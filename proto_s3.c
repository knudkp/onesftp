/*
 * OneSFTP - proto_s3.c : Amazon S3 og S3-kompatible (R2, B2, Wasabi, Spaces, MinIO)
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Signatur: AWS Signature Version 4. Adressering: path-style (https://endepunkt/bucket/nøgle).
 * Stier i OneSFTP: "/" = liste over buckets, "/bucket/mappe/fil".
 */
#define LOG_CAT LC_CONN
#include "onesftp.h"
#include <winhttp.h>

#define EMPTY_SHA "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"

typedef struct S3 {
    HINTERNET ses, con;
    int secure, port, nohome;
    wchar_t host[256];
    char hosthdr[300];
    char region[64];
    char ak[256], sk[512];
    int revdone;                 /* tjekket, om certifikatet er tilbagekaldt */
} S3;

typedef struct S3H { HINTERNET req; } S3H;

/* ---------- hjælpere ---------- */
static void aws_enc(const char *in, char *out, int n, int keepslash)
{
    static const char *H = "0123456789ABCDEF";
    int o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && o < n - 4; p++) {
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || strchr("-_.~", *p) ||
            (keepslash && *p == '/'))
            out[o++] = (char)*p;
        else { out[o++] = '%'; out[o++] = H[*p >> 4]; out[o++] = H[*p & 15]; }
    }
    out[o] = 0;
}

/* "/bucket/a/b" -> bucket="bucket", key="a/b" */
static void split(const char *path, char *bucket, int bn, char *key, int kn)
{
    while (*path == '/') path++;
    const char *sl = strchr(path, '/');
    if (!sl) { scpy(bucket, path, bn); key[0] = 0; return; }
    int l = (int)(sl - path);
    if (l >= bn) l = bn - 1;
    memcpy(bucket, path, l);
    bucket[l] = 0;
    scpy(key, sl + 1, kn);
}

static void guess_region(const char *h, char *out, int n)
{
    const char *p;
    if (strstr(h, ".r2.cloudflarestorage.com")) { scpy(out, "auto", n); return; }
    if (!strncmp(h, "s3.", 3) && (p = strchr(h + 3, '.')) && (strstr(h, "amazonaws.com") || strstr(h, "backblazeb2.com") ||
                                                             strstr(h, "wasabisys.com"))) {
        int l = (int)(p - (h + 3));
        if (l > 0 && l < n && strncmp(h + 3, "amazonaws", 9)) { memcpy(out, h + 3, l); out[l] = 0; return; }
    }
    if (!strncmp(h, "s3-", 3) && (p = strstr(h, ".amazonaws.com"))) {
        int l = (int)(p - (h + 3));
        if (l > 0 && l < n) { memcpy(out, h + 3, l); out[l] = 0; return; }
    }
    if ((p = strstr(h, ".digitaloceanspaces.com")) && p > h) {
        int l = (int)(p - h);
        const char *dot = memchr(h, '.', l);
        if (dot) { l = (int)(p - dot - 1); h = dot + 1; }
        if (l > 0 && l < n) { memcpy(out, h, l); out[l] = 0; return; }
    }
    scpy(out, "us-east-1", n);
}

