/*
 * OneSFTP - enterprise.c : central styring (gruppepolitik/Intune), fælles standarder fra netværket,
 *                          revisionslog til Windows' hændelseslog, egen datamappe og automatisk backup
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Rækkefølge for en indstilling (sidste vinder):
 *   1. OneSFTP's indbyggede standard
 *   2. Fælles standarder (fil på netværket) – KUN hvis værdien er mindst lige så sikker som 1.
 *   3. Brugerens egen settings.ini
 *   4. Politik i registreringsdatabasen (HKLM, derefter HKCU \Software\Policies\OneSFTP) – låser feltet.
 * Politikker kan kun skrives af administratorer (HKLM) eller af gruppepolitik/Intune (HKCU\...\Policies),
 * derfor stoler vi på dem. Standardfilen kan alle med adgang til netværksmappen ændre – derfor kan den
 * aldrig slå sikkerhed fra, og adgangskoder hentes aldrig derfra.
 */
#define LOG_CAT LC_SETTINGS
#include "onesftp.h"
#include "resource.h"
#include "lang.h"
#include <shlobj.h>
#include <wctype.h>

int g_skipSaveOnExit;

#define POLKEY L"SOFTWARE\\Policies\\OneSFTP"
#define APPKEY L"Software\\OneSFTP"

