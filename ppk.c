/*
 * OneSFTP - ppk.c : læser PuTTY-nøglefiler (.ppk, version 2 og 3)
 * (c) 2026 Knud Kjølhede Petersen
 *
 * PuTTY og WinSCP gemmer SSH-nøgler som .ppk. Her omdannes de i hukommelsen til
 * OpenSSH-format (uden kode), som resten af keyconv.c og libssh2 forstår.
 *
 *   Version 3 (PuTTY 0.75+): kode → Argon2 (id/i/d) → AES-256-CBC + HMAC-SHA-256
 *   Version 2 (ældre)      : kode → SHA-1          → AES-256-CBC + HMAC-SHA-1
 *   Version 1              : afvises (forældet og svag)
 *
 * Nøgletyper: ssh-ed25519, ecdsa-sha2-nistp256/384/521, ssh-rsa.
 * Filens MAC kontrolleres ALTID (også uden kode), før nøglen bruges, så en ændret
 * eller ødelagt fil afvises. Forkert kode giver også forkert MAC.
 * Al hemmelig data overskrives, før hukommelsen frigives.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <openssl/evp.h>
#include <openssl/crypto.h>

/* Argon2 kommer fra vault.c (OpenSSL's KDF). variant: 0 = Argon2d, 1 = Argon2i, 2 = Argon2id */
int ppk_argon2(int variant, const unsigned char *pw, size_t pl, const unsigned char *salt, size_t sl,
               unsigned t, unsigned m, unsigned p, unsigned char *out, size_t outl);
int ppk_to_openssh(const char *txt, const char *pass, char **out, size_t *outlen, char *err, int errn);

#define PPK_MAX_LINES 2000

typedef struct { unsigned char *b; size_t n, cap; int bad; } Buf;

static void b_raw(Buf *w, const void *d, size_t n)
{
    if (w->bad) return;
    if (w->n + n > w->cap) {
        size_t nc = (w->n + n) * 2 + 64;
        unsigned char *nb = malloc(nc);
        if (!nb) { w->bad = 1; return; }
        if (w->b) {
            memcpy(nb, w->b, w->n);
            OPENSSL_cleanse(w->b, w->cap);
            free(w->b);
        }
        w->b = nb;
        w->cap = nc;
    }
    if (n) memcpy(w->b + w->n, d, n);
    w->n += n;
}
static void b_u32(Buf *w, uint32_t v)
{
    unsigned char t[4] = {(unsigned char)(v >> 24), (unsigned char)(v >> 16), (unsigned char)(v >> 8), (unsigned char)v};
    b_raw(w, t, 4);
}
static void b_str(Buf *w, const void *d, size_t n) { b_u32(w, (uint32_t)n); b_raw(w, d, n); }
static void b_free(Buf *w)
{
    if (w->b) { OPENSSL_cleanse(w->b, w->cap); free(w->b); }
    memset(w, 0, sizeof *w);
}

typedef struct { const unsigned char *p; size_t n; } Rd;
static int r_str(Rd *r, const unsigned char **s, size_t *len)
{
    if (r->n < 4) return -1;
    uint32_t l = ((uint32_t)r->p[0] << 24) | ((uint32_t)r->p[1] << 16) | ((uint32_t)r->p[2] << 8) | r->p[3];
    if (l > r->n - 4) return -1;
    *s = r->p + 4;
    *len = l;
    r->p += 4 + l;
    r->n -= 4 + l;
    return 0;
}
static int is(const unsigned char *s, size_t n, const char *lit) { return strlen(lit) == n && !memcmp(s, lit, n); }

/* streng base64 (ingen andre tegn end alfabetet og = til sidst) */
static unsigned char *b64dec(const char *s, size_t sl, size_t *outn)
{
    unsigned char *o = malloc(sl / 4 * 3 + 3);
    if (!o) return NULL;
    size_t n = 0;
    uint32_t acc = 0;
    int bits = 0, pad = 0;
    for (size_t i = 0; i < sl; i++) {
        int c = (unsigned char)s[i], v;
        if (c == '=') { pad++; continue; }
        if (pad) { free(o); return NULL; }
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else { free(o); return NULL; }
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) { bits -= 8; o[n++] = (unsigned char)(acc >> bits); }
    }
    if (pad > 2 || (sl % 4) != 0) { OPENSSL_cleanse(o, n); free(o); return NULL; }
    *outn = n;
    return o;
}