static int s3_xml_err(Conn *c, const char *what, const char *body, int st)
{
    char code[128] = "", msg[512] = "";
    if (body) {
        const char *e = body + strlen(body);
        xml_text(body, e, "Code", code, sizeof code);
        xml_text(body, e, "Message", msg, sizeof msg);
    }
    if (!strcmp(code, "SignatureDoesNotMatch")) return conn_err(c, "%s: forkert Secret Access Key (signaturen passer ikke)", what);
    if (!strcmp(code, "InvalidAccessKeyId")) return conn_err(c, "%s: ukendt Access Key ID", what);
    if (!strcmp(code, "AccessDenied")) return conn_err(c, "%s: adgang nægtet", what);
    if (!strcmp(code, "NoSuchBucket")) return conn_err(c, "%s: bucketten findes ikke", what);
    if (!strcmp(code, "NoSuchKey")) return conn_err(c, "%s: filen findes ikke (mapper kan ikke omdøbes på S3)", what);
    if (!strcmp(code, "BucketNotEmpty")) return conn_err(c, "%s: bucketten er ikke tom", what);
    if (!strcmp(code, "BucketAlreadyExists") || !strcmp(code, "BucketAlreadyOwnedByYou")) return conn_err(c, "%s: navnet er allerede i brug", what);
    if (!strcmp(code, "AuthorizationHeaderMalformed") || !strcmp(code, "PermanentRedirect"))
        return conn_err(c, "%s: forkert region – udfyld feltet Region i Site Manager (%s)", what, msg);
    if (code[0]) return conn_err(c, "%s: %s %s", what, code, msg);
    return conn_err(c, "%s: HTTP-status %d", what, st);
}

