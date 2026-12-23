/*
 * OneSFTP - sites.c : gemte forbindelser, indstillinger, kendte værter, import
 * (c) 2026 Knud Kjølhede Petersen
 */
#define LOG_CAT LC_SETTINGS
#include "onesftp.h"
#include <wctype.h>
#include <wincrypt.h>
#include <shlobj.h>

const wchar_t *g_protoNames[P_COUNT] = {
    L"SFTP", L"SCP", L"FTP (ukrypteret)", L"FTP med TLS (eksplicit, FTPES)",
    L"FTPS (implicit TLS, port 990)", L"WebDAV (http)", L"WebDAV (https)",
    L"Amazon S3 / S3-kompatibel", L"Azure Blob Storage", L"Windows-deling (SMB)",
    L"HTTP (kun læsning)", L"HTTPS (kun læsning)", L"TFTP (router/switch)"
};
const wchar_t *g_protoSchemes[P_COUNT] = { L"sftp", L"scp", L"ftp", L"ftpes", L"ftps", L"dav", L"davs",
                                           L"s3", L"azure", L"smb", L"http", L"https", L"tftp" };
const int g_protoPorts[P_COUNT] = { 22, 22, 21, 21, 990, 80, 443, 443, 443, 445, 80, 443, 69 };

Settings g_set;

/* {d} = domænet brugeren skriver i "Domæne"-feltet */
const Provider g_providers[] = {
    { L"one.com – SFTP (anbefalet)", P_SFTP, 22, L"ssh.{d}", L"{d}", L"/www",
      L"Slå 'SSH & SFTP' til i one.com kontrolpanelet (Avanceret → SSH & SFTP). Tjek værtsnavnet dér. Hjemmesiden ligger i /www." },
    { L"one.com – FTP med TLS", P_FTPES, 21, L"ftp.{d}", L"{d}", L"/",
      L"FTP skal være slået til i kontrolpanelet. one.com har max 4 GB pr. fil via FTP (16 GB via SFTP)." },
    { L"Generisk SFTP-server", P_SFTP, 22, L"{d}", L"", L"",
      L"Almindelig SSH/SFTP på port 22." },
    { L"Generisk FTP med TLS", P_FTPES, 21, L"ftp.{d}", L"", L"",
      L"FTP med AUTH TLS på port 21 – virker hos de fleste webhoteller." },
    { L"Generisk FTPS (implicit, 990)", P_FTPS, 990, L"ftp.{d}", L"", L"",
      L"Ældre FTPS-variant, hvor hele forbindelsen er krypteret fra start." },
    { L"Hetzner webhosting (konsoleH)", P_SFTP, 22, L"{d}", L"", L"",
      L"Brug servernavnet fra konsoleH (fx wwwNNN.your-server.de) som vært." },
    { L"IONOS webhosting", P_SFTP, 22, L"{d}", L"", L"",
      L"Brug værtsnavnet fra IONOS (fx accessNNNN.webspace-data.io)." },
    { L"Strato webhosting", P_SFTP, 22, L"{d}", L"", L"",
      L"Brug det personlige servernavn fra Strato-kundelogin (SFTP & SSH)." },
    { L"Nextcloud / ownCloud (WebDAV)", P_DAVS, 443, L"{d}", L"", L"/remote.php/dav/files/BRUGERNAVN/",
      L"Erstat BRUGERNAVN i fjernmappen. Brug gerne en app-adgangskode." },
    { L"Synology NAS (WebDAV https)", P_DAVS, 5006, L"{d}", L"", L"/",
      L"Kræver at WebDAV Server-pakken er installeret og HTTPS slået til." },
    { L"Amazon S3", P_S3, 443, L"s3.{d}.amazonaws.com", L"", L"/",
      L"Skriv regionen (fx eu-north-1) i domænefeltet. Brugernavn = Access Key ID, adgangskode = Secret Access Key.", L"{d}" },
    { L"Cloudflare R2", P_S3, 443, L"{d}.r2.cloudflarestorage.com", L"", L"/",
      L"Skriv dit Cloudflare-konto-ID i domænefeltet. Brug en R2 API-nøgle (Access Key ID / Secret).", L"auto" },
    { L"Backblaze B2 (S3)", P_S3, 443, L"s3.{d}.backblazeb2.com", L"", L"/",
      L"Skriv regionen (fx eu-central-003) i domænefeltet. Brug en Application Key (keyID / applicationKey).", L"{d}" },
    { L"Wasabi", P_S3, 443, L"s3.{d}.wasabisys.com", L"", L"/",
      L"Skriv regionen (fx eu-central-1) i domænefeltet.", L"{d}" },
    { L"DigitalOcean Spaces", P_S3, 443, L"{d}.digitaloceanspaces.com", L"", L"/",
      L"Skriv regionen (fx ams3) i domænefeltet. Brug en Spaces-nøgle.", L"{d}" },
    { L"MinIO / eget S3", P_S3, 9000, L"{d}", L"", L"/",
      L"Skriv værtsnavnet. Skriv http://vært, hvis serveren ikke bruger https.", L"us-east-1" },
    { L"Azure Blob Storage", P_AZURE, 443, L"{d}.blob.core.windows.net", L"{d}", L"/",
      L"Skriv lagerkontoens navn i domænefeltet. Adgangskode = kontonøglen (Access key) fra Azure-portalen." },
    { L"Windows-deling / NAS (SMB)", P_SMB, 445, L"{d}", L"", L"/",
      L"Skriv servernavn eller IP. Brugernavn som DOMÆNE\\bruger eller bruger. Tomt brugernavn = dit Windows-login." },
    { L"Router / switch (TFTP)", P_TFTP, 69, L"{d}", L"", L"/",
      L"TFTP har hverken login eller mappeliste: skriv filnavnet i adresselinjen for at hente en fil." },
};
const int g_nproviders = sizeof g_providers / sizeof g_providers[0];

/* ---------------- Filer ---------------- */
/* Bærbar tilstand: findes mappen "OneSFTP-data" ved siden af OneSFTP.exe, ligger alle data dér
   (fx på et USB-stik) i stedet for i %APPDATA%\OneSFTP. Mappen må ikke være en genvej (reparse point). */
static wchar_t g_dirOverride[MAX_PATH];      /* sat midlertidigt, mens data flyttes */
static int g_portable = -1;                  /* -1 = ikke undersøgt endnu */

void portable_dir(wchar_t *out, int cap)
{
    wchar_t exe[MAX_PATH];
    if (selftest_env(L"ONESFTP_PORTABLE_ROOT", exe, MAX_PATH) && exe[0]) {   /* kun /portabletest */
        _snwprintf(out, cap, L"%s\\OneSFTP-data", exe);
        out[cap - 1] = 0;
        return;
    }
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) { out[0] = 0; return; }
    wchar_t *s = wcsrchr(exe, L'\\');
    if (s) *s = 0;
    _snwprintf(out, cap, L"%s\\OneSFTP-data", exe);
    out[cap - 1] = 0;
}

void appdata_dir(wchar_t *out, int cap)
{
    wchar_t p[MAX_PATH];
    if (!(selftest_env(L"ONESFTP_APPDATA_ROOT", p, MAX_PATH) && p[0]) &&   /* kun /portabletest */
        SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, p) != S_OK)
        GetTempPathW(MAX_PATH, p);
    _snwprintf(out, cap, L"%s\\OneSFTP", p);
    out[cap - 1] = 0;
}

