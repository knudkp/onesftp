/* ============================================================
 *  OneSFTP – keyconv.c
 *  Gør SSH-nøglefiler klar til libssh2 (OpenSSL-udgaven).
 *
 *  Oprindelig skrevet til libssh2's Windows-backend (WinCNG), som kun
 *  kunne læse RSA i det gamle PEM-format. Med OpenSSL kan libssh2 selv
 *  mere, men oversættelsen beholdes: den er afprøvet (også med fuzzing)
 *  og giver ens, forståelige fejlbeskeder. Formater i hukommelsen:
 *
 *    OPENSSH PRIVATE KEY (RSA)    -> RSA PRIVATE KEY (PKCS#1) – også kodebeskyttet
 *    OPENSSH PRIVATE KEY (ECDSA,  -> uændret + offentlig nøgle fra filens hoved
 *                         ed25519)
 *    PRIVATE KEY (PKCS#8, RSA/EC) -> PKCS#1 / OpenSSH-format
 *    EC PRIVATE KEY (SEC1)        -> OpenSSH-format
 *    RSA PRIVATE KEY              -> uændret
 *
 *    PuTTY (.ppk, version 2 og 3)  -> via ppk.c til OpenSSH-format
 *  FIDO-nøgler (sk-) og krypteret PKCS#8 giver en klar
 *  besked om, hvad man kan gøre i stedet.
 *
 *  Filen er data udefra: alle længder kontrolleres mod bufferen.
 *  (c) 2026 Knud Kjølhede Petersen
 * ============================================================ */
#define LOG_CAT LC_SECURITY
#include "onesftp.h"

/* fra libssh2 (bcrypt_pbkdf.c) – samme funktion som OpenSSH bruger */
int ssh2_bcrypt_pbkdf(const char *pass, size_t passlen, const unsigned char *salt, size_t saltlen,
                      unsigned char *key, size_t keylen, unsigned int rounds);

#define KEY_MAX_FILE  (64 * 1024)
#define KDF_MAX_ROUNDS 1000

/* ---------- små hjælpere ---------- */

typedef struct { const unsigned char *p; size_t n; } Rd;          /* læser med grænsekontrol */

static int rd_u32(Rd *r, unsigned *v)
{
    if (r->n < 4) return -1;
    *v = (unsigned)r->p[0] << 24 | (unsigned)r->p[1] << 16 | (unsigned)r->p[2] << 8 | r->p[3];
    r->p += 4;
    r->n -= 4;
    return 0;
}

static int rd_str(Rd *r, const unsigned char **s, size_t *len)
{
    unsigned l;
    if (rd_u32(r, &l) || l > r->n) return -1;
    *s = r->p;
    *len = l;
    r->p += l;
    r->n -= l;
    return 0;
}

static int str_is(const unsigned char *s, size_t n, const char *lit)
{
    return n == strlen(lit) && !memcmp(s, lit, n);
}

typedef struct { unsigned char *b; size_t n, cap; int bad; } Wr;    /* voksende buffer */

static void wr_raw(Wr *w, const void *d, size_t n)
{
    if (w->bad) return;
    if (w->n + n > w->cap) {
        size_t nc = (w->cap ? w->cap * 2 : 256);
        while (nc < w->n + n) nc *= 2;
        unsigned char *nb = malloc(nc), *old = w->b;
        if (!nb) { w->bad = 1; return; }
        if (old) memcpy(nb, old, w->n);
        w->b = nb;
        if (old) { SecureZeroMemory(old, w->cap); free(old); }   /* nøgledata ryddes før frigivelse */
        w->cap = nc;
    }
    memcpy(w->b + w->n, d, n);
    w->n += n;
}

static void wr_u32(Wr *w, unsigned v)
{
    unsigned char b[4] = {(unsigned char)(v >> 24), (unsigned char)(v >> 16), (unsigned char)(v >> 8), (unsigned char)v};
    wr_raw(w, b, 4);
}