/* ================= Politikker ================= */
/* safer: 1 = højere værdi er sikrere (standardfilen må kun hæve den), 0 = neutral, -2 = minutter (lavere er sikrere, 0 = aldrig) */
typedef struct { const wchar_t *key; int *v; int lo, hi, safer, ctl; const wchar_t *name; } PolDef;
static const PolDef POL[] = {
    {L"ConfirmDelete", &g_set.confirmDelete, 0, 1, 1, IDC_S_CONFDEL, L"Bekræft før sletning"},
    {L"ConfirmOverwrite", &g_set.confirmOverwrite, 0, 1, 1, IDC_S_CONFOW, L"Spørg før overskrivning"},
    {L"ShowHidden", &g_set.showHidden, 0, 1, 0, IDC_S_HIDDEN, L"Vis skjulte filer"},
    {L"KeepTime", &g_set.keepTime, 0, 1, 0, IDC_S_KEEPTIME, L"Bevar tidsstempler"},
    {L"Recycle", &g_set.recycle, 0, 1, 1, IDC_S_RECYCLE, L"Slet til papirkurven"},
    {L"Theme", &g_set.theme, 0, 3, 0, IDC_S_THEME, L"Tema"},
    {L"DateFormat", &g_set.dateFormat, 0, 2, 0, IDC_S_DATEFMT, L"Datoformat"},
    {L"SizeUnit", &g_set.sizeUnit, 0, 4, 0, IDC_S_SZUNIT, L"Vis filstørrelser som"},
    {L"SizeDecimals", &g_set.sizeDec, 0, 2, 0, IDC_S_SZDEC, L"Decimaler i filstørrelser"},
    {L"AutoBackup", &g_set.autoBackup, 0, 1, 1, IDC_S_BKAUTO, L"Automatisk backup"},
    {L"StrongCrypto", &g_set.strongCrypto, 0, 1, 1, IDC_S_STRONG, L"Kun stærk kryptografi"},
    {L"AllowTls13", &g_set.allowTls13, 0, 1, 1, IDC_S_TLSVER, L"Tillad TLS 1.3"},
    {L"Tls13Only", &g_set.tls13Only, 0, 1, 1, IDC_S_TLSVER, L"Kun TLS 1.3"},
    {L"StrictRevocation", &g_set.strictRevocation, 0, 1, 1, IDC_S_REVOKE, L"Streng kontrol af tilbagekaldte certifikater"},
    {L"StrictHost", &g_set.strictHost, 0, 1, 1, IDC_S_STRICT, L"Streng værtskontrol"},
    {L"WarnPlain", &g_set.warnPlain, 0, 1, 1, IDC_S_WARNPLAIN, L"Advar før ukrypteret login"},
    {L"BlockPlain", &g_set.blockPlain, 0, 1, 1, IDC_S_BLOCKPLAIN, L"Bloker ukrypterede forbindelser"},
    {L"PasvControlIp", &g_set.pasvControlIp, 0, 1, 1, IDC_S_PASV, L"FTP: data kun til serverens egen IP"},
    {L"MarkOfTheWeb", &g_set.motw, 0, 1, 1, IDC_S_MOTW, L"Marker downloadede filer"},
    {L"ExeDownload", &g_set.exeDownload, 0, 2, 1, IDC_S_EXEDL, L"Hentede programfiler"},
    {L"ClearHistory", &g_set.clearHistory, 0, 1, 1, IDC_S_CLEARHIST, L"Ryd historik ved lukning"},
    {L"TransferLog", &g_set.xferLog, 0, 1, 1, IDC_S_XLOG, L"Overførselslog"},
    {L"LogToDisk", &g_set.logToDisk, 0, 1, 0, IDC_S_LOGDISK, L"Programlog på disken"},
    {L"EventLog", &g_set.eventLog, 0, 1, 1, IDC_S_EVLOG, L"Revisionslog til Windows' hændelseslog"},
    {L"MicrosoftDllsOnly", &g_set.msDllsOnly, 0, 1, 1, IDC_S_MSDLL, L"Kun DLL'er fra Microsoft"},
    {L"ExtraHardening", &g_set.extraHardening, 0, 1, 1, IDC_S_EXTRAHARD, L"Ekstra hærdning"},
    {L"IdleMinutes", &g_set.idleMin, 0, 1440, -2, IDC_S_IDLE, L"Afbryd/lås efter inaktivitet"},
    {L"CaptureProtect", &g_set.captureProtect, 0, 1, 1, IDC_S_CAPTURE, L"Beskyt mod skærmoptagelse"},
    {L"ClipboardClear", &g_set.clipClear, 0, 1, 1, IDC_S_CLIP, L"Ryd udklipsholderen"},
    {L"UpdateCheck", &g_set.updateCheck, 0, 1, 1, IDC_S_UPDATE, L"Søg efter opdateringer"},
    {L"LockOnWinLock", &g_set.lockOnWinLock, 0, 1, 1, IDC_S_LOCKWIN, L"Lås, når Windows låses"},
    {L"WinLockMode", &g_set.winLockMode, 0, 1, 1, IDC_S_LOCKWINMODE, L"Når Windows låses: skærmlås eller afbryd alt"},
    {L"ScreenLockMinutes", &g_set.screenLockMin, 0, 1440, -2, IDC_S_SCRLOCK, L"Skærmlås efter inaktivitet"},
    {L"ScreenLockAuth", &g_set.lockAuth, 0, 2, 0, IDC_S_LOCKAUTH, L"Skærmlås: lås op med"},
    {L"NeverSavePass", &g_set.neverSavePass, 0, 1, 1, IDC_S_NOSAVE, L"Gem aldrig adgangskoder"},
    {L"ConnPanel", &g_set.connPanel, 0, 2, 0, IDC_S_CONNPANEL, L"Panel til nye forbindelser"},
    {L"ConnTimeout", &g_set.connTimeout, 5, 120, 0, IDC_S_TIMEOUT, L"Tidsgrænse for at forbinde"},
    {L"KeepaliveSec", &g_set.keepaliveSec, 0, 3600, 0, IDC_S_KEEPALIVE, L"Livstegn"},
    {L"LimitUpKB", &g_set.limitUpKB, 0, 1000000, 0, IDC_S_LIMUP, L"Maks. upload"},
    {L"LimitDownKB", &g_set.limitDownKB, 0, 1000000, 0, IDC_S_LIMDN, L"Maks. download"},
    {L"UploadPermMode", &g_set.upPermMode, 0, 2, 0, IDC_S_PERMMODE, L"Rettigheder ved upload"},
    {L"Toolbar", &g_set.toolbar, 0, 1, 0, IDC_S_TBON, L"Ikonlinje"},
    {L"ToolbarLocked", &g_set.tbLocked, 0, 1, 1, IDC_S_TBLOCK, L"Lås knapperne på ikonlinjen"},
    {L"ToolbarBlockPrograms", &g_set.tbBlockPrograms, 0, 1, 1, IDC_S_TBBLOCK, L"Start aldrig programfiler fra ikonlinjen"},
};
#define NPOL ((int)(sizeof POL / sizeof POL[0]))
static unsigned char g_locked[NPOL];
/* streng-politikker */
static const struct { const wchar_t *key; int ctl; const wchar_t *name; } SPOL[] = {
    {L"Language", IDC_S_LANG, L"Sprog"},
    {L"Editor", IDC_S_EDITOR, L"Editor til F4"},
    {L"DataDir", IDC_S_DDMODE, L"Datamappe"},
    {L"DefaultsFile", IDC_S_DEFFILE, L"Fælles standarder (fil)"},
};
#define NSPOL ((int)(sizeof SPOL / sizeof SPOL[0]))
static wchar_t g_spol[NSPOL][MAX_PATH];
static int g_spolLoaded;

static int reg_dword(HKEY root, const wchar_t *name, DWORD *out)
{
    DWORD t = 0, n = sizeof *out;
    return RegGetValueW(root, POLKEY, name, RRF_RT_REG_DWORD, &t, out, &n) == ERROR_SUCCESS;
}

static int reg_str(HKEY root, const wchar_t *sub, const wchar_t *name, wchar_t *out, int cap)
{
    DWORD n = (DWORD)(cap * sizeof(wchar_t));
    /* REG_EXPAND_SZ udfoldes automatisk af Windows (fx %USERPROFILE%) */
    if (RegGetValueW(root, sub, name, RRF_RT_REG_SZ, NULL, out, &n) != ERROR_SUCCESS) { out[0] = 0; return 0; }
    out[cap - 1] = 0;
    return out[0] != 0;
}