int portable_active(void)
{
    if (g_dirOverride[0]) {
        wchar_t pd[MAX_PATH];
        portable_dir(pd, MAX_PATH);
        return !_wcsicmp(pd, g_dirOverride);
    }
    if (g_portable < 0) {
        wchar_t pd[MAX_PATH], e[8];
        portable_dir(pd, MAX_PATH);
        DWORD a = pd[0] ? GetFileAttributesW(pd) : INVALID_FILE_ATTRIBUTES;
        g_portable = a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) && !(a & FILE_ATTRIBUTE_REPARSE_POINT);
        if (selftest_env(L"ONESFTP_HOME", e, 8)) g_portable = 0;   /* selvtesten */
    }
    return g_portable;
}

/* bruges kun, mens data flyttes (NULL = tilbage til normal opførsel) */
void app_dir_override(const wchar_t *dir)
{
    if (dir) wcpy(g_dirOverride, dir, MAX_PATH);
    else g_dirOverride[0] = 0;
    g_portable = -1;
}

/* datamappe fastsat af organisationen (gruppepolitik/Intune). Første gang: kopiér data fra AppData, hvis mappen er tom */
static int policy_dir(wchar_t *out, int cap)
{
    static int state;                            /* 0 ikke undersøgt, 1 ingen, 2 i brug */
    static wchar_t dir[MAX_PATH];
    if (!state) {
        state = 1;
        wchar_t d[MAX_PATH];
        if (policy_string(L"DataDir", d, MAX_PATH) && wcslen(d) > 3) {
            SHCreateDirectoryExW(NULL, d, NULL);
            DWORD a = GetFileAttributesW(d);
            if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) {
                wcpy(dir, d, MAX_PATH);
                state = 2;
                wchar_t s1[MAX_PATH], s2[MAX_PATH], ad[MAX_PATH];
                _snwprintf(s1, MAX_PATH, L"%s\\settings.ini", dir);
                _snwprintf(s2, MAX_PATH, L"%s\\sites.ini", dir);
                appdata_dir(ad, MAX_PATH);
                if (GetFileAttributesW(s1) == INVALID_FILE_ATTRIBUTES && GetFileAttributesW(s2) == INVALID_FILE_ATTRIBUTES &&
                    _wcsicmp(ad, dir)) {
                    wchar_t pat[MAX_PATH], a1[MAX_PATH], b1[MAX_PATH];
                    _snwprintf(pat, MAX_PATH, L"%s\\*", ad);
                    WIN32_FIND_DATAW fd;
                    HANDLE f = FindFirstFileW(pat, &fd);
                    if (f != INVALID_HANDLE_VALUE) {
                        do {
                            if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
                            _snwprintf(a1, MAX_PATH, L"%s\\%s", ad, fd.cFileName);
                            _snwprintf(b1, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
                            CopyFileW(a1, b1, TRUE);
                        } while (FindNextFileW(f, &fd));
                        FindClose(f);
                    }
                }
            }
        }
    }
    if (state != 2) return 0;
    wcpy(out, dir, cap);
    return 1;
}

/* egen datamappe valgt af brugeren (Indstillinger → System → Datamappe) */
static int user_dir(wchar_t *out, int cap)
{
    wchar_t d[MAX_PATH];
    custom_dir_get(d, MAX_PATH);
    if (!d[0]) return 0;
    DWORD a = GetFileAttributesW(d);
    if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) return 0;   /* fx netværksdrev ikke forbundet */
    wcpy(out, d, cap);
    return 1;
}

int data_mode(void)
{
    wchar_t p[MAX_PATH];
    if (selftest_env(L"ONESFTP_HOME", p, MAX_PATH) && p[0]) return 3;
    if (policy_dir(p, MAX_PATH)) return 3;
    if (portable_active()) return 1;
    if (user_dir(p, MAX_PATH)) return 2;
    return 0;
}

void app_dir(wchar_t *out, int cap)
{
    wchar_t p[MAX_PATH];
    if (g_dirOverride[0]) { wcpy(out, g_dirOverride, cap); return; }
    if (selftest_env(L"ONESFTP_HOME", p, MAX_PATH) && p[0]) {   /* bruges af selvtesten */
        wcpy(out, p, cap);
        CreateDirectoryW(out, NULL);
        return;
    }
    if (policy_dir(out, cap)) return;
    if (portable_active()) { portable_dir(out, cap); return; }
    if (user_dir(out, cap)) return;
    appdata_dir(out, cap);
    CreateDirectoryW(out, NULL);
}

/* opret en tom unicode-ini (UTF-16 med BOM), så WritePrivateProfileStringW gemmer æøå korrekt */
void ini_create_unicode(const wchar_t *path)
{
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return;
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD w;
        WriteFile(h, "\xFF\xFE", 2, &w, NULL);
        CloseHandle(h);
    }
}

static void ini_path(const wchar_t *file, wchar_t *out, int cap)
{
    wchar_t d[MAX_PATH];
    app_dir(d, MAX_PATH);
    _snwprintf(out, cap, L"%s\\%s", d, file);
    out[cap - 1] = 0;
    ini_create_unicode(out);
}

/* ---------------- DPAPI ---------------- */
/* Format i sites.ini:
     *base64   = DPAPI (Windows-bruger)
     #base64   = master-adgangskode (AES-256-GCM) og derefter DPAPI
   Begge kan kun læses af din Windows-bruger; # kræver desuden master-adgangskoden. */
static void enc_pass(const wchar_t *pass, wchar_t *out, int cap)
{
    out[0] = 0;
    if (!pass[0]) return;
    const BYTE *data = (const BYTE *)pass;
    DWORD dn = (DWORD)((wcslen(pass) + 1) * sizeof(wchar_t));
    BYTE *v = NULL, *d = NULL;
    DWORD vn = 0, n = 0;
    wchar_t mark = L'*';
    if (vault_enabled()) {
        if (!vault_unlocked() || vault_encrypt(data, dn, &v, &vn)) return;   /* gem hellere ingenting end svagere */
        data = v;
        dn = vn;
        mark = L'#';
        if (portable_active()) {          /* bærbar: kun master-nøglen, så koden virker på alle pc'er */
            char *b = malloc(vn * 2 + 8);
            b64enc(v, (int)vn, b, 0);
            out[0] = L'!';
            u2wb(b, out + 1, cap - 1);
            free(b);
            SecureZeroMemory(v, vn);
            free(v);
            return;
        }
    }
    if (dpapi_crypt(data, dn, &d, &n, 1) == 0) {
        char *b = malloc(n * 2 + 8);
        b64enc(d, (int)n, b, 0);
        out[0] = mark;
        u2wb(b, out + 1, cap - 1);
        free(b);
        free(d);
    }
    if (v) { SecureZeroMemory(v, vn); free(v); }
}

/* returnerer -1 hvis koden er låst med master-adgangskoden og boksen ikke er åbnet */
static int dec_pass(const wchar_t *enc, wchar_t *out, int cap)
{
    out[0] = 0;
    if (enc[0] != L'*' && enc[0] != L'#' && enc[0] != L'!') { wcpy(out, enc, cap); return 0; }
    if ((enc[0] == L'#' || enc[0] == L'!') && !vault_unlocked()) return -1;
    char *b = w2u(enc + 1);
    int n = (int)strlen(b);
    unsigned char *raw = malloc(n + 4);
    int rl = b64dec(b, raw, n);
    free(b);
    BYTE *d = NULL, *p = NULL;
    DWORD dn = 0, pn = 0;
    int res = -1;
    if (enc[0] == L'!') {                 /* kun master-nøglen (bærbar tilstand) */
        if (rl > 0 && vault_decrypt(raw, (DWORD)rl, &p, &pn) == 0) {
            wcpy(out, (wchar_t *)p, cap);
            SecureZeroMemory(p, pn);
            free(p);
            res = 0;
        }
        free(raw);
        return res;
    }
    if (dpapi_crypt(raw, (DWORD)rl, &d, &dn, 0) == 0) {
        if (enc[0] == L'#') {
            if (vault_decrypt(d, dn, &p, &pn) == 0) {
                wcpy(out, (wchar_t *)p, cap);
                SecureZeroMemory(p, pn);
                free(p);
                res = 0;
            }
        } else {
            wcpy(out, (wchar_t *)d, cap);
            res = 0;
        }
        SecureZeroMemory(d, dn);
        free(d);
    }
    free(raw);
    return res;
}

