/*
 * OneSFTP - proto_azure.c : Azure Blob Storage (SharedKey)
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Brugernavn = lagerkontoens navn, adgangskode = kontonøglen (base64).
 * Stier: "/" = containere, "/container/mappe/fil". Mapper er "virtuelle" (navne med /).
 * Azurite (lokal emulator, fx 127.0.0.1:10000) understøttes med path-style.
 */
#define LOG_CAT LC_CONN
#include "onesftp.h"
#include <winhttp.h>

#define AZ_VERSION "2021-08-06"

typedef struct Az {
    HINTERNET ses, con;
    int secure, port, emu, nohome;
    wchar_t host[256];
    char hostname[256];
    char account[128];
    unsigned char key[128];
    int keylen;
    int revdone;                 /* tjekket, om certifikatet er tilbagekaldt */
} Az;

typedef struct AzH { HINTERNET req; } AzH;

static void az_enc(const char *in, char *out, int n)
{
    static const char *H = "0123456789ABCDEF";
    int o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && o < n - 4; p++) {
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || strchr("-_.~/", *p))
            out[o++] = (char)*p;
        else { out[o++] = '%'; out[o++] = H[*p >> 4]; out[o++] = H[*p & 15]; }
    }
    out[o] = 0;
}

static void split(const char *path, char *cont, int cn, char *blob, int bn)
{
    while (*path == '/') path++;
    const char *sl = strchr(path, '/');
    if (!sl) { scpy(cont, path, cn); blob[0] = 0; return; }
    int l = (int)(sl - path);
    if (l >= cn) l = cn - 1;
    memcpy(cont, path, l);
    cont[l] = 0;
    scpy(blob, sl + 1, bn);
}

static int az_err(Conn *c, const char *what, const char *body, int st)
{
    char code[128] = "", msg[512] = "";
    if (body) {
        const char *e = body + strlen(body);
        xml_text(body, e, "Code", code, sizeof code);
        xml_text(body, e, "Message", msg, sizeof msg);
        char *nl = strchr(msg, '\n');
        if (nl) *nl = 0;
    }
    if (!strcmp(code, "AuthenticationFailed")) return conn_err(c, "%s: forkert kontonøgle eller kontonavn", what);
    if (!strcmp(code, "ContainerNotFound")) return conn_err(c, "%s: containeren findes ikke", what);
    if (!strcmp(code, "BlobNotFound")) return conn_err(c, "%s: filen findes ikke (mapper kan ikke omdøbes i Azure)", what);
    if (!strcmp(code, "ContainerAlreadyExists")) return conn_err(c, "%s: containeren findes allerede", what);
    if (code[0]) return conn_err(c, "%s: %s %s", what, code, msg);
    if (st == 403) return conn_err(c, "%s: adgang nægtet (403)", what);
    return conn_err(c, "%s: HTTP-status %d", what, st);
}

