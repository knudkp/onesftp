/*
 * OneSFTP - util.c : tekst, tid, net, log, stier
 * (c) 2026 Knud Kjølhede Petersen
 */
#include "onesftp.h"
#include <bcrypt.h>
#include <sddl.h>
#include <io.h>
#include <fcntl.h>
#include <ctype.h>

volatile LONG g_cancel = 0;
FILE *g_logfile = NULL;

/* ---------------- UTF-8 <-> UTF-16 ---------------- */
wchar_t *u2w(const char *s)
{
    if (!s) s = "";
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) {                       /* ugyldig UTF-8: prøv ANSI */
        n = MultiByteToWideChar(CP_ACP, 0, s, -1, NULL, 0);
        wchar_t *w = malloc((n + 1) * sizeof(wchar_t));
        MultiByteToWideChar(CP_ACP, 0, s, -1, w, n);
        return w;
    }
    wchar_t *w = malloc((n + 1) * sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

char *w2u(const wchar_t *s)
{
    if (!s) s = L"";
    int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, NULL, 0, NULL, NULL);
    char *u = malloc(n + 1);
    WideCharToMultiByte(CP_UTF8, 0, s, -1, u, n, NULL, NULL);
    return u;
}

void u2wb(const char *s, wchar_t *out, int cap)
{
    wchar_t *w = u2w(s);
    wcpy(out, w, cap);
    free(w);
}

void w2ub(const wchar_t *s, char *out, int cap)
{
    char *u = w2u(s);
    scpy(out, u, cap);
    free(u);
}

void scpy(char *d, const char *s, size_t n)
{
    if (!n) return;
    if (!s) s = "";
    size_t l = strlen(s);
    if (l >= n) l = n - 1;
    memmove(d, s, l);
    d[l] = 0;
}

/* Tilføj formateret tekst til b[cap] fra position *o. Stopper sikkert, når bufferen er fuld:
   så peger *o på det afsluttende nul, og der returneres -1 (teksten er afkortet). */
int sappendf(char *b, size_t cap, size_t *o, const char *fmt, ...)
{
    if (!cap || *o >= cap) return -1;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b + *o, cap - *o, fmt, ap);
    va_end(ap);
    if (n < 0) { b[*o] = 0; return -1; }
    if ((size_t)n >= cap - *o) { *o = cap - 1; return -1; }
    *o += (size_t)n;
    return 0;
}

/* Sikkerhedsbeskrivelse til OneSFTP's egne filer: kun den aktuelle bruger, SYSTEM og
   administratorer har adgang, og filen arver IKKE mappens rettigheder (beskyttet DACL).
   Så kan andre brugere på pc'en eller netværksdrevet ikke læse log, indstillinger osv. */
static INIT_ONCE g_sdOnce = INIT_ONCE_STATIC_INIT;
static PSECURITY_DESCRIPTOR g_ownSd;

static BOOL CALLBACK own_sd_init(PINIT_ONCE o, PVOID p, PVOID *c)
{
    (void)o; (void)p; (void)c;
    HANDLE tok;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return TRUE;
    BYTE buf[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD n = 0;
    wchar_t *sid = NULL;
    if (GetTokenInformation(tok, TokenUser, buf, sizeof buf, &n) &&
        ConvertSidToStringSidW(((TOKEN_USER *)buf)->User.Sid, &sid)) {
        wchar_t sddl[256];
        _snwprintf(sddl, 256, L"D:P(A;OICI;FA;;;%s)(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", sid);
        sddl[255] = 0;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &g_ownSd, NULL)) g_ownSd = NULL;
        LocalFree(sid);
    }
    CloseHandle(tok);
    return TRUE;
}

/* Opretter en mappe med samme kun-brugeren-rettigheder; filer, der kopieres ind, arver dem. */
int mkdir_own(const wchar_t *dir)
{
    InitOnceExecuteOnce(&g_sdOnce, own_sd_init, NULL, NULL);
    SECURITY_ATTRIBUTES sa = {sizeof sa, g_ownSd, FALSE};
    if (CreateDirectoryW(dir, g_ownSd ? &sa : NULL)) return 1;
    DWORD e = GetLastError();
    if (g_ownSd && e != ERROR_ALREADY_EXISTS && e != ERROR_PATH_NOT_FOUND) return CreateDirectoryW(dir, NULL) != 0;
    return 0;
}

/* Åbner en fil til skrivning ("wb" = ny/tom, "ab" = tilføj). priv=1: en NY fil får kun-brugeren-
   rettigheder (se ovenfor); priv=0: filen arver mappens rettigheder (fx en eksport, brugeren
   selv har valgt placering til). Andre programmer må læse med, mens filen er åben, men ikke
   skrive i den eller slette den. */
FILE *wfopen_own(const wchar_t *path, const wchar_t *mode, int priv)
{
    int app = mode[0] == L'a';
    if (mode[0] != L'w' && !app) return NULL;
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, FALSE};
    if (priv) {
        InitOnceExecuteOnce(&g_sdOnce, own_sd_init, NULL, NULL);
        sa.lpSecurityDescriptor = g_ownSd;
    }
    DWORD disp = app ? OPEN_ALWAYS : CREATE_ALWAYS;
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, &sa, disp, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE && sa.lpSecurityDescriptor) {
        DWORD e = GetLastError();          /* fx et netværksdrev, der ikke tager imod rettigheder */
        if (e == ERROR_PRIVILEGE_NOT_HELD || e == ERROR_INVALID_SECURITY_DESCR || e == ERROR_NOT_SUPPORTED ||
            e == ERROR_INVALID_PARAMETER) {
            sa.lpSecurityDescriptor = NULL;
            h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, &sa, disp, FILE_ATTRIBUTE_NORMAL, NULL);
        }
    }
    if (h == INVALID_HANDLE_VALUE) return NULL;
    int fd = _open_osfhandle((intptr_t)h, _O_WRONLY | _O_BINARY | (app ? _O_APPEND : 0));
    if (fd < 0) { CloseHandle(h); return NULL; }
    FILE *f = _wfdopen(fd, app ? L"ab" : L"wb");
    if (!f) _close(fd);
    return f;
}

void wcpy(wchar_t *d, const wchar_t *s, size_t n)
{
    if (!n) return;
    if (!s) s = L"";
    size_t l = wcslen(s);
    if (l >= n) l = n - 1;
    memmove(d, s, l * sizeof(wchar_t));
    d[l] = 0;
}

char *xstrdup(const char *s)
{
    if (!s) s = "";
    size_t l = strlen(s);
    char *d = malloc(l + 1);
    memcpy(d, s, l + 1);
    return d;
}

void str_trim(char *s)
{
    size_t l = strlen(s);
    while (l && (s[l - 1] == '\r' || s[l - 1] == '\n' || s[l - 1] == ' ' || s[l - 1] == '\t')) s[--l] = 0;
    size_t i = 0;
    while (s[i] == ' ' || s[i] == '\t') i++;
    if (i) memmove(s, s + i, l - i + 1);
}