static void wr_str(Wr *w, const void *d, size_t n) { wr_u32(w, (unsigned)n); wr_raw(w, d, n); }
static void wr_cstr(Wr *w, const char *s) { wr_str(w, s, strlen(s)); }

/* positivt heltal (big-endian, uden fortegn) som SSH-mpint */
static void wr_mpint(Wr *w, const unsigned char *d, size_t n)
{
    while (n && !*d) { d++; n--; }
    if (n && (*d & 0x80)) {
        wr_u32(w, (unsigned)n + 1);
        unsigned char z = 0;
        wr_raw(w, &z, 1);
        wr_raw(w, d, n);
    } else wr_str(w, d, n);
}

static void wr_free(Wr *w)
{
    if (w->b) { SecureZeroMemory(w->b, w->cap); free(w->b); }
    memset(w, 0, sizeof *w);
}

/* ---------- DER ---------- */

/* læs ét DER-element: tag, indhold. Kun bestemt længde (som i nøglefiler). */
static int der_get(Rd *r, int *tag, Rd *val)
{
    if (r->n < 2) return -1;
    *tag = r->p[0];
    size_t len = r->p[1], hdr = 2;
    if (len & 0x80) {
        int nb = (int)(len & 0x7F);
        if (nb < 1 || nb > 3 || r->n < (size_t)(2 + nb)) return -1;
        len = 0;
        for (int i = 0; i < nb; i++) len = len << 8 | r->p[2 + i];
        hdr = 2 + (size_t)nb;
    }
    if (len > r->n - hdr) return -1;
    val->p = r->p + hdr;
    val->n = len;
    r->p += hdr + len;
    r->n -= hdr + len;
    return 0;
}

static void der_hdr(Wr *w, int tag, size_t len)
{
    unsigned char h[5];
    int n = 0;
    h[n++] = (unsigned char)tag;
    if (len < 0x80) h[n++] = (unsigned char)len;
    else if (len < 0x100) { h[n++] = 0x81; h[n++] = (unsigned char)len; }
    else if (len < 0x10000) { h[n++] = 0x82; h[n++] = (unsigned char)(len >> 8); h[n++] = (unsigned char)len; }
    else { h[n++] = 0x83; h[n++] = (unsigned char)(len >> 16); h[n++] = (unsigned char)(len >> 8); h[n++] = (unsigned char)len; }
    wr_raw(w, h, n);
}

/* positivt heltal som DER INTEGER */
static void der_int(Wr *w, const unsigned char *d, size_t n)
{
    while (n && !*d) { d++; n--; }
    int pad = !n || (*d & 0x80);
    der_hdr(w, 0x02, n + (size_t)pad);
    if (pad) { unsigned char z = 0; wr_raw(w, &z, 1); }
    wr_raw(w, d, n);
}

/* ---------- stor-tals-rest: r = a mod m (til RSA's dp/dq) ---------- */

static int big_mod(const unsigned char *a, size_t an, const unsigned char *m, size_t mn,
                   unsigned char *out, size_t *outn)
{
    while (mn && !*m) { m++; mn--; }
    if (!mn || mn > 1024 || an > 2048) return -1;
    int L = (int)(mn + 4) / 4 + 1;                  /* 32-bit-lemmer, mindst-betydende først */
    unsigned *M = calloc((size_t)L, 4), *R = calloc((size_t)L, 4);
    if (!M || !R) { free(M); free(R); return -1; }
    for (size_t i = 0; i < mn; i++) M[i / 4] |= (unsigned)m[mn - 1 - i] << (8 * (i % 4));
    for (size_t i = 0; i < an * 8; i++) {           /* bit for bit fra den mest betydende */
        int bit = (a[i / 8] >> (7 - i % 8)) & 1;
        unsigned c = (unsigned)bit;
        for (int k = 0; k < L; k++) {                /* R = R*2 + bit */
            unsigned nc = R[k] >> 31;
            R[k] = R[k] << 1 | c;
            c = nc;
        }
        int ge = 1;                                  /* R >= M ? */
        for (int k = L - 1; k >= 0; k--)
            if (R[k] != M[k]) { ge = R[k] > M[k]; break; }
        if (ge) {
            unsigned long long br = 0;
            for (int k = 0; k < L; k++) {
                unsigned long long d = (unsigned long long)R[k] - M[k] - br;
                R[k] = (unsigned)d;
                br = (d >> 63) & 1;
            }
        }
    }
    for (size_t i = 0; i < mn; i++) out[mn - 1 - i] = (unsigned char)(R[i / 4] >> (8 * (i % 4)));
    *outn = mn;
    SecureZeroMemory(R, (size_t)L * 4);
    free(M);
    free(R);
    return 0;
}