/* ---------------- sites.ini via det krypterbare lager ---------------- */
static void sites_path(wchar_t *out)
{
    wchar_t d[MAX_PATH];
    app_dir(d, MAX_PATH);
    _snwprintf(out, MAX_PATH, L"%s\\sites.ini", d);
}

Ini *sites_ini_load(int *status)
{
    wchar_t p[MAX_PATH];
    sites_path(p);
    return ini_load(p, status);
}

int sites_ini_save(Ini *ini)
{
    wchar_t p[MAX_PATH];
    sites_path(p);
    int r = ini_save(ini, p, vault_full());
    if (!r) backup_after_change();
    return r;
}

/* Dekryptér alle gemte koder (med nuværende nøgle) – til om-kryptering */
wchar_t **sites_take_passwords(Ini *ini, int *n)
{
    wchar_t **names;
    *n = ini_sections(ini, &names);
    wchar_t **pw = calloc(*n + 1, sizeof(wchar_t *));
    for (int i = 0; i < *n; i++) {
        const wchar_t *v = ini_get(ini, names[i], L"Pass");
        if (v && v[0]) {
            pw[i] = calloc(256, sizeof(wchar_t));
            if (dec_pass(v, pw[i], 256)) { free(pw[i]); pw[i] = NULL; }
        }
        free(names[i]);
    }
    free(names);
    return pw;
}

void sites_put_passwords(Ini *ini, wchar_t **pw, int n)
{
    wchar_t **names, tmp[2048];
    int m = ini_sections(ini, &names);
    for (int i = 0; i < m && i < n; i++) {
        if (pw[i] && pw[i][0]) {
            enc_pass(pw[i], tmp, 2048);
            ini_set(ini, names[i], L"Pass", tmp);
        }
        free(names[i]);
    }
    for (int i = n; i < m; i++) free(names[i]);
    free(names);
    SecureZeroMemory(tmp, sizeof tmp);
}

void site_defaults(Site *s)
{
    memset(s, 0, sizeof *s);
    s->proto = P_SFTP;
    s->port = 22;
    s->savepass = 1;
}

static int cmpw(const void *a, const void *b)
{
    return _wcsicmp(*(const wchar_t *const *)a, *(const wchar_t *const *)b);
}

/* antal forbindelser med gemt adgangskode */
int sites_saved_passwords(void)
{
    int st, n = 0;
    Ini *ini = sites_ini_load(&st);
    if (st < 0) { ini_free(ini); return 0; }
    wchar_t **names = NULL;
    int cnt = ini_sections(ini, &names);
    for (int i = 0; i < cnt; i++) {
        const wchar_t *p = ini_get(ini, names[i], L"Pass");
        if (p && p[0]) n++;
        free(names[i]);
    }
    free(names);
    ini_free(ini);
    return n;
}

/* slet alle gemte adgangskoder (bruges når "Gem aldrig adgangskoder" slås til) */
int sites_forget_passwords(void)
{
    int st;
    Ini *ini = sites_ini_load(&st);
    if (st < 0) { ini_free(ini); return -1; }                /* krypteret og låst */
    wchar_t **names = NULL;
    int cnt = ini_sections(ini, &names);
    for (int i = 0; i < cnt; i++) {
        ini_set(ini, names[i], L"Pass", L"");
        ini_set(ini, names[i], L"SavePass", L"0");
        free(names[i]);
    }
    free(names);
    int r = sites_ini_save(ini);
    ini_free(ini);
    applog("Alle gemte adgangskoder er slettet (%d forbindelser)", cnt);
    if (!r) {                                        /* ældre backupper indeholder stadig koderne */
        backup_clear();
        backup_take(1, NULL, 0);
    }
    return r;
}

int sites_list(wchar_t ***names)
{
    Ini *ini = sites_ini_load(NULL);
    int cnt = ini_sections(ini, names);
    ini_free(ini);
    qsort(*names, cnt, sizeof(wchar_t *), cmpw);
    return cnt;
}

int proto_from_scheme(const wchar_t *s)
{
    for (int i = 0; i < P_COUNT; i++) if (!_wcsicmp(s, g_protoSchemes[i])) return i;
    if (!_wcsicmp(s, L"http") || !_wcsicmp(s, L"webdav")) return P_DAV;
    if (!_wcsicmp(s, L"https") || !_wcsicmp(s, L"webdavs")) return P_DAVS;
    if (!_wcsicmp(s, L"ftpse")) return P_FTPES;
    if (!_wcsicmp(s, L"cifs") || !_wcsicmp(s, L"file")) return P_SMB;
    if (!_wcsicmp(s, L"wasb") || !_wcsicmp(s, L"az")) return P_AZURE;
    return -1;
}

static void unesc_nl(wchar_t *s)
{
    wchar_t *o = s;
    while (*s) {
        if (s[0] == L'\\' && s[1] == L'n') { *o++ = L'\r'; *o++ = L'\n'; s += 2; }
        else *o++ = *s++;
    }
    *o = 0;
}

static const wchar_t *gv(Ini *ini, const wchar_t *sec, const wchar_t *k, const wchar_t *def)
{
    const wchar_t *v = ini_get(ini, sec, k);
    return v ? v : def;
}

int site_load(const wchar_t *name, Site *s)
{
    Ini *ini = sites_ini_load(NULL);
    site_defaults(s);
    wcpy(s->name, name, 128);
    int p = proto_from_scheme(gv(ini, name, L"Proto", L"sftp"));
    s->proto = p < 0 ? P_SFTP : p;
    s->port = _wtoi(gv(ini, name, L"Port", L"0"));
    if (!s->port) s->port = g_protoPorts[s->proto];
    wcpy(s->host, gv(ini, name, L"Host", L""), 256);
    wcpy(s->user, gv(ini, name, L"User", L""), 128);
    const wchar_t *pw = gv(ini, name, L"Pass", L"");
    s->passlocked = dec_pass(pw, s->pass, 256) != 0 && (pw[0] == L'#' || pw[0] == L'!');
    s->savepass = _wtoi(gv(ini, name, L"SavePass", L"1"));
    s->useagent = _wtoi(gv(ini, name, L"Agent", L"0"));
    wcpy(s->keyfile, gv(ini, name, L"KeyFile", L""), MAX_PATH);
    wcpy(s->rdir, gv(ini, name, L"RemoteDir", L""), 512);
    wcpy(s->ldir, gv(ini, name, L"LocalDir", L""), MAX_PATH);
    wcpy(s->region, gv(ini, name, L"Region", L""), 64);
    wcpy(s->notes, gv(ini, name, L"Notes", L""), 512);
    unesc_nl(s->notes);
    int found = ini_get(ini, name, L"Host") != NULL;
    ini_free(ini);
    return found && s->host[0] ? 0 : -1;
}