static int hexv(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void url_decode(char *s)
{
    char *o = s;
    while (*s) {
        if (*s == '%' && hexv(s[1]) >= 0 && hexv(s[2]) >= 0) {
            *o++ = (char)(hexv(s[1]) * 16 + hexv(s[2]));
            s += 3;
        } else *o++ = *s++;
    }
    *o = 0;
}

/* ---------------- Base64 / SHA-256 ---------------- */
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int b64enc(const unsigned char *in, int n, char *out, int nopad)
{
    int o = 0;
    for (int i = 0; i < n; i += 3) {
        unsigned v = in[i] << 16;
        if (i + 1 < n) v |= in[i + 1] << 8;
        if (i + 2 < n) v |= in[i + 2];
        out[o++] = B64[(v >> 18) & 63];
        out[o++] = B64[(v >> 12) & 63];
        if (i + 1 < n) out[o++] = B64[(v >> 6) & 63]; else if (!nopad) out[o++] = '=';
        if (i + 2 < n) out[o++] = B64[v & 63]; else if (!nopad) out[o++] = '=';
    }
    out[o] = 0;
    return o;
}

int b64dec(const char *in, unsigned char *out, int cap)
{
    unsigned v = 0;
    int bits = 0, o = 0;
    for (; *in; in++) {
        const char *p = strchr(B64, *in);
        if (*in == '=' || !p) continue;
        v = (v << 6) | (unsigned)(p - B64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (o < cap) out[o++] = (unsigned char)((v >> bits) & 0xFF);
        }
    }
    return o;
}

int sha256(const void *data, size_t len, unsigned char out[32])
{
    BCRYPT_ALG_HANDLE alg;
    BCRYPT_HASH_HANDLE h;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) != 0) return -1;
    if (BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0) != 0) { BCryptCloseAlgorithmProvider(alg, 0); return -1; }
    BCryptHashData(h, (PUCHAR)data, (ULONG)len, 0);
    BCryptFinishHash(h, out, 32, 0);
    BCryptDestroyHash(h);
    BCryptCloseAlgorithmProvider(alg, 0);
    return 0;
}

/* ---------------- Tid ---------------- */
i64 ft2unix(const FILETIME *ft)
{
    ULARGE_INTEGER u;
    u.LowPart = ft->dwLowDateTime;
    u.HighPart = ft->dwHighDateTime;
    if (!u.QuadPart) return 0;
    return (i64)(u.QuadPart / 10000000ULL) - 11644473600LL;
}

void unix2ft(i64 t, FILETIME *ft)
{
    ULARGE_INTEGER u;
    u.QuadPart = (u64)(t + 11644473600LL) * 10000000ULL;
    ft->dwLowDateTime = u.LowPart;
    ft->dwHighDateTime = u.HighPart;
}

/* tidsværdier fra servere kan være hvad som helst: kun rimelige datoer accepteres (0 = ukendt) */
static int time_ok(int y, int mo, int d, int h, int mi, int s)
{
    return y >= 1601 && y <= 9999 && mo >= 1 && mo <= 12 && d >= 1 && d <= 31 && h >= 0 && h <= 24 && mi >= 0 &&
           mi <= 59 && s >= 0 && s <= 61;
}

i64 mk_utc(int y, int mo, int d, int h, int mi, int s)
{
    if (!time_ok(y, mo, d, h, mi, s)) return 0;
    struct tm tm = {0};
    tm.tm_year = y - 1900;
    tm.tm_mon = mo - 1;
    tm.tm_mday = d;
    tm.tm_hour = h;
    tm.tm_min = mi;
    tm.tm_sec = s;
    return (i64)_mkgmtime64(&tm);
}

static i64 mk_local(int y, int mo, int d, int h, int mi)
{
    if (!time_ok(y, mo, d, h, mi, 0)) return 0;
    struct tm tm = {0};
    tm.tm_year = y - 1900;
    tm.tm_mon = mo - 1;
    tm.tm_mday = d;
    tm.tm_hour = h;
    tm.tm_min = mi;
    tm.tm_isdst = -1;
    return (i64)_mktime64(&tm);
}

void fmt_time(i64 t, wchar_t *out, int cap)
{
    if (t <= 0) { out[0] = 0; return; }
    __time64_t tt = t;
    struct tm *tm = _localtime64(&tt);
    if (!tm) { out[0] = 0; return; }
    if (g_set.dateFormat == 1)                        /* ISO 8601 */
        _snwprintf(out, cap, L"%04d-%02d-%02d %02d:%02d", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday, tm->tm_hour, tm->tm_min);
    else if (g_set.dateFormat == 2) {                 /* som Windows (kort dato + tid) */
        SYSTEMTIME st = {0};
        st.wYear = (WORD)(tm->tm_year + 1900);
        st.wMonth = (WORD)(tm->tm_mon + 1);
        st.wDay = (WORD)tm->tm_mday;
        st.wHour = (WORD)tm->tm_hour;
        st.wMinute = (WORD)tm->tm_min;
        wchar_t d[64] = L"", t[32] = L"";
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &st, NULL, d, 64, NULL);
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, NULL, t, 32);
        _snwprintf(out, cap, L"%s %s", d, t);
    } else
        _snwprintf(out, cap, L"%02d-%02d-%04d %02d:%02d", tm->tm_mday, tm->tm_mon + 1,
                   tm->tm_year + 1900, tm->tm_hour, tm->tm_min);
    out[cap - 1] = 0;
}

void fmt_size(u64 v, wchar_t *out, int cap)
{
    wchar_t tmp[32], res[48];
    _snwprintf(tmp, 32, L"%llu", v);
    int l = (int)wcslen(tmp), o = 0;
    for (int i = 0; i < l; i++) {
        if (i && (l - i) % 3 == 0) res[o++] = L'.';
        res[o++] = tmp[i];
    }
    res[o] = 0;
    wcpy(out, res, cap);
}

/* tal med tusindtalspunktum og decimalkomma (dec 0-2), korrekt afrundet */
static void fmt_grouped(double d, int dec, wchar_t *out, int cap)
{
    wchar_t raw[64];
    _snwprintf(raw, 64, L"%.*f", dec, d);
    raw[63] = 0;
    wchar_t *dot = wcschr(raw, L'.');
    int il = dot ? (int)(dot - raw) : (int)wcslen(raw), o = 0;
    wchar_t res[96];
    for (int i = 0; i < il && o < 90; i++) {
        if (i && (il - i) % 3 == 0) res[o++] = L'.';
        res[o++] = raw[i];
    }
    if (dot) { res[o++] = L','; for (wchar_t *q = dot + 1; *q && o < 94; q++) res[o++] = *q; }
    res[o] = 0;
    wcpy(out, res, cap);
}