/* tal minus 1 (big-endian, uden fortegn); tallet er > 1 for RSA-primtal */
static void minus_one(unsigned char *d, size_t n)
{
    for (size_t i = n; i-- > 0;) {
        if (d[i]) { d[i]--; return; }
        d[i] = 0xFF;
    }
}

/* ---------- PEM ---------- */

static char *pem_wrap(const char *label, const unsigned char *der, size_t n, int width, size_t *outlen)
{
    size_t b64n = (n + 2) / 3 * 4;
    char *b = malloc(b64n + 1);
    size_t cap = b64n + b64n / (size_t)width + 2 * strlen(label) + 64;
    char *o = malloc(cap);
    if (!b || !o) { free(b); free(o); return NULL; }
    b64enc(der, (int)n, b, 0);
    size_t k = (size_t)sprintf(o, "-----BEGIN %s-----\n", label);
    for (size_t i = 0; i < b64n; i += (size_t)width) {
        size_t l = b64n - i < (size_t)width ? b64n - i : (size_t)width;
        memcpy(o + k, b + i, l);
        k += l;
        o[k++] = '\n';
    }
    k += (size_t)sprintf(o + k, "-----END %s-----\n", label);
    SecureZeroMemory(b, b64n + 1);
    free(b);
    *outlen = k;
    return o;
}

/* find base64-indholdet mellem BEGIN/END-linjerne og dekod det */
static unsigned char *pem_body(const char *txt, const char *label, size_t *n)
{
    char begin[80], end[80];
    snprintf(begin, sizeof begin, "-----BEGIN %s-----", label);
    snprintf(end, sizeof end, "-----END %s-----", label);
    const char *a = strstr(txt, begin), *e;
    if (!a) return NULL;
    a += strlen(begin);
    e = strstr(a, end);
    if (!e) return NULL;
    if (memchr(a, ':', (size_t)(e - a))) return NULL;          /* "Proc-Type:"-hoveder: gammel krypteret PEM */
    size_t len = (size_t)(e - a);
    char *tmp = malloc(len + 1);
    unsigned char *out = malloc(len + 1);
    if (!tmp || !out) { free(tmp); free(out); return NULL; }
    memcpy(tmp, a, len);
    tmp[len] = 0;
    *n = (size_t)b64dec(tmp, out, (int)len);
    SecureZeroMemory(tmp, len);
    free(tmp);
    return out;
}

/* "type base64" – det format libssh2 læser offentlige nøgler i */
static char *pub_line(const unsigned char *blob, size_t n, size_t *outlen)
{
    Rd r = {blob, n};
    const unsigned char *t;
    size_t tl;
    if (rd_str(&r, &t, &tl) || tl > 64) return NULL;
    char *o = malloc(tl + 2 + (n + 2) / 3 * 4 + 4);
    if (!o) return NULL;
    memcpy(o, t, tl);
    o[tl] = ' ';
    b64enc(blob, (int)n, o + tl + 1, 0);
    *outlen = strlen(o);
    return o;
}

/* ---------- AES-CTR (OpenSSH's standard til kodebeskyttede nøgler) ---------- */