static int hexval(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static int hexdec(const char *s, size_t sl, unsigned char *o, size_t cap, size_t *n)
{
    if (sl % 2 || sl / 2 > cap) return -1;
    for (size_t i = 0; i < sl; i += 2) {
        int a = hexval((unsigned char)s[i]), b = hexval((unsigned char)s[i + 1]);
        if (a < 0 || b < 0) return -1;
        o[i / 2] = (unsigned char)(a * 16 + b);
    }
    *n = sl / 2;
    return 0;
}

/* linjer: en linje er [s, s+len) uden \r\n */
typedef struct { const char *s; size_t len; } Line;

static int split_lines(const char *txt, Line *L, int cap)
{
    int n = 0;
    const char *p = txt;
    while (*p && n < cap) {
        const char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        size_t l2 = len;
        if (l2 && p[l2 - 1] == '\r') l2--;
        L[n].s = p;
        L[n].len = l2;
        n++;
        if (!e) break;
        p = e + 1;
    }
    return n;
}

/* "Nøgle: værdi" – returnerer værdien, hvis linjen har nøglen */
static int hdr(const Line *l, const char *key, const char **v, size_t *vl)
{
    size_t k = strlen(key);
    if (l->len < k + 2 || memcmp(l->s, key, k) || l->s[k] != ':' || l->s[k + 1] != ' ') return 0;
    *v = l->s + k + 2;
    *vl = l->len - k - 2;
    return 1;
}

static int num(const char *v, size_t vl, unsigned long max, unsigned long *out)
{
    if (!vl || vl > 9) return -1;
    unsigned long x = 0;
    for (size_t i = 0; i < vl; i++) {
        if (v[i] < '0' || v[i] > '9') return -1;
        x = x * 10 + (unsigned long)(v[i] - '0');
    }
    if (x > max) return -1;
    *out = x;
    return 0;
}

/* læs N base64-linjer efter "X-Lines: N" */
static unsigned char *lines_blob(const Line *L, int nl, int *i, const char *key, size_t *bn)
{
    const char *v;
    size_t vl;
    unsigned long cnt;
    if (*i >= nl || !hdr(&L[*i], key, &v, &vl) || num(v, vl, PPK_MAX_LINES, &cnt) || !cnt) return NULL;
    if ((unsigned long)(nl - *i - 1) < cnt) return NULL;
    size_t tot = 0;
    for (unsigned long k = 1; k <= cnt; k++) tot += L[*i + k].len;
    char *cat = malloc(tot + 1);
    if (!cat) return NULL;
    size_t o = 0;
    for (unsigned long k = 1; k <= cnt; k++) { memcpy(cat + o, L[*i + k].s, L[*i + k].len); o += L[*i + k].len; }
    cat[o] = 0;
    unsigned char *b = b64dec(cat, o, bn);
    OPENSSL_cleanse(cat, tot + 1);
    free(cat);
    *i += (int)cnt + 1;
    return b;
}

static int sha1_2(const void *a, size_t an, const void *b, size_t bn, unsigned char out[20])
{
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    unsigned int ol = 0;
    int ok = c && EVP_DigestInit_ex(c, EVP_sha1(), NULL) && EVP_DigestUpdate(c, a, an) && (!bn || EVP_DigestUpdate(c, b, bn)) &&
             EVP_DigestFinal_ex(c, out, &ol) && ol == 20;
    EVP_MD_CTX_free(c);
    return ok ? 0 : -1;
}

static int hmac(const char *md, const unsigned char *key, size_t kl, const unsigned char *d, size_t dn, unsigned char *out, size_t *ol)
{
    static const unsigned char nokey[1] = {0};
    size_t got = 0;
    if (!EVP_Q_mac(NULL, "HMAC", NULL, md, NULL, kl ? key : nokey, kl, d, dn, out, 64, &got)) return -1;
    *ol = got;
    return 0;
}

static int aes256cbc_dec(const unsigned char *key, const unsigned char *iv, unsigned char *d, size_t n)
{
    if (n % 16) return -1;
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int l1 = 0, l2 = 0;
    int ok = c && EVP_DecryptInit_ex(c, EVP_aes_256_cbc(), NULL, key, iv) && EVP_CIPHER_CTX_set_padding(c, 0) &&
             EVP_DecryptUpdate(c, d, &l1, d, (int)n) && EVP_DecryptFinal_ex(c, d + l1, &l2) && (size_t)(l1 + l2) == n;
    EVP_CIPHER_CTX_free(c);
    return ok ? 0 : -1;
}

static char *b64enc_lines(const unsigned char *d, size_t n, const char *label, size_t *outlen)
{
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t enc = (n + 2) / 3 * 4;
    size_t cap = enc + enc / 70 + 2 * strlen(label) + 64;
    char *o = malloc(cap);
    if (!o) return NULL;
    size_t k = (size_t)snprintf(o, cap, "-----BEGIN %s-----\n", label), col = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < n ? (uint32_t)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        char q[4] = {T[(v >> 18) & 63], T[(v >> 12) & 63], i + 1 < n ? T[(v >> 6) & 63] : '=', i + 2 < n ? T[v & 63] : '='};
        for (int j = 0; j < 4; j++) {
            o[k++] = q[j];
            if (++col == 70) { o[k++] = '\n'; col = 0; }
        }
    }
    if (col) o[k++] = '\n';
    k += (size_t)snprintf(o + k, cap - k, "-----END %s-----\n", label);
    *outlen = k;
    return o;
}