/* størrelse i den valgte enhed (Indstillinger → Filer og editor). 1 KB = 1024 bytes, som i Windows' Stifinder. */
static void fmt_size_unit(u64 v, int unit, int dec, wchar_t *out, int cap)
{
    static const wchar_t *U[] = {L"B", L"KB", L"MB", L"GB", L"TB"};
    if (unit == 1) { wchar_t b[48]; fmt_size(v, b, 48); _snwprintf(out, cap, L"%s B", b); out[cap - 1] = 0; return; }
    int i = 0;
    double d = (double)v;
    if (unit >= 2) { i = unit - 1; for (int k = 0; k < i; k++) d /= 1024.0; }
    else while (d >= 1024.0 && i < 4) { d /= 1024.0; i++; }
    if (i == 0) { wchar_t b[48]; fmt_size(v, b, 48); _snwprintf(out, cap, L"%s B", b); out[cap - 1] = 0; return; }
    double step = dec == 0 ? 1.0 : dec == 1 ? 0.1 : 0.01;
    wchar_t num[64];
    if (v && d < step / 2) {                           /* for lille til at blive vist som 0 */
        fmt_grouped(step, dec, num, 64);
        _snwprintf(out, cap, L"< %s %s", num, U[i]);
    } else {
        fmt_grouped(d, dec, num, 64);
        _snwprintf(out, cap, L"%s %s", num, U[i]);
    }
    out[cap - 1] = 0;
}

void fmt_size_short(u64 v, wchar_t *out, int cap)
{
    /* opsummeringer (statuslinje, fremskridt, log): altid en enhed, der passer, med de valgte decimaler */
    fmt_size_unit(v, g_set.sizeUnit == 1 ? 0 : g_set.sizeUnit, g_set.sizeDec, out, cap);
}

void fmt_size_list(u64 v, wchar_t *out, int cap)
{
    fmt_size_unit(v, g_set.sizeUnit, g_set.sizeDec, out, cap);
}

void fmt_perm(unsigned perm, int isdir, int islink, char *out)
{
    const char *r = "rwxrwxrwx";
    out[0] = islink ? 'l' : (isdir ? 'd' : '-');
    for (int i = 0; i < 9; i++) out[i + 1] = (perm & (1u << (8 - i))) ? r[i] : '-';
    if (perm & 04000) out[3] = (perm & 0100) ? 's' : 'S';
    if (perm & 02000) out[6] = (perm & 010) ? 's' : 'S';
    if (perm & 01000) out[9] = (perm & 01) ? 't' : 'T';
    out[10] = 0;
}

unsigned parse_perm(const char *s)
{
    unsigned m = 0;
    if (strlen(s) < 10) return 0;
    for (int i = 0; i < 9; i++) {
        char c = s[i + 1];
        if (c != '-' && c != 'S' && c != 'T') m |= 1u << (8 - i);
        if ((i == 2 && (c == 's' || c == 'S'))) m |= 04000;
        if ((i == 5 && (c == 's' || c == 'S'))) m |= 02000;
        if ((i == 8 && (c == 't' || c == 'T'))) m |= 01000;
    }
    return m;
}

/* ---------------- Net ---------------- */
const char *wsa_errstr(int e)
{
    switch (e) {
    case WSAECONNREFUSED: return "forbindelsen blev afvist";
    case WSAETIMEDOUT:    return "tiden løb ud";
    case WSAEHOSTUNREACH: return "værten kan ikke nås";
    case WSAENETUNREACH:  return "netværket kan ikke nås";
    case WSAECONNRESET:   return "forbindelsen blev nulstillet";
    case WSAEINTR:        return "afbrudt";
    case 0:               return "ukendt fejl";
    default: {
        static char buf[64];
        snprintf(buf, sizeof buf, "winsock-fejl %d", e);
        return buf;
    }
    }
}

SOCKET net_connect_addr(const struct sockaddr *sa, int salen, int timeout_ms, int *wsaerr)
{
    SOCKET s = socket(sa->sa_family, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) { *wsaerr = WSAGetLastError(); return s; }
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    int r = connect(s, sa, salen);
    if (r == SOCKET_ERROR) {
        int e = WSAGetLastError();
        if (e != WSAEWOULDBLOCK) { *wsaerr = e; closesocket(s); return INVALID_SOCKET; }
        int waited = 0;
        r = 0;
        fd_set wf, ef;
        while (waited < timeout_ms && !CANCELLED()) {
            struct timeval tv = {0, 200000};
            FD_ZERO(&wf); FD_SET(s, &wf);
            FD_ZERO(&ef); FD_SET(s, &ef);
            r = select(0, NULL, &wf, &ef, &tv);
            if (r) break;
            waited += 200;
        }
        if (r > 0 && FD_ISSET(s, &wf)) r = 0;
        else {
            int err = 0, el = sizeof err;
            getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &el);
            *wsaerr = CANCELLED() ? WSAEINTR : (err ? err : WSAETIMEDOUT);
            closesocket(s);
            return INVALID_SOCKET;
        }
    }
    nb = 0;
    ioctlsocket(s, FIONBIO, &nb);
    DWORD to = 60000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&to, sizeof to);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (char *)&to, sizeof to);
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char *)&one, sizeof one);
    int bufsz = 512 * 1024;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (char *)&bufsz, sizeof bufsz);
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, (char *)&bufsz, sizeof bufsz);
    return s;
}

SOCKET net_connect(const char *host, int port, int timeout_ms, char *err, int errn)
{
    struct addrinfo hints, *res = NULL, *ai;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    char ps[16];
    snprintf(ps, sizeof ps, "%d", port);
    int r = getaddrinfo(host, ps, &hints, &res);
    if (r) {
        snprintf(err, errn, "Kan ikke finde værten '%s' (DNS-fejl %d)", host, r);
        return INVALID_SOCKET;
    }
    SOCKET s = INVALID_SOCKET;
    int lasterr = 0;
    for (ai = res; ai && s == INVALID_SOCKET && !CANCELLED(); ai = ai->ai_next)
        s = net_connect_addr(ai->ai_addr, (int)ai->ai_addrlen, timeout_ms, &lasterr);
    freeaddrinfo(res);
    if (s == INVALID_SOCKET)
        snprintf(err, errn, "Kan ikke forbinde til %s:%d (%s)", host, port, wsa_errstr(lasterr));
    return s;
}

int sock_send_all(SOCKET s, const char *buf, int len)
{
    while (len > 0) {
        int r = send(s, buf, len, 0);
        if (r <= 0) return -1;
        buf += r;
        len -= r;
    }
    return 0;
}

/* ---------------- Lister ---------------- */
void rlist_add(RList *l, const RFile *f)
{
    if (l->n == l->cap) {
        int nc = l->cap ? l->cap * 2 : 64;
        RFile *nv = nc > l->cap && nc < (1 << 24) ? realloc(l->v, (size_t)nc * sizeof(RFile)) : NULL;
        if (!nv) {                                   /* ingen plads: drop posten frem for at gå ned */
            free(f->name);
            return;
        }
        l->v = nv;
        l->cap = nc;
    }
    l->v[l->n++] = *f;
}

void rfile_free(RFile *f)
{
    free(f->name);
    f->name = NULL;
}