/* Opretter og signerer en forespørgsel. canon_query skal være sorteret og kodet. */
static HINTERNET s3_open(Conn *c, const char *verb, const char *bucket, const char *key, const char *canon_query,
                         const char *payload_hash, const char *copy_source)
{
    S3 *s = c->priv;
    char uri[4096], ek[3500];
    if (!bucket[0]) strcpy(uri, "/");
    else {
        aws_enc(key, ek, sizeof ek, 1);
        snprintf(uri, sizeof uri, "/%s/%s", bucket, ek);
    }
    SYSTEMTIME st;
    GetSystemTime(&st);
    char amzdate[20], date8[10];
    snprintf(amzdate, sizeof amzdate, "%04d%02d%02dT%02d%02d%02dZ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    memcpy(date8, amzdate, 8);
    date8[8] = 0;
    char cs_enc[3700] = "";
    if (copy_source) aws_enc(copy_source, cs_enc, sizeof cs_enc, 1);
    char canon[9000];
    snprintf(canon, sizeof canon, "%s\n%s\n%s\nhost:%s\nx-amz-content-sha256:%s\n%s%s%sx-amz-date:%s\n\n%s\n%s", verb, uri,
             canon_query ? canon_query : "", s->hosthdr, payload_hash, copy_source ? "x-amz-copy-source:" : "",
             copy_source ? cs_enc : "", copy_source ? "\n" : "", amzdate,
             copy_source ? "host;x-amz-content-sha256;x-amz-copy-source;x-amz-date" : "host;x-amz-content-sha256;x-amz-date",
             payload_hash);
    unsigned char h[32], k1[32], k2[32], k3[32], k4[32], sig[32];
    char hhex[65], sts[512], ksec[600], sighex[65];
    sha256(canon, strlen(canon), h);
    hexstr(h, 32, hhex);
    snprintf(sts, sizeof sts, "AWS4-HMAC-SHA256\n%s\n%s/%s/s3/aws4_request\n%s", amzdate, date8, s->region, hhex);
    snprintf(ksec, sizeof ksec, "AWS4%s", s->sk);
    hmac_sha256(ksec, (int)strlen(ksec), date8, strlen(date8), k1);
    hmac_sha256(k1, 32, s->region, strlen(s->region), k2);
    hmac_sha256(k2, 32, "s3", 2, k3);
    hmac_sha256(k3, 32, "aws4_request", 12, k4);
    hmac_sha256(k4, 32, sts, strlen(sts), sig);
    hexstr(sig, 32, sighex);
    SecureZeroMemory(ksec, sizeof ksec);
    SecureZeroMemory(k1, 32); SecureZeroMemory(k2, 32); SecureZeroMemory(k3, 32); SecureZeroMemory(k4, 32);

    char full[4200];
    snprintf(full, sizeof full, "%s%s%s", uri, canon_query && canon_query[0] ? "?" : "", canon_query ? canon_query : "");
    wchar_t *wv = u2w(verb), *wp = u2w(full);
    HINTERNET r = WinHttpOpenRequest(s->con, wv, wp, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                     (s->secure ? WINHTTP_FLAG_SECURE : 0) | WINHTTP_FLAG_ESCAPE_DISABLE |
                                         WINHTTP_FLAG_ESCAPE_DISABLE_QUERY);
    free(wv);
    free(wp);
    if (!r) return NULL;
    DWORD dis = WINHTTP_DISABLE_REDIRECTS;
    WinHttpSetOption(r, WINHTTP_OPTION_DISABLE_FEATURE, &dis, sizeof dis);
    char hdr[6000];
    snprintf(hdr, sizeof hdr,
             "x-amz-date: %s\r\nx-amz-content-sha256: %s\r\n%s%s%sAuthorization: AWS4-HMAC-SHA256 Credential=%s/%s/%s/s3/aws4_request, "
             "SignedHeaders=%s, Signature=%s\r\n",
             amzdate, payload_hash, copy_source ? "x-amz-copy-source: " : "", copy_source ? cs_enc : "", copy_source ? "\r\n" : "",
             s->ak, date8, s->region,
             copy_source ? "host;x-amz-content-sha256;x-amz-copy-source;x-amz-date" : "host;x-amz-content-sha256;x-amz-date", sighex);
    wchar_t *wh = u2w(hdr);
    WinHttpAddRequestHeaders(r, wh, (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    free(wh);
    return r;
}

static int status_of(HINTERNET r)
{
    DWORD st = 0, sl = sizeof st;
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &st, &sl, NULL);
    return (int)st;
}

static char *body_of(HINTERNET r)
{
    size_t cap = 65536, len = 0;
    char *b = malloc(cap);
    if (!b) { b = malloc(1); cap = b ? 1 : 0; }
    for (;;) {
        DWORD got = 0;
        if (!b || buf_reserve(&b, &cap, len + 16384 + 1, NET_BODY_MAX)) {
            applog("ADVARSEL: serverens svar er over %u MB – afkortet", (unsigned)(NET_BODY_MAX >> 20));
            break;
        }
        if (!WinHttpReadData(r, b + len, 16384, &got) || !got) break;
        len += got;
    }
    if (!b) return xstrdup("");
    b[len] = 0;
    return b;
}

static int net_err(Conn *c, const char *what)
{
    DWORD e = GetLastError();
    if (e == ERROR_WINHTTP_CONNECTION_ERROR) c->lost = 1;
    return conn_err(c, "%s: netværksfejl (WinHTTP %lu)%s", what, (unsigned long)e,
                    e == ERROR_WINHTTP_SECURE_FAILURE ? " – certifikatet kunne ikke verificeres" : "");
}

/* Simpel forespørgsel; returnerer status eller -1 og evt. svar */
static int s3_simple(Conn *c, const char *verb, const char *bucket, const char *key, const char *q, const char *body,
                     const char *copy_source, char **resp)
{
    char ph[65] = EMPTY_SHA;
    DWORD bl = body ? (DWORD)strlen(body) : 0;
    if (bl) { unsigned char h[32]; sha256(body, bl, h); hexstr(h, 32, ph); }
    HINTERNET r = s3_open(c, verb, bucket, key, q, ph, copy_source);
    if (!r) return net_err(c, "Forespørgsel");
    if (!WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, (LPVOID)body, bl, bl, 0) || !WinHttpReceiveResponse(r, NULL)) {
        net_err(c, "Forespørgsel");
        WinHttpCloseHandle(r);
        return -1;
    }
    S3 *s3c = c->priv;
    if (!s3c->revdone) {
        s3c->revdone = 1;
        if (winhttp_cert_revoked(r)) {
            conn_err(c, "Serverens certifikat er tilbagekaldt – eller det kunne ikke kontrolleres, og streng kontrol er slået til. Forbindelsen afvises.");
            WinHttpCloseHandle(r);
            return -1;
        }
    }
    int st = status_of(r);
    char *b = body_of(r);
    if (st == 301) {
        wchar_t reg[64] = L"";
        DWORD l = sizeof reg;
        if (WinHttpQueryHeaders(r, WINHTTP_QUERY_CUSTOM, L"x-amz-bucket-region", reg, &l, NULL) && reg[0]) {
            char r8[64];
            w2ub(reg, r8, sizeof r8);
            conn_err(c, "Bucketten ligger i regionen %s – skriv den i feltet Region i Site Manager", r8);
            free(b);
            WinHttpCloseHandle(r);
            return -2;
        }
    }
    WinHttpCloseHandle(r);
    applog("S3 %s /%s%s%s%s%s -> %d", verb, bucket, bucket[0] ? "/" : "", key, q && q[0] ? "?" : "", q ? q : "", st);
    if (resp) *resp = b; else free(b);
    return st;
}

/* ---------- forbindelse ---------- */
static void s3_disconnect(Conn *c)
{
    S3 *s = c->priv;
    if (!s) return;
    if (s->con) WinHttpCloseHandle(s->con);
    if (s->ses) WinHttpCloseHandle(s->ses);
    SecureZeroMemory(s->sk, sizeof s->sk);
    free(s);
    c->priv = NULL;
    c->connected = 0;
}

static int s3_connect(Conn *c)
{
    S3 *s = calloc(1, sizeof *s);
    c->priv = s;
    c->lost = 0;
    char h8[300];
    w2ub(c->site.host, h8, sizeof h8);
    char *hp = h8;
    s->secure = 1;
    if (!_strnicmp(hp, "http://", 7)) { s->secure = 0; hp += 7; }
    else if (!_strnicmp(hp, "https://", 8)) hp += 8;
    char *sl = strchr(hp, '/');
    if (sl) *sl = 0;
    char *pc = strchr(hp, ':');
    s->port = c->site.port ? c->site.port : (s->secure ? 443 : 80);
    if (pc) { s->port = atoi(pc + 1); *pc = 0; }
    u2wb(hp, s->host, 256);
    if ((s->secure && s->port == 443) || (!s->secure && s->port == 80)) scpy(s->hosthdr, hp, sizeof s->hosthdr);
    else snprintf(s->hosthdr, sizeof s->hosthdr, "%s:%d", hp, s->port);
    if (c->site.region[0]) w2ub(c->site.region, s->region, sizeof s->region);
    else guess_region(hp, s->region, sizeof s->region);
    w2ub(c->site.user, s->ak, sizeof s->ak);
    pass_plain(&c->site, s->sk, sizeof s->sk);
    if (!s->ak[0] || !s->sk[0]) { conn_err(c, "S3 kræver Access Key ID (brugernavn) og Secret Access Key (adgangskode)"); goto fail; }
    s->ses = WinHttpOpen(L"OneSFTP/" APP_VER, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s->ses) s->ses = WinHttpOpen(L"OneSFTP/" APP_VER, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s->ses) { net_err(c, "WinHTTP"); goto fail; }
    if (winhttp_tls_setup(s->ses)) { conn_err(c, "Kun TLS 1.3 er valgt, men Windows kan ikke bruge TLS 1.3 her"); goto fail; }
    WinHttpSetTimeouts(s->ses, CONN_TIMEOUT_MS, CONN_TIMEOUT_MS, 60000, 120000);
    s->con = WinHttpConnect(s->ses, s->host, (INTERNET_PORT)s->port, 0);
    if (!s->con) { net_err(c, "Kan ikke forbinde"); goto fail; }
    applog("Forbinder til S3 %s://%s (region %s) ...", s->secure ? "https" : "http", s->hosthdr, s->region);
    /* test: list buckets – eller startmappens bucket, hvis nøglen kun må se den */
    char start[600] = "", bucket[256], key[512];
    w2ub(c->site.rdir, start, sizeof start);
    split(start, bucket, sizeof bucket, key, sizeof key);
    char *resp = NULL;
    int st = bucket[0] ? s3_simple(c, "GET", bucket, "", "list-type=2&max-keys=1", NULL, NULL, &resp)
                       : s3_simple(c, "GET", "", "", "", NULL, NULL, &resp);
    if (st == -2) { free(resp); goto fail; }
    if (st < 0) goto fail;
    if (st == 404 && bucket[0]) {                 /* startbucket findes ikke (endnu): vis bucket-listen */
        free(resp);
        resp = NULL;
        st = s3_simple(c, "GET", "", "", "", NULL, NULL, &resp);
        if (st == 200) {
            applog("Bucketten '%s' findes ikke – viser listen over buckets i stedet (F7 opretter den)", bucket);
            s->nohome = 1;
        } else if (st >= 0) { free(resp); resp = NULL; conn_err(c, "Login afvist: bucketten '%s' findes ikke", bucket); goto fail; }
    }
    if (st == -2) { free(resp); goto fail; }
    if (st < 0) goto fail;
    if (st != 200) { s3_xml_err(c, "Login afvist", resp, st); free(resp); goto fail; }
    free(resp);
    c->connected = 1;
    snprintf(c->info, sizeof c->info, "S3 – %s, region %s%s", s->hosthdr, s->region, s->secure ? ", https" : ", http (ukrypteret)");
    applog("Forbundet: %s", c->info);
    return 0;
fail:
    {
        char e[1024];
        scpy(e, c->err, sizeof e);
        s3_disconnect(c);
        scpy(c->err, e, sizeof c->err);
    }
    return -1;
}

static int s3_home(Conn *c, char *out, int n)
{
    S3 *s = c->priv;
    w2ub(c->site.rdir[0] && !(s && s->nohome) ? c->site.rdir : L"/", out, n);
    size_t l = strlen(out);
    while (l > 1 && out[l - 1] == '/') out[--l] = 0;
    if (!out[0]) scpy(out, "/", n);
    return 0;
}

static i64 iso_time(const char *s)
{
    int y, mo, d, h, mi, se;
    if (sscanf(s, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &se) != 6) return 0;
    return mk_utc(y, mo, d, h, mi, se);
}

/* ---------- listning ---------- */
/* ListAllMyBucketsResult -> liste over buckets. Ren funktion, fuzz-testet. */
int s3_parse_buckets(const char *resp, RList *out)
{
    const char *p = resp, *end = resp + strlen(resp);
    while ((p = xml_find(p, end, "Bucket", 0))) {
        const char *e = xml_find(p, end, "Bucket", 1);
        if (!e) break;
        char nm[256], cd[64];
        if (xml_text(p, e, "Name", nm, sizeof nm)) {
            xml_unescape(nm);
            RFile f;
            memset(&f, 0, sizeof f);
            f.name = xstrdup(nm);
            f.isdir = 1;
            if (xml_text(p, e, "CreationDate", cd, sizeof cd)) f.mtime = iso_time(cd);
            rlist_add(out, &f);
        }
        p = e + 1;
    }
    return 0;
}

/* ListBucketResult (v2) -> filer og "mapper" under prefix. token får evt. næste side. Ren funktion, fuzz-testet. */
int s3_parse_objects(const char *resp, const char *prefix, RList *out, char *token, int tokcap)
{
    size_t pl = strlen(prefix);
    const char *end = resp + strlen(resp);
    for (const char *p = resp; (p = xml_find(p, end, "Contents", 0));) {
        const char *e = xml_find(p, end, "Contents", 1);
        if (!e) break;
        char k[2100], sz[32], lm[64];
        if (xml_text(p, e, "Key", k, sizeof k)) {
            xml_unescape(k);
            if (strlen(k) > pl && !strncmp(k, prefix, pl)) {     /* kun nøgler under den ønskede mappe */
                RFile f;
                memset(&f, 0, sizeof f);
                f.name = xstrdup(k + pl);
                if (xml_text(p, e, "Size", sz, sizeof sz)) f.size = _strtoui64(sz, NULL, 10);
                if (xml_text(p, e, "LastModified", lm, sizeof lm)) f.mtime = iso_time(lm);
                f.hidden = f.name[0] == '.';
                rlist_add(out, &f);
            }
        }
        p = e + 1;
    }
    for (const char *p = resp; (p = xml_find(p, end, "CommonPrefixes", 0));) {
        const char *e = xml_find(p, end, "CommonPrefixes", 1);
        if (!e) break;
        char k[2100];
        if (xml_text(p, e, "Prefix", k, sizeof k)) {
            xml_unescape(k);
            size_t kl = strlen(k);
            if (kl && k[kl - 1] == '/') k[--kl] = 0;
            if (kl > pl && !strncmp(k, prefix, pl)) {
                RFile f;
                memset(&f, 0, sizeof f);
                f.name = xstrdup(k + pl);
                f.isdir = 1;
                f.hidden = f.name[0] == '.';
                rlist_add(out, &f);
            }
        }
        p = e + 1;
    }
    char trunc[16] = "";
    xml_text(resp, end, "IsTruncated", trunc, sizeof trunc);
    token[0] = 0;
    if (!strcmp(trunc, "true")) {
        xml_text(resp, end, "NextContinuationToken", token, tokcap);
        xml_unescape(token);
    }
    return 0;
}

static int s3_list(Conn *c, const char *path, RList *out)
{
    char bucket[256], key[2048];
    split(path, bucket, sizeof bucket, key, sizeof key);
    char *resp = NULL;
    if (!bucket[0]) {
        int st = s3_simple(c, "GET", "", "", "", NULL, NULL, &resp);
        if (st < 0) return -1;
        if (st != 200) { s3_xml_err(c, "Kan ikke liste buckets", resp, st); free(resp); return -1; }
        s3_parse_buckets(resp, out);
        free(resp);
        return 0;
    }
    char prefix[2100] = "";
    if (key[0]) snprintf(prefix, sizeof prefix, "%s%s", key, key[strlen(key) - 1] == '/' ? "" : "/");
    char token[2048] = "";
    for (int page = 0; page < 1000; page++) {
        char q[6000], ep[4200], et[4200];
        aws_enc(prefix, ep, sizeof ep, 0);
        aws_enc(token, et, sizeof et, 0);
        /* parametre i alfabetisk orden (kræves af signaturen) */
        snprintf(q, sizeof q, "%s%s%sdelimiter=%%2F&list-type=2&prefix=%s", token[0] ? "continuation-token=" : "", token[0] ? et : "",
                 token[0] ? "&" : "", ep);
        int st = s3_simple(c, "GET", bucket, "", q, NULL, NULL, &resp);
        if (st < 0) return -1;
        if (st != 200) { s3_xml_err(c, "Kan ikke åbne mappen", resp, st); free(resp); return -1; }
        s3_parse_objects(resp, prefix, out, token, sizeof token);
        free(resp);
        resp = NULL;
        if (!token[0]) break;
    }
    return 0;
}

/* ---------- overførsler ---------- */
static void *s3_open_read(Conn *c, const char *path, u64 off, u64 *size)
{
    char bucket[256], key[2048];
    split(path, bucket, sizeof bucket, key, sizeof key);
    HINTERNET r = s3_open(c, "GET", bucket, key, "", EMPTY_SHA, NULL);
    if (!r) { net_err(c, "Kan ikke hente"); return NULL; }
    if (off) {
        wchar_t rg[64];
        _snwprintf(rg, 64, L"Range: bytes=%llu-\r\n", off);
        WinHttpAddRequestHeaders(r, rg, (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
    }
    if (!WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0) || !WinHttpReceiveResponse(r, NULL)) {
        net_err(c, "Kan ikke hente");
        WinHttpCloseHandle(r);
        return NULL;
    }
    int st = status_of(r);
    if (st != 200 && st != 206) {
        char *b = body_of(r);
        s3_xml_err(c, "Kan ikke hente", b, st);
        free(b);
        WinHttpCloseHandle(r);
        return NULL;
    }
    if (size) {
        wchar_t cl[64];
        DWORD l = sizeof cl;
        *size = 0;
        if (WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, NULL, cl, &l, NULL)) *size = _wcstoui64(cl, NULL, 10) + off;
    }
    S3H *h = calloc(1, sizeof *h);
    h->req = r;
    return h;
}

static int s3_read(Conn *c, void *hh, char *buf, int len)
{
    S3H *h = hh;
    DWORD got = 0;
    if (!WinHttpReadData(h->req, buf, (DWORD)len, &got)) return net_err(c, "Læsefejl");
    return (int)got;
}

static int s3_close(Conn *c, void *hh, int complete)
{
    (void)c; (void)complete;
    S3H *h = hh;
    WinHttpCloseHandle(h->req);
    free(h);
    return 0;
}

static void *s3_open_write(Conn *c, const char *path, u64 size, u64 off)
{
    if (off) { conn_err(c, "S3 kan ikke genoptage uploads"); return NULL; }
    if (size > 5ULL * 1024 * 1024 * 1024) { conn_err(c, "Filer over 5 GB kræver multipart-upload, som endnu ikke understøttes"); return NULL; }
    char bucket[256], key[2048];
    split(path, bucket, sizeof bucket, key, sizeof key);
    if (!key[0]) { conn_err(c, "Åbn en bucket først – filer kan ikke ligge uden for en bucket"); return NULL; }
    HINTERNET r = s3_open(c, "PUT", bucket, key, "", "UNSIGNED-PAYLOAD", NULL);
    if (!r) { net_err(c, "Kan ikke skrive"); return NULL; }
    if (!WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, (DWORD)size, 0)) {
        net_err(c, "Kan ikke skrive");
        WinHttpCloseHandle(r);
        return NULL;
    }
    S3H *h = calloc(1, sizeof *h);
    h->req = r;
    return h;
}