int site_save(const Site *s)
{
    if (!s->name[0]) return -1;
    int st;
    Ini *ini = sites_ini_load(&st);
    if (st < 0) { ini_free(ini); return -1; }              /* krypteret og låst: skriv aldrig over */
    const wchar_t *n = s->name;
    wchar_t tmp[2048];
    ini_set(ini, n, L"Proto", g_protoSchemes[s->proto]);
    _snwprintf(tmp, 32, L"%d", s->port);
    ini_set(ini, n, L"Port", tmp);
    ini_set(ini, n, L"Host", s->host);
    ini_set(ini, n, L"User", s->user);
    wchar_t plain[256];
    memcpy(plain, s->pass, sizeof plain);
    if (s->passprot) CryptUnprotectMemory(plain, sizeof plain, CRYPTPROTECTMEMORY_SAME_PROCESS);
    int savep = s->savepass && !g_set.neverSavePass;        /* "Gem aldrig adgangskoder" vinder altid */
    if (savep) enc_pass(plain, tmp, 2048); else tmp[0] = 0;
    int keep = savep && !plain[0] && s->passlocked;          /* rør ikke en låst kode vi ikke kunne læse */
    SecureZeroMemory(plain, sizeof plain);
    if (!keep) ini_set(ini, n, L"Pass", tmp);
    ini_set(ini, n, L"SavePass", s->savepass ? L"1" : L"0");
    ini_set(ini, n, L"Agent", s->useagent ? L"1" : L"0");
    ini_set(ini, n, L"KeyFile", s->keyfile);
    ini_set(ini, n, L"RemoteDir", s->rdir);
    ini_set(ini, n, L"LocalDir", s->ldir);
    ini_set(ini, n, L"Region", s->region);
    int o = 0;
    for (const wchar_t *p = s->notes; *p && o < 2040; p++) {
        if (*p == L'\r') continue;
        if (*p == L'\n') { tmp[o++] = L'\\'; tmp[o++] = L'n'; }
        else tmp[o++] = *p;
    }
    tmp[o] = 0;
    ini_set(ini, n, L"Notes", tmp);
    int r = sites_ini_save(ini);
    ini_free(ini);
    applogx(LC_SETTINGS, r ? LOG_ERR : LOG_INFO, "%sForbindelse gemt: \"%ls\" (%ls://%ls%s%ls:%d)%s", r ? "FEJL – " : "", s->name,
            g_protoSchemes[s->proto], s->user, s->user[0] ? "@" : "", s->host, s->port,
            savep ? " med gemt adgangskode" : "");
    return r;
}

int site_delete(const wchar_t *name)
{
    int st;
    Ini *ini = sites_ini_load(&st);
    if (st < 0) { ini_free(ini); return -1; }
    ini_delsec(ini, name);
    int r = sites_ini_save(ini);
    ini_free(ini);
    applogx(LC_SETTINGS, r ? LOG_ERR : LOG_INFO, "%sForbindelse slettet: \"%ls\"", r ? "FEJL – " : "", name);
    return r;
}

/* sftp://bruger:kode@vært:port/sti */
int site_from_url(const wchar_t *url, Site *s)
{
    site_defaults(s);
    const wchar_t *p = wcsstr(url, L"://");
    if (!p) return -1;
    wchar_t scheme[24];
    int sl = (int)(p - url);
    if (sl >= 24) return -1;
    wcsncpy(scheme, url, sl);
    scheme[sl] = 0;
    int plainhttp = 0;                            /* s3+http:// og azure+http:// = uden TLS (lokal MinIO/Azurite) */
    wchar_t *plus = wcschr(scheme, L'+');
    if (plus && !_wcsicmp(plus, L"+http")) { *plus = 0; plainhttp = 1; }
    int pr = proto_from_scheme(scheme);
    if (plainhttp && pr != P_S3 && pr != P_AZURE) return -1;
    if (pr < 0) return -1;
    s->proto = pr;
    s->port = g_protoPorts[pr];
    p += 3;
    char *u = w2u(p);
    char *path = strchr(u, '/');
    if (path) { u2wb(path, s->rdir, 512); *path = 0; }
    char *at = strrchr(u, '@');
    char *hostpart = u;
    if (at) {
        *at = 0;
        hostpart = at + 1;
        char *colon = strchr(u, ':');
        if (colon) {
            *colon = 0;
            url_decode(colon + 1);
            u2wb(colon + 1, s->pass, 256);
        }
        url_decode(u);
        u2wb(u, s->user, 128);
    }
    char *pc = NULL;
    if (hostpart[0] == '[') {                     /* IPv6 */
        char *e = strchr(hostpart, ']');
        if (e) { *e = 0; hostpart++; pc = strchr(e + 1, ':'); }
    } else pc = strrchr(hostpart, ':');
    if (pc) { *pc = 0; s->port = atoi(pc + 1); }
    if (plainhttp) {
        wcscpy(s->host, L"http://");
        u2wb(hostpart, s->host + 7, 249);
        if (!pc) s->port = 80;
    } else u2wb(hostpart, s->host, 256);
    free(u);
    if (s->rdir[0]) {
        char *r = w2u(s->rdir);
        url_decode(r);
        u2wb(r, s->rdir, 512);
        free(r);
    }
    _snwprintf(s->name, 128, L"%s@%s", s->user, s->host);
    return s->host[0] ? 0 : -1;
}

/* ---------------- Indstillinger ---------------- */
/* værdi fra brugerens settings.ini – mangler den, bruges de fælles standarder (hvis de må), ellers def */
static int key_present(const wchar_t *sec, const wchar_t *key, const wchar_t *ini)
{
    wchar_t b[4];
    GetPrivateProfileStringW(sec, key, L"\x01", b, 4, ini);
    return !(b[0] == 1 && b[1] == 0);
}

static int gpi(const wchar_t *sec, const wchar_t *key, int def, const wchar_t *ini)
{
    if (key_present(sec, key, ini)) return (int)GetPrivateProfileIntW(sec, key, def, ini);
    int v;
    if (defaults_int(sec, key, def, &v)) return v;
    return def;
}

static DWORD gps(const wchar_t *sec, const wchar_t *key, const wchar_t *def, wchar_t *out, DWORD cap, const wchar_t *ini)
{
    if (key_present(sec, key, ini)) return GetPrivateProfileStringW(sec, key, def, out, cap, ini);
    if (defaults_str(sec, key, out, (int)cap)) return (DWORD)wcslen(out);
    wcpy(out, def, cap);
    return (DWORD)wcslen(out);
}