static int aes_ctr(const unsigned char *key, size_t keylen, const unsigned char iv[16], unsigned char *data, size_t n)
{
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_KEY_HANDLE k = NULL;
    int ok = -1;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, NULL, 0)) return -1;
    if (BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_ECB, sizeof(BCRYPT_CHAIN_MODE_ECB), 0))
        goto out;
    if (BCryptGenerateSymmetricKey(alg, &k, NULL, 0, (PUCHAR)key, (ULONG)keylen, 0)) goto out;
    unsigned char ctr[16], ks[16];
    memcpy(ctr, iv, 16);
    for (size_t off = 0; off < n; off += 16) {
        ULONG got = 0;
        if (BCryptEncrypt(k, ctr, 16, NULL, NULL, 0, ks, 16, &got, 0) || got != 16) goto out;
        size_t l = n - off < 16 ? n - off : 16;
        for (size_t i = 0; i < l; i++) data[off + i] ^= ks[i];
        for (int i = 15; i >= 0; i--) if (++ctr[i]) break;
    }
    SecureZeroMemory(ks, sizeof ks);
    ok = 0;
out:
    if (k) BCryptDestroyKey(k);
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

/* ---------- RSA -> PKCS#1 ---------- */

/* n, e, d, iqmp, p, q (uden fortegn) -> "RSA PRIVATE KEY"-PEM */
static char *rsa_pkcs1(const unsigned char *n, size_t nn, const unsigned char *e, size_t en,
                       const unsigned char *d, size_t dn, const unsigned char *iqmp, size_t in,
                       const unsigned char *p, size_t pn, const unsigned char *q, size_t qn, size_t *outlen)
{
    unsigned char *pm1 = malloc(pn + 1), *qm1 = malloc(qn + 1), *dp = malloc(pn + 1), *dq = malloc(qn + 1);
    char *pem = NULL;
    Wr body = {0}, all = {0};
    size_t dpn = 0, dqn = 0;
    if (!pm1 || !qm1 || !dp || !dq || !pn || !qn) goto out;
    memcpy(pm1, p, pn);
    memcpy(qm1, q, qn);
    minus_one(pm1, pn);
    minus_one(qm1, qn);
    if (big_mod(d, dn, pm1, pn, dp, &dpn) || big_mod(d, dn, qm1, qn, dq, &dqn)) goto out;
    unsigned char zero = 0;
    der_int(&body, &zero, 1);                        /* version 0 */
    der_int(&body, n, nn);
    der_int(&body, e, en);
    der_int(&body, d, dn);
    der_int(&body, p, pn);
    der_int(&body, q, qn);
    der_int(&body, dp, dpn);
    der_int(&body, dq, dqn);
    der_int(&body, iqmp, in);
    if (body.bad) goto out;
    der_hdr(&all, 0x30, body.n);
    wr_raw(&all, body.b, body.n);
    if (all.bad) goto out;
    pem = pem_wrap("RSA PRIVATE KEY", all.b, all.n, 64, outlen);
out:
    if (dp) SecureZeroMemory(dp, pn + 1);
    if (dq) SecureZeroMemory(dq, qn + 1);
    free(pm1); free(qm1); free(dp); free(dq);
    wr_free(&body);
    wr_free(&all);
    return pem;
}

/* ---------- EC (SEC1) -> OpenSSH-format ---------- */

static const char *curve_from_oid(const unsigned char *o, size_t n)
{
    static const unsigned char p256[] = {0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07};
    static const unsigned char p384[] = {0x2B, 0x81, 0x04, 0x00, 0x22};
    static const unsigned char p521[] = {0x2B, 0x81, 0x04, 0x00, 0x23};
    if (n == sizeof p256 && !memcmp(o, p256, n)) return "nistp256";
    if (n == sizeof p384 && !memcmp(o, p384, n)) return "nistp384";
    if (n == sizeof p521 && !memcmp(o, p521, n)) return "nistp521";
    return NULL;
}