static int s3_write(Conn *c, void *hh, const char *buf, int len)
{
    S3H *h = hh;
    while (len > 0) {
        DWORD put = 0;
        if (!WinHttpWriteData(h->req, buf, (DWORD)len, &put)) return net_err(c, "Skrivefejl");
        buf += put;
        len -= (int)put;
    }
    return 0;
}

static int s3_close_write(Conn *c, void *hh, int complete)
{
    S3H *h = hh;
    int res = complete ? 0 : -1;
    if (complete) {
        if (!WinHttpReceiveResponse(h->req, NULL)) res = net_err(c, "Upload fejlede");
        else {
            int st = status_of(h->req);
            if (st < 200 || st >= 300) {
                char *b = body_of(h->req);
                res = s3_xml_err(c, "Upload fejlede", b, st);
                free(b);
            }
        }
    }
    WinHttpCloseHandle(h->req);
    free(h);
    return res;
}

/* ---------- filhandlinger ---------- */
static int ok_or(Conn *c, int st, char *resp, const char *what)
{
    if (st < 0) { free(resp); return -1; }
    if (st >= 200 && st < 300) { free(resp); return 0; }
    s3_xml_err(c, what, resp, st);
    free(resp);
    return -1;
}

/* AWS' regler for bucketnavne: 3-63 tegn, små bogstaver, tal, punktum og bindestreg */
static int bucket_name_ok(const char *b)
{
    size_t n = strlen(b);
    if (n < 3 || n > 63) return 0;
    for (size_t i = 0; i < n; i++)
        if (!((b[i] >= 'a' && b[i] <= 'z') || (b[i] >= '0' && b[i] <= '9') || b[i] == '-' || b[i] == '.')) return 0;
    if (!isalnum((unsigned char)b[0]) || !isalnum((unsigned char)b[n - 1]) || strstr(b, "..")) return 0;
    return 1;
}