void settings_load(void)
{
    wchar_t ini[MAX_PATH];
    ini_path(L"settings.ini", ini, MAX_PATH);
    const wchar_t *S = L"Settings";
    /* fælles standarder: stien kan komme fra politik (låst) eller fra brugerens indstillinger */
    if (!policy_string(L"DefaultsFile", g_set.defaultsFile, MAX_PATH))
        GetPrivateProfileStringW(L"System", L"DefaultsFile", L"", g_set.defaultsFile, MAX_PATH, ini);
    defaults_load();
    /* standard-editor: VS Code hvis den er installeret, ellers Notesblok */
    wchar_t defed[MAX_PATH] = L"notepad.exe", la[MAX_PATH];
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", la, MAX_PATH)) {
        wchar_t code[MAX_PATH];
        _snwprintf(code, MAX_PATH, L"%s\\Programs\\Microsoft VS Code\\Code.exe", la);
        if (GetFileAttributesW(code) != INVALID_FILE_ATTRIBUTES) wcpy(defed, code, MAX_PATH);
    }
    gps(S, L"Editor", defed, g_set.editor, MAX_PATH, ini);
    g_set.confirmDelete = gpi(S, L"ConfirmDelete", 1, ini);
    g_set.confirmOverwrite = gpi(S, L"ConfirmOverwrite", 1, ini);
    g_set.showHidden = gpi(S, L"ShowHidden", 1, ini);
    g_set.greenConnect = gpi(S, L"GreenConnect", 1, ini) != 0;
    g_set.redDisconnect = gpi(S, L"RedDisconnect", 1, ini) != 0;
    g_set.keepTime = gpi(S, L"KeepTime", 1, ini);
    g_set.recycle = gpi(S, L"Recycle", 1, ini);
    g_set.sortCol[0] = gpi(S, L"SortL", 0, ini);
    g_set.sortCol[1] = gpi(S, L"SortR", 0, ini);
    g_set.sortDesc[0] = gpi(S, L"SortDescL", 0, ini);
    g_set.sortDesc[1] = gpi(S, L"SortDescR", 0, ini);
    gps(S, L"LastLeft", L"", g_set.lastLocal[0], MAX_PATH, ini);
    gps(S, L"LastRight", L"", g_set.lastLocal[1], MAX_PATH, ini);
    g_set.winX = gpi(S, L"WinX", CW_USEDEFAULT, ini);
    g_set.winY = gpi(S, L"WinY", CW_USEDEFAULT, ini);
    g_set.winW = gpi(S, L"WinW", 0, ini);
    g_set.winH = gpi(S, L"WinH", 0, ini);
    g_set.maximized = gpi(S, L"Max", 0, ini);
    g_set.splitPm = gpi(S, L"Split", 500, ini);
    g_set.theme = gpi(S, L"Theme", 0, ini);
    g_set.themeBase = gpi(S, L"ThemeBase", 0, ini) == 1;
    {
        wchar_t uc[200], *q = uc;
        gps(S, L"UserColors", L"", uc, 200, ini);
        for (int i = 0; i < 16; i++) {                 /* "RRGGBB,-,RRGGBB,..." ; "-" = grundtemaets farve */
            g_set.userCol[i] = 0xFF000000u;
            if (!*q) continue;
            wchar_t *e = q;
            while (*e && *e != L',') e++;
            if (e - q == 6) {
                int ok = 1;
                for (wchar_t *c = q; c < e; c++) if (!iswxdigit(*c)) ok = 0;
                if (ok) {
                    wchar_t hx[7];
                    memcpy(hx, q, 6 * sizeof(wchar_t));
                    hx[6] = 0;
                    unsigned v = (unsigned)wcstoul(hx, NULL, 16);
                    g_set.userCol[i] = RGB((v >> 16) & 255, (v >> 8) & 255, v & 255);
                }
            }
            q = *e ? e + 1 : e;
        }
    }
    g_set.accentMode = gpi(S, L"AccentMode", 0, ini);
    if (g_set.accentMode < 0 || g_set.accentMode > 2) g_set.accentMode = 0;
    g_set.accentCol = (unsigned)gpi(S, L"AccentColor", (int)RGB(0, 120, 212), ini) & 0xFFFFFFu;
    g_set.typeColors = gpi(S, L"TypeColors", 0, ini) != 0;
    for (int i = 0; i < 6; i++) {
        wchar_t k[24];
        _snwprintf(k, 24, L"TypeColor%d", i);
        int v = gpi(S, k, -1, ini);
        g_set.typeCol[i] = v < 0 ? 0xFF000000u : ((unsigned)v & 0xFFFFFFu);
        _snwprintf(k, 24, L"TypeExt%d", i);
        gps(S, k, L"", g_set.typeExt[i], 200, ini);
    }
    for (int i = 0; i < 5; i++) {
        wchar_t k[16];
        _snwprintf(k, 16, L"Sound%d", i);
        g_set.snd[i] = gpi(S, k, 0, ini) != 0;
    }
    g_set.notify = gpi(S, L"Notify", 0, ini) != 0;
    g_set.tabs = gpi(S, L"Tabs", 0, ini) != 0;
    g_set.favorites = gpi(S, L"Favorites", 0, ini) != 0;
    g_set.quickView = gpi(S, L"QuickView", 0, ini) != 0;
    g_set.listZoom = gpi(S, L"ListZoom", 100, ini);
    if (g_set.listZoom < 70 || g_set.listZoom > 200) g_set.listZoom = 100;
    g_set.sndVol = gpi(S, L"SoundVolume", 60, ini);
    if (g_set.sndVol < 10 || g_set.sndVol > 100) g_set.sndVol = 60;
    for (int sd = 0; sd < 2; sd++) {
        wchar_t k[24];
        _snwprintf(k, 24, L"TabCur%d", sd);
        g_set.tabCur[sd] = gpi(S, k, 0, ini);
        for (int i = 0; i < 16; i++) {
            _snwprintf(k, 24, L"Tab%d_%d", sd, i + 1);
            gps(S, k, L"", g_set.tabSave[sd][i], 700, ini);
        }
    }
    for (int i = 0; i < 20; i++) {
        wchar_t k[16];
        _snwprintf(k, 16, L"Fav%d", i + 1);
        gps(S, k, L"", g_set.fav[i], 700, ini);
    }
    /* ikonlinjen: slået fra fra start. Knapperne læses KUN fra brugerens egen settings.ini – aldrig fra den
       fælles standardfil – og kontrolleres igen af ikonlinje.c (tb_parse), før de bruges. */
    g_set.toolbar = gpi(S, L"Toolbar", 0, ini) != 0;
    g_set.tbSize = gpi(S, L"ToolbarSize", 1, ini);
    if (g_set.tbSize < 0 || g_set.tbSize > 2) g_set.tbSize = 1;
    g_set.tbText = gpi(S, L"ToolbarText", 0, ini) != 0;
    g_set.tbColor = gpi(S, L"ToolbarColor", 0, ini) != 0;
    g_set.tbLocked = gpi(S, L"ToolbarLocked", 0, ini) != 0;
    g_set.tbBlockPrograms = gpi(S, L"ToolbarBlockPrograms", 0, ini) != 0;
    g_set.tbInit = GetPrivateProfileIntW(S, L"ToolbarInit", 0, ini) != 0;
    for (int i = 0; i < TB_MAX; i++) {
        wchar_t k[16];
        _snwprintf(k, 16, L"Toolbar%d", i + 1);
        GetPrivateProfileStringW(S, k, L"", g_set.tbItem[i], TB_LINE, ini);
    }
    gps(S, L"Language", L"", g_set.language, 8, ini);
    if (wcscmp(g_set.language, L"da") && wcscmp(g_set.language, L"de") && wcscmp(g_set.language, L"en")) g_set.language[0] = 0;
    g_set.rememberPos = gpi(S, L"RememberPos", 1, ini);
    for (int i = 0; i < 2; i++) {
        wchar_t k[24];
        _snwprintf(k, 24, L"StartMode%d", i);
        g_set.startMode[i] = gpi(S, k, 0, ini);
        _snwprintf(k, 24, L"StartDir%d", i);
        gps(S, k, L"", g_set.startDir[i], MAX_PATH, ini);
        _snwprintf(k, 24, L"Cols%d", i);
        g_set.colmask[i] = gpi(S, k, 0x97, ini);      /* standard: Navn, Størrelse, Type, Ændret, Attributter */
        _snwprintf(k, 24, L"ColOrder%d", i);
        wchar_t ord[64];
        gps(S, k, L"0,1,7,2,4,3,5,6", ord, 64, ini);      /* 7 = Type efter Størrelse; 4 = Attributter efter Ændret */
        int c = 0;
        for (wchar_t *p = ord; *p && c < 8; ) {
            g_set.colorder[i][c++] = _wtoi(p);
            while (*p && *p != L',') p++;
            if (*p) p++;
        }
        g_set.colorder[i][c] = -1;
        int seen = 0, okord = 1;                           /* ugyldig rækkefølge (fx fra en importeret fil): nulstil */
        for (int k = 0; k < c; k++) {
            int v = g_set.colorder[i][k];
            if (v < 0 || v > 7 || (seen & (1 << v))) okord = 0;
            else seen |= 1 << v;
        }
        static const int std[8] = {0, 1, 7, 2, 4, 3, 5, 6};
        if (!okord) { for (int k = 0; k < 8; k++) g_set.colorder[i][k] = std[k]; g_set.colorder[i][8] = -1; }
        else if (!(seen & 0x80)) {
            /* indstillinger fra før 1.9.1 (uden kolonnen Type): sæt Type ind efter Størrelse og vis den */
            int o[9], n = 0;
            for (int k = 0; k < c; k++) {
                o[n++] = g_set.colorder[i][k];
                if (g_set.colorder[i][k] == 1) o[n++] = 7;
            }
            if (n == c) o[n++] = 7;
            for (int k = 0; k < n; k++) g_set.colorder[i][k] = o[k];
            g_set.colorder[i][n] = -1;
            g_set.colmask[i] |= 0x80;
        }
        g_set.colmask[i] = (g_set.colmask[i] & 0xFF) | 1;  /* navnekolonnen kan ikke skjules */
        /* 1.9.1: ny standard (Navn, Størrelse, Type, Ændret, Attributter) for alle, der stadig har den gamle
           standard med alle kolonner. Gøres én gang (ColDefaults=2), så et senere valg af alle kolonner bliver stående. */
        _snwprintf(k, 24, L"ColDefaults%d", i);
        if (gpi(S, k, 0, ini) < 2 && g_set.colmask[i] == 0xFF) {
            g_set.colmask[i] = 0x97;
            for (int q = 0; q < 8; q++) g_set.colorder[i][q] = std[q];
            g_set.colorder[i][8] = -1;
        }
    }
    const wchar_t *Z = L"Security";
    g_set.strongCrypto = gpi(Z, L"StrongCrypto", 1, ini);
    g_set.allowTls13 = gpi(Z, L"AllowTls13", 1, ini);
    g_set.strictHost = gpi(Z, L"StrictHost", 0, ini);
    g_set.warnPlain = gpi(Z, L"WarnPlain", 1, ini);
    g_set.pasvControlIp = gpi(Z, L"PasvControlIp", 1, ini);
    g_set.motw = gpi(Z, L"MarkOfTheWeb", 1, ini);
    g_set.xferLog = gpi(Z, L"TransferLog", 1, ini);
    g_set.logToDisk = gpi(Z, L"LogToDisk", 1, ini) != 0;
    g_set.msDllsOnly = gpi(Z, L"MicrosoftDllsOnly", 1, ini) != 0;
    g_set.extraHardening = gpi(Z, L"ExtraHardening", 1, ini) != 0;
    g_set.idleMin = gpi(Z, L"IdleMinutes", 60, ini);
    g_set.captureProtect = gpi(Z, L"CaptureProtect", 1, ini);
    g_set.clipClear = gpi(Z, L"ClipboardClear", 1, ini);
    g_set.updateCheck = gpi(Z, L"UpdateCheck", 1, ini);
    g_set.lockOnWinLock = gpi(Z, L"LockOnWinLock", 1, ini);
    g_set.winLockMode = gpi(Z, L"WinLockMode", 0, ini);
    g_set.screenLockMin = gpi(Z, L"ScreenLockMinutes", 0, ini);
    g_set.lockAuth = gpi(Z, L"ScreenLockAuth", 0, ini);
    g_set.neverSavePass = gpi(Z, L"NeverSavePass", 0, ini);
    g_set.connPanel = gpi(Z, L"ConnPanel", 0, ini);
    if (g_set.connPanel < 0 || g_set.connPanel > 2) g_set.connPanel = 0;
    g_set.connTimeout = gpi(Z, L"ConnTimeout", 20, ini);
    if (g_set.connTimeout < 5 || g_set.connTimeout > 120) g_set.connTimeout = 20;
    g_set.keepaliveSec = gpi(Z, L"KeepaliveSec", 45, ini);
    if (g_set.keepaliveSec < 0 || g_set.keepaliveSec > 3600) g_set.keepaliveSec = 45;
    if (g_set.keepaliveSec && g_set.keepaliveSec < 10) g_set.keepaliveSec = 10;
    g_set.limitUpKB = gpi(Z, L"LimitUpKB", 0, ini);
    g_set.limitDownKB = gpi(Z, L"LimitDownKB", 0, ini);
    if (g_set.limitUpKB < 0 || g_set.limitUpKB > 1000000) g_set.limitUpKB = 0;
    if (g_set.limitDownKB < 0 || g_set.limitDownKB > 1000000) g_set.limitDownKB = 0;
    g_set.upPermMode = gpi(Z, L"UploadPermMode", 0, ini);
    wchar_t pb[16];
    gps(Z, L"UploadFilePerm", L"644", pb, 16, ini);
    g_set.upFilePerm = (unsigned)wcstoul(pb, NULL, 8) & 07777;
    gps(Z, L"UploadDirPerm", L"755", pb, 16, ini);
    g_set.upDirPerm = (unsigned)wcstoul(pb, NULL, 8) & 07777;
    for (int p = 0; p < 2; p++)
        for (int i = 0; i < 8; i++) {
            wchar_t k[16];
            _snwprintf(k, 16, L"Col%d%d", p, i);
            g_set.colw[p][i] = gpi(S, k, 0, ini);
            if (g_set.colw[p][i] < 0 || g_set.colw[p][i] > 5000) g_set.colw[p][i] = 0;
        }
    /* hold alle tal inden for gyldige grænser (settings.ini kan være importeret eller rettet i hånden) */
    g_set.tls13Only = gpi(Z, L"Tls13Only", 0, ini) != 0;
    g_set.strictRevocation = gpi(Z, L"StrictRevocation", 0, ini) != 0;
    g_set.blockPlain = gpi(Z, L"BlockPlain", 0, ini) != 0;
    g_set.exeDownload = gpi(Z, L"ExeDownload", 1, ini);
    g_set.clearHistory = gpi(Z, L"ClearHistory", 0, ini) != 0;
    g_set.eventLog = gpi(Z, L"EventLog", 0, ini) != 0;
    g_set.autoBackup = gpi(S, L"AutoBackup", 1, ini) != 0;
    g_set.dateFormat = gpi(S, L"DateFormat", 0, ini);
    g_set.sizeUnit = gpi(S, L"SizeUnit", 0, ini);
    g_set.sizeDec = gpi(S, L"SizeDecimals", 1, ini);
