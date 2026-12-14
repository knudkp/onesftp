/*
 * OneSFTP - proto_dav.c : WebDAV (http/https) via WinHTTP
 * (c) 2026 Knud Kjølhede Petersen
 */
#define LOG_CAT LC_CONN
#include "onesftp.h"
#include <winhttp.h>

typedef struct Dav {
    HINTERNET ses, con;
    int secure, insecure;
    DWORD lasterr;
    int probing;                                  /* første forsøg ved connect: certifikatfejl er forventet og logges ikke */
    char pinfp[96];
    char lastloc[512];
    wchar_t host[256];
    int port;
    char auth[1024];
    int revdone;                 /* tjekket, om certifikatet er tilbagekaldt */
    volatile LONG pinstate;      /* godkendt certifikat: 0 ikke set, 1 passer, 2 passer IKKE (sat i dav_cb) */
} Dav;

typedef struct DavH {
    HINTERNET req;
    int write;
} DavH;

static void url_enc(const char *path, char *out, int n)
{
    static const char *H = "0123456789ABCDEF";
    int o = 0;
    for (const unsigned char *p = (const unsigned char *)path; *p && o < n - 4; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') ||
            strchr("/-_.~!$&'()*+,;=:@", *p))
            out[o++] = (char)*p;
        else { out[o++] = '%'; out[o++] = H[*p >> 4]; out[o++] = H[*p & 15]; }
    }
    out[o] = 0;
}

static int dav_err(Conn *c, const char *what, const char *path)
{
    DWORD e = GetLastError();
    if (c->priv) ((Dav *)c->priv)->lasterr = e;
    const char *m;
    switch (e) {
    case ERROR_WINHTTP_TIMEOUT:            m = "tiden løb ud"; break;
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:  m = "værtsnavnet kunne ikke findes"; break;
    case ERROR_WINHTTP_CANNOT_CONNECT:     m = "kan ikke forbinde"; break;
    case ERROR_WINHTTP_CONNECTION_ERROR:   m = "forbindelsen blev afbrudt"; c->lost = 1; break;
    case ERROR_WINHTTP_SECURE_FAILURE:     m = "TLS/certifikat-fejl"; break;
    case ERROR_WINHTTP_SECURE_CHANNEL_ERROR: m = "TLS-forbindelsen fejlede"; break;
    case ERROR_WINHTTP_OPERATION_CANCELLED: m = "afbrudt"; break;
    default: {
        static char b[48];
        snprintf(b, sizeof b, "WinHTTP-fejl %lu", (unsigned long)e);
        m = b;
    }
    }
    Dav *dv = c->priv;
    if (dv && dv->probing && (e == ERROR_WINHTTP_SECURE_FAILURE || e == ERROR_WINHTTP_SECURE_CHANNEL_ERROR)) {
        snprintf(c->err, sizeof c->err, "%s: %s", what, m);   /* stille: certifikatet kontrolleres herefter */
        return -1;
    }
    return conn_err(c, "%s%s%s%s: %s", what, path ? " '" : "", path ? path : "", path ? "'" : "", m);
}

static const char *status_text(int st)
{
    switch (st) {
    case 401: return "login afvist (401)";
    case 403: return "adgang nægtet (403)";
    case 404: return "findes ikke (404)";
    case 405: return "handlingen er ikke tilladt (405)";
    case 409: return "konflikt – findes forældremappen? (409)";
    case 412: return "forudsætning fejlede – findes målet allerede? (412)";
    case 423: return "låst (423)";
    case 507: return "ikke mere plads på serveren (507)";
    default: {
        static char b[48];
        snprintf(b, sizeof b, "HTTP-status %d", st);
        return b;
    }
    }
}

/* SHA-256-fingeraftryk af certifikatet – samme form som cert_check() */
static void cert_fp(PCCERT_CONTEXT cert, char *fp, int fpn)
{
    unsigned char h[32];
    char b[64];
    sha256(cert->pbCertEncoded, cert->cbCertEncoded, h);
    b64enc(h, 32, b, 1);
    snprintf(fp, fpn, "SHA256:%s", b);
}