void rlist_free(RList *l)
{
    for (int i = 0; i < l->n; i++) free(l->v[i].name);
    free(l->v);
    l->v = NULL;
    l->n = l->cap = 0;
}

int conn_err(Conn *c, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(c->err, sizeof c->err, fmt, ap);
    va_end(ap);
    applog("FEJL: %s", c->err);
    return -1;
}

/* ---------------- Stier ---------------- */
void path_join(char *out, int n, const char *dir, const char *name, char sep)
{
    if (!dir[0]) {
        if (sep == '\\') snprintf(out, n, "%s\\", name);     /* drevliste -> "C:\" */
        else snprintf(out, n, "/%s", name);
        return;
    }
    size_t l = strlen(dir);
    if (dir[l - 1] == sep) snprintf(out, n, "%s%s", dir, name);
    else snprintf(out, n, "%s%c%s", dir, sep, name);
}

const char *path_name(const char *path, char sep)
{
    const char *p = strrchr(path, sep);
    return p ? p + 1 : path;
}

void path_parent(char *path, char sep, char *lastname, int ln)
{
    if (lastname) lastname[0] = 0;
    size_t l = strlen(path);
    if (sep == '/') {
        while (l > 1 && path[l - 1] == '/') path[--l] = 0;
        if (l <= 1) { if (!l) strcpy(path, "/"); return; }
        char *p = strrchr(path, '/');
        if (lastname) scpy(lastname, p ? p + 1 : path, ln);
        if (!p) strcpy(path, "/");
        else if (p == path) path[1] = 0;
        else *p = 0;
        return;
    }
    /* lokal */
    if (l == 3 && path[1] == ':' && path[2] == '\\') {     /* "C:\" -> drevliste */
        if (lastname) { scpy(lastname, path, ln); lastname[2] = 0; }
        path[0] = 0;
        return;
    }
    while (l > 3 && path[l - 1] == '\\') path[--l] = 0;
    if (path[0] == '\\' && path[1] == '\\') {               /* UNC: \\server\share -> \\server -> drevlisten */
        int cnt = 0;
        for (size_t i = 0; i < l; i++) if (path[i] == '\\') cnt++;
        if (cnt <= 2) { if (lastname) scpy(lastname, path + 2, ln); path[0] = 0; return; }
        if (cnt == 3) {
            char *p3 = strrchr(path, '\\');
            if (lastname) scpy(lastname, p3 + 1, ln);
            *p3 = 0;
            return;
        }
    }
    char *p = strrchr(path, '\\');
    if (!p) { path[0] = 0; return; }
    if (lastname) scpy(lastname, p + 1, ln);
    if (p == path + 2 && path[1] == ':') p[1] = 0;            /* "C:\x" -> "C:\" */
    else *p = 0;
}

/* ---------------- Sikker buffer-vækst ----------------
   Gør plads til mindst need bytes. Afviser over max, så en server ikke kan
   få programmet til at æde al hukommelsen ved at sende i det uendelige. */
int buf_reserve(char **b, size_t *cap, size_t need, size_t max)
{
    if (need <= *cap) return 0;
    if (need > max) return -1;
    size_t nc = *cap ? *cap : 4096;
    while (nc < need) nc = nc > max / 2 ? max : nc * 2;
    char *n = realloc(*b, nc);
    if (!n) return -1;
    *b = n;
    *cap = nc;
    return 0;
}

/* ---------------- ls -l / LIST-parser ---------------- */
static int month_no(const char *s, int l)
{
    static const char *m[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
    static const char *m2[] = {"jan", "feb", "mar", "apr", "maj", "jun", "jul", "aug", "sep", "okt", "nov", "dec"};
    if (l < 3) return 0;
    for (int i = 0; i < 12; i++)
        if (!_strnicmp(s, m[i], 3) || !_strnicmp(s, m2[i], 3)) return i + 1;
    return 0;
}

int parse_ls_line(const char *line, RFile *f, int epoch)
{
    memset(f, 0, sizeof *f);
    size_t L = strlen(line);
    if (L < 10) return 0;

    /* DOS/IIS: "12-31-20  10:30AM       <DIR>          navn" */
    if (isdigit((unsigned char)line[0]) && isdigit((unsigned char)line[1]) && line[2] == '-') {
        int mo, d, y, h, mi;
        char ap[3] = "", sz[32];
        int pos = 0;
        if (sscanf(line, "%d-%d-%d %d:%d%2s %31s %n", &mo, &d, &y, &h, &mi, ap, sz, &pos) >= 7 && pos > 0) {
            if (y < 100) y += (y < 70) ? 2000 : 1900;
            if ((ap[0] == 'P' || ap[0] == 'p') && h < 12) h += 12;
            if ((ap[0] == 'A' || ap[0] == 'a') && h == 12) h = 0;
            f->mtime = mk_local(y, mo, d, h, mi);
            if (!strcmp(sz, "<DIR>")) f->isdir = 1;
            else f->size = _strtoui64(sz, NULL, 10);
            char *nm = xstrdup(line + pos);
            str_trim(nm);
            if (!nm[0] || !strcmp(nm, ".") || !strcmp(nm, "..")) { free(nm); return 0; }
            f->name = nm;
            return 1;
        }
        return 0;
    }

    if (!strchr("-dlcbpsD", line[0])) return 0;
    const char *tok[64];
    int tl[64], nt = 0;
    const char *p = line;
    while (*p && nt < 64) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        tok[nt] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        tl[nt] = (int)(p - tok[nt]);
        nt++;
    }
    int nameidx;
    if (epoch) {
        if (nt < 7) return 0;
        f->size = _strtoui64(tok[4], NULL, 10);
        f->mtime = _strtoi64(tok[5], NULL, 10);
        scpy(f->owner, tok[2], tl[2] + 1 < 32 ? tl[2] + 1 : 32);
        scpy(f->group, tok[3], tl[3] + 1 < 32 ? tl[3] + 1 : 32);
        nameidx = 6;
    } else {
        int m = 0;
        for (int i = 2; i < nt - 3; i++)
            if (month_no(tok[i], tl[i]) && isdigit((unsigned char)tok[i + 1][0]) &&
                isdigit((unsigned char)tok[i - 1][0])) { m = i; break; }
        if (!m) return 0;
        f->size = _strtoui64(tok[m - 1], NULL, 10);
        int oi = m >= 5 ? 2 : 1;
        scpy(f->owner, tok[oi], tl[oi] + 1 < 32 ? tl[oi] + 1 : 32);
        if (m >= 5) scpy(f->group, tok[3], tl[3] + 1 < 32 ? tl[3] + 1 : 32);
        int mo = month_no(tok[m], tl[m]);
        int d = atoi(tok[m + 1]);
        if (strchr(tok[m + 2], ':') && tl[m + 2] <= 5) {
            int h = atoi(tok[m + 2]), mi = atoi(strchr(tok[m + 2], ':') + 1);
            time_t now = time(NULL);
            struct tm tn;
            if (localtime_s(&tn, &now)) tn.tm_year = 70;         /* kan ikke ske */
            int y = tn.tm_year + 1900;
            i64 t = mk_local(y, mo, d, h, mi);
            if (t > (i64)now + 2 * 86400) t = mk_local(y - 1, mo, d, h, mi);
            f->mtime = t;
        } else {
            f->mtime = mk_local(atoi(tok[m + 2]), mo, d, 23, 59) + 59;   /* kun dato: slutningen af dagen */
        }
        nameidx = m + 3;
    }
    if (nameidx >= nt) return 0;
    char *nm = xstrdup(tok[nameidx]);
    str_trim(nm);
    f->islink = line[0] == 'l';
    f->isdir = line[0] == 'd';
    if (f->islink) {
        char *arrow = strstr(nm, " -> ");
        if (arrow) *arrow = 0;
    }
    if (!nm[0] || !strcmp(nm, ".") || !strcmp(nm, "..")) { free(nm); return 0; }
    f->perm = parse_perm(tok[0]);
    f->hasperm = 1;
    f->name = nm;
    f->hidden = nm[0] == '.';
    return 1;
}