int ppk_to_openssh(const char *txt, const char *pass, char **out, size_t *outlen, char *err, int errn)
{
    *out = NULL;
    *outlen = 0;
    int rc = -1, ver = 0, enc = 0, kdfvar = -1;
    const char *v, *alg = NULL, *encv = NULL, *cmt = NULL, *macv = NULL;
    size_t vl, algl = 0, encl = 0, cmtl = 0, macl = 0, pubn = 0, privn = 0, saltn = 0, mac2n = 0;
    unsigned long a2mem = 0, a2pass = 0, a2par = 0;
    unsigned char *pub = NULL, *priv = NULL, salt[64], keymat[80], mac[64], mac2[64];
    Buf md = {0}, os = {0}, sec = {0};
    Line *L = calloc(PPK_MAX_LINES * 2 + 64, sizeof(Line));
    if (!pass) pass = "";
    memset(keymat, 0, sizeof keymat);
    if (!L) goto oom;
    int nl = split_lines(txt, L, PPK_MAX_LINES * 2 + 64), i = 0;

    if (nl < 1) goto bad;
    if (hdr(&L[0], "PuTTY-User-Key-File-3", &alg, &algl)) ver = 3;
    else if (hdr(&L[0], "PuTTY-User-Key-File-2", &alg, &algl)) ver = 2;
    else if (L[0].len >= 19 && !memcmp(L[0].s, "PuTTY-User-Key-File", 19)) {
        snprintf(err, errn, "denne gamle PuTTY-nøgle (version 1) er usikker og understøttes ikke. Åbn den i PuTTYgen og gem den igen");
        goto out;
    } else goto bad;
    i = 1;
    if (i >= nl || !hdr(&L[i], "Encryption", &encv, &encl)) goto bad;
    if (is((const unsigned char *)encv, encl, "none")) enc = 0;
    else if (is((const unsigned char *)encv, encl, "aes256-cbc")) enc = 1;
    else { snprintf(err, errn, "ukendt kryptering i .ppk-filen"); goto out; }
    i++;
    if (i >= nl || !hdr(&L[i], "Comment", &cmt, &cmtl)) goto bad;
    i++;
    pub = lines_blob(L, nl, &i, "Public-Lines", &pubn);
    if (!pub) goto bad;
    if (ver == 3 && enc) {
        if (i >= nl || !hdr(&L[i], "Key-Derivation", &v, &vl)) goto bad;
        if (is((const unsigned char *)v, vl, "Argon2id")) kdfvar = 2;
        else if (is((const unsigned char *)v, vl, "Argon2i")) kdfvar = 1;
        else if (is((const unsigned char *)v, vl, "Argon2d")) kdfvar = 0;
        else goto bad;
        i++;
        /* grænser: beskytter mod en fil, der beder om flere GB RAM eller timers regnetid */
        if (i >= nl || !hdr(&L[i], "Argon2-Memory", &v, &vl) || num(v, vl, 1048576, &a2mem) || a2mem < 8) goto bad;
        i++;
        if (i >= nl || !hdr(&L[i], "Argon2-Passes", &v, &vl) || num(v, vl, 1000, &a2pass) || !a2pass) goto bad;
        i++;
        if (i >= nl || !hdr(&L[i], "Argon2-Parallelism", &v, &vl) || num(v, vl, 64, &a2par) || !a2par || a2mem < 8 * a2par) goto bad;
        i++;
        if (i >= nl || !hdr(&L[i], "Argon2-Salt", &v, &vl) || hexdec(v, vl, salt, sizeof salt, &saltn) || saltn < 8) goto bad;
        i++;
    }
    priv = lines_blob(L, nl, &i, "Private-Lines", &privn);
    if (!priv) goto bad;
    if (i >= nl || !hdr(&L[i], "Private-MAC", &macv, &macl)) goto bad;
    if (hexdec(macv, macl, mac, sizeof mac, &mac2n)) goto bad;

    /* nøgle til dekryptering og MAC */
    size_t mklen = 0;
    if (ver == 3) {
        if (enc) {
            if (!pass[0]) { snprintf(err, errn, "nøglen er beskyttet med en kode – skriv den i feltet Adgangskode"); goto out; }
            if (ppk_argon2(kdfvar, (const unsigned char *)pass, strlen(pass), salt, saltn, (unsigned)a2pass, (unsigned)a2mem,
                           (unsigned)a2par, keymat, 80)) { snprintf(err, errn, "Argon2-beregningen fejlede"); goto out; }
            mklen = 32;                                   /* keymat: 32 AES-nøgle, 16 IV, 32 MAC-nøgle */
        }
    } else {
        if (enc) {
            if (!pass[0]) { snprintf(err, errn, "nøglen er beskyttet med en kode – skriv den i feltet Adgangskode"); goto out; }
            static const unsigned char c0[4] = {0, 0, 0, 0}, c1[4] = {0, 0, 0, 1};
            unsigned char h[40];
            if (sha1_2(c0, 4, pass, strlen(pass), h) || sha1_2(c1, 4, pass, strlen(pass), h + 20)) goto oom;
            memcpy(keymat, h, 32);                        /* AES-nøgle; IV = 0 */
            OPENSSL_cleanse(h, sizeof h);
        }
        static const char mk[] = "putty-private-key-file-mac-key";
        if (sha1_2(mk, strlen(mk), pass, enc ? strlen(pass) : 0, keymat + 48)) goto oom;
        mklen = 20;
    }
    if (enc) {
        unsigned char iv[16] = {0};
        if (ver == 3) memcpy(iv, keymat + 32, 16);
        if (privn % 16 || aes256cbc_dec(keymat, iv, priv, privn)) goto badkey;
    }
    /* MAC over type, kryptering, kommentar, offentlig og privat del */
    b_str(&md, alg, algl);
    b_str(&md, encv, encl);
    b_str(&md, cmt, cmtl);
    b_str(&md, pub, pubn);
    b_str(&md, priv, privn);
    if (md.bad) goto oom;
    size_t ml = 0;
    if (hmac(ver == 3 ? "SHA256" : "SHA1", keymat + 48, mklen, md.b, md.n, mac2, &ml)) goto oom;
    if (ml != mac2n || CRYPTO_memcmp(mac, mac2, ml)) {
        snprintf(err, errn, enc ? "forkert kode til nøglen (eller .ppk-filen er ændret)" : ".ppk-filen er ændret eller ødelagt (kontrolsummen passer ikke)");
        goto out;
    }

    /* omdan til OpenSSH: offentlig del fra Public-Lines, privat del fra Private-Lines */
    Rd rp = {pub, pubn}, rv = {priv, privn};
    const unsigned char *t, *a, *b, *c, *d, *e, *f;
    size_t tl, al, bl, cl, dl, el, fl;
    if (r_str(&rp, &t, &tl) || tl != algl || memcmp(t, alg, algl)) goto bad;
    b_u32(&sec, 0x4f6e6553);                              /* kontroltal (to ens) */
    b_u32(&sec, 0x4f6e6553);
    b_str(&sec, t, tl);
    if (is(t, tl, "ssh-ed25519")) {
        if (r_str(&rp, &a, &al) || al != 32 || r_str(&rv, &b, &bl) || bl != 32) goto bad;
        unsigned char sk[64];
        memcpy(sk, b, 32);
        memcpy(sk + 32, a, 32);
        b_str(&sec, a, 32);
        b_str(&sec, sk, 64);
        OPENSSL_cleanse(sk, sizeof sk);
    } else if (is(t, tl, "ecdsa-sha2-nistp256") || is(t, tl, "ecdsa-sha2-nistp384") || is(t, tl, "ecdsa-sha2-nistp521")) {
        if (r_str(&rp, &a, &al) || r_str(&rp, &b, &bl) || !bl || r_str(&rv, &c, &cl) || !cl) goto bad;
        if (al != 8 || memcmp(a, t + 11, 8)) goto bad;    /* kurvenavnet skal passe med typen */
        b_str(&sec, a, al);
        b_str(&sec, b, bl);
        b_str(&sec, c, cl);
    } else if (is(t, tl, "ssh-rsa")) {
        /* offentlig: e, n – privat: d, p, q, iqmp */
        if (r_str(&rp, &a, &al) || r_str(&rp, &b, &bl) || !al || !bl) goto bad;
        if (r_str(&rv, &c, &cl) || r_str(&rv, &d, &dl) || r_str(&rv, &e, &el) || r_str(&rv, &f, &fl) || !cl || !dl || !el || !fl) goto bad;
        b_str(&sec, b, bl);                               /* n */
        b_str(&sec, a, al);                               /* e */
        b_str(&sec, c, cl);                               /* d */
        b_str(&sec, f, fl);                               /* iqmp */
        b_str(&sec, d, dl);                               /* p */
        b_str(&sec, e, el);                               /* q */
    } else {
        snprintf(err, errn, "nøgletypen '%.*s' i .ppk-filen understøttes ikke (brug ed25519, ECDSA eller RSA)", (int)(tl > 40 ? 40 : tl), (const char *)t);
        goto out;
    }
    b_str(&sec, cmt, cmtl);
    for (unsigned char padb = 1; sec.n % 8; padb++) b_raw(&sec, &padb, 1);
    static const char magic[] = "openssh-key-v1";
    b_raw(&os, magic, sizeof magic);                      /* inkl. 0-byte */
    b_str(&os, "none", 4);
    b_str(&os, "none", 4);
    b_str(&os, "", 0);
    b_u32(&os, 1);
    b_str(&os, pub, pubn);
    b_str(&os, sec.b, sec.n);
    if (os.bad || sec.bad) goto oom;
    *out = b64enc_lines(os.b, os.n, "OPENSSH PRIVATE KEY", outlen);
    if (!*out) goto oom;
    rc = 0;
    goto out;
badkey:
    snprintf(err, errn, enc ? "forkert kode til nøglen (eller .ppk-filen er ændret)" : ".ppk-filen er ødelagt");
    goto out;
oom:
    snprintf(err, errn, "for lidt hukommelse til at læse nøglen");
    goto out;
bad:
    snprintf(err, errn, ".ppk-filen er ødelagt eller har et ukendt format");
out:
    if (priv) { OPENSSL_cleanse(priv, privn); free(priv); }
    free(pub);
    free(L);
    b_free(&md);
    b_free(&os);
    b_free(&sec);
    OPENSSL_cleanse(keymat, sizeof keymat);
    OPENSSL_cleanse(mac2, sizeof mac2);
    return rc;
}