/* Godkendt (uverificeret) certifikat: login-headeren må først sendes, når det er bekræftet, at
   serveren viser PRÆCIS det godkendte certifikat. WinHTTP kalder denne funktion, når TLS-
   forbindelsen er oprettet, men før forespørgslen sendes. Headeren lægges kun på her – passer
   certifikatet ikke (eller kan det ikke læses), sendes forespørgslen uden login og afvises
   bagefter af dav_pin_ok(). Fejler det at lægge headeren på, går forespørgslen også uden login:
   det kan give "login afvist", men aldrig sende koden til en forkert server. */
static void CALLBACK dav_cb(HINTERNET h, DWORD_PTR ctx, DWORD status, LPVOID info, DWORD len)
{
    (void)info; (void)len;
    if (status != WINHTTP_CALLBACK_STATUS_SENDING_REQUEST || !ctx) return;
    Dav *d = (Dav *)ctx;
    PCCERT_CONTEXT cert = NULL;
    DWORD sz = sizeof cert;
    char fp[96] = "";
    if (WinHttpQueryOption(h, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &cert, &sz) && cert) {
        cert_fp(cert, fp, sizeof fp);
        CertFreeCertificateContext(cert);
    }
    int ok = d->pinfp[0] && fp[0] && !strcmp(fp, d->pinfp);
    InterlockedExchange(&d->pinstate, ok ? 1 : 2);
    if (ok && d->auth[0]) {
        wchar_t *wh = u2w(d->auth);
        if (wh) {
            WinHttpAddRequestHeaders(h, wh, (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
            SecureZeroMemory(wh, wcslen(wh) * sizeof *wh);
            free(wh);
        }
    }
}

static HINTERNET dav_open(Conn *c, const wchar_t *verb, const char *path, const char *extra)
{
    Dav *d = c->priv;
    char enc[4096];
    url_enc(path, enc, sizeof enc);
    wchar_t *wp = u2w(enc);
    HINTERNET r = WinHttpOpenRequest(d->con, verb, wp, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                     d->secure ? WINHTTP_FLAG_SECURE : 0);
    free(wp);
    if (!r) return NULL;
    if (d->insecure) {
        DWORD fl = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID |
                   SECURITY_FLAG_IGNORE_CERT_DATE_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
        WinHttpSetOption(r, WINHTTP_OPTION_SECURITY_FLAGS, &fl, sizeof fl);
        /* login-headeren lægges først på i dav_cb, når certifikatet er kontrolleret */
        DWORD_PTR ctx = (DWORD_PTR)d;
        InterlockedExchange(&d->pinstate, 0);
        if (!WinHttpSetOption(r, WINHTTP_OPTION_CONTEXT_VALUE, &ctx, sizeof ctx) ||
            WinHttpSetStatusCallback(r, dav_cb, WINHTTP_CALLBACK_FLAG_SEND_REQUEST, 0) == WINHTTP_INVALID_STATUS_CALLBACK) {
            WinHttpCloseHandle(r);
            SetLastError(ERROR_WINHTTP_SECURE_FAILURE);
            return NULL;
        }
    }
    /* Sikkerhed: følg aldrig omdirigeringer automatisk (login-headeren må ikke sendes videre) */
    DWORD dis = WINHTTP_DISABLE_REDIRECTS;
    WinHttpSetOption(r, WINHTTP_OPTION_DISABLE_FEATURE, &dis, sizeof dis);
    char hdr[4096];
    /* Login sendes kun direkte, når WinHTTP selv har verificeret certifikatet (eller ved http) */
    snprintf(hdr, sizeof hdr, "%s%s", d->insecure ? "" : d->auth, extra ? extra : "");
    if (hdr[0]) {
        wchar_t *wh = u2w(hdr);
        WinHttpAddRequestHeaders(r, wh, (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        SecureZeroMemory(wh, wcslen(wh) * sizeof *wh);
        free(wh);
    }
    SecureZeroMemory(hdr, sizeof hdr);
    return r;
}

static int dav_status(HINTERNET r)
{
    DWORD st = 0, sl = sizeof st;
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &st, &sl, NULL);
    return (int)st;
}

/* Ved godkendt (uverificeret) certifikat: kontrollér at det stadig er præcis det samme */
static int dav_pin_ok(Conn *c, HINTERNET r)
{
    Dav *d = c->priv;
    if (!d->secure || !d->insecure || !d->pinfp[0]) return 1;
    if (d->pinstate == 2) {
        conn_err(c, "Serverens certifikat er ÆNDRET – login blev ikke sendt, og forbindelsen afbrydes af sikkerhedshensyn");
        return 0;
    }
    PCCERT_CONTEXT cert = NULL;
    DWORD sz = sizeof cert;
    if (!WinHttpQueryOption(r, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &cert, &sz) || !cert) {
        conn_err(c, "Serverens certifikat kunne ikke læses – afbryder af sikkerhedshensyn");
        return 0;
    }
    char prob[256], fp[96], desc[512];
    cert_check(cert, d->host, prob, sizeof prob, fp, sizeof fp, desc, sizeof desc);
    CertFreeCertificateContext(cert);
    if (strcmp(fp, d->pinfp)) {
        conn_err(c, "Serverens certifikat er ÆNDRET (%s) – afbryder af sikkerhedshensyn", fp);
        return 0;
    }
    return 1;
}

static void dav_remember_location(Conn *c, HINTERNET r, int st)
{
    Dav *d = c->priv;
    d->lastloc[0] = 0;
    if (st < 300 || st >= 400) return;
    wchar_t loc[512];
    DWORD l = sizeof loc;
    if (WinHttpQueryHeaders(r, WINHTTP_QUERY_LOCATION, NULL, loc, &l, NULL)) w2ub(loc, d->lastloc, sizeof d->lastloc);
}

static char *read_all(HINTERNET r, size_t *outlen)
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
    if (outlen) *outlen = len;
    return b;
}

/* Simpel forespørgsel uden streaming. Returnerer HTTP-status eller -1. */
static int dav_simple(Conn *c, const wchar_t *verb, const char *path, const char *extra, const char *body,
                      char **resp)
{
    HINTERNET r = dav_open(c, verb, path, extra);
    if (!r) { dav_err(c, "Forespørgsel fejlede", path); return -1; }
    DWORD bl = body ? (DWORD)strlen(body) : 0;
    if (!WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, (LPVOID)body, bl, bl, 0) ||
        !WinHttpReceiveResponse(r, NULL)) {
        dav_err(c, "Forespørgsel fejlede", path);
        WinHttpCloseHandle(r);
        return -1;
    }
    if (!dav_pin_ok(c, r)) { WinHttpCloseHandle(r); return -1; }
    Dav *dv = c->priv;
    if (dv->secure && !dv->revdone) {
        dv->revdone = 1;
        if (winhttp_cert_revoked(r)) {
            conn_err(c, "Serverens certifikat er tilbagekaldt – eller det kunne ikke kontrolleres, og streng kontrol er slået til. Forbindelsen afvises.");
            WinHttpCloseHandle(r);
            return -1;
        }
    }
    int st = dav_status(r);
    dav_remember_location(c, r, st);
    if (resp) *resp = read_all(r, NULL);
    WinHttpCloseHandle(r);
    applog("%ls %s -> %d", verb, path, st);
    return st;
}

static void d_disconnect(Conn *c)
{
    Dav *d = c->priv;
    if (!d) return;
    if (d->con) WinHttpCloseHandle(d->con);
    if (d->ses) WinHttpCloseHandle(d->ses);
    SecureZeroMemory(d->auth, sizeof d->auth);
    free(d);
    c->priv = NULL;
    c->connected = 0;
}

static const char *PROPFIND_BODY =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
    "<D:propfind xmlns:D=\"DAV:\"><D:prop><D:resourcetype/><D:getcontentlength/><D:getlastmodified/>"
    "</D:prop></D:propfind>";

static int d_connect(Conn *c)
{
    Dav *d = calloc(1, sizeof *d);
    c->priv = d;
    c->lost = 0;
    d->secure = c->site.proto == P_DAVS || c->site.proto == P_HTTPS;
    int http = c->site.proto == P_HTTP || c->site.proto == P_HTTPS;
    wcpy(d->host, c->site.host, 256);
    d->port = c->site.port ? c->site.port : g_protoPorts[c->site.proto];
    d->ses = WinHttpOpen(L"OneSFTP/" APP_VER, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                         WINHTTP_NO_PROXY_BYPASS, 0);
    if (!d->ses)
        d->ses = WinHttpOpen(L"OneSFTP/" APP_VER, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                             WINHTTP_NO_PROXY_BYPASS, 0);
    if (!d->ses) { dav_err(c, "WinHTTP kunne ikke startes", NULL); goto fail; }
    if (winhttp_tls_setup(d->ses)) { dav_err(c, "Kun TLS 1.3 er valgt, men Windows kan ikke bruge TLS 1.3 her", NULL); goto fail; }
    WinHttpSetTimeouts(d->ses, CONN_TIMEOUT_MS, CONN_TIMEOUT_MS, 60000, 60000);
    /* TLS-versioner: Windows 11's standard (TLS 1.2 og 1.3) */
    d->con = WinHttpConnect(d->ses, d->host, (INTERNET_PORT)d->port, 0);
    if (!d->con) { dav_err(c, "Kan ikke forbinde", NULL); goto fail; }
    if (c->site.user[0]) {
        char up[800], b[1200];
        char *u = w2u(c->site.user), pw[512];
        pass_plain(&c->site, pw, sizeof pw);
        snprintf(up, sizeof up, "%s:%s", u, pw);
        b64enc((unsigned char *)up, (int)strlen(up), b, 0);
        snprintf(d->auth, sizeof d->auth, "Authorization: Basic %s\r\n", b);
        SecureZeroMemory(up, sizeof up);
        SecureZeroMemory(pw, sizeof pw);
        free(u);
    }
    char start[1024];
    w2ub(c->site.rdir[0] ? c->site.rdir : L"/", start, sizeof start);
    applog("Forbinder til %s://%ls:%d%s ...", d->secure ? "https" : "http", d->host, d->port, start);
    for (int attempt = 0; attempt < 2; attempt++) {
        d->probing = attempt == 0 && d->secure && !d->insecure;
        int st = http ? dav_simple(c, L"HEAD", start, NULL, NULL, NULL)
                      : dav_simple(c, L"PROPFIND", start, "Depth: 0\r\nContent-Type: application/xml\r\n", PROPFIND_BODY, NULL);
        d->probing = 0;
        if (http && st == 405) st = 200;               /* nogle servere afviser HEAD */
        DWORD le = d->lasterr;
        d->lasterr = 0;
        if (st == -1 && (le == ERROR_WINHTTP_SECURE_FAILURE || le == ERROR_WINHTTP_SECURE_CHANNEL_ERROR) && d->secure && !d->insecure) {
            /* Hent certifikatet uden kontrol, så vi kan vise og låse det fast */
            d->insecure = 1;
            d->pinfp[0] = 0;
            char prob[256] = "", fp[96] = "", desc[512] = "", hp[300];
            HINTERNET r = dav_open(c, L"HEAD", start, NULL);
            if (r && WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0)) {
                PCCERT_CONTEXT cert = NULL;
                DWORD sz = sizeof cert;
                if (WinHttpQueryOption(r, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &cert, &sz) && cert) {
                    if (cert_check(cert, d->host, prob, sizeof prob, fp, sizeof fp, desc, sizeof desc) == 2) fp[0] = 0, d->revdone = -1;
                    CertFreeCertificateContext(cert);
                }
            }
            if (r) WinHttpCloseHandle(r);
            if (d->revdone < 0) { conn_err(c, "Serverens certifikat er tilbagekaldt – eller det kunne ikke kontrolleres, og streng kontrol er slået til. Forbindelsen afvises."); goto fail; }
            if (!fp[0]) { conn_err(c, "TLS-forbindelsen fejlede, og certifikatet kunne ikke læses"); goto fail; }
            char *hu = w2u(d->host);
            snprintf(hp, sizeof hp, "%s:%d", hu, d->port);
            free(hu);
            applog("Certifikatproblem: %s (%s)", prob, fp);
            if (kh_check(hp, "x509", fp) != 0) {
                if (g_set.strictHost) { conn_err(c, "Certifikatet kunne ikke verificeres (%s), og streng værtskontrol er slået til.", prob); goto fail; }
                char txt[1500];
                snprintf(txt, sizeof txt,
                         "HTTPS-certifikatet kunne ikke verificeres automatisk.\n\nProblem: %s\n\n%s\nFingeraftryk: %s\n\n"
                         "Vil du stole på dette certifikat? OneSFTP låser forbindelsen fast til netop dette certifikat.",
                         prob[0] ? prob : "ukendt", desc, fp);
                wchar_t *w = u2w(txt);
                int rr = ui_ask(ASK_CERT, w);
                free(w);
                if (rr == R_CANCEL) { conn_err(c, "Certifikatet blev afvist"); goto fail; }
                if (rr == R_SAVE) kh_add(hp, "x509", fp);
            }
            scpy(d->pinfp, fp, sizeof d->pinfp);
            continue;
        }
        if (st < 0) goto fail;
        if (st == 207 || st == 200) break;
        if (st >= 300 && st < 400)
            conn_err(c, "Serveren omdirigerer til %s – ret vært/fjernmappe i Site Manager (OneSFTP følger ikke omdirigeringer af sikkerhedshensyn).",
                     d->lastloc[0] ? d->lastloc : "en anden adresse");
        else if (st == 401 && d->insecure && d->auth[0] && d->pinstate != 1)
            conn_err(c, "Login blev ikke sendt, fordi det godkendte certifikat ikke kunne bekræftes, før forespørgslen gik af sted (%s).",
                     status_text(st));
        else conn_err(c, "WebDAV-serveren svarede: %s", status_text(st));
        goto fail;
    }
    c->connected = 1;
    snprintf(c->info, sizeof c->info, "%s %s", http ? "HTTP (kun læsning)" : "WebDAV", d->secure ? (d->insecure ? "https (godkendt certifikat, låst fast)" : "https") : "http (ukrypteret)");
    applog("Forbundet: %s", c->info);
    return 0;
fail:
    {
        char e[1024];
        scpy(e, c->err, sizeof e);
        d_disconnect(c);
        scpy(c->err, e, sizeof c->err);
    }
    return -1;
}