static void spol_load(void)
{
    if (g_spolLoaded) return;
    g_spolLoaded = 1;
    wchar_t e[8];
    if (selftest_env(L"ONESFTP_NOPOLICY", e, 8)) return;      /* selvtesten */
    for (int i = 0; i < NSPOL; i++)
        if (!reg_str(HKEY_LOCAL_MACHINE, POLKEY, SPOL[i].key, g_spol[i], MAX_PATH))
            reg_str(HKEY_CURRENT_USER, POLKEY, SPOL[i].key, g_spol[i], MAX_PATH);
}

int policy_string(const wchar_t *name, wchar_t *out, int cap)
{
    spol_load();
    for (int i = 0; i < NSPOL; i++)
        if (!wcscmp(SPOL[i].key, name) && g_spol[i][0]) { wcpy(out, g_spol[i], cap); return 1; }
    return 0;
}

/* selvtesten kan lægge politikker ind uden registreringsdatabasen (ONESFTP_TESTPOLICY="Nøgle=værdi;...") */
static int test_policy(const wchar_t *key, DWORD *out)
{
    wchar_t t[512];
    if (!selftest_env(L"ONESFTP_TESTPOLICY", t, 512)) return 0;
    size_t kl = wcslen(key);
    for (wchar_t *p = t; *p; ) {
        if (!wcsncmp(p, key, kl) && p[kl] == L'=') { *out = (DWORD)wcstoul(p + kl + 1, NULL, 10); return 1; }
        while (*p && *p != L';') p++;
        if (*p) p++;
    }
    return 0;
}

void policy_apply(void)
{
    wchar_t e[8];
    int nopol = selftest_env(L"ONESFTP_NOPOLICY", e, 8) != 0;
    int n = 0;
    for (int i = 0; i < NPOL; i++) {
        DWORD v;
        g_locked[i] = 0;
        int have = test_policy(POL[i].key, &v);
        if (!have && !nopol) have = reg_dword(HKEY_LOCAL_MACHINE, POL[i].key, &v) || reg_dword(HKEY_CURRENT_USER, POL[i].key, &v);
        if (!have) continue;
        int iv = (int)v;
        if (iv < POL[i].lo) iv = POL[i].lo;
        if (iv > POL[i].hi) iv = POL[i].hi;
        *POL[i].v = iv;
        g_locked[i] = 1;
        n++;
    }
    spol_load();
    if (g_spol[0][0]) {                                  /* sprog */
        if (!wcscmp(g_spol[0], L"da") || !wcscmp(g_spol[0], L"de") || !wcscmp(g_spol[0], L"en")) wcpy(g_set.language, g_spol[0], 8);
        else if (!_wcsicmp(g_spol[0], L"auto")) g_set.language[0] = 0;
    }
    if (g_spol[1][0]) wcpy(g_set.editor, g_spol[1], MAX_PATH);
    if (g_set.keepaliveSec && g_set.keepaliveSec < 10) g_set.keepaliveSec = 10;
    static int logged;
    if (!logged && (n || g_spol[0][0] || g_spol[1][0] || g_spol[2][0] || g_spol[3][0])) {
        logged = 1;
        applogx(LC_SECURITY, LOG_INFO, "Central styring: %d indstilling(er) er låst af organisationen (gruppepolitik/Intune)",
                n + (g_spol[0][0] != 0) + (g_spol[1][0] != 0) + (g_spol[2][0] != 0) + (g_spol[3][0] != 0));
    }
}

int policy_locked(const wchar_t *key)
{
    for (int i = 0; i < NPOL; i++) if (!wcscmp(POL[i].key, key)) return g_locked[i];
    spol_load();
    for (int i = 0; i < NSPOL; i++) if (!wcscmp(SPOL[i].key, key)) return g_spol[i][0] != 0;
    return 0;
}

int policy_locked_ctl(int ctl)
{
    for (int i = 0; i < NPOL; i++) if (POL[i].ctl == ctl && g_locked[i]) return 1;
    spol_load();
    for (int i = 0; i < NSPOL; i++) if (SPOL[i].ctl == ctl && g_spol[i][0]) return 1;
    return 0;
}

int policy_count(void)
{
    int n = 0;
    for (int i = 0; i < NPOL; i++) n += g_locked[i];
    spol_load();
    for (int i = 0; i < NSPOL; i++) n += g_spol[i][0] != 0;
    return n;
}

int policy_list(wchar_t *out, int cap)
{
    int n = 0;
    out[0] = 0;
    for (int i = 0; i < NPOL + NSPOL; i++) {
        const wchar_t *nm = NULL;
        if (i < NPOL) { if (g_locked[i]) nm = POL[i].name; }
        else if (g_spol[i - NPOL][0]) nm = SPOL[i - NPOL].name;
        if (!nm) continue;
        size_t l = wcslen(out);
        _snwprintf(out + l, (size_t)cap - l, L"%s• %s", n ? L"\r\n" : L"", TR(nm));
        out[cap - 1] = 0;
        n++;
    }
    return n;
}