/* ---------------- Log ----------------
   Poster i hukommelsen (højst LOG_MAXN, de ældste ryger først) + onesftp.log på disken
   (UTF-8, tabulatorsepareret: dato tid, niveau, kategori, tekst). Når filen når LOG_FILEMAX,
   omdøbes den til onesftp-gammel.log. Er hele programmet krypteret (master-adgangskode,
   "Hele programmet"), gemmes loggen kun i hukommelsen. */
const wchar_t *const g_logCat[LC_N] = {L"Program", L"Forbindelse", L"Overførsel", L"Filer", L"Navigation",
                                       L"Indstillinger", L"Sikkerhed", L"Opdatering"};
const wchar_t *const g_logLvl[3] = {L"Info", L"Advarsel", L"Fejl"};
static const char *const CAT8[LC_N] = {"Program", "Forbindelse", "Overførsel", "Filer", "Navigation",
                                       "Indstillinger", "Sikkerhed", "Opdatering"};
static const char *const LVL8[3] = {"Info", "Advarsel", "Fejl"};
static CRITICAL_SECTION g_logcs;
static LogEnt *g_le = NULL;
static int g_len = 0, g_lecap = 0;
static unsigned long long g_seq = 0;
static unsigned g_gen = 0;
static FILE *g_lf = NULL;
static int g_ldisk = 0;
#define LOG_MAXN    60000
#define LOG_FILEMAX (10 * 1024 * 1024)
#define LOG_LOADMAX (3 * 1024 * 1024)

void log_init(void)
{
    InitializeCriticalSection(&g_logcs);
}

void log_path(wchar_t *out, int cap)
{
    wchar_t d[MAX_PATH];
    app_dir(d, MAX_PATH);
    _snwprintf(out, cap, L"%s\\onesftp.log", d);
    out[cap - 1] = 0;
}

static int guess_lvl(const char *m)
{
    while (*m == ' ') m++;
    if (!_strnicmp(m, "FEJL", 4) || !_strnicmp(m, "Fejl", 4) || strstr(m, "fejlede") || strstr(m, "mislykkedes")) return LOG_ERR;
    if (!_strnicmp(m, "Advarsel", 8) || !_strnicmp(m, "OBS", 3) || strstr(m, "ADVARSEL")) return LOG_WARN;
    return LOG_INFO;
}

static void fmt_line(const LogEnt *e, char *out, size_t cap)
{
    SYSTEMTIME st;
    FileTimeToSystemTime(&e->ft, &st);
    snprintf(out, cap, "%04d-%02d-%02d %02d:%02d:%02d\t%s\t%s\t%s\r\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
             st.wSecond, LVL8[e->lvl], CAT8[e->cat], e->msg);
}

/* tilføj en post (kaldes med låsen taget) */
static int le_push(FILETIME ft, int lvl, int cat, char *msg)
{
    if (g_len >= LOG_MAXN) {
        int drop = LOG_MAXN / 10;
        for (int i = 0; i < drop; i++) free(g_le[i].msg);
        memmove(g_le, g_le + drop, (size_t)(g_len - drop) * sizeof(LogEnt));
        g_len -= drop;
    }
    if (g_len >= g_lecap) {
        int nc = g_lecap ? g_lecap * 2 : 1024;
        if (nc > LOG_MAXN) nc = LOG_MAXN;
        LogEnt *nv = realloc(g_le, (size_t)nc * sizeof(LogEnt));
        if (!nv) { free(msg); return 0; }
        g_le = nv;
        g_lecap = nc;
    }
    LogEnt *e = &g_le[g_len++];
    e->seq = ++g_seq;
    e->ft = ft;
    e->lvl = (unsigned char)lvl;
    e->cat = (unsigned char)cat;
    e->msg = msg;
    return 1;
}

static void lf_write(const LogEnt *e)
{
    if (!g_lf) return;
    char line[2600];
    fmt_line(e, line, sizeof line);
    fputs(line, g_lf);
    fflush(g_lf);
    if (ftell(g_lf) > LOG_FILEMAX) {                 /* rotation */
        wchar_t p[MAX_PATH], old[MAX_PATH];
        log_path(p, MAX_PATH);
        wcpy(old, p, MAX_PATH);
        wcscpy(old + wcslen(old) - 4, L"-gammel.log");
        fclose(g_lf);
        MoveFileExW(p, old, MOVEFILE_REPLACE_EXISTING);
        g_lf = wfopen_own(p, L"ab", 1);
        if (g_lf) fputs("\xEF\xBB\xBF", g_lf);
    }
}

/* Udfylder et færdigformateret felt (tal eller tekst) til bredden w.
   zero: fyld med 0 efter et eventuelt fortegn/0x; minus: venstrestil. */
static void fmt_pad(char *dst, size_t cap, const char *body, int w, int minus, int zero)
{
    size_t bl = strlen(body), o = 0;
    if (!cap) return;
    size_t fill = (w > 0 && (size_t)w > bl) ? (size_t)w - bl : 0;
    if (fill > cap - 1) fill = cap - 1;
    if (minus) {
        for (size_t i = 0; i < bl && o + 1 < cap; i++) dst[o++] = body[i];
        for (size_t i = 0; i < fill && o + 1 < cap; i++) dst[o++] = ' ';
    } else if (zero) {
        size_t pre = 0;                                  /* fortegn og 0x/0X skal stå før nullerne */
        if (body[0] == '-' || body[0] == '+' || body[0] == ' ') pre = 1;
        if (body[pre] == '0' && (body[pre + 1] == 'x' || body[pre + 1] == 'X')) pre += 2;
        for (size_t i = 0; i < pre && o + 1 < cap; i++) dst[o++] = body[i];
        for (size_t i = 0; i < fill && o + 1 < cap; i++) dst[o++] = '0';
        for (size_t i = pre; i < bl && o + 1 < cap; i++) dst[o++] = body[i];
    } else {
        for (size_t i = 0; i < fill && o + 1 < cap; i++) dst[o++] = ' ';
        for (size_t i = 0; i < bl && o + 1 < cap; i++) dst[o++] = body[i];
    }
    dst[o] = 0;
}