#define CLAMP(v, lo, hi, def) do { if ((v) < (lo) || (v) > (hi)) (v) = (def); } while (0)
    CLAMP(g_set.exeDownload, 0, 2, 1);
    CLAMP(g_set.dateFormat, 0, 2, 0);
    CLAMP(g_set.sizeUnit, 0, 4, 0);
    CLAMP(g_set.sizeDec, 0, 2, 1);
    CLAMP(g_set.splitPm, 150, 850, 500);
    CLAMP(g_set.theme, 0, 3, 0);
    CLAMP(g_set.upPermMode, 0, 2, 0);
    CLAMP(g_set.idleMin, 0, 1440, 60);
    CLAMP(g_set.winLockMode, 0, 1, 0);
    CLAMP(g_set.screenLockMin, 0, 1440, 0);
    CLAMP(g_set.lockAuth, 0, 2, 0);
    for (int i = 0; i < 2; i++) {
        CLAMP(g_set.startMode[i], 0, 1, 0);
        CLAMP(g_set.sortCol[i], 0, 7, 0);
        g_set.sortDesc[i] = g_set.sortDesc[i] != 0;
    }
#undef CLAMP
    policy_apply();                                /* gruppepolitik/Intune vinder altid */
    if (g_set.tls13Only) g_set.allowTls13 = 1;
    tls_set_policy(g_set.tls13Only, g_set.strictRevocation);
}