static int d_home(Conn *c, char *out, int n)
{
    w2ub(c->site.rdir[0] ? c->site.rdir : L"/", out, n);
    size_t l = strlen(out);
    while (l > 1 && out[l - 1] == '/') out[--l] = 0;
    return 0;
}

/* ---------- lille XML-hjælper (ignorerer navnerums-præfikser) ---------- */
const char *xml_find(const char *p, const char *end, const char *local, int closing)
{
    size_t L = strlen(local);
    while (p && p < end && (p = memchr(p, '<', (size_t)(end - p)))) {
        const char *q = p + 1;
        if (closing) {
            if (*q != '/') { p++; continue; }
            q++;
        } else if (*q == '/' || *q == '?' || *q == '!') { p++; continue; }
        const char *nm = q;
        while (q < end && *q != '>' && *q != ' ' && *q != '/' && *q != '\t' && *q != '\r' && *q != '\n') q++;
        const char *ln = nm;
        for (const char *k = nm; k < q; k++) if (*k == ':') ln = k + 1;
        if ((size_t)(q - ln) == L && !memcmp(ln, local, L)) return p;
        p++;
    }
    return NULL;
}

int xml_text(const char *blk, const char *end, const char *local, char *out, int cap)
{
    out[0] = 0;
    const char *s = xml_find(blk, end, local, 0);
    if (!s) return 0;
    const char *gt = memchr(s, '>', (size_t)(end - s));
    if (!gt) return 0;
    if (gt[-1] == '/') return 1;
    const char *e = xml_find(gt, end, local, 1);
    if (!e) return 0;
    int l = (int)(e - gt - 1);
    if (l >= cap) l = cap - 1;
    memcpy(out, gt + 1, l);
    out[l] = 0;
    str_trim(out);
    return 1;
}