/* ================= Fælles standarder ================= */
static Ini *g_def;
static int g_defState;                 /* 0 ikke i brug, 1 kan ikke læses, 2 hentet, 3 kopi fra sidst */
static wchar_t g_defWhen[40];
static int g_defLoaded;

int defaults_value_ok(const wchar_t *key, int v, int builtin)
{
    for (int i = 0; i < NPOL; i++) {
        if (wcscmp(POL[i].key, key)) continue;
        if (v < POL[i].lo || v > POL[i].hi) return 0;
        if (POL[i].safer == 1) return v >= builtin;                       /* kun strammere */
        if (POL[i].safer == -2) return v != 0 && (builtin == 0 || v <= builtin);
        return 1;
    }
    return 1;                                                              /* fx kolonner og sortering */
}

typedef struct { wchar_t src[MAX_PATH], cache[MAX_PATH]; volatile LONG refs; int ok; } DefLoad;

static void def_release(DefLoad *d) { if (!InterlockedDecrement(&d->refs)) free(d); }

static DWORD WINAPI def_thread(LPVOID p)
{
    DefLoad *d = p;
    d->ok = CopyFileW(d->src, d->cache, FALSE) != 0;          /* kan tage tid, hvis serveren ikke svarer */
    def_release(d);
    return 0;
}

static Ini *def_parse(const wchar_t *path)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER sz;
    Ini *ini = NULL;
    if (GetFileSizeEx(f, &sz) && sz.QuadPart > 10 && sz.QuadPart < 2 * 1024 * 1024) {
        DWORD n = (DWORD)sz.QuadPart, got = 0;
        char *b = malloc(n + 4);
        if (b && ReadFile(f, b, n, &got, NULL) && got == n) {
            memset(b + n, 0, 4);
            ini = ini_parse(b, n, 2000, 300);
            const wchar_t *fmt = ini ? ini_get(ini, L"OneSFTP", L"Format") : NULL;
            if (!fmt || (_wtoi(fmt) != 1 && _wtoi(fmt) != 2)) { ini_free(ini); ini = NULL; }
        }
        free(b);
    }
    CloseHandle(f);
    return ini;
}

void defaults_load(void)
{
    if (g_defLoaded) return;
    g_defLoaded = 1;
    if (!g_set.defaultsFile[0]) { g_defState = 0; return; }
    DefLoad *d = calloc(1, sizeof *d);
    if (!d) return;
    wcpy(d->src, g_set.defaultsFile, MAX_PATH);
    wchar_t dir[MAX_PATH];
    app_dir(dir, MAX_PATH);
    _snwprintf(d->cache, MAX_PATH, L"%s\\standarder-kopi.ini", dir);
    d->cache[MAX_PATH - 1] = 0;
    wchar_t cache[MAX_PATH];
    wcpy(cache, d->cache, MAX_PATH);
    int fresh = 0;
    d->refs = 2;                                          /* tråden og os – den sidste rydder op */
    HANDLE th = CreateThread(NULL, 0, def_thread, d, 0, NULL);
    if (th) {
        if (WaitForSingleObject(th, 4000) == WAIT_OBJECT_0) fresh = d->ok;   /* ellers: brug kopien fra sidst */
        CloseHandle(th);
        def_release(d);
    } else free(d);
    g_def = def_parse(cache);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    wchar_t when[40] = L"?";
    if (GetFileAttributesExW(cache, GetFileExInfoStandard, &fa)) {
        FILETIME lft;
        SYSTEMTIME st;
        FileTimeToLocalFileTime(&fa.ftLastWriteTime, &lft);
        FileTimeToSystemTime(&lft, &st);
        _snwprintf(when, 40, L"%02d-%02d-%04d %02d:%02d", st.wDay, st.wMonth, st.wYear, st.wHour, st.wMinute);
    }
    wcpy(g_defWhen, when, 40);
    if (!g_def) {
        g_defState = 1;
        applogx(LC_SETTINGS, LOG_WARN, "Fælles standarder: filen kunne ikke læses (%ls)", g_set.defaultsFile);
    } else if (fresh) {
        g_defState = 2;
        applogx(LC_SETTINGS, LOG_INFO, "Fælles standarder hentet fra %ls", g_set.defaultsFile);
    } else {
        g_defState = 3;
        applogx(LC_SETTINGS, LOG_WARN, "Fælles standarder: %ls kunne ikke nås – bruger kopien fra %ls", g_set.defaultsFile, when);
    }
}

void defaults_reset(void)                             /* kun selvtesten */
{
    ini_free(g_def);
    g_def = NULL;
    g_defLoaded = 0;
    g_defState = 0;
}