/* printf til loggen: som vsnprintf, men %ls (bred tekst) bliver altid til UTF-8.
   (Windows' egen printf laver %ls om til ANSI-tegnsættet, så æøå blev til ?.)
   Formatteksten kan komme fra en oversættelse, så den bruges ALDRIG direkte som
   format: hver %-kode læses ud (flag, bredde, præcision, længde, type), værdien
   hentes med den rigtige type, og der formateres kun med faste formater. */
int log_vfmt(char *out, size_t cap, const char *fmt, va_list ap)
{
    size_t o = 0;
    if (!cap) return 0;
    out[0] = 0;
    for (const char *p = fmt; *p && o + 1 < cap;) {
        if (*p != '%') { out[o++] = *p++; continue; }
        if (p[1] == '%') { out[o++] = '%'; p += 2; continue; }
        p++;
        int minus = 0, plus = 0, space = 0, hash = 0, zero = 0, w = -1, prec = -1;
        for (;; p++) {
            if (*p == '-') minus = 1;
            else if (*p == '+') plus = 1;
            else if (*p == ' ') space = 1;
            else if (*p == '#') hash = 1;
            else if (*p == '0') zero = 1;
            else break;
        }
        if (*p == '*') {                                   /* bredde som argument */
            w = va_arg(ap, int);
            if (w < 0) { minus = 1; w = -w; }
            p++;
        } else if (isdigit((unsigned char)*p)) {
            w = 0;
            while (isdigit((unsigned char)*p)) { if (w < 10000) w = w * 10 + (*p - '0'); p++; }
        }
        if (*p == '.') {
            p++;
            prec = 0;
            if (*p == '*') { prec = va_arg(ap, int); p++; }
            else while (isdigit((unsigned char)*p)) { if (prec < 10000) prec = prec * 10 + (*p - '0'); p++; }
        }
        if (w > 4096) w = 4096;                            /* et felt kan ikke fylde mere end bufferen */
        if (prec > 4096) prec = 4096;
        int lng = 0, sz = 0;                               /* 1 = l, 2 = ll/I64 */
        for (;;) {
            if (*p == 'l') { lng++; p++; }
            else if (*p == 'h') p++;
            else if (*p == 'z' || *p == 'j' || *p == 't') { sz = 1; p++; }
            else if (p[0] == 'I' && p[1] == '6' && p[2] == '4') { lng = 2; p += 3; }
            else break;
        }
        char conv = *p ? *p++ : 0;
        char tmp[1024], body[512];
        tmp[0] = body[0] = 0;
        if (conv == 's') {
            char *u = NULL;
            const char *a;
            if (lng) {
                const wchar_t *wv = va_arg(ap, const wchar_t *);
                u = wv ? w2u(wv) : NULL;
                a = wv ? (u ? u : "") : "(null)";
            } else {
                a = va_arg(ap, const char *);
                if (!a) a = "(null)";
            }
            if (prec >= 0) snprintf(body, sizeof body, "%.*s", prec, a);
            else snprintf(body, sizeof body, "%s", a);
            free(u);
            fmt_pad(tmp, sizeof tmp, body, w, minus, 0);
        } else if (conv == 'c') {
            body[0] = (char)va_arg(ap, int);
            body[1] = 0;
            fmt_pad(tmp, sizeof tmp, body, w, minus, 0);
        } else if (conv && strchr("diuxXo", conv)) {
            int sgn = conv == 'd' || conv == 'i';
            long long sv = 0;
            unsigned long long uv = 0;
            if (lng >= 2 || sz) { if (sgn) sv = va_arg(ap, long long); else uv = va_arg(ap, unsigned long long); }
            else if (lng == 1) { if (sgn) sv = va_arg(ap, long); else uv = va_arg(ap, unsigned long); }
            else { if (sgn) sv = va_arg(ap, int); else uv = va_arg(ap, unsigned int); }
            char dig[32];
            int neg = sgn && sv < 0;
            if (sgn) uv = neg ? 0ULL - (unsigned long long)sv : (unsigned long long)sv;
            if (conv == 'x') snprintf(dig, sizeof dig, "%llx", uv);
            else if (conv == 'X') snprintf(dig, sizeof dig, "%llX", uv);
            else if (conv == 'o') snprintf(dig, sizeof dig, "%llo", uv);
            else snprintf(dig, sizeof dig, "%llu", uv);
            if (prec == 0 && uv == 0) dig[0] = 0;          /* som printf: %.0d af 0 er tom */
            size_t bo = 0, dl = strlen(dig);
            if (neg) body[bo++] = '-';
            else if (sgn && plus) body[bo++] = '+';
            else if (sgn && space) body[bo++] = ' ';
            if (hash && uv && (conv == 'x' || conv == 'X')) { body[bo++] = '0'; body[bo++] = conv; }
            if (hash && conv == 'o' && dig[0] != '0') body[bo++] = '0';
            for (int k = (int)dl; k < prec && bo + 1 < sizeof body; k++) body[bo++] = '0';
            for (size_t k = 0; k < dl && bo + 1 < sizeof body; k++) body[bo++] = dig[k];
            body[bo] = 0;
            fmt_pad(tmp, sizeof tmp, body, w, minus, zero && prec < 0);
        } else if (conv && strchr("fFeEgGaA", conv)) {
            double v = va_arg(ap, double);
            int pr = prec < 0 ? 6 : prec;
            if (pr > 60) pr = 60;
            if (conv == 'e') snprintf(body, sizeof body, "%.*e", pr, v);
            else if (conv == 'E') snprintf(body, sizeof body, "%.*E", pr, v);
            else if (conv == 'g' || conv == 'a') snprintf(body, sizeof body, "%.*g", pr, v);
            else if (conv == 'G' || conv == 'A') snprintf(body, sizeof body, "%.*G", pr, v);
            else snprintf(body, sizeof body, "%.*f", pr, v);
            if (body[0] != '-' && (plus || space)) {         /* fortegn sat foran */
                memmove(body + 1, body, strlen(body) + 1 < sizeof body - 1 ? strlen(body) + 1 : sizeof body - 2);
                body[0] = plus ? '+' : ' ';
                body[sizeof body - 1] = 0;
            }
            fmt_pad(tmp, sizeof tmp, body, w, minus, zero);
        } else if (conv == 'p') {
            snprintf(body, sizeof body, "%p", va_arg(ap, void *));
            fmt_pad(tmp, sizeof tmp, body, w, minus, 0);
        } else break;                                      /* ukendt: stop her */
        size_t tl = strlen(tmp);
        if (o + tl >= cap) tl = cap - o - 1;
        memcpy(out + o, tmp, tl);
        o += tl;
    }
    out[o] = 0;
    return (int)o;
}