static i64 parse_http_date(const char *s)
{
    static const char *M = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char mon[4];
    int d, y, h, mi, se;
    const char *comma = strchr(s, ',');
    if (comma) s = comma + 1;
    if (sscanf(s, "%d %3s %d %d:%d:%d", &d, mon, &y, &h, &mi, &se) != 6) return 0;
    const char *mp = strstr(M, mon);
    if (!mp) return 0;
    return mk_utc(y, (int)(mp - M) / 3 + 1, d, h, mi, se);
}

void xml_unescape(char *s)
{
    char *o = s;
    while (*s) {
        if (!strncmp(s, "&amp;", 5)) { *o++ = '&'; s += 5; }
        else if (!strncmp(s, "&lt;", 4)) { *o++ = '<'; s += 4; }
        else if (!strncmp(s, "&gt;", 4)) { *o++ = '>'; s += 4; }
        else if (!strncmp(s, "&quot;", 6)) { *o++ = '"'; s += 6; }
        else if (!strncmp(s, "&apos;", 6)) { *o++ = '\''; s += 6; }
        else *o++ = *s++;
    }
    *o = 0;
}

static void norm(char *p)
{
    size_t l = strlen(p);
    while (l > 1 && p[l - 1] == '/') p[--l] = 0;
}

/* PROPFIND-svar (207 Multi-Status) -> filliste. Ren funktion: data udefra, fuzz-testet. */
int dav_parse_multistatus(const char *resp, const char *path, RList *out)
{
    char self[2100];
    scpy(self, path, sizeof self);
    norm(self);
    const char *p = resp, *end = resp + strlen(resp);
    while ((p = xml_find(p, end, "response", 0))) {
        const char *e = xml_find(p, end, "response", 1);
        if (!e) break;
        char href[2048], tmp[256];
        if (xml_text(p, e, "href", href, sizeof href)) {
            xml_unescape(href);
            char *h = href;
            size_t skip = !_strnicmp(h, "http://", 7) ? 7 : !_strnicmp(h, "https://", 8) ? 8 : 0;
            if (skip) {                               /* fuld URL: spring vært over */
                h = strchr(h + skip, '/');
                if (!h) { strcpy(href, "/"); h = href; }   /* skrivbar kopi – url_decode/norm ændrer i den */
            }
            url_decode(h);
            int isdir = xml_find(p, e, "collection", 0) != NULL;
            norm(h);
            if (strcmp(h, self)) {
                const char *nm = strrchr(h, '/');
                nm = nm ? nm + 1 : h;
                if (nm[0]) {
                    RFile f;
                    memset(&f, 0, sizeof f);
                    f.name = xstrdup(nm);
                    f.isdir = (unsigned char)isdir;
                    f.hidden = nm[0] == '.';
                    if (xml_text(p, e, "getcontentlength", tmp, sizeof tmp)) f.size = _strtoui64(tmp, NULL, 10);
                    if (xml_text(p, e, "getlastmodified", tmp, sizeof tmp)) f.mtime = parse_http_date(tmp);
                    rlist_add(out, &f);
                }
            }
        }
        p = e + 1;
    }
    return 0;
}