static void wint(const wchar_t *k, int v, const wchar_t *ini)
{
    wchar_t b[32];
    _snwprintf(b, 32, L"%d", v);
    WritePrivateProfileStringW(L"Settings", k, b, ini);
}

void settings_save(void)
{
    wchar_t ini[MAX_PATH];
    ini_path(L"settings.ini", ini, MAX_PATH);
    settings_write(ini, 0);
    backup_after_change();
}

/* skriv indstillingerne til en ini-fil. portable=1: uden det, der kun giver mening på
   denne pc (vinduets placering og størrelse, sidst brugte mapper) – bruges ved eksport.
   Master-adgangskodens data ([Vault]) skrives aldrig herfra. */
void settings_write(const wchar_t *ini, int portable)
{
    ini_create_unicode(ini);
    WritePrivateProfileStringW(L"Settings", L"Editor", g_set.editor, ini);
    wint(L"ConfirmDelete", g_set.confirmDelete, ini);
    wint(L"ConfirmOverwrite", g_set.confirmOverwrite, ini);
    wint(L"ShowHidden", g_set.showHidden, ini);
    wint(L"GreenConnect", g_set.greenConnect, ini);
    wint(L"RedDisconnect", g_set.redDisconnect, ini);
    wint(L"KeepTime", g_set.keepTime, ini);
    wint(L"Recycle", g_set.recycle, ini);
    wint(L"SortL", g_set.sortCol[0], ini);
    wint(L"SortR", g_set.sortCol[1], ini);
    wint(L"SortDescL", g_set.sortDesc[0], ini);
    wint(L"SortDescR", g_set.sortDesc[1], ini);
    wint(L"Split", g_set.splitPm, ini);
    if (!portable) {
        WritePrivateProfileStringW(L"Settings", L"LastLeft", g_set.lastLocal[0], ini);
        WritePrivateProfileStringW(L"Settings", L"LastRight", g_set.lastLocal[1], ini);
        wint(L"WinX", g_set.winX, ini);
        wint(L"WinY", g_set.winY, ini);
        wint(L"WinW", g_set.winW, ini);
        wint(L"WinH", g_set.winH, ini);
        wint(L"Max", g_set.maximized, ini);
    }
    wint(L"Theme", g_set.theme, ini);
    wint(L"ThemeBase", g_set.themeBase, ini);
    {
        wchar_t uc[200] = L"";
        for (int i = 0; i < 15; i++) {
            wchar_t b[12];
            unsigned c = g_set.userCol[i];
            if (c & 0xFF000000u) wcscpy(b, L"-");
            else _snwprintf(b, 12, L"%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
            if (i) wcscat(uc, L",");
            wcscat(uc, b);
        }
        WritePrivateProfileStringW(L"Settings", L"UserColors", uc, ini);
    }
    WritePrivateProfileStringW(L"Settings", L"Language", g_set.language[0] ? g_set.language : NULL, ini);
    wint(L"AccentMode", g_set.accentMode, ini);
    wint(L"AccentColor", (int)g_set.accentCol, ini);
    wint(L"TypeColors", g_set.typeColors, ini);
    for (int i = 0; i < 6; i++) {
        wchar_t k[24];
        _snwprintf(k, 24, L"TypeColor%d", i);
        if (g_set.typeCol[i] & 0xFF000000u) WritePrivateProfileStringW(L"Settings", k, NULL, ini);
        else wint(k, (int)g_set.typeCol[i], ini);
        _snwprintf(k, 24, L"TypeExt%d", i);
        WritePrivateProfileStringW(L"Settings", k, g_set.typeExt[i][0] ? g_set.typeExt[i] : NULL, ini);
    }
    for (int i = 0; i < 5; i++) {
        wchar_t k[16];
        _snwprintf(k, 16, L"Sound%d", i);
        wint(k, g_set.snd[i], ini);
    }
    wint(L"Notify", g_set.notify, ini);
    wint(L"Tabs", g_set.tabs, ini);
    wint(L"Favorites", g_set.favorites, ini);
    wint(L"QuickView", g_set.quickView, ini);
    wint(L"ListZoom", g_set.listZoom, ini);
    wint(L"SoundVolume", g_set.sndVol, ini);
    for (int sd = 0; sd < 2; sd++) {
        wchar_t k[24];
        _snwprintf(k, 24, L"TabCur%d", sd);
        wint(k, g_set.tabCur[sd], ini);
        for (int i = 0; i < 16; i++) {
            _snwprintf(k, 24, L"Tab%d_%d", sd, i + 1);
            WritePrivateProfileStringW(L"Settings", k, g_set.tabSave[sd][i][0] ? g_set.tabSave[sd][i] : NULL, ini);
        }
    }
    for (int i = 0; i < 20; i++) {
        wchar_t k[16];
        _snwprintf(k, 16, L"Fav%d", i + 1);
        WritePrivateProfileStringW(L"Settings", k, g_set.fav[i][0] ? g_set.fav[i] : NULL, ini);
    }
    wint(L"Toolbar", g_set.toolbar, ini);
    wint(L"ToolbarSize", g_set.tbSize, ini);
    wint(L"ToolbarText", g_set.tbText, ini);
    wint(L"ToolbarColor", g_set.tbColor, ini);
    wint(L"ToolbarLocked", g_set.tbLocked, ini);
    wint(L"ToolbarBlockPrograms", g_set.tbBlockPrograms, ini);
    wint(L"ToolbarInit", g_set.tbInit, ini);
    for (int i = 0; i < TB_MAX; i++) {
        wchar_t k[16];
        _snwprintf(k, 16, L"Toolbar%d", i + 1);
        WritePrivateProfileStringW(L"Settings", k, g_set.tbItem[i][0] ? g_set.tbItem[i] : NULL, ini);
    }
    wint(L"RememberPos", g_set.rememberPos, ini);
    for (int i = 0; i < 2; i++) {
        wchar_t k[24], ord[64] = L"";
        _snwprintf(k, 24, L"StartMode%d", i);
        wint(k, g_set.startMode[i], ini);
        _snwprintf(k, 24, L"StartDir%d", i);
        WritePrivateProfileStringW(L"Settings", k, g_set.startDir[i], ini);
        _snwprintf(k, 24, L"Cols%d", i);
        wint(k, g_set.colmask[i], ini);
        _snwprintf(k, 24, L"ColDefaults%d", i);
        wint(k, 2, ini);
        for (int c = 0; c < 8 && g_set.colorder[i][c] >= 0; c++) {
            wchar_t b[8];
            _snwprintf(b, 8, c ? L",%d" : L"%d", g_set.colorder[i][c]);
            wcscat(ord, b);
        }
        _snwprintf(k, 24, L"ColOrder%d", i);
        WritePrivateProfileStringW(L"Settings", k, ord, ini);
    }
    const wchar_t *Z = L"Security";
#define WZ(k, v) do { wchar_t b_[32]; _snwprintf(b_, 32, L"%d", (int)(v)); WritePrivateProfileStringW(Z, k, b_, ini); } while (0)
    WZ(L"StrongCrypto", g_set.strongCrypto);
    WZ(L"AllowTls13", g_set.allowTls13);
    WZ(L"StrictHost", g_set.strictHost);
    WZ(L"WarnPlain", g_set.warnPlain);
    WZ(L"PasvControlIp", g_set.pasvControlIp);
    WZ(L"MarkOfTheWeb", g_set.motw);
    WZ(L"TransferLog", g_set.xferLog);
    WZ(L"LogToDisk", g_set.logToDisk);
    WZ(L"MicrosoftDllsOnly", g_set.msDllsOnly);
    WZ(L"ExtraHardening", g_set.extraHardening);
    WZ(L"IdleMinutes", g_set.idleMin);
    WZ(L"CaptureProtect", g_set.captureProtect);
    WZ(L"ClipboardClear", g_set.clipClear);
    WZ(L"UpdateCheck", g_set.updateCheck);
    WZ(L"LockOnWinLock", g_set.lockOnWinLock);
    WZ(L"WinLockMode", g_set.winLockMode);
    WZ(L"ScreenLockMinutes", g_set.screenLockMin);
    WZ(L"ScreenLockAuth", g_set.lockAuth);
    WZ(L"NeverSavePass", g_set.neverSavePass);
    WZ(L"ConnPanel", g_set.connPanel);
    WZ(L"ConnTimeout", g_set.connTimeout);
    WZ(L"KeepaliveSec", g_set.keepaliveSec);
    WZ(L"LimitUpKB", g_set.limitUpKB);
    WZ(L"LimitDownKB", g_set.limitDownKB);
    WZ(L"UploadPermMode", g_set.upPermMode);
    WZ(L"Tls13Only", g_set.tls13Only);
    WZ(L"StrictRevocation", g_set.strictRevocation);
    WZ(L"BlockPlain", g_set.blockPlain);
    WZ(L"ExeDownload", g_set.exeDownload);
    WZ(L"ClearHistory", g_set.clearHistory);
    WZ(L"EventLog", g_set.eventLog);
#undef WZ
    wint(L"AutoBackup", g_set.autoBackup, ini);
    wint(L"DateFormat", g_set.dateFormat, ini);
    wint(L"SizeUnit", g_set.sizeUnit, ini);
    wint(L"SizeDecimals", g_set.sizeDec, ini);
    if (!portable && !policy_locked(L"DefaultsFile"))
        WritePrivateProfileStringW(L"System", L"DefaultsFile", g_set.defaultsFile[0] ? g_set.defaultsFile : NULL, ini);
    wchar_t pb[16];
    _snwprintf(pb, 16, L"%o", g_set.upFilePerm);
    WritePrivateProfileStringW(Z, L"UploadFilePerm", pb, ini);
    _snwprintf(pb, 16, L"%o", g_set.upDirPerm);
    WritePrivateProfileStringW(Z, L"UploadDirPerm", pb, ini);
    for (int p = 0; p < 2; p++)
        for (int i = 0; i < 8; i++) {
            wchar_t k[16];
            _snwprintf(k, 16, L"Col%d%d", p, i);
            wint(k, g_set.colw[p][i], ini);
        }
}

/* ---------------- Kendte værter / certifikater ---------------- */
static CRITICAL_SECTION *kh_cs(void)
{
    static CRITICAL_SECTION cs;
    static LONG init = 0;
    if (InterlockedCompareExchange(&init, 1, 0) == 0) InitializeCriticalSection(&cs);
    return &cs;
}

static char *kh_read(void)
{
    wchar_t d[MAX_PATH], f[MAX_PATH];
    app_dir(d, MAX_PATH);
    _snwprintf(f, MAX_PATH, L"%s\\known_hosts.txt", d);
    size_t n;
    char *t = sfile_read(f, &n, NULL);
    return t ? t : xstrdup("");
}

int kh_check(const char *hostport, const char *type, const char *fp)
{
    EnterCriticalSection(kh_cs());
    char *t = kh_read();
    int res = 1, other = 0;
    char *ctx = NULL;
    for (char *line = strtok_r(t, "\r\n", &ctx); line; line = strtok_r(NULL, "\r\n", &ctx)) {
        char h[512], ty[64], k[256];
        if (sscanf(line, "%511s %63s %255s", h, ty, k) != 3) continue;
        if (_stricmp(h, hostport)) continue;
        if (strcmp(ty, type)) { if (strcmp(ty, "x509")) other = 1; continue; }
        res = strcmp(k, fp) ? 2 : 0;
        if (!res) break;
    }
    free(t);
    LeaveCriticalSection(kh_cs());
    if (res == 1 && other && strcmp(type, "x509")) res = 3;
    return res;
}

int kh_types(const char *hostport, char *out, int n)
{
    out[0] = 0;
    EnterCriticalSection(kh_cs());
    char *t = kh_read();
    char *ctx = NULL;
    for (char *line = strtok_r(t, "\r\n", &ctx); line; line = strtok_r(NULL, "\r\n", &ctx)) {
        char h[512], ty[64];
        if (sscanf(line, "%511s %63s", h, ty) != 2 || _stricmp(h, hostport) || !strcmp(ty, "x509")) continue;
        size_t o = strlen(out);
        if (n > 0 && o + strlen(ty) + 2 < (size_t)n) sappendf(out, (size_t)n, &o, "%s%s", o ? " " : "", ty);
    }
    free(t);
    LeaveCriticalSection(kh_cs());
    return out[0] != 0;
}

/* alle godkendte servere som tekst (én pr. linje: vært:port type fingeraftryk). free() bagefter */
char *kh_dump(void)
{
    EnterCriticalSection(kh_cs());
    char *t = kh_read();
    LeaveCriticalSection(kh_cs());
    return t;
}

void kh_add(const char *hostport, const char *type, const char *fp)
{
    applogx(LC_SECURITY, LOG_INFO, "Server godkendt og husket: %s (%s %s)", hostport, type, fp);
    wchar_t d[MAX_PATH], f[MAX_PATH];
    app_dir(d, MAX_PATH);
    _snwprintf(f, MAX_PATH, L"%s\\known_hosts.txt", d);
    EnterCriticalSection(kh_cs());
    char *t = kh_read();
    size_t cap = strlen(t) + 1024, o = 0;
    char *out = malloc(cap);
    char *ctx = NULL;
    for (char *line = strtok_r(t, "\r\n", &ctx); line; line = strtok_r(NULL, "\r\n", &ctx)) {
        char h[512], ty[64];
        if (sscanf(line, "%511s %63s", h, ty) == 2 && !_stricmp(h, hostport) && !strcmp(ty, type)) continue;
        sappendf(out, cap, &o, "%s\n", line);
    }
    if (sappendf(out, cap, &o, "%s %s %s\n", hostport, type, fp)) {   /* kan ikke ske, men aldrig en halv linje */
        free(out);
        free(t);
        LeaveCriticalSection(kh_cs());
        return;
    }
    sfile_write(f, out, o, vault_full());
    free(out);
    free(t);
    LeaveCriticalSection(kh_cs());
}

/* ---------------- Import ---------------- */
/* gør et forbindelsesnavn unikt ved at tilføje (2), (3) ... */
int site_unique_name(wchar_t *name)
{
    wchar_t **names;
    int n = sites_list(&names);
    wchar_t base[128];
    wcpy(base, name, 100);
    for (int k = 2; k < 100; k++) {
        int clash = 0;
        for (int i = 0; i < n; i++) if (!_wcsicmp(names[i], name)) clash = 1;
        if (!clash) break;
        _snwprintf(name, 128, L"%s (%d)", base, k);
    }
    for (int i = 0; i < n; i++) free(names[i]);
    free(names);
    return 0;
}