int defaults_status(wchar_t *out, int cap)
{
    switch (g_defState) {
    case 1: _snwprintf(out, (size_t)cap, TR(L"Filen kunne ikke læses: %s"), g_set.defaultsFile); break;
    case 2: _snwprintf(out, (size_t)cap, TR(L"Hentet fra %s"), g_set.defaultsFile); break;
    case 3: _snwprintf(out, (size_t)cap, TR(L"Netværket kunne ikke nås – bruger kopien fra %s"), g_defWhen); break;
    default: wcpy(out, TR(L"Ikke i brug"), cap);
    }
    out[cap - 1] = 0;
    return g_def != NULL;
}

static const wchar_t *def_get(const wchar_t *sec, const wchar_t *key)
{
    if (!g_def) return NULL;
    const wchar_t *v = ini_get(g_def, sec, key);
    if (!v || !v[0] || wcslen(v) >= MAX_PATH) return NULL;
    return v;
}

int defaults_int(const wchar_t *sec, const wchar_t *key, int builtin, int *out)
{
    const wchar_t *v = def_get(sec, key);
    if (!v) return 0;
    wchar_t *end;
    long l = wcstol(v, &end, 10);
    if (end == v || l < -100000000 || l > 100000000) return 0;
    if (!defaults_value_ok(key, (int)l, builtin)) {
        applogx(LC_SECURITY, LOG_WARN, "Fælles standarder: %ls=%ld er afvist (filen må ikke svække sikkerheden)", key, l);
        return 0;
    }
    *out = (int)l;
    return 1;
}

int defaults_str(const wchar_t *sec, const wchar_t *key, wchar_t *out, int cap)
{
    const wchar_t *v = def_get(sec, key);
    if (!v) return 0;
    if (!wcscmp(key, L"Editor")) return 0;                /* et program at køre: kun fra politik eller brugeren selv */
    if (!_wcsnicmp(key, L"Toolbar", 7) && key[7] >= L'0' && key[7] <= L'9') return 0;   /* ikonlinjens knapper: kun brugerens egne */
    if (!wcscmp(key, L"UploadFilePerm") || !wcscmp(key, L"UploadDirPerm")) {
        unsigned p = (unsigned)wcstoul(v, NULL, 8);
        if (p & 022) return 0;                             /* aldrig skrivbart for gruppe/alle via standardfilen */
    }
    wcpy(out, v, cap);
    return 1;
}

void defaults_sites(void)
{
    if (!g_def) return;
    wchar_t dir[MAX_PATH], cache[MAX_PATH], sum[600];
    app_dir(dir, MAX_PATH);
    _snwprintf(cache, MAX_PATH, L"%s\\standarder-kopi.ini", dir);
    int n = cfg_import_defaults(cache, sum, 600);
    if (n > 0) applogx(LC_SETTINGS, LOG_INFO, "Fælles standarder: %d ny(e) forbindelse(r) tilføjet til Site Manager", n);
}

/* ================= Revisionslog (Windows' hændelseslog) ================= */
static HANDLE g_ev;
static INIT_ONCE g_evOnce = INIT_ONCE_STATIC_INIT;
static BYTE g_sid[SECURITY_MAX_SID_SIZE];
static PSID g_psid;

static BOOL CALLBACK ev_init(PINIT_ONCE o, PVOID p, PVOID *c)
{
    (void)o; (void)p; (void)c;
    g_ev = RegisterEventSourceW(NULL, L"OneSFTP");
    HANDLE tok;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        BYTE buf[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
        DWORD n = 0;
        if (GetTokenInformation(tok, TokenUser, buf, sizeof buf, &n)) {
            PSID s = ((TOKEN_USER *)buf)->User.Sid;
            if (CopySid(sizeof g_sid, g_sid, s)) g_psid = g_sid;
        }
        CloseHandle(tok);
    }
    return TRUE;
}

void evlog_write(int cat, int lvl, const char *msg)
{
    if (!g_set.eventLog) return;
    if (cat == LC_NAV) return;                             /* mappeskift er for mange og for lidt interessante */
    if (cat == LC_PROGRAM && lvl == LOG_INFO) return;
    InitOnceExecuteOnce(&g_evOnce, ev_init, NULL, NULL);
    if (!g_ev) return;
    wchar_t w[2100];
    u2wb(msg, w, 2100);
    const wchar_t *s[1] = {w};
    WORD type = lvl == LOG_ERR ? EVENTLOG_ERROR_TYPE : lvl == LOG_WARN ? EVENTLOG_WARNING_TYPE : EVENTLOG_INFORMATION_TYPE;
    ReportEventW(g_ev, type, 0, (DWORD)(1000 + cat), g_psid, 1, 0, s, NULL);
}

#define EVKEY L"SYSTEM\\CurrentControlSet\\Services\\EventLog\\Application\\OneSFTP"
int evlog_registered(void)
{
    HKEY k;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, EVKEY, 0, KEY_READ, &k) != ERROR_SUCCESS) return 0;
    RegCloseKey(k);
    return 1;
}