static int d_list(Conn *c, const char *path, RList *out)
{
    char *resp = NULL;
    char req[2100];
    snprintf(req, sizeof req, "%s%s", path, path[strlen(path) - 1] == '/' ? "" : "/");
    int st = dav_simple(c, L"PROPFIND", req, "Depth: 1\r\nContent-Type: application/xml\r\n", PROPFIND_BODY, &resp);
    if (st < 0) return -1;
    if (st != 207) { free(resp); return conn_err(c, "Kan ikke åbne mappen '%s': %s", path, status_text(st)); }
    dav_parse_multistatus(resp, path, out);
    free(resp);
    return 0;
}

static void *d_open_read(Conn *c, const char *path, u64 off, u64 *size)
{
    char extra[128] = "";
    if (off) snprintf(extra, sizeof extra, "Range: bytes=%llu-\r\n", off);
    HINTERNET r = dav_open(c, L"GET", path, extra);
    if (!r) { dav_err(c, "Kan ikke hente", path); return NULL; }
    if (!WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0) || !WinHttpReceiveResponse(r, NULL)) {
        dav_err(c, "Kan ikke hente", path);
        WinHttpCloseHandle(r);
        return NULL;
    }
    if (!dav_pin_ok(c, r)) { WinHttpCloseHandle(r); return NULL; }
    int st = dav_status(r);
    if (st != 200 && st != 206) {
        WinHttpCloseHandle(r);
        conn_err(c, "Kan ikke hente '%s': %s", path, status_text(st));
        return NULL;
    }
    if (off && st == 200) {
        WinHttpCloseHandle(r);
        conn_err(c, "Serveren understøtter ikke genoptagelse");
        return NULL;
    }
    if (size) {
        wchar_t cl[64];
        DWORD l = sizeof cl;
        *size = 0;
        if (WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, NULL, cl, &l, NULL)) *size = _wcstoui64(cl, NULL, 10) + off;
    }
    DavH *h = calloc(1, sizeof *h);
    h->req = r;
    return h;
}