/* query: "a=1&b=2" (ukodet værdier er ok for vores brug, men kodes alligevel). Signerer med SharedKey. */
static HINTERNET az_open(Conn *c, const char *verb, const char *cont, const char *blob, const char *const *qk,
                         const char *const *qv, int nq, u64 clen, int has_len, const char *extra_ms /* "x-ms-..:v\n" sorteret */)
{
    Az *a = c->priv;
    char path[4096], eb[3500];
    az_enc(blob, eb, sizeof eb);
    if (a->emu) snprintf(path, sizeof path, "/%s/%s%s%s", a->account, cont, blob[0] ? "/" : "", eb);
    else snprintf(path, sizeof path, "/%s%s%s", cont, blob[0] ? "/" : "", eb);
    if (!cont[0]) snprintf(path, sizeof path, a->emu ? "/%s/" : "/", a->account);
    char query[3000] = "";
    size_t qo = 0;
    int trunc = 0;
    for (int i = 0; i < nq; i++) {
        char ev[2100];
        az_enc(qv[i], ev, sizeof ev);
        for (char *p = ev; *p; p++) if (*p == '/') { memmove(p + 3, p + 1, strlen(p)); p[0] = '%'; p[1] = '2'; p[2] = 'F'; }
        trunc |= sappendf(query, sizeof query, &qo, "%s%s=%s", i ? "&" : "", qk[i], ev);
    }
    SYSTEMTIME st;
    GetSystemTime(&st);
    static const char *DN[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *MN[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    char date[64];
    snprintf(date, sizeof date, "%s, %02d %s %04d %02d:%02d:%02d GMT", DN[st.wDayOfWeek], st.wDay, MN[st.wMonth - 1], st.wYear,
             st.wHour, st.wMinute, st.wSecond);
    /* kanoniske x-ms-headers (sorteret) */
    char ms[3000];
    snprintf(ms, sizeof ms, "%sx-ms-date:%s\nx-ms-version:%s\n", extra_ms ? extra_ms : "", date, AZ_VERSION);
    /* extra_ms skal ligge alfabetisk før x-ms-date (x-ms-blob-type, x-ms-copy-source, x-ms-range: før/efter?) – sorter */
    char *lines[16];
    int nl = 0;
    char msc[3000];
    scpy(msc, ms, sizeof msc);
    for (char *tk_l1 = NULL, *l = strtok_r(msc, "\n", &tk_l1); l && nl < 16; l = strtok_r(NULL, "\n", &tk_l1)) lines[nl++] = l;
    for (int i = 0; i < nl; i++)
        for (int j = i + 1; j < nl; j++)
            if (strcmp(lines[i], lines[j]) > 0) { char *t = lines[i]; lines[i] = lines[j]; lines[j] = t; }
    char canonh[3000] = "";
    for (int i = 0; i < nl; i++) { strcat(canonh, lines[i]); strcat(canonh, "\n"); }
    /* kanonisk ressource */
    char res[6000];
    size_t ro = 0;
    trunc |= sappendf(res, sizeof res, &ro, "/%s%s", a->account, path);
    /* parametre sorteret efter navn (vi giver dem allerede i alfabetisk orden) */
    for (int i = 0; i < nq; i++) trunc |= sappendf(res, sizeof res, &ro, "\n%s:%s", qk[i], qv[i]);
    if (trunc) { conn_err(c, "Azure: stien eller forespørgslen er for lang"); return NULL; }
    char lenstr[32] = "";
    if (has_len && clen) snprintf(lenstr, sizeof lenstr, "%llu", clen);
    char sts[9000];
    snprintf(sts, sizeof sts, "%s\n\n\n%s\n\n\n\n\n\n\n\n\n%s%s", verb, lenstr, canonh, res);
    unsigned char sig[32];
    char sig64[64];
    hmac_sha256(a->key, a->keylen, sts, strlen(sts), sig);
    b64enc(sig, 32, sig64, 0);

    char full[7200];
    snprintf(full, sizeof full, "%s%s%s", path, query[0] ? "?" : "", query);
    wchar_t *wv = u2w(verb), *wp = u2w(full);
    HINTERNET r = WinHttpOpenRequest(a->con, wv, wp, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                     (a->secure ? WINHTTP_FLAG_SECURE : 0) | WINHTTP_FLAG_ESCAPE_DISABLE | WINHTTP_FLAG_ESCAPE_DISABLE_QUERY);
    free(wv);
    free(wp);
    if (!r) return NULL;
    DWORD dis = WINHTTP_DISABLE_REDIRECTS;
    WinHttpSetOption(r, WINHTTP_OPTION_DISABLE_FEATURE, &dis, sizeof dis);
    char hdr[4000];
    size_t ho = 0;
    int htr = sappendf(hdr, sizeof hdr, &ho, "x-ms-date: %s\r\nx-ms-version: %s\r\nAuthorization: SharedKey %s:%s\r\n", date,
                       AZ_VERSION, a->account, sig64);
    if (extra_ms) {
        char ex[2000];
        scpy(ex, extra_ms, sizeof ex);
        for (char *tk_l2 = NULL, *l = strtok_r(ex, "\n", &tk_l2); l; l = strtok_r(NULL, "\n", &tk_l2)) {
            char *colon = strchr(l, ':');
            if (!colon) continue;
            *colon = 0;
            htr |= sappendf(hdr, sizeof hdr, &ho, "%s: %s\r\n", l, colon + 1);
        }
    }
    if (htr) { WinHttpCloseHandle(r); conn_err(c, "Azure: for mange eller for lange headere"); return NULL; }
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
    /* fjern evt. UTF-8 BOM */
    if (len >= 3 && !memcmp(b, "\xEF\xBB\xBF", 3)) memmove(b, b + 3, len - 2);
    return b;
}

static int net_err(Conn *c, const char *what)
{
    DWORD e = GetLastError();
    if (e == ERROR_WINHTTP_CONNECTION_ERROR) c->lost = 1;
    return conn_err(c, "%s: netværksfejl (WinHTTP %lu)", what, (unsigned long)e);
}

static int az_simple(Conn *c, const char *verb, const char *cont, const char *blob, const char *const *qk, const char *const *qv,
                     int nq, const char *extra, char **resp)
{
    int put = !strcmp(verb, "PUT");
    HINTERNET r = az_open(c, verb, cont, blob, qk, qv, nq, 0, put, extra);
    if (!r) return net_err(c, "Forespørgsel");
    if (!WinHttpSendRequest(r, put ? L"Content-Length: 0\r\n" : WINHTTP_NO_ADDITIONAL_HEADERS, (DWORD)-1, NULL, 0, 0, 0) ||
        !WinHttpReceiveResponse(r, NULL)) {
        net_err(c, "Forespørgsel");
        WinHttpCloseHandle(r);
        return -1;
    }
    Az *az = c->priv;
    if (!az->revdone) {
        az->revdone = 1;
        if (winhttp_cert_revoked(r)) {
            conn_err(c, "Serverens certifikat er tilbagekaldt – eller det kunne ikke kontrolleres, og streng kontrol er slået til. Forbindelsen afvises.");
            WinHttpCloseHandle(r);
            return -1;
        }
    }
    int st = status_of(r);
    char *b = body_of(r);
    WinHttpCloseHandle(r);
    applog("Azure %s /%s%s%s -> %d", verb, cont, cont[0] ? "/" : "", blob, st);
    if (resp) *resp = b; else free(b);
    return st;
}

static void az_disconnect(Conn *c)
{
    Az *a = c->priv;
    if (!a) return;
    if (a->con) WinHttpCloseHandle(a->con);
    if (a->ses) WinHttpCloseHandle(a->ses);
    SecureZeroMemory(a->key, sizeof a->key);
    free(a);
    c->priv = NULL;
    c->connected = 0;
}

static int az_connect(Conn *c)
{
    Az *a = calloc(1, sizeof *a);
    c->priv = a;
    c->lost = 0;
    char h8[300];
    w2ub(c->site.host, h8, sizeof h8);
    char *hp = h8;
    a->secure = 1;
    if (!_strnicmp(hp, "http://", 7)) { a->secure = 0; hp += 7; }
    else if (!_strnicmp(hp, "https://", 8)) hp += 8;
    char *sl = strchr(hp, '/');
    if (sl) *sl = 0;
    char *pc = strchr(hp, ':');
    a->port = c->site.port ? c->site.port : (a->secure ? 443 : 80);
    if (pc) { a->port = atoi(pc + 1); *pc = 0; }
    scpy(a->hostname, hp, sizeof a->hostname);
    u2wb(hp, a->host, 256);
    a->emu = (hp[0] >= '0' && hp[0] <= '9') || !_stricmp(hp, "localhost");
    w2ub(c->site.user, a->account, sizeof a->account);
    if (!a->account[0]) {                                  /* kontonavn ud fra værtsnavnet */
        char *dot = strchr(hp, '.');
        if (dot && !a->emu) { *dot = 0; scpy(a->account, hp, sizeof a->account); *dot = '.'; }
    }
    char k64[512];
    pass_plain(&c->site, k64, sizeof k64);
    a->keylen = b64dec(k64, a->key, sizeof a->key);
    SecureZeroMemory(k64, sizeof k64);
    if (!a->account[0] || a->keylen < 16) { conn_err(c, "Azure kræver lagerkontoens navn (brugernavn) og kontonøglen (adgangskode)"); goto fail; }
    a->ses = WinHttpOpen(L"OneSFTP/" APP_VER, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!a->ses) a->ses = WinHttpOpen(L"OneSFTP/" APP_VER, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!a->ses) { net_err(c, "WinHTTP"); goto fail; }
    if (winhttp_tls_setup(a->ses)) { conn_err(c, "Kun TLS 1.3 er valgt, men Windows kan ikke bruge TLS 1.3 her"); goto fail; }
    WinHttpSetTimeouts(a->ses, CONN_TIMEOUT_MS, CONN_TIMEOUT_MS, 60000, 120000);
    a->con = WinHttpConnect(a->ses, a->host, (INTERNET_PORT)a->port, 0);
    if (!a->con) { net_err(c, "Kan ikke forbinde"); goto fail; }
    applog("Forbinder til Azure-kontoen %s på %s ...", a->account, a->hostname);
    const char *qk[] = {"comp", "maxresults"}, *qv[] = {"list", "1"};
    char *resp = NULL;
    int st = az_simple(c, "GET", "", "", qk, qv, 2, NULL, &resp);
    if (st < 0) goto fail;
    if (st != 200) { az_err(c, "Login afvist", resp, st); free(resp); goto fail; }
    free(resp);
    {                                             /* findes startcontaineren? ellers vis containerlisten */
        char start[600], cont[256], blob[512];
        w2ub(c->site.rdir, start, sizeof start);
        split(start, cont, sizeof cont, blob, sizeof blob);
        if (cont[0]) {
            const char *ck[] = {"restype"}, *cv[] = {"container"};
            resp = NULL;
            int cs = az_simple(c, "GET", cont, "", ck, cv, 1, NULL, &resp);
            free(resp);
            if (cs == 404) {
                applog("Containeren '%s' findes ikke – viser listen over containere i stedet (F7 opretter den)", cont);
                a->nohome = 1;
            }
        }
    }
    c->connected = 1;
    snprintf(c->info, sizeof c->info, "Azure Blob – konto %s%s", a->account, a->secure ? ", https" : ", http (ukrypteret)");
    applog("Forbundet: %s", c->info);
    return 0;
fail:
    {
        char e[1024];
        scpy(e, c->err, sizeof e);
        az_disconnect(c);
        scpy(c->err, e, sizeof c->err);
    }
    return -1;
}

static int az_home(Conn *c, char *out, int n)
{
    Az *a0 = c->priv;
    w2ub(c->site.rdir[0] && !(a0 && a0->nohome) ? c->site.rdir : L"/", out, n);
    size_t l = strlen(out);
    while (l > 1 && out[l - 1] == '/') out[--l] = 0;
    if (!out[0]) scpy(out, "/", n);
    return 0;
}

static i64 rfc1123(const char *s)
{
    static const char *M = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char mon[4];
    int d, y, h, mi, se;
    const char *comma = strchr(s, ',');
    if (comma) s = comma + 1;
    if (sscanf(s, "%d %3s %d %d:%d:%d", &d, mon, &y, &h, &mi, &se) != 6) return 0;
    const char *mp = strstr(M, mon);
    return mp ? mk_utc(y, (int)(mp - M) / 3 + 1, d, h, mi, se) : 0;
}

/* EnumerationResults (containere) -> liste. Ren funktion, fuzz-testet. */
int az_parse_containers(const char *resp, RList *out)
{
    const char *end = resp + strlen(resp);
    for (const char *p = resp; (p = xml_find(p, end, "Container", 0));) {
        const char *e = xml_find(p, end, "Container", 1);
        if (!e) break;
        char nm[256], lm[64];
        if (xml_text(p, e, "Name", nm, sizeof nm)) {
            xml_unescape(nm);
            RFile f;
            memset(&f, 0, sizeof f);
            f.name = xstrdup(nm);
            f.isdir = 1;
            if (xml_text(p, e, "Last-Modified", lm, sizeof lm)) f.mtime = rfc1123(lm);
            rlist_add(out, &f);
        }
        p = e + 1;
    }
    return 0;
}

/* EnumerationResults (blobs + BlobPrefix) under prefix -> liste. Ren funktion, fuzz-testet. */
int az_parse_blobs(const char *resp, const char *prefix, RList *out)
{
    size_t pl = strlen(prefix);
    const char *end = resp + strlen(resp);
    for (const char *p = resp; (p = xml_find(p, end, "Blob", 0));) {
        const char *e = xml_find(p, end, "Blob", 1);
        if (!e) break;
        char nm[2100], sz[32], lm[64];
        if (xml_text(p, e, "Name", nm, sizeof nm)) {
            xml_unescape(nm);
            if (strlen(nm) > pl && !strncmp(nm, prefix, pl)) {
                RFile f;
                memset(&f, 0, sizeof f);
                f.name = xstrdup(nm + pl);
                if (xml_text(p, e, "Content-Length", sz, sizeof sz)) f.size = _strtoui64(sz, NULL, 10);
                if (xml_text(p, e, "Last-Modified", lm, sizeof lm)) f.mtime = rfc1123(lm);
                f.hidden = f.name[0] == '.';
                rlist_add(out, &f);
            }
        }
        p = e + 1;
    }
    for (const char *p = resp; (p = xml_find(p, end, "BlobPrefix", 0));) {
        const char *e = xml_find(p, end, "BlobPrefix", 1);
        if (!e) break;
        char nm[2100];
        if (xml_text(p, e, "Name", nm, sizeof nm)) {
            xml_unescape(nm);
            size_t l = strlen(nm);
            if (l && nm[l - 1] == '/') nm[--l] = 0;
            if (l > pl && !strncmp(nm, prefix, pl)) {
                RFile f;
                memset(&f, 0, sizeof f);
                f.name = xstrdup(nm + pl);
                f.isdir = 1;
                f.hidden = f.name[0] == '.';
                rlist_add(out, &f);
            }
        }
        p = e + 1;
    }
    return 0;
}

static int az_list(Conn *c, const char *path, RList *out)
{
    char cont[256], blob[2048];
    split(path, cont, sizeof cont, blob, sizeof blob);
    char marker[1024] = "";
    char prefix[2100] = "";
    if (blob[0]) snprintf(prefix, sizeof prefix, "%s%s", blob, blob[strlen(blob) - 1] == '/' ? "" : "/");
    for (int page = 0; page < 1000; page++) {
        char *resp = NULL;
        int st;
        if (!cont[0]) {
            const char *qk[] = {"comp", "marker"}, *qv[] = {"list", marker};
            st = az_simple(c, "GET", "", "", qk, qv, marker[0] ? 2 : 1, NULL, &resp);
        } else {
            const char *qk[] = {"comp", "delimiter", "marker", "prefix", "restype"};
            const char *qv[] = {"list", "/", marker, prefix, "container"};
            const char *k2[5], *v2[5];
            int n = 0;
            for (int i = 0; i < 5; i++) {
                if (i == 2 && !marker[0]) continue;
                if (i == 3 && !prefix[0]) continue;
                k2[n] = qk[i];
                v2[n++] = qv[i];
            }
            st = az_simple(c, "GET", cont, "", k2, v2, n, NULL, &resp);
        }
        if (st < 0) return -1;
        if (st != 200) { az_err(c, "Kan ikke åbne mappen", resp, st); free(resp); return -1; }
        if (!cont[0]) az_parse_containers(resp, out);
        else az_parse_blobs(resp, prefix, out);
        marker[0] = 0;
        xml_text(resp, resp + strlen(resp), "NextMarker", marker, sizeof marker);
        xml_unescape(marker);
        free(resp);
        if (!marker[0]) break;
    }
    return 0;
}

static void *az_open_read(Conn *c, const char *path, u64 off, u64 *size)
{
    char cont[256], blob[2048], ex[64] = "";
    split(path, cont, sizeof cont, blob, sizeof blob);
    if (off) snprintf(ex, sizeof ex, "x-ms-range:bytes=%llu-\n", off);
    HINTERNET r = az_open(c, "GET", cont, blob, NULL, NULL, 0, 0, 0, off ? ex : NULL);
    if (!r) { net_err(c, "Kan ikke hente"); return NULL; }
    if (!WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0) || !WinHttpReceiveResponse(r, NULL)) {
        net_err(c, "Kan ikke hente");
        WinHttpCloseHandle(r);
        return NULL;
    }
    int st = status_of(r);
    if (st != 200 && st != 206) {
        char *b = body_of(r);
        az_err(c, "Kan ikke hente", b, st);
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
    AzH *h = calloc(1, sizeof *h);
    h->req = r;
    return h;
}

static int az_read(Conn *c, void *hh, char *buf, int len)
{
    AzH *h = hh;
    DWORD got = 0;
    if (!WinHttpReadData(h->req, buf, (DWORD)len, &got)) return net_err(c, "Læsefejl");
    return (int)got;
}

static int az_close(Conn *c, void *hh, int complete)
{
    (void)c; (void)complete;
    AzH *h = hh;
    WinHttpCloseHandle(h->req);
    free(h);
    return 0;
}

static void *az_open_write(Conn *c, const char *path, u64 size, u64 off)
{
    if (off) { conn_err(c, "Azure kan ikke genoptage uploads"); return NULL; }
    if (size > 5000ULL * 1024 * 1024) { conn_err(c, "Filer over 5000 MB kræver blokvis upload, som endnu ikke understøttes"); return NULL; }
    char cont[256], blob[2048];
    split(path, cont, sizeof cont, blob, sizeof blob);
    if (!blob[0]) { conn_err(c, "Åbn en container først – filer kan ikke ligge uden for en container"); return NULL; }
    HINTERNET r = az_open(c, "PUT", cont, blob, NULL, NULL, 0, size, 1, "x-ms-blob-type:BlockBlob\n");
    if (!r) { net_err(c, "Kan ikke skrive"); return NULL; }
    wchar_t cl[64];
    _snwprintf(cl, 64, L"Content-Length: %llu\r\n", size);
    if (!WinHttpSendRequest(r, cl, (DWORD)-1, NULL, 0, (DWORD)size, 0)) {
        net_err(c, "Kan ikke skrive");
        WinHttpCloseHandle(r);
        return NULL;
    }
    AzH *h = calloc(1, sizeof *h);
    h->req = r;
    return h;
}

static int az_write(Conn *c, void *hh, const char *buf, int len)
{
    AzH *h = hh;
    while (len > 0) {
        DWORD put = 0;
        if (!WinHttpWriteData(h->req, buf, (DWORD)len, &put)) return net_err(c, "Skrivefejl");
        buf += put;
        len -= (int)put;
    }
    return 0;
}

static int az_close_write(Conn *c, void *hh, int complete)
{
    AzH *h = hh;
    int res = complete ? 0 : -1;
    if (complete) {
        if (!WinHttpReceiveResponse(h->req, NULL)) res = net_err(c, "Upload fejlede");
        else {
            int st = status_of(h->req);
            if (st < 200 || st >= 300) {
                char *b = body_of(h->req);
                res = az_err(c, "Upload fejlede", b, st);
                free(b);
            }
        }
    }
    WinHttpCloseHandle(h->req);
    free(h);
    return res;
}

static int ok_or(Conn *c, int st, char *resp, const char *what)
{
    if (st < 0) { free(resp); return -1; }
    if (st >= 200 && st < 300) { free(resp); return 0; }
    az_err(c, what, resp, st);
    free(resp);
    return -1;
}

/* Azures regler for containernavne: 3-63 tegn, små bogstaver, tal og enkelte bindestreger */
static int cont_name_ok(const char *b)
{
    size_t n = strlen(b);
    if (n < 3 || n > 63) return 0;
    for (size_t i = 0; i < n; i++)
        if (!((b[i] >= 'a' && b[i] <= 'z') || (b[i] >= '0' && b[i] <= '9') || b[i] == '-')) return 0;
    if (b[0] == '-' || b[n - 1] == '-' || strstr(b, "--")) return 0;
    return 1;
}

static int az_mkdir(Conn *c, const char *path)
{
    char cont[256], blob[2048], b2[2100];
    split(path, cont, sizeof cont, blob, sizeof blob);
    char *resp = NULL;
    if (!blob[0]) {
        if (!cont_name_ok(cont))
            return conn_err(c, "Ugyldigt containernavn '%s': brug 3-63 tegn – kun små bogstaver, tal og bindestreg "
                               "(ikke to i træk, ikke først/sidst)", cont);
        const char *qk[] = {"restype"}, *qv[] = {"container"};
        return ok_or(c, az_simple(c, "PUT", cont, "", qk, qv, 1, NULL, &resp), resp, "Kan ikke oprette container");
    }
    snprintf(b2, sizeof b2, "%s/", blob);
    return ok_or(c, az_simple(c, "PUT", cont, b2, NULL, NULL, 0, "x-ms-blob-type:BlockBlob\n", &resp), resp, "Kan ikke oprette mappe");
}

static int az_rmdir(Conn *c, const char *path)
{
    char cont[256], blob[2048], b2[2100];
    split(path, cont, sizeof cont, blob, sizeof blob);
    char *resp = NULL;
    if (!blob[0]) {
        const char *qk[] = {"restype"}, *qv[] = {"container"};
        return ok_or(c, az_simple(c, "DELETE", cont, "", qk, qv, 1, NULL, &resp), resp, "Kan ikke slette container");
    }
    snprintf(b2, sizeof b2, "%s/", blob);
    int st = az_simple(c, "DELETE", cont, b2, NULL, NULL, 0, NULL, &resp);
    if (st == 404) st = 202;
    return ok_or(c, st, resp, "Kan ikke slette mappe");
}

static int az_remove(Conn *c, const char *path)
{
    char cont[256], blob[2048];
    split(path, cont, sizeof cont, blob, sizeof blob);
    char *resp = NULL;
    return ok_or(c, az_simple(c, "DELETE", cont, blob, NULL, NULL, 0, NULL, &resp), resp, "Kan ikke slette");
}

static int az_rename(Conn *c, const char *a, const char *b)
{
    Az *z = c->priv;
    char ca[256], ba[2048], cb[256], bb[2048], src[3000], eb[2500], ex[3200];
    split(a, ca, sizeof ca, ba, sizeof ba);
    split(b, cb, sizeof cb, bb, sizeof bb);
    if (!ba[0] || !bb[0]) return conn_err(c, "Containere kan ikke omdøbes");
    az_enc(ba, eb, sizeof eb);
    if (z->emu) snprintf(src, sizeof src, "%s://%s:%d/%s/%s/%s", z->secure ? "https" : "http", z->hostname, z->port, z->account, ca, eb);
    else snprintf(src, sizeof src, "https://%s/%s/%s", z->hostname, ca, eb);
    snprintf(ex, sizeof ex, "x-ms-copy-source:%s\n", src);
    char *resp = NULL;
    if (ok_or(c, az_simple(c, "PUT", cb, bb, NULL, NULL, 0, ex, &resp), resp, "Kan ikke omdøbe")) return -1;
    return az_remove(c, a);
}

const FsOps g_azureOps = {
    "Azure", '/', az_connect, az_disconnect, az_list, az_home,
    az_open_read, az_read, az_close, az_open_write, az_write, az_close_write,
    az_mkdir, az_rmdir, az_remove, az_rename, NULL, NULL, NULL, NULL
};