static int s3_mkdir(Conn *c, const char *path)
{
    char bucket[256], key[2048], k2[2100];
    split(path, bucket, sizeof bucket, key, sizeof key);
    char *resp = NULL;
    if (!key[0]) {                                     /* ny bucket */
        S3 *s = c->priv;
        if (!bucket_name_ok(bucket))
            return conn_err(c, "Ugyldigt bucketnavn '%s': brug 3-63 tegn – kun små bogstaver, tal, punktum og bindestreg "
                               "(start og slut med bogstav/tal)", bucket);
        char body[400] = "";
        if (strcmp(s->region, "us-east-1") && strcmp(s->region, "auto"))
            snprintf(body, sizeof body, "<CreateBucketConfiguration xmlns=\"http://s3.amazonaws.com/doc/2006-03-01/\">"
                                        "<LocationConstraint>%s</LocationConstraint></CreateBucketConfiguration>", s->region);
        return ok_or(c, s3_simple(c, "PUT", bucket, "", "", body[0] ? body : NULL, NULL, &resp), resp, "Kan ikke oprette bucket");
    }
    snprintf(k2, sizeof k2, "%s/", key);                /* mappe = tom "mappe/"-markør */
    return ok_or(c, s3_simple(c, "PUT", bucket, k2, "", NULL, NULL, &resp), resp, "Kan ikke oprette mappe");
}