/* SEC1 ECPrivateKey (DER). curve kan komme udefra (PKCS#8). */
static int ec_to_openssh(const unsigned char *der, size_t dn, const char *curve,
                         char **priv, size_t *pl, char **pub, size_t *ul, char *err, int errn)
{
    Rd r = {der, dn}, seq, v;
    int tag;
    const unsigned char *d = NULL, *Q = NULL;
    size_t dl = 0, Ql = 0;
    if (der_get(&r, &tag, &seq) || tag != 0x30) goto bad;
    if (der_get(&seq, &tag, &v) || tag != 0x02) goto bad;              /* version 1 */
    if (der_get(&seq, &tag, &v) || tag != 0x04) goto bad;              /* privat tal */
    d = v.p;
    dl = v.n;
    while (seq.n) {
        Rd x;
        if (der_get(&seq, &tag, &x)) goto bad;
        if (tag == 0xA0) {                                               /* [0] kurve-OID */
            Rd o;
            int t2;
            if (der_get(&x, &t2, &o) || t2 != 0x06) goto bad;
            const char *c2 = curve_from_oid(o.p, o.n);
            if (!c2) { snprintf(err, errn, "ukendt EC-kurve (kun P-256, P-384 og P-521 kan bruges)"); return -1; }
            curve = c2;
        } else if (tag == 0xA1) {                                        /* [1] offentlig nøgle */
            Rd b;
            int t2;
            if (der_get(&x, &t2, &b) || t2 != 0x03 || b.n < 2 || b.p[0] != 0) goto bad;
            Q = b.p + 1;
            Ql = b.n - 1;
        }
    }
    if (!curve) { snprintf(err, errn, "EC-nøglen angiver ikke sin kurve"); return -1; }
    if (!Q) {
        snprintf(err, errn, "EC-nøglen mangler den offentlige del. Konvertér den med:  ssh-keygen -p -f nøglefil");
        return -1;
    }
    char ktype[32];
    snprintf(ktype, sizeof ktype, "ecdsa-sha2-%s", curve);
    Wr pb = {0}, pv = {0}, all = {0};
    wr_cstr(&pb, ktype);
    wr_cstr(&pb, curve);
    wr_str(&pb, Q, Ql);
    unsigned chk;
    BCryptGenRandom(NULL, (PUCHAR)&chk, sizeof chk, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    wr_u32(&pv, chk);
    wr_u32(&pv, chk);
    wr_cstr(&pv, ktype);
    wr_cstr(&pv, curve);
    wr_str(&pv, Q, Ql);
    wr_mpint(&pv, d, dl);
    wr_cstr(&pv, "");                                                    /* kommentar */
    for (unsigned char pad = 1; pv.n % 8; pad++) wr_raw(&pv, &pad, 1);
    wr_raw(&all, "openssh-key-v1", 15);                                  /* inkl. 0-byte */
    wr_cstr(&all, "none");
    wr_cstr(&all, "none");
    wr_cstr(&all, "");
    wr_u32(&all, 1);
    wr_str(&all, pb.b, pb.n);
    wr_str(&all, pv.b, pv.n);
    int rc = -1;
    if (!pb.bad && !pv.bad && !all.bad) {
        *priv = pem_wrap("OPENSSH PRIVATE KEY", all.b, all.n, 70, pl);
        *pub = pub_line(pb.b, pb.n, ul);
        rc = *priv && *pub ? 0 : -1;
    }
    wr_free(&pb);
    wr_free(&pv);
    wr_free(&all);
    if (rc) snprintf(err, errn, "ikke nok hukommelse");
    return rc;
bad:
    snprintf(err, errn, "EC-nøglefilen er beskadiget eller i et ukendt format");
    return -1;
}

/* ---------- OpenSSH-format ---------- */

static int from_openssh(const char *txt, const char *pass, char **priv, size_t *pl, char **pub, size_t *ul,
                        char *err, int errn)
{
    size_t n = 0;
    unsigned char *raw = pem_body(txt, "OPENSSH PRIVATE KEY", &n);
    int rc = -1;
    unsigned char *sec = NULL;
    size_t secn = 0;
    if (!raw) { snprintf(err, errn, "OpenSSH-nøglen kunne ikke læses"); return -1; }
    Rd r = {raw, n};
    const unsigned char *ciph, *kdf, *kdfo, *pubblob, *privblob;
    size_t cl, kl, kol, pbl, pvl;
    unsigned nkeys;
    if (n < 15 || memcmp(raw, "openssh-key-v1", 15)) goto bad;
    r.p += 15;
    r.n -= 15;
    if (rd_str(&r, &ciph, &cl) || rd_str(&r, &kdf, &kl) || rd_str(&r, &kdfo, &kol) || rd_u32(&r, &nkeys) ||
        nkeys != 1 || rd_str(&r, &pubblob, &pbl) || rd_str(&r, &privblob, &pvl))
        goto bad;
    Rd pr = {pubblob, pbl};
    const unsigned char *kt;
    size_t ktl;
    if (rd_str(&pr, &kt, &ktl)) goto bad;

    if (str_is(kt, ktl, "sk-ssh-ed25519@openssh.com") || str_is(kt, ktl, "sk-ecdsa-sha2-nistp256@openssh.com")) {
        snprintf(err, errn, "Nøgler på en sikkerhedsnøgle (FIDO/YubiKey, typen 'sk-') kan ikke bruges direkte. "
                            "Løsning: læg nøglen i SSH-agenten (Windows: 'ssh-add nøglefil') og sæt flueben i 'Brug SSH-agent'.");
        goto out;
    }
    if ((ktl > 11 && !memcmp(kt, "ecdsa-sha2-", 11)) || str_is(kt, ktl, "ssh-ed25519")) {   /* libssh2 klarer resten selv */
        *priv = _strdup(txt);
        *pl = strlen(txt);
        *pub = pub_line(pubblob, pbl, ul);
        rc = *priv && *pub ? 0 : -1;
        if (rc) snprintf(err, errn, "ikke nok hukommelse");
        goto out;
    }
    if (!str_is(kt, ktl, "ssh-rsa")) {
        snprintf(err, errn, "nøgletypen '%.*s' understøttes ikke (brug ed25519, ECDSA eller RSA, eller SSH-agenten)",
                 (int)(ktl > 40 ? 40 : ktl), kt);
        goto out;
    }

    /* RSA: dekryptér om nødvendigt, og lav PKCS#1 */
    sec = malloc(pvl ? pvl : 1);
    if (!sec) goto bad;
    memcpy(sec, privblob, pvl);
    secn = pvl;
    if (!str_is(ciph, cl, "none")) {
        size_t keylen;
        if (str_is(ciph, cl, "aes256-ctr")) keylen = 32;
        else if (str_is(ciph, cl, "aes192-ctr")) keylen = 24;
        else if (str_is(ciph, cl, "aes128-ctr")) keylen = 16;
        else {
            snprintf(err, errn, "nøglen er krypteret med '%.*s', som ikke understøttes. Skift kode med:  "
                                "ssh-keygen -p -Z aes256-ctr -f nøglefil", (int)(cl > 30 ? 30 : cl), ciph);
            goto out;
        }
        if (!str_is(kdf, kl, "bcrypt")) goto bad;
        if (!pass || !pass[0]) {
            snprintf(err, errn, "nøglen er beskyttet med en kode – skriv nøglens kode i feltet Adgangskode");
            goto out;
        }
        Rd ko = {kdfo, kol};
        const unsigned char *salt;
        size_t sl;
        unsigned rounds;
        if (rd_str(&ko, &salt, &sl) || rd_u32(&ko, &rounds) || !rounds) goto bad;
        if (rounds > KDF_MAX_ROUNDS) {
            snprintf(err, errn, "nøglens KDF bruger %u runder (højst %d tilladt)", rounds, KDF_MAX_ROUNDS);
            goto out;
        }
        if (secn % 16) goto bad;
        unsigned char km[48];
        if (ssh2_bcrypt_pbkdf(pass, strlen(pass), salt, sl, km, keylen + 16, rounds) < 0) goto bad;
        int dr = aes_ctr(km, keylen, km + keylen, sec, secn);
        SecureZeroMemory(km, sizeof km);
        if (dr) { snprintf(err, errn, "nøglen kunne ikke dekrypteres"); goto out; }
    }
    Rd s = {sec, secn};
    unsigned c1, c2;
    if (rd_u32(&s, &c1) || rd_u32(&s, &c2)) goto bad;
    if (c1 != c2) { snprintf(err, errn, "forkert kode til nøglen"); goto out; }
    const unsigned char *t2, *N, *E, *D, *IQ, *P, *Q;
    size_t t2l, Nl, El, Dl, IQl, Pl, Ql;
    if (rd_str(&s, &t2, &t2l) || !str_is(t2, t2l, "ssh-rsa") || rd_str(&s, &N, &Nl) || rd_str(&s, &E, &El) ||
        rd_str(&s, &D, &Dl) || rd_str(&s, &IQ, &IQl) || rd_str(&s, &P, &Pl) || rd_str(&s, &Q, &Ql))
        goto bad;
    *priv = rsa_pkcs1(N, Nl, E, El, D, Dl, IQ, IQl, P, Pl, Q, Ql, pl);
    *pub = pub_line(pubblob, pbl, ul);
    rc = *priv && *pub ? 0 : -1;
    if (rc) snprintf(err, errn, "RSA-nøglen kunne ikke omdannes");
    goto out;
bad:
    snprintf(err, errn, "OpenSSH-nøglefilen er beskadiget");
out:
    if (sec) { SecureZeroMemory(sec, secn); free(sec); }
    SecureZeroMemory(raw, n);
    free(raw);
    return rc;
}

/* ---------- PKCS#8 (ukrypteret) ---------- */

static int from_pkcs8(const char *txt, char **priv, size_t *pl, char **pub, size_t *ul, char *err, int errn)
{
    static const unsigned char oid_rsa[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x01};
    static const unsigned char oid_ec[] = {0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x02, 0x01};
    size_t n = 0;
    unsigned char *raw = pem_body(txt, "PRIVATE KEY", &n);
    int rc = -1, tag;
    if (!raw) { snprintf(err, errn, "PKCS#8-nøglen kunne ikke læses"); return -1; }
    Rd r = {raw, n}, seq, v, alg, oid, inner;
    if (der_get(&r, &tag, &seq) || tag != 0x30 || der_get(&seq, &tag, &v) || tag != 0x02 ||
        der_get(&seq, &tag, &alg) || tag != 0x30 || der_get(&alg, &tag, &oid) || tag != 0x06 ||
        der_get(&seq, &tag, &inner) || tag != 0x04)
        goto bad;
    if (oid.n == sizeof oid_rsa && !memcmp(oid.p, oid_rsa, oid.n)) {
        *priv = pem_wrap("RSA PRIVATE KEY", inner.p, inner.n, 64, pl);    /* indholdet ER PKCS#1 */
        *pub = NULL;
        *ul = 0;
        rc = *priv ? 0 : -1;
    } else if (oid.n == sizeof oid_ec && !memcmp(oid.p, oid_ec, oid.n)) {
        Rd co;
        const char *curve = NULL;
        if (!der_get(&alg, &tag, &co) && tag == 0x06) curve = curve_from_oid(co.p, co.n);
        rc = ec_to_openssh(inner.p, inner.n, curve, priv, pl, pub, ul, err, errn);
    } else {
        snprintf(err, errn, "nøgletypen i PKCS#8-filen understøttes ikke (brug RSA eller ECDSA)");
    }
    goto out;
bad:
    snprintf(err, errn, "PKCS#8-nøglefilen er beskadiget");
out:
    SecureZeroMemory(raw, n);
    free(raw);
    return rc;
}

/* ---------- indgang ---------- */

/* læs hele filen (Unicode-sti), 0-termineret, højst max bytes */
static char *read_small(const wchar_t *path, size_t *n, size_t max)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER sz;
    char *b = NULL;
    if (GetFileSizeEx(h, &sz) && sz.QuadPart > 0 && (unsigned long long)sz.QuadPart <= max) {
        b = malloc((size_t)sz.QuadPart + 1);
        DWORD got = 0;
        if (b && ReadFile(h, b, (DWORD)sz.QuadPart, &got, NULL) && got == (DWORD)sz.QuadPart) {
            b[got] = 0;
            *n = got;
        } else { free(b); b = NULL; }
    }
    CloseHandle(h);
    return b;
}