/* registrér OneSFTP som kilde, så Hændelsesviser kan vise teksterne (kræver administrator) */
int evlog_register(int on)
{
    if (!on) return RegDeleteKeyW(HKEY_LOCAL_MACHINE, EVKEY) == ERROR_SUCCESS ? 0 : -1;
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) return -1;
    HKEY k;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, EVKEY, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS) return -1;
    DWORD types = EVENTLOG_ERROR_TYPE | EVENTLOG_WARNING_TYPE | EVENTLOG_INFORMATION_TYPE;
    LONG r = RegSetValueExW(k, L"EventMessageFile", 0, REG_EXPAND_SZ, (const BYTE *)exe, (DWORD)((wcslen(exe) + 1) * sizeof(wchar_t)));
    if (r == ERROR_SUCCESS) r = RegSetValueExW(k, L"TypesSupported", 0, REG_DWORD, (const BYTE *)&types, sizeof types);
    RegCloseKey(k);
    return r == ERROR_SUCCESS ? 0 : -1;
}

/* ================= Egen datamappe ================= */
void custom_dir_get(wchar_t *out, int cap)
{
    out[0] = 0;
    reg_str(HKEY_CURRENT_USER, APPKEY, L"DataDir", out, cap);
}

int custom_dir_set(const wchar_t *dir)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APPKEY, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS) return -1;
    LONG r = dir && dir[0] ? RegSetValueExW(k, L"DataDir", 0, REG_SZ, (const BYTE *)dir, (DWORD)((wcslen(dir) + 1) * sizeof(wchar_t)))
                           : RegDeleteValueW(k, L"DataDir");
    RegCloseKey(k);
    return r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND ? 0 : -1;
}

/* ================= Backup ================= */
#define BACKUP_KEEP 10

void backup_dir(wchar_t *out, int cap)
{
    wchar_t d[MAX_PATH];
    app_dir(d, MAX_PATH);
    _snwprintf(out, cap, L"%s\\backup", d);
    out[cap - 1] = 0;
}