void applogx(int cat, int lvl, const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    log_vfmt(buf, sizeof buf, fmt, ap);
    va_end(ap);
    /* ingen styretegn i loggen: en server kan ikke forfalske ekstra linjer eller kolonner */
    for (char *p = buf; *p; p++) if ((unsigned char)*p < 0x20 || *p == 0x7F) *p = ' ';
    size_t l = strlen(buf);
    while (l && buf[l - 1] == ' ') buf[--l] = 0;
    if (cat < 0 || cat >= LC_N) cat = LC_PROGRAM;
    if (lvl < 0 || lvl > 2) lvl = guess_lvl(buf);
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    FILETIME lft;
    FileTimeToLocalFileTime(&ft, &lft);
    char *msg = xstrdup(buf);
    EnterCriticalSection(&g_logcs);
    if (le_push(lft, lvl, cat, msg)) lf_write(&g_le[g_len - 1]);
    if (g_logfile) {
        SYSTEMTIME st;
        FileTimeToSystemTime(&lft, &st);
        fprintf(g_logfile, "%02d:%02d:%02d  %s\r\n", st.wHour, st.wMinute, st.wSecond, buf);
        fflush(g_logfile);
    }
    LeaveCriticalSection(&g_logcs);
    evlog_write(cat, lvl, buf);                       /* revisionslog til Windows (hvis slået til) */
}

/* indlæs de seneste linjer fra en logfil (historik fra tidligere starter) */
static void load_file(const wchar_t *p, LogEnt **out, int *n, int *cap)
{
    HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER sz;
    GetFileSizeEx(h, &sz);
    LONGLONG start = sz.QuadPart > LOG_LOADMAX ? sz.QuadPart - LOG_LOADMAX : 0;
    LARGE_INTEGER li;
    li.QuadPart = start;
    SetFilePointerEx(h, li, NULL, FILE_BEGIN);
    DWORD want = (DWORD)(sz.QuadPart - start), got = 0;
    char *b = malloc(want + 1);
    if (b && ReadFile(h, b, want, &got, NULL)) {
        b[got] = 0;
        char *ctx = NULL, *line = strtok_r(b, "\r\n", &ctx);
        if (start && line) line = strtok_r(NULL, "\r\n", &ctx);   /* første linje kan være halv */
        for (; line; line = strtok_r(NULL, "\r\n", &ctx)) {
            if (!strncmp(line, "\xEF\xBB\xBF", 3)) line += 3;
            int Y, M, D, hh, mm, ss;
            char lv[16], ct[24];
            int off = 0;
            if (sscanf(line, "%4d-%2d-%2d %2d:%2d:%2d\t%15[^\t]\t%23[^\t]\t%n", &Y, &M, &D, &hh, &mm, &ss, lv, ct, &off) < 8 || !off) continue;
            int lvl = 0, cat = 0;
            for (int i = 0; i < 3; i++) if (!strcmp(lv, LVL8[i])) lvl = i;
            for (int i = 0; i < LC_N; i++) if (!strcmp(ct, CAT8[i])) cat = i;
            SYSTEMTIME st = {(WORD)Y, (WORD)M, 0, (WORD)D, (WORD)hh, (WORD)mm, (WORD)ss, 0};
            FILETIME ft;
            if (!SystemTimeToFileTime(&st, &ft)) continue;
            if (*n >= *cap) {
                int nc = *cap ? *cap * 2 : 1024;
                LogEnt *nv = realloc(*out, (size_t)nc * sizeof(LogEnt));
                if (!nv) break;
                *out = nv;
                *cap = nc;
            }
            LogEnt *e = &(*out)[(*n)++];
            e->ft = ft;
            e->lvl = (unsigned char)lvl;
            e->cat = (unsigned char)cat;
            e->msg = xstrdup(line + off);
        }
    }
    free(b);
    CloseHandle(h);
}

/* slå disklog til/fra. Til: tidligere historik indlæses foran denne starts poster, og
   denne starts poster skrives til filen. Fra: filen slettes (den kan indeholde servernavne og filnavne). */
void log_disk(int on)
{
    wchar_t p[MAX_PATH], old[MAX_PATH];
    log_path(p, MAX_PATH);
    wcpy(old, p, MAX_PATH);
    wcscpy(old + wcslen(old) - 4, L"-gammel.log");
    EnterCriticalSection(&g_logcs);
    if (on && !g_ldisk) {
        LogEnt *hist = NULL;
        int n = 0, cap = 0, sess = 0;                  /* sess = første post fra denne start */
        load_file(p, &hist, &n, &cap);
        int keep = n;
        if (keep + g_len > LOG_MAXN) keep = LOG_MAXN - g_len;
        if (keep < 0) keep = 0;
        LogEnt *nv = keep ? malloc((size_t)(keep + g_len + 16) * sizeof(LogEnt)) : NULL;
        if (nv) {
            for (int i = 0; hist && i < n - keep; i++) free(hist[i].msg);
            if (hist && keep) memcpy(nv, hist + (n - keep), (size_t)keep * sizeof(LogEnt));
            if (g_len) memcpy(nv + keep, g_le, (size_t)g_len * sizeof(LogEnt));
            free(g_le);
            g_le = nv;
            g_len += keep;
            g_lecap = g_len + 16;
            g_seq = 0;
            for (int i = 0; i < g_len; i++) g_le[i].seq = ++g_seq;
            g_gen++;
            sess = keep;
        } else for (int i = 0; i < n; i++) free(hist[i].msg);
        free(hist);
        int isnew = GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES;
        g_lf = wfopen_own(p, L"ab", 1);
        if (g_lf) {
            if (isnew) fputs("\xEF\xBB\xBF", g_lf);
            for (int i = sess; i < g_len; i++) lf_write(&g_le[i]);
        }
        g_ldisk = 1;
    } else if (!on) {
        if (g_lf) { fclose(g_lf); g_lf = NULL; }
        DeleteFileW(p);                                /* kan indeholde servernavne og filnavne */
        DeleteFileW(old);
        g_ldisk = 0;
    }
    LeaveCriticalSection(&g_logcs);
}

int log_disk_on(void) { return g_ldisk && g_lf; }

/* datamappen er flyttet (bærbar tilstand): fortsæt loggen i den nye mappe */
void log_reopen(void)
{
    EnterCriticalSection(&g_logcs);
    if (g_lf) {
        fclose(g_lf);
        wchar_t p[MAX_PATH];
        log_path(p, MAX_PATH);
        int isnew = GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES;
        g_lf = wfopen_own(p, L"ab", 1);
        if (g_lf && isnew) fputs("\xEF\xBB\xBF", g_lf);
    }
    LeaveCriticalSection(&g_logcs);
}

char *log_get(void)
{
    EnterCriticalSection(&g_logcs);
    size_t tot = 1;
    for (int i = 0; i < g_len; i++) tot += strlen(g_le[i].msg) + 64;
    char *r = malloc(tot);
    size_t o = 0;
    if (r) r[0] = 0;
    for (int i = 0; i < g_len && r; i++) {
        SYSTEMTIME st;
        FileTimeToSystemTime(&g_le[i].ft, &st);
        if (sappendf(r, tot, &o, "%02d:%02d:%02d  %s\r\n", st.wHour, st.wMinute, st.wSecond, g_le[i].msg)) break;
    }
    LeaveCriticalSection(&g_logcs);
    return r ? r : xstrdup("");
}

