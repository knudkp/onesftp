/*
 * OneSFTP - importapp.c : importér forbindelser fra andre programmer
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Total Commander (indbygget FTP + SFTP-plugin), WinSCP, FileZilla, PuTTY, KiTTY,
 * OpenSSH (ssh config), Cyberduck / Mountain Duck og MobaXterm.
 *
 * Alt læses kun – de andre programmers filer ændres aldrig. Filerne behandles som fremmed
 * data: størrelsen er begrænset, navne og værtsnavne kontrolleres, og intet gemmes, før
 * brugeren har set listen og valgt, hvad der skal med. Adgangskoder, som de andre programmer
 * kun har "forklædt" (Total Commander, WinSCP, FileZilla), gemmes i OneSFTP med Windows'
 * beskyttelse (DPAPI) eller master-adgangskoden – altså bedre beskyttet end i kilden.
 */
#define LOG_CAT LC_SETTINGS
#include "ui.h"
#include <shlobj.h>
#include <ctype.h>

#define IMP_MAXFILE (8 * 1024 * 1024)

typedef struct ImpEnt { Site s; int haspass; int checked; } ImpEnt;
typedef struct ImpSet {
    ImpEnt *v;
    int n, cap;
    wchar_t where[600];                  /* hvor der blev læst fra */
    wchar_t note[600];                   /* særlige forhold for dette program */
} ImpSet;

/* ---------------- fælles hjælpere ---------------- */
static void set_free(ImpSet *s)
{
    if (s->v) SecureZeroMemory(s->v, (size_t)s->cap * sizeof(ImpEnt));
    free(s->v);
    memset(s, 0, sizeof *s);
}

/* tilføj en fundet forbindelse (navn og vært kontrolleres) */
static void set_add(ImpSet *set, Site *s)
{
    for (wchar_t *p = s->host; *p; p++)
        if (*p <= L' ' || *p == L'/' || *p == L'\\' || *p == L'"' || *p == L'[' || *p == L']' || *p == 0x7F) { *p = 0; break; }
    if (!s->host[0]) return;
    if (s->proto < 0 || s->proto >= P_COUNT) s->proto = P_SFTP;
    if (s->port < 1 || s->port > 65535) s->port = g_protoPorts[s->proto];
    if (!s->name[0]) wcpy(s->name, s->host, 128);
    for (wchar_t *p = s->name; *p; p++) if (*p < 0x20 || *p == L'[' || *p == L']' || *p == 0x7F) *p = L'-';
    while (s->name[0] == L' ' || s->name[0] == L';') memmove(s->name, s->name + 1, wcslen(s->name) * sizeof(wchar_t));
    if (!s->name[0]) wcpy(s->name, L"Importeret forbindelse", 128);
    if (set->n >= 5000) return;
    if (set->n >= set->cap) {
        int nc = set->cap ? set->cap * 2 : 32;
        ImpEnt *nv = realloc(set->v, (size_t)nc * sizeof(ImpEnt));
        if (!nv) return;
        set->v = nv;
        set->cap = nc;
    }
    ImpEnt *e = &set->v[set->n++];
    e->s = *s;
    e->haspass = s->pass[0] != 0;
    e->checked = 1;
}

static void where_add(ImpSet *set, const wchar_t *path)
{
    size_t l = wcslen(set->where);
    _snwprintf(set->where + l, 600 - l, L"%s%s", l ? L"; " : L"", path);
    set->where[599] = 0;
}

/* læs en tekstfil som UTF-8 (UTF-16 og ANSI/CP1252 konverteres) */
static char *read_text(const wchar_t *path, size_t *outlen)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart > IMP_MAXFILE) { CloseHandle(f); return NULL; }
    DWORD n = (DWORD)sz.QuadPart, got = 0;
    char *b = malloc(n + 4);
    if (!b || !ReadFile(f, b, n, &got, NULL)) { CloseHandle(f); free(b); return NULL; }
    CloseHandle(f);
    memset(b + got, 0, 4);
    char *u = NULL;
    if (got >= 2 && (unsigned char)b[0] == 0xFF && (unsigned char)b[1] == 0xFE) {
        u = w2u((wchar_t *)(b + 2));
    } else {
        const char *s = b;
        int sl = (int)got;
        if (got >= 3 && !memcmp(b, "\xEF\xBB\xBF", 3)) { s += 3; sl -= 3; }
        if (sl == 0 || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, sl, NULL, 0) > 0) u = xstrdup(s);
        else {                                         /* ikke UTF-8: Windows-1252 (som de fleste ældre programmer) */
            int wl = MultiByteToWideChar(1252, 0, s, sl, NULL, 0);
            wchar_t *w = malloc(((size_t)wl + 1) * sizeof(wchar_t));
            if (w) {
                MultiByteToWideChar(1252, 0, s, sl, w, wl);
                w[wl] = 0;
                u = w2u(w);
                free(w);
            }
        }
    }
    SecureZeroMemory(b, got);
    free(b);
    if (u && outlen) *outlen = strlen(u);
    return u;
}

static Ini *read_ini(const wchar_t *path)
{
    size_t n;
    char *t = read_text(path, &n);
    if (!t) return NULL;
    Ini *ini = ini_parse(t, n, 5000, 400);
    SecureZeroMemory(t, n);
    free(t);
    return ini;
}