static int is_data_file(const WIN32_FIND_DATAW *fd)
{
    if (fd->dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
    const wchar_t *n = fd->cFileName, *e = wcsrchr(n, L'.');
    if (e && (!_wcsicmp(e, L".log") || !_wcsicmp(e, L".tmp") || !_wcsicmp(e, L".txt"))) return 0;
    if (!_wcsicmp(n, L"standarder-kopi.ini")) return 0;
    if (fd->nFileSizeHigh || fd->nFileSizeLow > 8 * 1024 * 1024) return 0;
    return 1;
}

static char *read_file(const wchar_t *p, DWORD *len)
{
    HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER sz;
    char *b = NULL;
    if (GetFileSizeEx(h, &sz) && sz.QuadPart < 8 * 1024 * 1024) {
        DWORD n = (DWORD)sz.QuadPart, got = 0;
        b = malloc(n + 2);
        if (b && ReadFile(h, b, n, &got, NULL) && got == n) { b[n] = b[n + 1] = 0; *len = n; }
        else { free(b); b = NULL; }
    }
    CloseHandle(h);
    return b;
}

/* settings.ini uden det, der ændrer sig hele tiden (vinduets placering, sidste mapper, kolonnebredder) */
static int volatile_line(const wchar_t *l)
{
    static const wchar_t *const K[] = {L"WinX=", L"WinY=", L"WinW=", L"WinH=", L"Max=", L"LastLeft=", L"LastRight=",
                                       L"SortL=", L"SortR=", L"SortDescL=", L"SortDescR=", L"Split="};
    for (size_t i = 0; i < sizeof K / sizeof K[0]; i++) if (!wcsncmp(l, K[i], wcslen(K[i]))) return 1;
    return l[0] == L'C' && l[1] == L'o' && l[2] == L'l' && iswdigit(l[3]);   /* Col00= ... Col16= */
}

static wchar_t *norm_settings(const char *b, DWORD n)
{
    if (n < 2 || (BYTE)b[0] != 0xFF || (BYTE)b[1] != 0xFE) return NULL;
    const wchar_t *w = (const wchar_t *)(b + 2);
    size_t wl = (n - 2) / 2;
    wchar_t *o = malloc((wl + 2) * sizeof(wchar_t));
    if (!o) return NULL;
    size_t on = 0, i = 0;
    while (i < wl) {
        size_t s = i;
        while (i < wl && w[i] != L'\n') i++;
        size_t e = i;
        if (i < wl) i++;
        wchar_t line[64];
        size_t ll = e - s < 63 ? e - s : 63;
        memcpy(line, w + s, ll * sizeof(wchar_t));
        line[ll] = 0;
        if (volatile_line(line)) continue;
        memcpy(o + on, w + s, (e - s) * sizeof(wchar_t));
        on += e - s;
        o[on++] = L'\n';
    }
    o[on] = 0;
    return o;
}

static int same_file(const wchar_t *a, const wchar_t *b, int settings)
{
    DWORD na = 0, nb = 0;
    char *x = read_file(a, &na), *y = read_file(b, &nb);
    int same = 0;
    if (x && y) {
        if (settings) {
            wchar_t *p = norm_settings(x, na), *q = norm_settings(y, nb);
            same = p && q ? !wcscmp(p, q) : (na == nb && !memcmp(x, y, na));
            free(p);
            free(q);
        } else same = na == nb && !memcmp(x, y, na);
    }
    if (x) { SecureZeroMemory(x, na); free(x); }
    if (y) { SecureZeroMemory(y, nb); free(y); }
    return same;
}

static int name_cmp_desc(const void *a, const void *b) { return wcscmp(*(wchar_t *const *)b, *(wchar_t *const *)a); }

int backup_list(wchar_t ***names)
{
    wchar_t bd[MAX_PATH], pat[MAX_PATH];
    backup_dir(bd, MAX_PATH);
    _snwprintf(pat, MAX_PATH, L"%s\\*", bd);
    *names = NULL;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW(pat, &fd);
    if (f == INVALID_HANDLE_VALUE) return 0;
    int n = 0, cap = 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (fd.cFileName[0] < L'0' || fd.cFileName[0] > L'9') continue;    /* kun vores egne (dato-navne) */
        if (n == cap) {
            cap = cap ? cap * 2 : 16;
            wchar_t **nv = realloc(*names, (size_t)cap * sizeof(wchar_t *));
            if (!nv) break;
            *names = nv;
        }
        (*names)[n++] = _wcsdup(fd.cFileName);
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    if (n) qsort(*names, (size_t)n, sizeof(wchar_t *), name_cmp_desc);
    return n;
}

static void list_free(wchar_t **v, int n)
{
    for (int i = 0; i < n; i++) free(v[i]);
    free(v);
}

static void rm_backup(const wchar_t *dir)
{
    wchar_t pat[MAX_PATH], p[MAX_PATH];
    _snwprintf(pat, MAX_PATH, L"%s\\*", dir);
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW(pat, &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            _snwprintf(p, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
            SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL);
            HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
            if (h != INVALID_HANDLE_VALUE) {           /* overskriv før sletning (krypterede koder) */
                static const BYTE zero[4096];
                DWORD left = fd.nFileSizeLow, w;
                while (left) {
                    DWORD n = left > sizeof zero ? (DWORD)sizeof zero : left;
                    if (!WriteFile(h, zero, n, &w, NULL) || !w) break;
                    left -= w;
                }
                FlushFileBuffers(h);
                CloseHandle(h);
            }
            DeleteFileW(p);
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    RemoveDirectoryW(dir);
}

/* har data ændret sig siden den nyeste backup? */
static int changed_since(const wchar_t *data, const wchar_t *last)
{
    wchar_t pat[MAX_PATH], a[MAX_PATH], b[MAX_PATH];
    int files = 0, changed = 0;
    _snwprintf(pat, MAX_PATH, L"%s\\*", data);
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW(pat, &fd);
    if (f == INVALID_HANDLE_VALUE) return 0;
    do {
        if (!is_data_file(&fd)) continue;
        files++;
        _snwprintf(a, MAX_PATH, L"%s\\%s", data, fd.cFileName);
        _snwprintf(b, MAX_PATH, L"%s\\%s", last, fd.cFileName);
        if (!same_file(a, b, !_wcsicmp(fd.cFileName, L"settings.ini"))) changed = 1;
    } while (!changed && FindNextFileW(f, &fd));
    FindClose(f);
    if (!changed) {                                       /* en fil, der er forsvundet, er også en ændring */
        _snwprintf(pat, MAX_PATH, L"%s\\*", last);
        f = FindFirstFileW(pat, &fd);
        if (f != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                _snwprintf(a, MAX_PATH, L"%s\\%s", data, fd.cFileName);
                if (GetFileAttributesW(a) == INVALID_FILE_ATTRIBUTES) changed = 1;
            } while (!changed && FindNextFileW(f, &fd));
            FindClose(f);
        }
    }
    return files && changed;
}

int backup_take(int force, wchar_t *name, int cap)
{
    wchar_t data[MAX_PATH], bd[MAX_PATH], last[MAX_PATH], dst[MAX_PATH];
    app_dir(data, MAX_PATH);
    backup_dir(bd, MAX_PATH);
    if (name && cap) name[0] = 0;
    wchar_t **v;
    int n = backup_list(&v);
    if (n) _snwprintf(last, MAX_PATH, L"%s\\%s", bd, v[0]);
    int ch = n ? changed_since(data, last) : 1;
    if (!force && !ch) { list_free(v, n); return 1; }
    {                                                      /* tomt eller ingen data endnu: ingen backup */
        wchar_t s1[MAX_PATH], s2[MAX_PATH];
        _snwprintf(s1, MAX_PATH, L"%s\\settings.ini", data);
        _snwprintf(s2, MAX_PATH, L"%s\\sites.ini", data);
        if (GetFileAttributesW(s1) == INVALID_FILE_ATTRIBUTES && GetFileAttributesW(s2) == INVALID_FILE_ATTRIBUTES) { list_free(v, n); return 1; }
    }
    mkdir_own(bd);
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t nm[40];
    _snwprintf(nm, 40, L"%04d-%02d-%02d_%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    _snwprintf(dst, MAX_PATH, L"%s\\%s", bd, nm);
    for (int k = 2; GetFileAttributesW(dst) != INVALID_FILE_ATTRIBUTES && k < 50; k++) {
        _snwprintf(nm, 40, L"%04d-%02d-%02d_%02d%02d%02d-%d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, k);
        _snwprintf(dst, MAX_PATH, L"%s\\%s", bd, nm);
    }
    if (!mkdir_own(dst)) { list_free(v, n); return -1; }      /* backupperne kan kun læses af brugeren */
    wchar_t pat[MAX_PATH], a[MAX_PATH], b[MAX_PATH];
    _snwprintf(pat, MAX_PATH, L"%s\\*", data);
    WIN32_FIND_DATAW fd;
    int copied = 0, bad = 0;
    HANDLE f = FindFirstFileW(pat, &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            if (!is_data_file(&fd)) continue;
            _snwprintf(a, MAX_PATH, L"%s\\%s", data, fd.cFileName);
            _snwprintf(b, MAX_PATH, L"%s\\%s", dst, fd.cFileName);
            if (CopyFileW(a, b, FALSE)) copied++;
            else bad++;
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    if (!copied || bad) { rm_backup(dst); list_free(v, n); return -1; }
    if (name && cap) wcpy(name, nm, cap);
    list_free(v, n);
    n = backup_list(&v);                                  /* ryd op: behold de 10 nyeste */
    for (int i = BACKUP_KEEP; i < n; i++) {
        _snwprintf(a, MAX_PATH, L"%s\\%s", bd, v[i]);
        rm_backup(a);
    }
    list_free(v, n);
    applogx(LC_SETTINGS, LOG_INFO, "Backup taget: %ls (%d fil(er))", nm, copied);
    return 0;
}

/* slet alle backupper (fx når gemte koder slettes, eller programmet nulstilles) */
void backup_clear(void)
{
    wchar_t bd[MAX_PATH], d[MAX_PATH];
    backup_dir(bd, MAX_PATH);
    wchar_t **v;
    int n = backup_list(&v);
    for (int i = 0; i < n; i++) {
        _snwprintf(d, MAX_PATH, L"%s\\%s", bd, v[i]);
        rm_backup(d);
    }
    list_free(v, n);
    RemoveDirectoryW(bd);
    if (n) applogx(LC_SECURITY, LOG_INFO, "Alle %d backupper er overskrevet og slettet", n);
}

void backup_after_change(void)
{
    static int busy;
    if (!g_set.autoBackup || busy) return;
    wchar_t e[8];
    if (selftest_env(L"ONESFTP_NOBACKUP", e, 8)) return;
    busy = 1;
    backup_take(0, NULL, 0);
    busy = 0;
}

int backup_restore(const wchar_t *name, char *err, int errn)
{
    err[0] = 0;
    for (const wchar_t *p = name; *p; p++)
        if (!(iswdigit(*p) || *p == L'-' || *p == L'_')) { scpy(err, "Ugyldigt navn på backup.", (size_t)errn); return -1; }
    wchar_t data[MAX_PATH], bd[MAX_PATH], src[MAX_PATH], pat[MAX_PATH], a[MAX_PATH], b[MAX_PATH];
    app_dir(data, MAX_PATH);
    backup_dir(bd, MAX_PATH);
    _snwprintf(src, MAX_PATH, L"%s\\%s", bd, name);
    if (GetFileAttributesW(src) == INVALID_FILE_ATTRIBUTES) { scpy(err, "Backuppen findes ikke længere.", (size_t)errn); return -1; }
    wchar_t pre[40];
    if (backup_take(1, pre, 40) < 0) { scpy(err, "Kunne ikke tage en backup af de nuværende data først – intet er ændret.", (size_t)errn); return -1; }
    _snwprintf(pat, MAX_PATH, L"%s\\*", src);
    WIN32_FIND_DATAW fd;
    int bad = 0, n = 0;
    HANDLE f = FindFirstFileW(pat, &fd);
    if (f == INVALID_HANDLE_VALUE) { scpy(err, "Backuppen er tom.", (size_t)errn); return -1; }
    do {
        if (!is_data_file(&fd)) continue;
        _snwprintf(a, MAX_PATH, L"%s\\%s", src, fd.cFileName);
        _snwprintf(b, MAX_PATH, L"%s\\%s", data, fd.cFileName);
        if (CopyFileW(a, b, FALSE)) n++;
        else bad++;
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    if (bad) { snprintf(err, (size_t)errn, "%d fil(er) kunne ikke gendannes. De nuværende data ligger i backuppen %ls.", bad, pre); return -1; }
    applogx(LC_SETTINGS, LOG_WARN, "Backup gendannet: %ls (%d fil(er)); de forrige data er gemt som %ls", name, n, pre);
    g_skipSaveOnExit = 1;                                 /* gem ikke de gamle værdier oven i det gendannede */
    return 0;
}