void log_clear(void)
{
    wchar_t p[MAX_PATH], old[MAX_PATH];
    log_path(p, MAX_PATH);
    wcpy(old, p, MAX_PATH);
    wcscpy(old + wcslen(old) - 4, L"-gammel.log");
    EnterCriticalSection(&g_logcs);
    for (int i = 0; i < g_len; i++) free(g_le[i].msg);
    g_len = 0;
    g_gen++;
    if (g_lf) {
        fclose(g_lf);
        g_lf = wfopen_own(p, L"wb", 1);
        if (g_lf) { fputs("\xEF\xBB\xBF", g_lf); fflush(g_lf); }
        DeleteFileW(old);
    }
    LeaveCriticalSection(&g_logcs);
    applogx(LC_SECURITY, LOG_INFO, "Loggen blev renset af brugeren");
}

unsigned long long log_lastseq(void)
{
    EnterCriticalSection(&g_logcs);
    unsigned long long s = g_len ? g_le[g_len - 1].seq : 0;
    LeaveCriticalSection(&g_logcs);
    return s;
}

unsigned log_generation(void) { return g_gen; }

int log_since(unsigned long long seq, LogEnt **out)
{
    EnterCriticalSection(&g_logcs);
    int lo = 0, hi = g_len;                          /* første post med seq > seq */
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (g_le[mid].seq <= seq) lo = mid + 1;
        else hi = mid;
    }
    int n = g_len - lo;
    *out = n > 0 ? malloc((size_t)n * sizeof(LogEnt)) : NULL;
    if (!*out) n = 0;
    for (int i = 0; i < n; i++) {
        (*out)[i] = g_le[lo + i];
        (*out)[i].msg = xstrdup(g_le[lo + i].msg);
    }
    LeaveCriticalSection(&g_logcs);
    return n;
}

void log_free(LogEnt *v, int n)
{
    for (int i = 0; i < n; i++) free(v[i].msg);
    free(v);
}

/* ---------------- Sikkerhed: filnavne fra serveren ---------------- */
/* Returnerer 1 hvis navnet er et sikkert enkelt filnavn.
   forlocal: navnet skal bruges som Windows-filnavn (strengere regler). */
int name_ok(const char *n, int forlocal)
{
    if (!n || !n[0] || !strcmp(n, ".") || !strcmp(n, "..")) return 0;
    for (const unsigned char *p = (const unsigned char *)n; *p; p++) {
        if (*p < 0x20 || *p == 0x7F || *p == '/') return 0;
        if (forlocal && strchr("\\:*?\"<>|", *p)) return 0;
    }
    if (!forlocal) return 1;
    size_t l = strlen(n);
    if (n[l - 1] == '.' || n[l - 1] == ' ') return 0;          /* Windows fjerner dem stille */
    static const char *res[] = {"CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6",
                                "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6",
                                "LPT7", "LPT8", "LPT9", "CONIN$", "CONOUT$"};
    char base[16];
    size_t bl = strcspn(n, ".");
    if (bl < sizeof base) {
        memcpy(base, n, bl);
        base[bl] = 0;
        while (bl && base[bl - 1] == ' ') base[--bl] = 0;
        for (size_t i = 0; i < sizeof res / sizeof res[0]; i++) if (!_stricmp(base, res[i])) return 0;
    }
    return 1;
}

/* Fjerner poster en server aldrig må sende (sti-tegn, kontroltegn, . og ..) */
void rlist_sanitize(RList *l)
{
    int o = 0;
    for (int i = 0; i < l->n; i++) {
        if (name_ok(l->v[i].name, 0)) l->v[o++] = l->v[i];
        else {
            applog("ADVARSEL: serveren sendte et ugyldigt filnavn – ignoreret");
            free(l->v[i].name);
        }
    }
    l->n = o;
}

/* Filtyper Windows vil KØRE i stedet for at vise */
int is_risky_ext(const char *name)
{
    static const char *ext[] = {"exe", "com", "bat", "cmd", "ps1", "psm1", "psd1", "vbs", "vbe", "js", "jse",
                                "wsf", "wsh", "hta", "msi", "msp", "mst", "scr", "pif", "lnk", "url", "reg",
                                "cpl", "jar", "inf", "scf", "application", "gadget", "msc", "appx", "msix",
                                "appref-ms", "settingcontent-ms", "library-ms", "chm", "dll", "sys", "iso",
                                "img", "vhd", "vhdx", "xll", "xlam", "ppam", "docm", "xlsm", "pptm", "website"};
    const char *d = strrchr(name, '.');
    if (!d) return 0;
    d++;
    for (size_t i = 0; i < sizeof ext / sizeof ext[0]; i++) if (!_stricmp(d, ext[i])) return 1;
    return 0;
}

/* ---------------- Adgangskode i hukommelsen ---------------- */
void pass_protect(Site *s)
{
    if (s->passprot) return;
    /* sizeof(s->pass) = 512 bytes = multiplum af CRYPTPROTECTMEMORY_BLOCK_SIZE */
    if (CryptProtectMemory(s->pass, sizeof s->pass, CRYPTPROTECTMEMORY_SAME_PROCESS)) s->passprot = 1;
}

void pass_plain(const Site *s, char *out8, int n)
{
    wchar_t tmp[256];
    memcpy(tmp, s->pass, sizeof tmp);
    if (s->passprot) CryptUnprotectMemory(tmp, sizeof tmp, CRYPTPROTECTMEMORY_SAME_PROCESS);
    tmp[255] = 0;
    w2ub(tmp, out8, n);
    SecureZeroMemory(tmp, sizeof tmp);
}

/* ---------------- HMAC-SHA256 og hex ---------------- */
int hmac_sha256(const void *key, int klen, const void *data, size_t dlen, unsigned char out[32])
{
    BCRYPT_ALG_HANDLE a;
    BCRYPT_HASH_HANDLE h;
    if (BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG)) return -1;
    if (BCryptCreateHash(a, &h, NULL, 0, (PUCHAR)key, (ULONG)klen, 0)) { BCryptCloseAlgorithmProvider(a, 0); return -1; }
    BCryptHashData(h, (PUCHAR)data, (ULONG)dlen, 0);
    BCryptFinishHash(h, out, 32, 0);
    BCryptDestroyHash(h);
    BCryptCloseAlgorithmProvider(a, 0);
    return 0;
}

void hexstr(const unsigned char *in, int n, char *out)
{
    static const char *H = "0123456789abcdef";
    for (int i = 0; i < n; i++) { out[i * 2] = H[in[i] >> 4]; out[i * 2 + 1] = H[in[i] & 15]; }
    out[n * 2] = 0;
}