static int d_read(Conn *c, void *hh, char *buf, int len)
{
    DavH *h = hh;
    DWORD got = 0;
    if (!WinHttpReadData(h->req, buf, (DWORD)len, &got)) return dav_err(c, "Læsefejl", NULL);
    return (int)got;
}

static int d_close_read(Conn *c, void *hh, int complete)
{
    (void)c; (void)complete;
    DavH *h = hh;
    WinHttpCloseHandle(h->req);
    free(h);
    return 0;
}

static void *d_open_write(Conn *c, const char *path, u64 size, u64 off)
{
    if (off) { conn_err(c, "WebDAV kan ikke genoptage uploads"); return NULL; }
    if (size > 0xFFFFFFFFULL) { conn_err(c, "Filer over 4 GB understøttes ikke via WebDAV endnu"); return NULL; }
    HINTERNET r = dav_open(c, L"PUT", path, "Content-Type: application/octet-stream\r\n");
    if (!r) { dav_err(c, "Kan ikke skrive", path); return NULL; }
    if (!WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, (DWORD)size, 0)) {
        dav_err(c, "Kan ikke skrive", path);
        WinHttpCloseHandle(r);
        return NULL;
    }
    if (!dav_pin_ok(c, r)) { WinHttpCloseHandle(r); return NULL; }   /* før data sendes */
    DavH *h = calloc(1, sizeof *h);
    h->req = r;
    h->write = 1;
    return h;
}