static int s3_rmdir(Conn *c, const char *path)
{
    char bucket[256], key[2048], k2[2100];
    split(path, bucket, sizeof bucket, key, sizeof key);
    char *resp = NULL;
    if (!key[0]) return ok_or(c, s3_simple(c, "DELETE", bucket, "", "", NULL, NULL, &resp), resp, "Kan ikke slette bucket");
    snprintf(k2, sizeof k2, "%s/", key);
    int st = s3_simple(c, "DELETE", bucket, k2, "", NULL, NULL, &resp);
    if (st == 404) st = 204;
    return ok_or(c, st, resp, "Kan ikke slette mappe");
}

static int s3_remove(Conn *c, const char *path)
{
    char bucket[256], key[2048];
    split(path, bucket, sizeof bucket, key, sizeof key);
    char *resp = NULL;
    return ok_or(c, s3_simple(c, "DELETE", bucket, key, "", NULL, NULL, &resp), resp, "Kan ikke slette");
}

static int s3_rename(Conn *c, const char *a, const char *b)
{
    char ba[256], ka[2048], bb[256], kb[2048], src[2400];
    split(a, ba, sizeof ba, ka, sizeof ka);
    split(b, bb, sizeof bb, kb, sizeof kb);
    if (!ka[0] || !kb[0]) return conn_err(c, "Buckets kan ikke omdøbes");
    snprintf(src, sizeof src, "/%s/%s", ba, ka);
    char *resp = NULL;
    int st = s3_simple(c, "PUT", bb, kb, "", NULL, src, &resp);
    /* S3 kan svare 200 med en fejl i XML-kroppen */
    if (st == 200 && resp && strstr(resp, "<Error>")) st = 500;
    if (ok_or(c, st, resp, "Kan ikke omdøbe")) return -1;
    return s3_remove(c, a);
}

const FsOps g_s3Ops = {
    "S3", '/', s3_connect, s3_disconnect, s3_list, s3_home,
    s3_open_read, s3_read, s3_close, s3_open_write, s3_write, s3_close_write,
    s3_mkdir, s3_rmdir, s3_remove, s3_rename, NULL, NULL, NULL, NULL
};