/* fortolk nøglefilens indhold (0-termineret tekst, n bytes). Ren funktion, fuzz-testet. */
int key_prepare_mem(const char *txt, size_t n, const char *pass, char **priv, size_t *pl, char **pub, size_t *ul,
                    char *err, int errn)
{
    *priv = *pub = NULL;
    *pl = *ul = 0;
    err[0] = 0;
    int rc = -1;
    if (strstr(txt, "-----BEGIN OPENSSH PRIVATE KEY-----"))
        rc = from_openssh(txt, pass, priv, pl, pub, ul, err, errn);
    else if (strstr(txt, "-----BEGIN RSA PRIVATE KEY-----")) {
        *priv = _strdup(txt);                                            /* libssh2 læser selv dette format */
        *pl = n;
        rc = *priv ? 0 : -1;
    } else if (strstr(txt, "-----BEGIN EC PRIVATE KEY-----")) {
        size_t dn = 0;
        unsigned char *der = pem_body(txt, "EC PRIVATE KEY", &dn);
        if (!der) snprintf(err, errn, "kodebeskyttede EC-nøgler i PEM-format understøttes ikke. Konvertér med:  "
                                      "ssh-keygen -p -f nøglefil   (giver OpenSSH-format)");
        else {
            rc = ec_to_openssh(der, dn, NULL, priv, pl, pub, ul, err, errn);
            SecureZeroMemory(der, dn);
            free(der);
        }
    } else if (strstr(txt, "-----BEGIN ENCRYPTED PRIVATE KEY-----"))
        snprintf(err, errn, "krypteret PKCS#8 understøttes ikke. Konvertér med:  ssh-keygen -p -f nøglefil   "
                            "(giver OpenSSH-format, som OneSFTP kan læse – også med kode)");
    else if (strstr(txt, "-----BEGIN PRIVATE KEY-----"))
        rc = from_pkcs8(txt, priv, pl, pub, ul, err, errn);
    else if (!strncmp(txt, "PuTTY-User-Key-File", 19)) {                /* PuTTY/WinSCP (.ppk) – se ppk.c */
        char *os = NULL;
        size_t osl = 0;
        if (ppk_to_openssh(txt, pass, &os, &osl, err, errn) == 0) {
            rc = from_openssh(os, "", priv, pl, pub, ul, err, errn);
            SecureZeroMemory(os, osl);
            free(os);
        }
    }
    else if (strstr(txt, "-----BEGIN DSA PRIVATE KEY-----"))
        snprintf(err, errn, "DSA-nøgler er forældede og usikre og understøttes ikke. Lav en ny:  ssh-keygen -t ecdsa");
    else if (!strncmp(txt, "ssh-", 4) || !strncmp(txt, "ecdsa-", 6))
        snprintf(err, errn, "det er den OFFENTLIGE nøgle (.pub). Vælg filen uden .pub");
    else
        snprintf(err, errn, "ukendt nøgleformat");
    if (rc) {
        if (*priv) { SecureZeroMemory(*priv, *pl); free(*priv); }
        free(*pub);
        *priv = *pub = NULL;
        if (!err[0]) snprintf(err, errn, "nøglen kunne ikke læses");
    }
    return rc;
}

int key_prepare(const wchar_t *path, const char *pass, char **priv, size_t *pl, char **pub, size_t *ul,
                char *err, int errn)
{
    *priv = *pub = NULL;
    *pl = *ul = 0;
    size_t n = 0;
    char *txt = read_small(path, &n, KEY_MAX_FILE);
    if (!txt) {
        snprintf(err, errn, "nøglefilen kan ikke åbnes (findes den, og er den under 64 KB?)");
        return -1;
    }
    int rc = key_prepare_mem(txt, n, pass, priv, pl, pub, ul, err, errn);
    SecureZeroMemory(txt, n);
    free(txt);
    return rc;
}