static int d_write(Conn *c, void *hh, const char *buf, int len)
{
    DavH *h = hh;
    while (len > 0) {
        DWORD put = 0;
        if (!WinHttpWriteData(h->req, buf, (DWORD)len, &put)) return dav_err(c, "Skrivefejl", NULL);
        buf += put;
        len -= (int)put;
    }
    return 0;
}

static int d_close_write(Conn *c, void *hh, int complete)
{
    DavH *h = hh;
    int res = 0;
    if (complete) {
        if (!WinHttpReceiveResponse(h->req, NULL)) res = dav_err(c, "Upload fejlede", NULL);
        else {
            int st = dav_status(h->req);
            if (st < 200 || st >= 300) res = conn_err(c, "Upload fejlede: %s", status_text(st));
        }
    }
    WinHttpCloseHandle(h->req);
    free(h);
    return complete ? res : -1;
}

static int d_check(Conn *c, int st, int ok1, int ok2, const char *what, const char *path)
{
    if (st < 0) return -1;
    if (st == ok1 || st == ok2 || (st >= 200 && st < 300)) return 0;
    return conn_err(c, "%s '%s': %s", what, path, status_text(st));
}

static int d_mkdir(Conn *c, const char *p)
{
    int st = dav_simple(c, L"MKCOL", p, NULL, NULL, NULL);
    if (st == 405) return 0;  /* findes allerede */
    return d_check(c, st, 201, 200, "Kan ikke oprette mappe", p);
}

static int d_remove(Conn *c, const char *p) { return d_check(c, dav_simple(c, L"DELETE", p, NULL, NULL, NULL), 204, 200, "Kan ikke slette", p); }

static int d_rename(Conn *c, const char *a, const char *b)
{
    Dav *d = c->priv;
    char enc[4096], hdr[4500];
    url_enc(b, enc, sizeof enc);
    char *h = w2u(d->host);
    int defport = d->port == (d->secure ? 443 : 80);
    char portstr[16] = "";
    if (!defport) snprintf(portstr, sizeof portstr, ":%d", d->port);
    snprintf(hdr, sizeof hdr, "Destination: %s://%s%s%s\r\nOverwrite: T\r\n", d->secure ? "https" : "http", h, portstr, enc);
    free(h);
    return d_check(c, dav_simple(c, L"MOVE", a, hdr, NULL, NULL), 201, 204, "Kan ikke omdøbe", a);
}

const FsOps g_davOps = {
    "WebDAV", '/', d_connect, d_disconnect, d_list, d_home,
    d_open_read, d_read, d_close_read, d_open_write, d_write, d_close_write,
    d_mkdir, d_remove, d_remove, d_rename, NULL, NULL, NULL, NULL
};