static int file_exists(const wchar_t *p)
{
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static void folder(int csidl, wchar_t *out)
{
    out[0] = 0;
    if (SHGetFolderPathW(NULL, csidl, NULL, 0, out) != S_OK) out[0] = 0;
}

/* "vært:port" eller "[ipv6]:port" -> vært + port */
static void split_hostport(const wchar_t *in, wchar_t *host, int hcap, int *port)
{
    wchar_t t[300];
    wcpy(t, in, 300);
    const wchar_t *sch = wcsstr(t, L"://");
    wchar_t *h = sch ? (wchar_t *)sch + 3 : t;
    wchar_t *sl = wcschr(h, L'/');
    if (sl) *sl = 0;
    wchar_t *at = wcsrchr(h, L'@');
    if (at) h = at + 1;
    if (h[0] == L'[') {
        wchar_t *e = wcschr(h, L']');
        if (e) {
            *e = 0;
            if (e[1] == L':') *port = _wtoi(e + 2);
            wcpy(host, h + 1, hcap);
            return;
        }
    }
    wchar_t *c = wcsrchr(h, L':');
    if (c && wcschr(h, L':') == c) { *c = 0; *port = _wtoi(c + 1); }
    wcpy(host, h, hcap);
}

/* ---------------- Total Commander ---------------- */
/* Total Commanders FTP-koder er kun forklædt (ikke krypteret): hex-bytes + 4 bytes kontrolsum,
   blandet med en fast pseudotilfældig talrække i fire trin. */
static unsigned g_tcs;
static unsigned tc_rand(unsigned n)
{
    g_tcs = g_tcs * 0x8088405u + 1u;
    return (unsigned)(((unsigned long long)g_tcs * n) >> 32);
}

int tc_decrypt(const char *hex, char *out, int cap)
{
    size_t hl = strlen(hex);
    out[0] = 0;
    if (hl < 10 || hl % 2 || hl > 1024) return -1;
    unsigned char b[512];
    int n = (int)(hl / 2);
    for (int i = 0; i < n; i++) {
        unsigned v;
        if (!isxdigit((unsigned char)hex[2 * i]) || !isxdigit((unsigned char)hex[2 * i + 1])) return -1;
        if (sscanf(hex + 2 * i, "%2x", &v) != 1) return -1;
        b[i] = (unsigned char)v;
    }
    int len = n - 4;
    if (len <= 0 || len >= cap) return -1;
    g_tcs = 849521;
    for (int i = 0; i < len; i++) {
        unsigned r = tc_rand(8);
        b[i] = (unsigned char)(((b[i] << r) | (b[i] >> (8 - r))) & 0xFF);
    }
    g_tcs = 12345;
    for (int i = 0; i < 256; i++) {
        unsigned x = tc_rand((unsigned)len), y = tc_rand((unsigned)len);
        unsigned char c = b[x];
        b[x] = b[y];
        b[y] = c;
    }
    g_tcs = 42340;
    for (int i = 0; i < len; i++) b[i] ^= (unsigned char)tc_rand(256);
    g_tcs = 54321;
    for (int i = 0; i < len; i++) b[i] = (unsigned char)(b[i] - tc_rand(256));
    for (int i = 0; i < len; i++) if (!b[i]) return -1;   /* nul midt i en kode: ikke en gyldig kode */
    memcpy(out, b, (size_t)len);
    out[len] = 0;
    SecureZeroMemory(b, sizeof b);
    return 0;
}

static void tc_regdirs(wchar_t *install, wchar_t *ftpini)
{
    install[0] = ftpini[0] = 0;
    DWORD sz = MAX_PATH * sizeof(wchar_t);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Ghisler\\Total Commander", L"InstallDir", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, install, &sz))
        { sz = MAX_PATH * sizeof(wchar_t); RegGetValueW(HKEY_LOCAL_MACHINE, L"Software\\Ghisler\\Total Commander", L"InstallDir", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, install, &sz); }
    wchar_t raw[MAX_PATH] = L"";
    sz = sizeof raw;
    if (!RegGetValueW(HKEY_CURRENT_USER, L"Software\\Ghisler\\Total Commander", L"FtpIniName", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, NULL, raw, &sz) && raw[0]) {
        wchar_t t[MAX_PATH * 2];
        if (!_wcsnicmp(raw, L"%COMMANDER_PATH%", 16)) _snwprintf(t, MAX_PATH * 2, L"%s%s", install, raw + 16);
        else if (raw[0] == L'.' && install[0]) _snwprintf(t, MAX_PATH * 2, L"%s\\%s", install, raw);
        else wcpy(t, raw, MAX_PATH * 2);
        ExpandEnvironmentStringsW(t, ftpini, MAX_PATH);
    }
}

static void tc_ftp(Ini *ini, ImpSet *set, int *masterpw)
{
    wchar_t **keys;
    int nk = ini_keys(ini, L"connections", &keys);
    for (int i = 0; i < nk; i++) {
        const wchar_t *sec = ini_get(ini, L"connections", keys[i]);
        free(keys[i]);
        const wchar_t *host = sec ? ini_get(ini, sec, L"host") : NULL;
        if (!host || !host[0]) continue;
        Site s;
        site_defaults(&s);
        s.proto = P_FTP;
        if (!_wcsnicmp(host, L"ftps://", 7)) s.proto = P_FTPES;
        else if (!_wcsnicmp(host, L"sftp://", 7)) s.proto = P_SFTP;
        s.port = 0;
        split_hostport(host, s.host, 256, &s.port);
        wcpy(s.name, sec, 128);
        const wchar_t *v = ini_get(ini, sec, L"username");
        if (v) wcpy(s.user, v, 128);
        v = ini_get(ini, sec, L"anonymous");
        if (v && _wtoi(v) == 1 && !s.user[0]) wcpy(s.user, L"anonymous", 128);
        v = ini_get(ini, sec, L"directory");
        if (v) wcpy(s.rdir, v, 512);
        v = ini_get(ini, sec, L"localdir");
        if (v) wcpy(s.ldir, v, MAX_PATH);
        v = ini_get(ini, sec, L"password");
        if (v && v[0]) {
            if (v[0] == L'!') (*masterpw)++;               /* beskyttet af TC's master-adgangskode */
            else {
                char hex[1100], plain[256];
                w2ub(v, hex, sizeof hex);
                if (!tc_decrypt(hex, plain, sizeof plain)) {
                    MultiByteToWideChar(CP_ACP, 0, plain, -1, s.pass, 256);
                    s.savepass = 1;
                }
                SecureZeroMemory(plain, sizeof plain);
            }
        }
        set_add(set, &s);
        SecureZeroMemory(&s, sizeof s);
    }
    free(keys);
}

static void tc_sftpplug(Ini *ini, ImpSet *set)
{
    wchar_t **secs;
    int ns = ini_sections(ini, &secs);
    for (int i = 0; i < ns; i++) {
        const wchar_t *srv = ini_get(ini, secs[i], L"server");
        if (srv && srv[0] && _wcsicmp(secs[i], L"default")) {
            Site s;
            site_defaults(&s);
            s.proto = P_SFTP;
            s.port = 0;
            split_hostport(srv, s.host, 256, &s.port);
            wcpy(s.name, secs[i], 128);
            const wchar_t *v = ini_get(ini, secs[i], L"user");
            if (v) wcpy(s.user, v, 128);
            v = ini_get(ini, secs[i], L"privkeyfile");
            if (v && v[0]) wcpy(s.keyfile, v, MAX_PATH);
            v = ini_get(ini, secs[i], L"useagent");
            if (v && _wtoi(v)) s.useagent = 1;
            set_add(set, &s);
        }
        free(secs[i]);
    }
    free(secs);
}

static int scan_tc(const wchar_t *file, ImpSet *set)
{
    int master = 0;
    if (file) {
        Ini *ini = read_ini(file);
        if (!ini) return -1;
        where_add(set, file);
        tc_ftp(ini, set, &master);
        tc_sftpplug(ini, set);
        ini_free(ini);
    } else {
        wchar_t inst[MAX_PATH], ftpini[MAX_PATH], ad[MAX_PATH], win[MAX_PATH], cand[6][MAX_PATH];
        tc_regdirs(inst, ftpini);
        folder(CSIDL_APPDATA, ad);
        GetWindowsDirectoryW(win, MAX_PATH);
        int nc = 0;
        if (ftpini[0]) wcpy(cand[nc++], ftpini, MAX_PATH);
        _snwprintf(cand[nc++], MAX_PATH, L"%s\\GHISLER\\wcx_ftp.ini", ad);
        if (inst[0]) _snwprintf(cand[nc++], MAX_PATH, L"%s\\wcx_ftp.ini", inst);
        _snwprintf(cand[nc++], MAX_PATH, L"%s\\wcx_ftp.ini", win);
        for (int i = 0; i < nc; i++) {
            if (!file_exists(cand[i])) continue;
            int dup = 0;
            for (int k = 0; k < i; k++) if (!_wcsicmp(cand[k], cand[i])) dup = 1;
            if (dup) continue;
            Ini *ini = read_ini(cand[i]);
            if (!ini) continue;
            where_add(set, cand[i]);
            tc_ftp(ini, set, &master);
            ini_free(ini);
            break;                                     /* TC bruger kun én fil */
        }
        /* SFTP-pluginnet: sftpplug.ini ligger hos wincmd.ini eller i plugin-mappen */
        wchar_t sp[4][MAX_PATH];
        int ns = 0;
        _snwprintf(sp[ns++], MAX_PATH, L"%s\\GHISLER\\sftpplug.ini", ad);
        if (inst[0]) {
            _snwprintf(sp[ns++], MAX_PATH, L"%s\\sftpplug.ini", inst);
            _snwprintf(sp[ns++], MAX_PATH, L"%s\\plugins\\wfx\\sftpplug\\sftpplug.ini", inst);
        }
        for (int i = 0; i < ns; i++) {
            if (!file_exists(sp[i])) continue;
            Ini *ini = read_ini(sp[i]);
            if (!ini) continue;
            where_add(set, sp[i]);
            tc_sftpplug(ini, set);
            ini_free(ini);
            break;
        }
    }
    wcpy(set->note, L"FTP-koder hentes fra wcx_ftp.ini. Koder, der er beskyttet af Total Commanders master-adgangskode, "
                    L"og koder fra SFTP-pluginnet kan ikke læses – skriv dem selv i Site Manager.", 600);
    if (master) {
        size_t l = wcslen(set->note);
        _snwprintf(set->note + l, 600 - l, L" (%d kode(r) er beskyttet af master-adgangskoden.)", master);
    }
    return set->where[0] ? 0 : -1;
}

/* ---------------- WinSCP ---------------- */
static int wscp_next(const char **s)
{
    static const char *H = "0123456789ABCDEF";
    if (!(*s)[0] || !(*s)[1]) return 0;
    const char *a = strchr(H, (*s)[0]), *b = strchr(H, (*s)[1]);
    *s += 2;
    if (!a || !b) return 0;
    return (~(((((int)(a - H)) << 4) + (int)(b - H)) ^ 0xA3)) & 0xFF;
}

static void winscp_decrypt(const char *enc, const char *user, const char *host, char *out, int cap)
{
    const char *s = enc;
    out[0] = 0;
    int flag = wscp_next(&s), len;
    if (flag == 0xFF) { wscp_next(&s); len = wscp_next(&s); }
    else len = flag;
    int skip = wscp_next(&s) * 2;
    for (int i = 0; i < skip && *s; i++) s++;
    int o = 0;
    for (int i = 0; i < len && o < cap - 1; i++) out[o++] = (char)wscp_next(&s);
    out[o] = 0;
    if (flag == 0xFF) {
        char key[512];
        snprintf(key, sizeof key, "%s%s", user, host);
        size_t kl = strlen(key);
        if (!strncmp(out, key, kl)) memmove(out, out + kl, strlen(out + kl) + 1);
        else out[0] = 0;                               /* sandsynligvis WinSCP's master-adgangskode */
    }
}

typedef struct WVal { HKEY k; Ini *ini; const wchar_t *sec; } WVal;

static int wv_str(WVal *w, const wchar_t *name, wchar_t *out, int cap)
{
    out[0] = 0;
    if (w->ini) {
        const wchar_t *v = ini_get(w->ini, w->sec, name);
        if (!v) return 0;
        char *u = w2u(v);                              /* WinSCP.ini: værdier er URL-kodede */
        url_decode(u);
        u2wb(u, out, cap);
        free(u);
        return 1;
    }
    DWORD bl = (DWORD)(cap * sizeof(wchar_t)), type;
    if (RegQueryValueExW(w->k, name, NULL, &type, (BYTE *)out, &bl) || (type != REG_SZ && type != REG_EXPAND_SZ)) { out[0] = 0; return 0; }
    out[cap - 1] = 0;
    return 1;
}

static int wv_int(WVal *w, const wchar_t *name, int def)
{
    if (w->ini) {
        const wchar_t *v = ini_get(w->ini, w->sec, name);
        return v ? _wtoi(v) : def;
    }
    DWORD v, vl = sizeof v, type;
    if (!RegQueryValueExW(w->k, name, NULL, &type, (BYTE *)&v, &vl) && type == REG_DWORD) return (int)v;
    return def;
}

static void winscp_one(WVal *w, const wchar_t *rawname, ImpSet *set, int *s3skip)
{
    Site s;
    site_defaults(&s);
    int fsp = wv_int(w, L"FSProtocol", 2), ftps = wv_int(w, L"Ftps", 0);
    switch (fsp) {
    case 0: s.proto = P_SCP; break;
    case 5: s.proto = ftps == 1 ? P_FTPS : ftps ? P_FTPES : P_FTP; break;
    case 6: s.proto = ftps ? P_DAVS : P_DAV; break;
    case 7: s.proto = P_S3; break;
    default: s.proto = P_SFTP;
    }
    s.port = wv_int(w, L"PortNumber", g_protoPorts[s.proto]);
    wv_str(w, L"HostName", s.host, 256);
    wv_str(w, L"UserName", s.user, 128);
    wv_str(w, L"RemoteDirectory", s.rdir, 512);
    wv_str(w, L"LocalDirectory", s.ldir, MAX_PATH);
    wv_str(w, L"PublicKeyFile", s.keyfile, MAX_PATH);
    if (s.proto == P_S3) wv_str(w, L"S3DefaultRegion", s.region, 64);
    wchar_t pw[1024];
    if (wv_str(w, L"Password", pw, 1024) && pw[0]) {
        char *e = w2u(pw), *u = w2u(s.user), *h = w2u(s.host), plain[256];
        winscp_decrypt(e, u, h, plain, sizeof plain);
        u2wb(plain, s.pass, 256);
        s.savepass = plain[0] != 0;
        SecureZeroMemory(plain, sizeof plain);
        free(e); free(u); free(h);
    }
    SecureZeroMemory(pw, sizeof pw);
    char *nm = w2u(rawname);                           /* sessionsnavn er URL-kodet; mapper adskilt af / */
    url_decode(nm);
    for (char *p = nm; *p; p++) if (*p == '/') *p = '-';
    u2wb(nm, s.name, 128);
    free(nm);
    (void)s3skip;
    set_add(set, &s);
    SecureZeroMemory(&s, sizeof s);
}

static int scan_winscp(const wchar_t *file, ImpSet *set)
{
    if (file) {
        Ini *ini = read_ini(file);
        if (!ini) return -1;
        where_add(set, file);
        wchar_t **secs;
        int ns = ini_sections(ini, &secs);
        for (int i = 0; i < ns; i++) {
            if (!_wcsnicmp(secs[i], L"Sessions\\", 9) && _wcsicmp(secs[i] + 9, L"Default%20Settings")) {
                WVal w = {NULL, ini, secs[i]};
                winscp_one(&w, secs[i] + 9, set, NULL);
            }
            free(secs[i]);
        }
        free(secs);
        ini_free(ini);
    } else {
        HKEY root;
        if (!RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Martin Prikryl\\WinSCP 2\\Sessions", 0, KEY_READ, &root)) {
            where_add(set, L"Windows-registreringsdatabasen (HKCU\\Software\\Martin Prikryl\\WinSCP 2)");
            wchar_t sub[512];
            for (DWORD i = 0; i < 5000; i++) {
                DWORD sl = 512;
                if (RegEnumKeyExW(root, i, sub, &sl, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
                if (!_wcsicmp(sub, L"Default%20Settings")) continue;
                HKEY k;
                if (RegOpenKeyExW(root, sub, 0, KEY_READ, &k)) continue;
                WVal w = {k, NULL, NULL};
                winscp_one(&w, sub, set, NULL);
                RegCloseKey(k);
            }
            RegCloseKey(root);
        }
        wchar_t ad[MAX_PATH], f[MAX_PATH];                 /* WinSCP kan også gemme i WinSCP.ini */
        folder(CSIDL_APPDATA, ad);
        _snwprintf(f, MAX_PATH, L"%s\\WinSCP.ini", ad);
        if (file_exists(f)) return scan_winscp(f, set);
    }
    wcpy(set->note, L"Koder, der er beskyttet af WinSCP's master-adgangskode, kan ikke læses. "
                    L"Bærbar WinSCP: vælg filen WinSCP.ini med \"Vælg fil...\".", 600);
    return set->where[0] ? 0 : -1;
}

/* ---------------- FileZilla ---------------- */
static void xml_unesc(char *s)
{
    char *o = s;
    while (*s) {
        if (*s == '&') {
            if (!strncmp(s, "&amp;", 5)) { *o++ = '&'; s += 5; continue; }
            if (!strncmp(s, "&lt;", 4)) { *o++ = '<'; s += 4; continue; }
            if (!strncmp(s, "&gt;", 4)) { *o++ = '>'; s += 4; continue; }
            if (!strncmp(s, "&quot;", 6)) { *o++ = '"'; s += 6; continue; }
            if (!strncmp(s, "&apos;", 6)) { *o++ = '\''; s += 6; continue; }
        }
        *o++ = *s++;
    }
    *o = 0;
}

/* <tag ...>værdi</tag> inden for [blk, end). attr: kopi af attributterne (eller NULL) */
static int xml_get(const char *blk, const char *end, const char *tag, char *out, int cap, char *attr, int acap)
{
    char open[64], close[64];
    snprintf(open, sizeof open, "<%s", tag);
    snprintf(close, sizeof close, "</%s>", tag);
    out[0] = 0;
    if (attr) attr[0] = 0;
    const char *p = blk;
    size_t ol = strlen(open);
    for (;;) {
        p = strstr(p, open);
        if (!p || p >= end) return 0;
        if (p[ol] == '>' || p[ol] == ' ') break;
        p += ol;
    }
    const char *gt = strchr(p, '>');
    if (!gt || gt > end) return 0;
    if (attr) {
        int al = (int)(gt - p - ol);
        if (al >= acap) al = acap - 1;
        if (al > 0) { memcpy(attr, p + ol, (size_t)al); attr[al] = 0; }
    }
    if (gt[-1] == '/') return 1;                     /* <tag/> */
    const char *c = strstr(gt, close);
    if (!c || c > end) return 0;
    int l = (int)(c - gt - 1);
    if (l >= cap) l = cap - 1;
    if (l < 0) l = 0;
    memcpy(out, gt + 1, (size_t)l);
    out[l] = 0;
    xml_unesc(out);
    return 1;
}

static void fz_parse(const char *x, ImpSet *set, int *crypt)
{
    const char *q = x;
    while ((q = strstr(q, "<Server>")) != NULL) {
        const char *e = strstr(q, "</Server>");
        if (!e) break;
        char host[256], port[16], proto[16], user[128], pass[700], name[256], lt[8], key[MAX_PATH], attr[200];
        xml_get(q, e, "Host", host, sizeof host, NULL, 0);
        xml_get(q, e, "Port", port, sizeof port, NULL, 0);
        xml_get(q, e, "Protocol", proto, sizeof proto, NULL, 0);
        xml_get(q, e, "User", user, sizeof user, NULL, 0);
        xml_get(q, e, "Logontype", lt, sizeof lt, NULL, 0);
        xml_get(q, e, "Keyfile", key, sizeof key, NULL, 0);
        int haspw = xml_get(q, e, "Pass", pass, sizeof pass, attr, sizeof attr);
        if (!xml_get(q, e, "Name", name, sizeof name, NULL, 0)) scpy(name, host, sizeof name);
        Site s;
        site_defaults(&s);
        switch (atoi(proto)) {
        case 1: s.proto = P_SFTP; break;
        case 3: s.proto = P_FTPS; break;
        case 4: s.proto = P_FTPES; break;
        case 6: s.proto = P_FTP; break;
        case 0: default: s.proto = P_FTPES;            /* "brug TLS, hvis muligt": vi kræver TLS */
        }
        int pn = atoi(port);
        s.port = pn >= 1 && pn <= 65535 ? pn : g_protoPorts[s.proto];
        u2wb(host, s.host, 256);
        u2wb(user, s.user, 128);
        if (atoi(lt) == 0 && !user[0]) wcpy(s.user, L"anonymous", 128);
        if (key[0]) u2wb(key, s.keyfile, MAX_PATH);
        if (haspw && pass[0]) {
            if (strstr(attr, "base64")) {
                unsigned char raw[512];
                int l = strspn(pass, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") == strlen(pass)
                            ? b64dec(pass, raw, 511) : -1;  /* kun gyldig base64 – ellers ingen kode frem for en forkert */
                if (l > 0) { raw[l] = 0; u2wb((char *)raw, s.pass, 256); s.savepass = 1; }
                SecureZeroMemory(raw, sizeof raw);
            } else if (strstr(attr, "crypt")) (*crypt)++;   /* FileZilla's master-adgangskode */
            else { u2wb(pass, s.pass, 256); s.savepass = 1; }
        }
        SecureZeroMemory(pass, sizeof pass);
        u2wb(name, s.name, 128);
        set_add(set, &s);
        SecureZeroMemory(&s, sizeof s);
        q = e;
    }
}

static int scan_filezilla(const wchar_t *file, ImpSet *set)
{
    wchar_t f[MAX_PATH], ad[MAX_PATH];
    int crypt = 0;
    if (file) wcpy(f, file, MAX_PATH);
    else {
        folder(CSIDL_APPDATA, ad);
        _snwprintf(f, MAX_PATH, L"%s\\FileZilla\\sitemanager.xml", ad);
    }
    char *x = read_text(f, NULL);
    if (!x) return -1;
    where_add(set, f);
    fz_parse(x, set, &crypt);
    free(x);
    wcpy(set->note, L"Også FileZilla's eksportfiler (Filer → Eksportér) kan vælges med \"Vælg fil...\". "
                    L"\"Brug TLS, hvis muligt\" importeres som FTP med TLS (krævet).", 600);
    if (crypt) {
        size_t l = wcslen(set->note);
        _snwprintf(set->note + l, 600 - l, L" %d kode(r) er beskyttet af FileZilla's master-adgangskode og kan ikke læses.", crypt);
    }
    return 0;
}

/* ---------------- PuTTY og KiTTY ---------------- */
static int scan_putty_key(const wchar_t *regpath, ImpSet *set)
{
    HKEY root;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, regpath, 0, KEY_READ, &root)) return -1;
    wchar_t w[400];
    _snwprintf(w, 400, L"Windows-registreringsdatabasen (HKCU\\%s)", regpath);
    where_add(set, w);
    wchar_t sub[512];
    for (DWORD i = 0; i < 5000; i++) {
        DWORD sl = 512;
        if (RegEnumKeyExW(root, i, sub, &sl, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
        if (!_wcsicmp(sub, L"Default%20Settings")) continue;
        HKEY k;
        if (RegOpenKeyExW(root, sub, 0, KEY_READ, &k)) continue;
        WVal wv = {k, NULL, NULL};
        wchar_t proto[32], hostraw[300], ppk[MAX_PATH];
        wv_str(&wv, L"Protocol", proto, 32);
        wv_str(&wv, L"HostName", hostraw, 300);
        if (!_wcsicmp(proto, L"ssh") && hostraw[0]) {
            Site s;
            site_defaults(&s);
            s.proto = P_SFTP;
            s.port = wv_int(&wv, L"PortNumber", 22);
            wv_str(&wv, L"UserName", s.user, 128);
            wchar_t *at = wcsrchr(hostraw, L'@');
            if (at) {                                   /* "bruger@vært" */
                *at = 0;
                if (!s.user[0]) wcpy(s.user, hostraw, 128);
                wcpy(s.host, at + 1, 256);
            } else wcpy(s.host, hostraw, 256);
            if (wv_str(&wv, L"PublicKeyFile", ppk, MAX_PATH) && ppk[0])
                _snwprintf(s.notes, 512, L"PuTTY-nøgle: %s\r\nKonvertér den med PuTTYgen (Conversions → Export OpenSSH key) "
                                         L"og vælg den nye fil som nøglefil.", ppk);
            char *nm = w2u(sub);
            url_decode(nm);
            u2wb(nm, s.name, 128);
            free(nm);
            set_add(set, &s);
        }
        RegCloseKey(k);
    }
    RegCloseKey(root);
    return 0;
}

static int scan_putty(const wchar_t *file, ImpSet *set)
{
    (void)file;
    int r = scan_putty_key(L"Software\\SimonTatham\\PuTTY\\Sessions", set);
    wcpy(set->note, L"Kun SSH-sessioner importeres – som SFTP. PuTTY gemmer ingen adgangskoder. "
                    L"PuTTY-nøgler (.ppk) skal konverteres til OpenSSH-format med PuTTYgen.", 600);
    return r;
}

static int scan_kitty(const wchar_t *file, ImpSet *set)
{
    (void)file;
    int r = scan_putty_key(L"Software\\9bis.com\\KiTTY\\Sessions", set);
    wcpy(set->note, L"Kun SSH-sessioner fra registreringsdatabasen importeres – som SFTP. "
                    L"Bærbar KiTTY (sessioner i filer) understøttes ikke endnu.", 600);
    return r;
}

/* ---------------- OpenSSH: ~/.ssh/config ---------------- */
static void ssh_config_parse(char *t, ImpSet *set, const wchar_t *prof);
static int scan_openssh(const wchar_t *file, ImpSet *set)
{
    wchar_t f[MAX_PATH], prof[MAX_PATH];
    folder(CSIDL_PROFILE, prof);
    if (file) wcpy(f, file, MAX_PATH);
    else _snwprintf(f, MAX_PATH, L"%s\\.ssh\\config", prof);
    size_t n;
    char *t = read_text(f, &n);
    if (!t) return -1;
    where_add(set, f);
    ssh_config_parse(t, set, prof);
    SecureZeroMemory(t, n);
    free(t);
    wcpy(set->note, L"Hver \"Host\"-blok bliver en SFTP-forbindelse. Mønstre som \"Host *\" springes over. "
                    L"ssh-config indeholder ingen adgangskoder.", 600);
    return 0;
}

/* fortolk ssh_config-tekst (ændrer teksten) */
static void ssh_config_parse(char *t, ImpSet *set, const wchar_t *prof)
{
    enum { MAXA = 16 };
    Site cur[MAXA];
    int nc = 0;
    char *ctx = NULL;
    for (char *line = strtok_r(t, "\r\n", &ctx);; line = strtok_r(NULL, "\r\n", &ctx)) {
        char key[64] = "", val[600] = "";
        if (line) {
            while (*line == ' ' || *line == '\t') line++;
            if (*line == '#' || !*line) continue;
            int kl = 0;
            while (*line && *line != ' ' && *line != '\t' && *line != '=' && kl < 63) key[kl++] = *line++;
            key[kl] = 0;
            while (*line == ' ' || *line == '\t' || *line == '=') line++;
            scpy(val, line, sizeof val);
            size_t vl = strlen(val);
            while (vl && (val[vl - 1] == ' ' || val[vl - 1] == '\t')) val[--vl] = 0;
            if (val[0] == '"' && vl > 1 && val[vl - 1] == '"') { val[vl - 1] = 0; memmove(val, val + 1, vl - 1); }
        }
        if (!line || !_stricmp(key, "Host") || !_stricmp(key, "Match")) {
            for (int i = 0; i < nc; i++) {             /* afslut den forrige blok */
                if (!cur[i].host[0]) wcpy(cur[i].host, cur[i].name, 256);
                set_add(set, &cur[i]);
            }
            nc = 0;
            if (!line) break;
            if (!_stricmp(key, "Host")) {
                char *c2 = NULL;
                for (char *a = strtok_r(val, " \t", &c2); a && nc < MAXA; a = strtok_r(NULL, " \t", &c2)) {
                    if (strpbrk(a, "*?!")) continue;   /* mønstre er ikke forbindelser */
                    site_defaults(&cur[nc]);
                    cur[nc].proto = P_SFTP;
                    cur[nc].port = 22;
                    u2wb(a, cur[nc].name, 128);
                    nc++;
                }
            }
            continue;
        }
        for (int i = 0; i < nc; i++) {
            if (!_stricmp(key, "HostName")) u2wb(val, cur[i].host, 256);
            else if (!_stricmp(key, "User")) u2wb(val, cur[i].user, 128);
            else if (!_stricmp(key, "Port")) cur[i].port = atoi(val);
            else if (!_stricmp(key, "IdentityFile") && !cur[i].keyfile[0]) {
                wchar_t w[MAX_PATH];
                u2wb(val, w, MAX_PATH);
                if (w[0] == L'~') _snwprintf(cur[i].keyfile, MAX_PATH, L"%s%s", prof, w + 1);
                else wcpy(cur[i].keyfile, w, MAX_PATH);
                for (wchar_t *p = cur[i].keyfile; *p; p++) if (*p == L'/') *p = L'\\';
            } else if (!_stricmp(key, "IdentityAgent") || (!_stricmp(key, "ForwardAgent") && !_stricmp(val, "yes"))) cur[i].useagent = 1;
        }
    }
}

/* ---------------- Cyberduck / Mountain Duck (.duck = plist) ---------------- */
static void duck_parse(const char *x, ImpSet *set)
{
    char proto[32] = "", host[256] = "", port[16] = "", user[128] = "", path[512] = "", nick[256] = "", region[64] = "";
    int depth = 0;
    const char *p = x;
    while ((p = strchr(p, '<')) != NULL) {
        if (!strncmp(p, "<dict>", 6)) { depth++; p += 6; continue; }
        if (!strncmp(p, "</dict>", 7)) { depth--; p += 7; continue; }
        if (depth == 1 && !strncmp(p, "<key>", 5)) {
            const char *ke = strstr(p, "</key>");
            if (!ke) break;
            char key[64];
            int kl = (int)(ke - p - 5);
            if (kl < 0 || kl >= 64) { p = ke; continue; }
            memcpy(key, p + 5, (size_t)kl);
            key[kl] = 0;
            const char *v = ke + 6;
            while (*v == ' ' || *v == '\t' || *v == '\r' || *v == '\n') v++;
            if (!strncmp(v, "<string>", 8)) {
                const char *ve = strstr(v, "</string>");
                if (!ve) break;
                char val[600];
                int vl = (int)(ve - v - 8);
                if (vl >= (int)sizeof val) vl = (int)sizeof val - 1;
                memcpy(val, v + 8, (size_t)vl);
                val[vl] = 0;
                xml_unesc(val);
                if (!strcmp(key, "Protocol")) scpy(proto, val, sizeof proto);
                else if (!strcmp(key, "Hostname")) scpy(host, val, sizeof host);
                else if (!strcmp(key, "Port")) scpy(port, val, sizeof port);
                else if (!strcmp(key, "Username")) scpy(user, val, sizeof user);
                else if (!strcmp(key, "Path")) scpy(path, val, sizeof path);
                else if (!strcmp(key, "Nickname")) scpy(nick, val, sizeof nick);
                else if (!strcmp(key, "Region")) scpy(region, val, sizeof region);
                p = ve;
                continue;
            }
            p = ke;
            continue;
        }
        p++;
    }
    static const struct { const char *n; int p; } M[] = {{"sftp", P_SFTP}, {"ftp", P_FTP}, {"ftps", P_FTPES}, {"dav", P_DAV},
                                                         {"davs", P_DAVS}, {"s3", P_S3}, {"azure", P_AZURE}, {"smb", P_SMB}};
    int pr = -1;
    for (size_t i = 0; i < sizeof M / sizeof M[0]; i++) if (!_stricmp(proto, M[i].n)) pr = M[i].p;
    if (pr < 0 || !host[0]) return;
    Site s;
    site_defaults(&s);
    s.proto = pr;
    s.port = port[0] ? atoi(port) : g_protoPorts[pr];
    u2wb(host, s.host, 256);
    u2wb(user, s.user, 128);
    u2wb(path, s.rdir, 512);
    u2wb(region, s.region, 64);
    u2wb(nick[0] ? nick : host, s.name, 128);
    set_add(set, &s);
}

static int scan_duck(const wchar_t *file, ImpSet *set)
{
    if (file) {
        char *x = read_text(file, NULL);
        if (!x) return -1;
        where_add(set, file);
        duck_parse(x, set);
        free(x);
    } else {
        wchar_t ad[MAX_PATH];
        folder(CSIDL_APPDATA, ad);
        static const wchar_t *const dirs[] = {L"Cyberduck\\Bookmarks", L"Mountain Duck\\Bookmarks"};
        for (int d = 0; d < 2; d++) {
            wchar_t pat[MAX_PATH], dir[MAX_PATH];
            _snwprintf(dir, MAX_PATH, L"%s\\%s", ad, dirs[d]);
            _snwprintf(pat, MAX_PATH, L"%s\\*.duck", dir);
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW(pat, &fd);
            if (h == INVALID_HANDLE_VALUE) continue;
            where_add(set, dir);
            int cnt = 0;
            do {
                wchar_t f[MAX_PATH];
                _snwprintf(f, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
                char *x = read_text(f, NULL);
                if (x) { duck_parse(x, set); free(x); }
            } while (++cnt < 5000 && FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    wcpy(set->note, L"Cyberduck gemmer adgangskoder i Windows' legitimationsadministrator, ikke i bogmærkerne – "
                    L"skriv dem selv ved første forbindelse.", 600);
    return set->where[0] ? 0 : -1;
}

/* ---------------- MobaXterm ---------------- */
static void moba_ini(Ini *ini, ImpSet *set)
{
    wchar_t **secs;
    int ns = ini_sections(ini, &secs);
    for (int i = 0; i < ns; i++) {
        if (_wcsnicmp(secs[i], L"Bookmarks", 9)) { free(secs[i]); continue; }
        wchar_t **keys;
        int nk = ini_keys(ini, secs[i], &keys);
        for (int k = 0; k < nk; k++) {
            const wchar_t *v = ini_get(ini, secs[i], keys[k]);
            if (v && v[0] == L'#' && _wcsicmp(keys[k], L"SubRep") && _wcsicmp(keys[k], L"ImgNum")) {
                const wchar_t *p = wcschr(v + 1, L'#');      /* "#ikon#type%vært%port%bruger%..." */
                if (p) {
                    wchar_t buf[2048], *f[20] = {0};
                    wcpy(buf, p + 1, 2048);
                    int nf = 0;
                    wchar_t *c = buf;
                    f[nf++] = c;
                    while (*c && nf < 20) { if (*c == L'%') { *c = 0; f[nf++] = c + 1; } c++; }
                    int type = _wtoi(f[0]);
                    if ((type == 0 || type == 7) && nf > 3 && f[1][0]) {
                        Site s;
                        site_defaults(&s);
                        s.proto = P_SFTP;
                        wcpy(s.host, f[1], 256);
                        s.port = _wtoi(f[2]);
                        if (_wcsicmp(f[3], L"<default>")) wcpy(s.user, f[3], 128);
                        if (type == 7) {
                            if (nf > 6) wcpy(s.rdir, f[6], 512);
                            if (nf > 9 && f[9][0]) {
                                wchar_t kp[MAX_PATH];
                                wcpy(kp, f[9], MAX_PATH);
                                if (!_wcsnicmp(kp, L"_CurrentDrive_:", 15)) { kp[0] = L'C'; memmove(kp + 1, kp + 14, (wcslen(kp + 14) + 1) * sizeof(wchar_t)); }
                                wcpy(s.keyfile, kp, MAX_PATH);
                            }
                            if (nf > 15) wcpy(s.ldir, f[15], MAX_PATH);
                        }
                        wcpy(s.name, keys[k], 128);
                        set_add(set, &s);
                    }
                }
            }
            free(keys[k]);
        }
        free(keys);
        free(secs[i]);
    }
    free(secs);
}

static int scan_moba(const wchar_t *file, ImpSet *set)
{
    if (file) {
        Ini *ini = read_ini(file);
        if (!ini) return -1;
        where_add(set, file);
        moba_ini(ini, set);
        ini_free(ini);
    } else {
        wchar_t ad[MAX_PATH], docs[MAX_PATH], c[2][MAX_PATH];
        folder(CSIDL_APPDATA, ad);
        folder(CSIDL_PERSONAL, docs);
        _snwprintf(c[0], MAX_PATH, L"%s\\MobaXterm\\MobaXterm.ini", ad);
        _snwprintf(c[1], MAX_PATH, L"%s\\MobaXterm\\MobaXterm.ini", docs);
        for (int i = 0; i < 2; i++) {
            if (!file_exists(c[i])) continue;
            Ini *ini = read_ini(c[i]);
            if (!ini) continue;
            where_add(set, c[i]);
            moba_ini(ini, set);
            ini_free(ini);
            break;
        }
    }
    wcpy(set->note, L"SSH- og SFTP-sessioner importeres som SFTP. MobaXterm gemmer adgangskoder krypteret i sin egen "
                    L"kodeboks – skriv dem selv. Bærbar MobaXterm: vælg MobaXterm.ini eller en .mxtsessions-fil.", 600);
    return set->where[0] ? 0 : -1;
}

/* ---------------- programlisten ---------------- */
typedef struct Prog {
    const wchar_t *name;
    const wchar_t *filter;               /* NULL: kun registreringsdatabasen */
    int (*scan)(const wchar_t *file, ImpSet *set);
} Prog;

static const Prog PROGS[] = {
    {L"Total Commander", L"Total Commander (wcx_ftp.ini, sftpplug.ini)\0*.ini\0Alle filer\0*.*\0", scan_tc},
    {L"WinSCP", L"WinSCP.ini\0*.ini\0Alle filer\0*.*\0", scan_winscp},
    {L"FileZilla", L"FileZilla (*.xml)\0*.xml\0Alle filer\0*.*\0", scan_filezilla},
    {L"PuTTY", NULL, scan_putty},
    {L"KiTTY", NULL, scan_kitty},
    {L"OpenSSH (ssh config)", L"ssh config\0config;*.conf\0Alle filer\0*.*\0", scan_openssh},
    {L"Cyberduck / Mountain Duck", L"Bogmærker (*.duck)\0*.duck\0Alle filer\0*.*\0", scan_duck},
    {L"MobaXterm", L"MobaXterm (*.ini, *.mxtsessions)\0*.ini;*.mxtsessions\0Alle filer\0*.*\0", scan_moba},
};
#define NPROGS ((int)(sizeof PROGS / sizeof PROGS[0]))

/* selvtest: læs en fil (eller standardstedet, file = NULL) som et bestemt program.
   Returnerer antal fundne (eller -1) og kopierer forbindelsen med navnet find (eller den første). */
int import_scan_file(int prog, const wchar_t *file, const wchar_t *find, Site *out, int *haspass)
{
    if (prog < 0 || prog >= NPROGS) return -1;
    ImpSet set = {0};
    int r = PROGS[prog].scan(file, &set);
    int n = r ? -1 : set.n;
    if (out) site_defaults(out);
    for (int i = 0; i < set.n && out; i++)
        if (!find || !wcscmp(set.v[i].s.name, find)) { *out = set.v[i].s; if (haspass) *haspass = set.v[i].haspass; break; }
    set_free(&set);
    return n;
}

/* gem de valgte; returnerer antal */
static int import_save(ImpSet *set, int withpass, int *npass)
{
    int n = 0;
    *npass = 0;
    for (int i = 0; i < set->n; i++) {
        ImpEnt *e = &set->v[i];
        if (!e->checked) continue;
        Site s = e->s;
        if (!withpass || !s.pass[0]) { SecureZeroMemory(s.pass, sizeof s.pass); s.savepass = 0; }
        else s.savepass = 1;
        site_unique_name(s.name);
        if (!site_save(&s)) { n++; if (s.savepass && !g_set.neverSavePass) (*npass)++; }
        SecureZeroMemory(&s, sizeof s);
    }
    return n;
}

/* ---------------- dialog ---------------- */
typedef struct IA { ImpSet sets[16]; int scanned[16]; int cur; HWND list; } IA;

static void ia_fill_progs(HWND h, IA *a)
{
    HWND lb = GetDlgItem(h, IDC_IA_PROGS);
    int sel = (int)SendMessageW(lb, LB_GETCURSEL, 0, 0);
    SendMessageW(lb, LB_RESETCONTENT, 0, 0);
    for (int i = 0; i < NPROGS; i++) {
        wchar_t t[120];
        if (a->sets[i].n) _snwprintf(t, 120, L"%s  (%d)", PROGS[i].name, a->sets[i].n);
        else _snwprintf(t, 120, TR(L"%s  (ikke fundet)"), PROGS[i].name);
        SendMessageW(lb, LB_ADDSTRING, 0, (LPARAM)t);
    }
    SendMessageW(lb, LB_SETCURSEL, sel >= 0 ? sel : 0, 0);
}

static void ia_status(HWND h, IA *a)
{
    ImpSet *s = &a->sets[a->cur];
    int sel = 0, pw = 0;
    for (int i = 0; i < s->n; i++) if (s->v[i].checked) { sel++; if (s->v[i].haspass) pw++; }
    wchar_t t[200];
    _snwprintf(t, 200, L"%d af %d valgt – %d med gemt adgangskode.", sel, s->n, pw);
    SetDlgItemTextW(h, IDC_IA_STAT, t);
    EnableWindow(GetDlgItem(h, IDOK), sel > 0);
}

static void ia_show(HWND h, IA *a)
{
    ImpSet *s = &a->sets[a->cur];
    ListView_DeleteAllItems(a->list);
    for (int i = 0; i < s->n; i++) {
        LVITEMW it = {LVIF_TEXT | LVIF_PARAM};
        it.iItem = i;
        it.pszText = s->v[i].s.name;
        it.lParam = i;
        int row = ListView_InsertItem(a->list, &it);
        ListView_SetItemText(a->list, row, 1, (LPWSTR)TR(g_protoNames[s->v[i].s.proto]));
        wchar_t hp[300];
        _snwprintf(hp, 300, L"%s:%d", s->v[i].s.host, s->v[i].s.port);
        ListView_SetItemText(a->list, row, 2, hp);
        ListView_SetItemText(a->list, row, 3, s->v[i].s.user);
        ListView_SetItemText(a->list, row, 4, (LPWSTR)(s->v[i].haspass ? TR(L"ja") : L"–"));
        ListView_SetCheckState(a->list, row, s->v[i].checked);
    }
    wchar_t info[1400];
    if (s->where[0]) _snwprintf(info, 1400, L"Læst fra: %s\r\n%s", s->where, s->note);
    else _snwprintf(info, 1400, L"%s blev ikke fundet på denne pc.%s", PROGS[a->cur].name,
                    PROGS[a->cur].filter ? L" Har du filen et andet sted (fx et USB-stik), så tryk \"Vælg fil...\"." : L"");
    SetDlgItemTextW(h, IDC_IA_INFO, info);
    EnableWindow(GetDlgItem(h, IDC_IA_FILE), PROGS[a->cur].filter != NULL);
    ia_status(h, a);
}

static INT_PTR CALLBACK ia_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    IA *a = (IA *)GetPropW(h, L"onesftp.ia");
    switch (m) {
    case WM_INITDIALOG: {
        a = (IA *)l;
        SetPropW(h, L"onesftp.ia", a);
        set_icon(h);
        protect_window(h);
        a->list = GetDlgItem(h, IDC_IA_LIST);
        ListView_SetExtendedListViewStyle(a->list, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        static const wchar_t *const cols[] = {L"Navn", L"Protokol", L"Vært", L"Bruger", L"Kode"};
        static const int cw[] = {140, 130, 150, 85, 40};
        UINT dpi = GetDpiForWindow(h);
        for (int i = 0; i < 5; i++) {
            LVCOLUMNW c = {LVCF_TEXT | LVCF_WIDTH};
            c.pszText = (LPWSTR)cols[i];
            c.cx = MulDiv(cw[i], dpi ? (int)dpi : 96, 96);
            ListView_InsertColumn(a->list, i, &c);
        }
        theme_control(a->list, TC_LIST);
        HCURSOR old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
        int first = -1;
        for (int i = 0; i < NPROGS; i++) {
            PROGS[i].scan(NULL, &a->sets[i]);
            if (first < 0 && a->sets[i].n) first = i;
        }
        SetCursor(old);
        a->cur = first >= 0 ? first : 0;
        ia_fill_progs(h, a);
        SendDlgItemMessageW(h, IDC_IA_PROGS, LB_SETCURSEL, a->cur, 0);
        CheckDlgButton(h, IDC_IA_PASS, g_set.neverSavePass ? BST_UNCHECKED : BST_CHECKED);
        if (g_set.neverSavePass) {
            EnableWindow(GetDlgItem(h, IDC_IA_PASS), FALSE);
            SetDlgItemTextW(h, IDC_IA_PASS, L"Adgangskoder importeres ikke (\"Gem aldrig adgangskoder\" er slået til)");
        }
        ia_show(h, a);
        center_on(h, GetParent(h));
        return TRUE;
    }
    case WM_NOTIFY: {
        NMHDR *nh = (NMHDR *)l;
        if (nh->hwndFrom == a->list && nh->code == LVN_ITEMCHANGED) {
            NMLISTVIEW *lv = (NMLISTVIEW *)l;
            if ((lv->uChanged & LVIF_STATE) && ((lv->uNewState ^ lv->uOldState) & LVIS_STATEIMAGEMASK) && lv->iItem >= 0 &&
                lv->iItem < a->sets[a->cur].n) {
                a->sets[a->cur].v[lv->iItem].checked = ListView_GetCheckState(a->list, lv->iItem) != 0;
                ia_status(h, a);
            }
        }
        break;
    }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_IA_PROGS:
            if (HIWORD(w) == LBN_SELCHANGE) {
                int c = (int)SendDlgItemMessageW(h, IDC_IA_PROGS, LB_GETCURSEL, 0, 0);
                if (c >= 0 && c < NPROGS) { a->cur = c; ia_show(h, a); }
            }
            break;
        case IDC_IA_FILE: {
            const Prog *p = &PROGS[a->cur];
            if (!p->filter) break;
            wchar_t file[MAX_PATH] = L"";
            OPENFILENAMEW of;
            memset(&of, 0, sizeof of);
            of.lStructSize = sizeof of;
            of.hwndOwner = h;
            of.lpstrFilter = p->filter;
            of.lpstrFile = file;
            of.nMaxFile = MAX_PATH;
            of.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
            if (!GetOpenFileNameW(&of)) break;
            ImpSet ns = {0};
            if (p->scan(file, &ns) || !ns.n) {
                set_free(&ns);
                msg_info(h, L"Intet fundet", L"Der blev ikke fundet nogen forbindelser i filen. Er det den rigtige fil til dette program?");
                break;
            }
            set_free(&a->sets[a->cur]);
            a->sets[a->cur] = ns;
            ia_fill_progs(h, a);
            ia_show(h, a);
            break;
        }
        case IDC_IA_ALL: {
            ImpSet *s = &a->sets[a->cur];
            int any = 0;
            for (int i = 0; i < s->n; i++) if (!s->v[i].checked) any = 1;
            for (int i = 0; i < s->n; i++) { s->v[i].checked = any; ListView_SetCheckState(a->list, i, any); }
            ia_status(h, a);
            break;
        }
        case IDOK: {
            int withpass = IsDlgButtonChecked(h, IDC_IA_PASS) == BST_CHECKED;
            if (vault_level() == VL_FULL && !vault_unlocked() && !vault_ask_unlock(h)) break;
            if (withpass && vault_enabled() && !vault_unlocked() && !vault_ask_unlock(h)) {
                msg_info(h, L"Importér", L"Adgangskoder kan kun gemmes, når master-adgangskoden er låst op. Fjern krydset, eller lås op.");
                break;
            }
            int np = 0, n = import_save(&a->sets[a->cur], withpass, &np);
            applog("Importeret fra %ls: %d forbindelse(r), %d med adgangskode", PROGS[a->cur].name, n, np);
            wchar_t t[300];
            _snwprintf(t, 300, L"%d forbindelse(r) fra %s er nu i Site Manager%s.", n, PROGS[a->cur].name,
                       np ? L" – adgangskoderne er gemt med Windows' beskyttelse" : L"");
            msg_info(h, L"Importeret", t);
            if (n) EndDialog(h, 1);
            break;
        }
        case IDCANCEL: EndDialog(h, 0); break;
        }
        return TRUE;
    case WM_DESTROY:
        RemovePropW(h, L"onesftp.ia");
        break;
    }
    return FALSE;
}

/* "Importér fra andre programmer" – 1 = noget blev importeret */
int dlg_import_apps(HWND owner)
{
    IA *a = calloc(1, sizeof *a);
    if (!a) return 0;
    int r = (int)dlgbox(IDD_IMPORTAPP, owner, ia_proc, (LPARAM)a);
    for (int i = 0; i < 16; i++) set_free(&a->sets[i]);
    free(a);
    return r == 1;
}