/* ---------- HTTP/HTTPS: bladre i mappeoversigter (Apache/nginx/IIS) og hente filer ---------- */
/* HTML-mappeoversigt -> filliste. base = den hentede mappe ("/a/b/"). Ren funktion, fuzz-testet. */
int http_parse_index(const char *resp, const char *base, RList *out)
{
    for (const char *p = resp; (p = strstr(p, "href=")); ) {
        p += 5;
        char q = *p;
        if (q != '"' && q != '\'') continue;
        const char *e = strchr(p + 1, q);
        if (!e || e - p > 1500) continue;
        char href[1600];
        memcpy(href, p + 1, (size_t)(e - p - 1));
        href[e - p - 1] = 0;
        p = e;
        xml_unescape(href);
        if (!href[0] || href[0] == '?' || href[0] == '#' || strstr(href, "://") || !_strnicmp(href, "mailto:", 7) ||
            !_strnicmp(href, "javascript:", 11) || !strncmp(href, "../", 3) || !strcmp(href, "./") || !strcmp(href, ".."))
            continue;
        char *rel = href;
        if (href[0] == '/') {                        /* absolut sti: kun hvis den ligger under den aktuelle mappe */
            char dec[1600];
            scpy(dec, href, sizeof dec);
            url_decode(dec);
            char bdec[2100];
            scpy(bdec, base, sizeof bdec);
            url_decode(bdec);
            size_t dl = strlen(bdec);
            if (strncmp(dec, bdec, dl) || !dec[dl]) continue;
            memmove(href, dec + dl, strlen(dec + dl) + 1);
        } else url_decode(rel);
        char *q2 = strchr(rel, '?');
        if (q2) *q2 = 0;
        size_t rl = strlen(rel);
        int isdir = rl && rel[rl - 1] == '/';
        if (isdir) rel[--rl] = 0;
        if (!rl || strchr(rel, '/')) continue;
        int dup = 0;
        for (int i = 0; i < out->n && !dup; i++) if (!strcmp(out->v[i].name, rel)) dup = 1;
        if (dup) continue;
        if (out->n >= 10000) {                       /* loft: dublet-tjekket er O(n²) */
            applog("ADVARSEL: mappeoversigten har over 10.000 links – resten vises ikke");
            break;
        }
        RFile f;
        memset(&f, 0, sizeof f);
        f.name = xstrdup(rel);
        f.isdir = (unsigned char)isdir;
        f.hidden = rel[0] == '.';
        rlist_add(out, &f);
    }
    return 0;
}

static int h_list(Conn *c, const char *path, RList *out)
{
    char *resp = NULL, req[2100];
    snprintf(req, sizeof req, "%s%s", path, path[strlen(path) - 1] == '/' ? "" : "/");
    int st = dav_simple(c, L"GET", req, NULL, NULL, &resp);
    if (st < 0) return -1;
    if (st != 200) { free(resp); return conn_err(c, "Kan ikke åbne '%s': %s", path, status_text(st)); }
    http_parse_index(resp, req, out);
    free(resp);
    return 0;
}

static int h_ro(Conn *c) { return conn_err(c, "HTTP er kun til læsning – brug WebDAV, SFTP eller FTP for at ændre filer"); }
static void *h_open_write(Conn *c, const char *p, u64 s, u64 o) { (void)p; (void)s; (void)o; h_ro(c); return NULL; }
static int h_write(Conn *c, void *h, const char *b, int l) { (void)h; (void)b; (void)l; return h_ro(c); }
static int h_close_write(Conn *c, void *h, int ok) { (void)h; (void)ok; return h_ro(c); }
static int h_path1(Conn *c, const char *p) { (void)p; return h_ro(c); }
static int h_path2(Conn *c, const char *a, const char *b) { (void)a; (void)b; return h_ro(c); }

const FsOps g_httpOps = {
    "HTTP", '/', d_connect, d_disconnect, h_list, d_home,
    d_open_read, d_read, d_close_read, h_open_write, h_write, h_close_write,
    h_path1, h_path1, h_path1, h_path2, NULL, NULL, NULL, NULL
};

const FsOps *ops_for_proto(int proto)
{
    switch (proto) {
    case P_SFTP: return &g_sftpOps;
    case P_SCP:  return &g_scpOps;
    case P_FTP: case P_FTPES: case P_FTPS: return &g_ftpOps;
    case P_S3: return &g_s3Ops;
    case P_AZURE: return &g_azureOps;
    case P_SMB: return &g_smbOps;
    case P_HTTP: case P_HTTPS: return &g_httpOps;
    case P_TFTP: return &g_tftpOps;
    default: return &g_davOps;
    }
}
