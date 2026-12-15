/*
 * OneSFTP - export.c : eksport og import af indstillinger (settings.ini)
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Eksportfilen er almindelig tekst (UTF-8 ini), så den kan læses og gemmes som backup.
 * Adgangskoder kommer KUN med, hvis brugeren sætter kryds. De krypteres så hver for sig med
 * AES-256-GCM med en nøgle, der afledes af en kode, brugeren vælger (PBKDF2-HMAC-SHA256,
 * 1 mio. runder). Master-adgangskodens data ([Vault]) eksporteres aldrig.
 *
 * Import behandler filen som fremmed data: størrelse og antal er begrænset, kun kendte
 * indstillinger læses, alle værdier kontrolleres, og forbindelser og godkendte servere med
 * ugyldige tegn springes over. Sikkerhedsindstillinger, som filen ville slå fra, vises først.
 */
#define LOG_CAT LC_SETTINGS
#include "ui.h"
#include <stddef.h>

enum { XP_SET = 1, XP_SITES = 2, XP_HOSTS = 4, XP_PASS = 8, XP_DEFAULTS = 16 };
#define XP_MAXFILE   (2 * 1024 * 1024)
#define XP_MAXSEC    2000
#define XP_MAXKEYS   300
#define XP_SITEPFX   L"Site:"
#define XP_PFXLEN    5

/* ---------------- hjælpere ---------------- */
typedef struct { char *b; size_t n, cap; int bad; } SB;

static void sb_add(SB *s, const char *t)
{
    size_t l = strlen(t);
    if (s->bad) return;
    if (s->n + l + 1 > s->cap) {
        size_t nc = (s->n + l + 1) * 2;
        char *nb = realloc(s->b, nc);
        if (!nb) { s->bad = 1; return; }
        s->b = nb;
        s->cap = nc;
    }
    memcpy(s->b + s->n, t, l + 1);
    s->n += l;
}

/* tilføj tekst; linjeskift i værdien erstattes, så en værdi aldrig kan blive til en ny linje */
static void sb_addw(SB *s, const wchar_t *w)
{
    char *u = w2u(w);
    if (!u) { s->bad = 1; return; }
    for (char *p = u; *p; p++) if (*p == '\r' || *p == '\n') *p = ' ';
    sb_add(s, u);
    SecureZeroMemory(u, strlen(u));
    free(u);
}

static void kv(SB *s, const char *k, const wchar_t *v)
{
    sb_add(s, k);
    sb_add(s, "=");
    sb_addw(s, v);
    sb_add(s, "\r\n");
}

static void kvi(SB *s, const char *k, int v)
{
    char b[32];
    snprintf(b, sizeof b, "%s=%d\r\n", k, v);
    sb_add(s, b);
}

/* gyldigt forbindelsesnavn: 1-127 tegn, ingen styretegn og ingen [ ] (ville ødelægge ini-filen) */
int xp_name_ok(const wchar_t *n)
{
    size_t l = wcslen(n);
    if (l < 1 || l > 127 || n[0] == L' ' || n[0] == L';') return 0;
    for (size_t i = 0; i < l; i++)
        if (n[i] < 0x20 || n[i] == 0x7F || n[i] == L'[' || n[i] == L']') return 0;
    return 1;
}

static int chars_ok(const char *s, size_t len, const char *extra)
{
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c && strchr(extra, c))))
            return 0;
    }
    return 1;
}

/* "vært:port type fingeraftryk" med kun sikre tegn. Kopierer delene ud. 1 = gyldig */
int xp_hostline_ok(const char *line, char h[512], char ty[64], char fp[256])
{
    const char *a = line, *b = strchr(a, ' ');
    if (!b) return 0;
    const char *c = strchr(b + 1, ' ');
    if (!c) return 0;
    size_t hl = (size_t)(b - a), tl = (size_t)(c - b - 1), fl = strlen(c + 1);
    if (hl < 1 || hl > 511 || tl < 1 || tl > 63 || fl < 1 || fl > 255) return 0;
    if (!chars_ok(a, hl, ".-_:[]%") || !chars_ok(b + 1, tl, "-@.") || !chars_ok(c + 1, fl, "+/=:")) return 0;
    memcpy(h, a, hl); h[hl] = 0;
    memcpy(ty, b + 1, tl); ty[tl] = 0;
    memcpy(fp, c + 1, fl); fp[fl] = 0;
    return 1;
}

static void settings_path(wchar_t *out)
{
    wchar_t d[MAX_PATH];
    app_dir(d, MAX_PATH);
    _snwprintf(out, MAX_PATH, L"%s\\settings.ini", d);
    out[MAX_PATH - 1] = 0;
}

/* de indstillinger, der kan flyttes mellem pc'er: skrives til en midlertidig fil og læses ind */
Ini *portable_settings(void)
{
    wchar_t d[MAX_PATH], tmp[MAX_PATH];
    app_dir(d, MAX_PATH);
    _snwprintf(tmp, MAX_PATH, L"%s\\eksport-%lu.tmp", d, GetCurrentProcessId());
    DeleteFileW(tmp);
    settings_write(tmp, 1);
    Ini *ini = ini_load(tmp, NULL);
    DeleteFileW(tmp);
    return ini;
}

static void b64w(const BYTE *b, int n, wchar_t *out, int cap)
{
    char t[200];
    b64enc(b, n, t, 0);
    u2wb(t, out, cap);
}

static int b64r(const wchar_t *w, BYTE *out, int cap)
{
    if (!w || wcslen(w) > 180) return -1;
    char t[200];
    w2ub(w, t, sizeof t);
    return b64dec(t, out, cap);
}

/* log, hvilke indstillinger der er ændret siden før (før = portable_settings() taget tidligere) */
void settings_log_diff(Ini *before)
{
    if (!before) return;
    Ini *after = portable_settings();
    static const wchar_t *const secs[] = {L"Settings", L"Security"};
    int n = 0;
    for (int i = 0; i < 2; i++) {
        wchar_t **keys;
        int nk = ini_keys(after, secs[i], &keys);
        for (int k = 0; k < nk; k++) {
            const wchar_t *a = ini_get(before, secs[i], keys[k]), *b = ini_get(after, secs[i], keys[k]);
            if (b && (!a || wcscmp(a, b))) {
                applogx(LC_SETTINGS, LOG_INFO, "Indstilling ændret: %ls = %ls (før: %ls)", keys[k], b, a ? a : L"–");
                n++;
            }
            free(keys[k]);
        }
        free(keys);
    }
    if (!n) applogx(LC_SETTINGS, LOG_INFO, "Indstillinger gemt uden ændringer");
    ini_free(after);
}

/* ---------------- eksport ---------------- */
/* Skriv eksportfilen. pw kræves, hvis XP_PASS er med. 0 = ok; sum = kort resumé eller fejltekst */
int cfg_export_file(const wchar_t *path, int parts, const wchar_t *pw, wchar_t *sum, int cap)
{
    return cfg_export_file_ex(path, parts, pw, NULL, sum, cap);
}

/* only: kun denne ene forbindelse (og kun dens egne godkendte fingeraftryk) */
int cfg_export_file_ex(const wchar_t *path, int parts, const wchar_t *pw, const wchar_t *only, wchar_t *sum, int cap)
{
    SB s = {0};
    BYTE key[32] = {0}, salt[16], chk[32];
    Kdf kd;
    kdf_default(&kd);
    int nsites = 0, npass = 0, nlocked = 0, nhosts = 0, r = -1;
    sum[0] = 0;
    if ((parts & XP_PASS) && (!pw || wcslen(pw) < 10)) { wcpy(sum, L"Koden til filen skal være mindst 10 tegn.", cap); return -1; }
    if (parts & XP_PASS) {
        xp_random(salt, sizeof salt);
        if (xp_derive(pw, salt, sizeof salt, &kd, key) || xp_check(key, chk)) {
            wcpy(sum, L"Krypteringen kunne ikke startes.", cap);
            return -1;
        }
    }
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t created[40];
    _snwprintf(created, 40, L"%04d-%02d-%02d %02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    char hdr[600];
    char *cu = w2u(created);
    snprintf(hdr, sizeof hdr,
             "\xEF\xBB\xBF; OneSFTP – %s\r\n"
             "; Lavet %s med OneSFTP %s\r\n"
             "; Adgangskoder: %s\r\n"
             "; Importeres i OneSFTP under %s.\r\n\r\n",
             only ? "eksporteret forbindelse" : "eksporterede indstillinger", cu, APP_VER_A,
             (parts & XP_PASS) ? "med – krypteret (AES-256-GCM, nøgle via Argon2id). Filens kode skal bruges ved import."
                               : "IKKE med i filen.",
             only ? "Site Manager → Importér → Fra en OneSFTP-fil" : "Indstillinger → knappen Importér nederst");
    free(cu);
    sb_add(&s, hdr);
    /* format 2 = adgangskoder med Argon2id (OneSFTP 1.7+). Uden adgangskoder: format 1, som alle udgaver kan læse */
    sb_add(&s, (parts & XP_PASS) ? "[OneSFTP]\r\nFormat=2\r\n" : "[OneSFTP]\r\nFormat=1\r\n");
    kv(&s, "Version", APP_VER);
    kv(&s, "Created", created);
    wchar_t parts_s[80];
    _snwprintf(parts_s, 80, L"%s%s%s", (parts & XP_SET) ? L"settings " : L"", (parts & XP_SITES) ? L"sites " : L"",
               (parts & XP_HOSTS) ? L"hosts" : L"");
    kv(&s, "Contents", parts_s);
    kvi(&s, "Passwords", (parts & XP_PASS) ? 1 : 0);
    if (parts & XP_PASS) {
        wchar_t b[100];
        b64w(salt, sizeof salt, b, 100);
        kv(&s, "Salt", b);
        kv(&s, "KDF", L"argon2id");
        kvi(&s, "Mem", (int)kd.memKiB);
        kvi(&s, "Time", (int)kd.iter);
        kvi(&s, "Lanes", (int)kd.lanes);
        b64w(chk, sizeof chk, b, 100);
        kv(&s, "Check", b);
    }
    sb_add(&s, "\r\n");

    if (parts & XP_SET) {                                /* [Settings] og [Security] */
        Ini *ps = portable_settings();
        static const wchar_t *const secs[] = {L"Settings", L"Security"};
        for (int i = 0; i < 2; i++) {
            wchar_t **keys;
            int n = ini_keys(ps, secs[i], &keys);
            sb_add(&s, i ? "[Security]\r\n" : "[Settings]\r\n");
            for (int k = 0; k < n; k++) {
                char *ku = w2u(keys[k]);
                const wchar_t *v = ini_get(ps, secs[i], keys[k]);
                kv(&s, ku, v ? v : L"");
                free(ku);
                free(keys[k]);
            }
            free(keys);
            sb_add(&s, "\r\n");
        }
        ini_free(ps);
    }

    if (parts & XP_SITES) {                              /* forbindelser fra Site Manager */
        wchar_t **names;
        int n = sites_list(&names);
        Site *site = calloc(1, sizeof *site);
        for (int i = 0; i < n; i++) {
            if (only && _wcsicmp(names[i], only)) { free(names[i]); continue; }
            if (site && xp_name_ok(names[i]) && site_load(names[i], site) == 0) {
                sb_add(&s, "[Site:");
                sb_addw(&s, names[i]);
                sb_add(&s, "]\r\n");
                kv(&s, "Proto", g_protoSchemes[site->proto]);
                kvi(&s, "Port", site->port);
                kv(&s, "Host", site->host);
                kv(&s, "User", site->user);
                kvi(&s, "SavePass", site->savepass ? 1 : 0);
                kvi(&s, "Agent", site->useagent ? 1 : 0);
                kv(&s, "KeyFile", site->keyfile);
                kv(&s, "RemoteDir", site->rdir);
                kv(&s, "LocalDir", site->ldir);
                kv(&s, "Region", site->region);
                wchar_t notes[1100];
                int o = 0;
                for (const wchar_t *p = site->notes; *p && o < 1090; p++) {
                    if (*p == L'\r') continue;
                    if (*p == L'\n') { notes[o++] = L'\\'; notes[o++] = L'n'; }
                    else notes[o++] = *p;
                }
                notes[o] = 0;
                kv(&s, "Notes", notes);
                if ((parts & XP_PASS) && site->savepass && site->pass[0]) {
                    char enc[1600];
                    if (xp_seal(key, names[i], site->pass, enc, sizeof enc) == 0) {
                        sb_add(&s, "Pass=");
                        sb_add(&s, enc);
                        sb_add(&s, "\r\n");
                        npass++;
                    }
                } else if ((parts & XP_PASS) && site->passlocked) nlocked++;
                sb_add(&s, "\r\n");
                nsites++;
                SecureZeroMemory(site, sizeof *site);
            }
            free(names[i]);
        }
        free(names);
        free(site);
    }

    if (parts & XP_HOSTS) {                              /* godkendte servere */
        char *t = kh_dump(), *ctx = NULL;
        sb_add(&s, "[KnownHosts]\r\n");
        char want[400] = "";
        if (only) {                                    /* kun den eksporterede servers egne aftryk */
            Site *os = calloc(1, sizeof *os);
            if (os && site_load(only, os) == 0) {
                char hh[300];
                w2ub(os->host, hh, sizeof hh);
                snprintf(want, sizeof want, "%s:%d", hh, os->port);
            }
            if (os) { SecureZeroMemory(os, sizeof *os); free(os); }
        }
        for (char *line = strtok_r(t, "\r\n", &ctx); line; line = strtok_r(NULL, "\r\n", &ctx)) {
            char h[512], ty[64], fp[256], b[900];
            if (!xp_hostline_ok(line, h, ty, fp)) continue;
            if (only && _stricmp(h, want)) continue;
            snprintf(b, sizeof b, "H%d=%s %s %s\r\n", ++nhosts, h, ty, fp);
            sb_add(&s, b);
        }
        free(t);
        sb_add(&s, "\r\n");
    }
    SecureZeroMemory(key, sizeof key);

    if (s.bad || !s.b) wcpy(sum, L"Ikke nok hukommelse til at lave filen.", cap);
    else if (sfile_write(path, s.b, s.n, 0)) {
        _snwprintf(sum, cap, L"Filen kunne ikke gemmes:\n%s\n\nFejl %lu.", path, GetLastError());
    } else {
        wchar_t what[400] = L"";
        if (parts & XP_SET) wcscat(what, L"• Indstillinger\n");
        if (parts & XP_SITES) {
            wchar_t b[160];
            if (parts & XP_PASS) _snwprintf(b, 160, L"• %d forbindelse%s (%d med krypteret adgangskode)\n", nsites, nsites == 1 ? L"" : L"r", npass);
            else _snwprintf(b, 160, L"• %d forbindelse%s (uden adgangskoder)\n", nsites, nsites == 1 ? L"" : L"r");
            wcscat(what, b);
        }
        if (parts & XP_HOSTS) {
            wchar_t b[80];
            if (nhosts == 1) wcpy(b, L"• 1 godkendt server (fingeraftryk)\n", 80);
            else _snwprintf(b, 80, L"• %d godkendte servere\n", nhosts);
            wcscat(what, b);
        }
        _snwprintf(sum, cap, L"Gemt i:\n%s\n\n%s%s", path, what,
                   nlocked ? L"\nNogle adgangskoder kunne ikke læses (master-adgangskoden var låst) og kom ikke med." : L"");
        applog("Eksporteret til %ls: %s%d forbindelse(r), %d krypteret(e) adgangskode(r), %d godkendt(e) server(e)", path,
               (parts & XP_SET) ? "indstillinger, " : "", nsites, npass, nhosts);
        r = 0;
    }
    if (s.b) { SecureZeroMemory(s.b, s.n); free(s.b); }
    return r;
}

/* ---------------- import ---------------- */
typedef struct {
    Ini *ini;
    int hasSet, nSites, nExisting, nHosts, nPass, passHdr, nDown;
    Kdf kdf;
    BYTE salt[64], check[32];
    int saltLen;
    wchar_t created[40], version[24];
    wchar_t warn[1600];
} ImpInfo;

static int is_site_sec(const wchar_t *sec)
{
    return !_wcsnicmp(sec, XP_SITEPFX, XP_PFXLEN) && xp_name_ok(sec + XP_PFXLEN);
}

static void warn_add(ImpInfo *ii, const wchar_t *t)
{
    size_t l = wcslen(ii->warn);
    _snwprintf(ii->warn + l, 1600 - l, L"%s", t);
    ii->warn[1599] = 0;
}

/* ikonlinjens knapper i filen: "Toolbar1".."Toolbar40" */
static int tb_key(const wchar_t *k)
{
    if (_wcsnicmp(k, L"Toolbar", 7) || !k[7]) return 0;
    for (const wchar_t *p = k + 7; *p; p++) if (*p < L'0' || *p > L'9') return 0;
    int n = _wtoi(k + 7);
    return n >= 1 && n <= TB_MAX && wcslen(k) <= 9 ? n : 0;
}

static int tb_import_locked(void) { return g_set.tbLocked && policy_locked(L"ToolbarLocked"); }

/* fortæl om knapper, der åbner filer – og især programfiler – før brugeren importerer */
static void tb_import_warn(ImpInfo *ii)
{
    int nfile = 0, nprog = 0, nbad = 0, nany = 0;
    wchar_t progs[3][120];
    for (int i = 1; i <= TB_MAX; i++) {
        wchar_t k[16];
        _snwprintf(k, 16, L"Toolbar%d", i);
        const wchar_t *v = ini_get(ii->ini, L"Settings", k);
        if (!v || !v[0]) continue;
        nany++;
        if (wcslen(v) >= TB_LINE || !tb_line_ok(v)) { nbad++; continue; }
        if (v[0] == L'F') nfile++;
        if (tb_line_is_program(v)) {
            if (nprog < 3) {
                const wchar_t *p = wcschr(v + 2, L'\t');
                wcpy(progs[nprog], p ? p + 1 : L"?", 120);
            }
            nprog++;
        }
    }
    if (!nany) return;
    wchar_t b[700];
    if (tb_import_locked()) {
        warn_add(ii, L"Ikonlinjens knapper i filen springes over (låst af din organisation).\n\n");
        return;
    }
    if (nprog) {
        _snwprintf(b, 700, L"Ikonlinjen i filen har %d knap(per), der starter programfiler:\n", nprog);
        warn_add(ii, b);
        for (int i = 0; i < nprog && i < 3; i++) { _snwprintf(b, 700, L"  • %s\n", progs[i]); warn_add(ii, b); }
        warn_add(ii, L"De bekræftes stadig med fuld sti, hver gang de startes.\n\n");
    } else if (nfile) {
        _snwprintf(b, 700, L"Ikonlinjen i filen har %d knap(per), der åbner filer.\n\n", nfile);
        warn_add(ii, b);
    }
    if (nbad) {
        _snwprintf(b, 700, L"%d ugyldig(e) knap(per) på ikonlinjen i filen springes over.\n\n", nbad);
        warn_add(ii, b);
    }
}

/* ikonlinjens knapper: erstat hele listen, hvis filen har en – hver knap kontrolleres */
static int tb_import_apply(ImpInfo *ii, const wchar_t *real, int *nbad)
{
    int any = 0;
    for (int i = 1; i <= TB_MAX && !any; i++) {
        wchar_t k[16];
        _snwprintf(k, 16, L"Toolbar%d", i);
        const wchar_t *v = ini_get(ii->ini, L"Settings", k);
        any = v && v[0];
    }
    if (!any || tb_import_locked()) return 0;
    int o = 0;
    for (int i = 1; i <= TB_MAX; i++) {
        wchar_t k[16], ok[16];
        _snwprintf(k, 16, L"Toolbar%d", i);
        const wchar_t *v = ini_get(ii->ini, L"Settings", k);
        if (!v || !v[0]) continue;
        if (wcslen(v) >= TB_LINE || !tb_line_ok(v)) { (*nbad)++; continue; }
        _snwprintf(ok, 16, L"Toolbar%d", ++o);
        WritePrivateProfileStringW(L"Settings", ok, v, real);
    }
    for (int i = o + 1; i <= TB_MAX; i++) {
        wchar_t k[16];
        _snwprintf(k, 16, L"Toolbar%d", i);
        WritePrivateProfileStringW(L"Settings", k, NULL, real);
    }
    WritePrivateProfileStringW(L"Settings", L"ToolbarInit", L"1", real);
    return o;
}

/* sikkerhedsindstillinger, som filen ville slå fra */
static void find_downgrades(ImpInfo *ii)
{
    static const struct { const wchar_t *key, *name; int off; } K[] = {
        {L"StrongCrypto", L"Kun stærk kryptografi", offsetof(Settings, strongCrypto)},
        {L"AllowTls13", L"Tillad TLS 1.3", offsetof(Settings, allowTls13)},
        {L"StrictHost", L"Streng værtskontrol", offsetof(Settings, strictHost)},
        {L"WarnPlain", L"Advar før ukrypteret login", offsetof(Settings, warnPlain)},
        {L"PasvControlIp", L"FTP: data kun til serverens egen IP", offsetof(Settings, pasvControlIp)},
        {L"MarkOfTheWeb", L"Marker downloadede filer", offsetof(Settings, motw)},
        {L"CaptureProtect", L"Beskyt kodevinduer mod skærmoptagelse", offsetof(Settings, captureProtect)},
        {L"ClipboardClear", L"Ryd udklipsholderen", offsetof(Settings, clipClear)},
        {L"UpdateCheck", L"Søg efter opdateringer", offsetof(Settings, updateCheck)},
        {L"LockOnWinLock", L"Lås, når Windows låses", offsetof(Settings, lockOnWinLock)},
        {L"NeverSavePass", L"Gem aldrig adgangskoder", offsetof(Settings, neverSavePass)},
        {L"TransferLog", L"Overførselslog", offsetof(Settings, xferLog)},
        {L"MicrosoftDllsOnly", L"Kun DLL'er fra Microsoft", offsetof(Settings, msDllsOnly)},
        {L"ExtraHardening", L"Ekstra hærdning", offsetof(Settings, extraHardening)},
    };
    int n = 0;
    for (size_t i = 0; i < sizeof K / sizeof K[0]; i++) {
        const wchar_t *v = ini_get(ii->ini, L"Security", K[i].key);
        int cur = *(const int *)((const char *)&g_set + K[i].off);
        if (v && cur && _wtoi(v) == 0) {
            wchar_t b[120];
            _snwprintf(b, 120, L"%s  • %s\n", n++ ? L"" : L"Indstillingerne i filen slår dette FRA:\n", K[i].name);
            warn_add(ii, b);
        }
    }
    const wchar_t *v = ini_get(ii->ini, L"Security", L"IdleMinutes");
    if (v && g_set.idleMin > 0 && (_wtoi(v) <= 0 || _wtoi(v) > g_set.idleMin)) {
        wchar_t b[160];
        _snwprintf(b, 160, L"%s  • Lås efter inaktivitet: %d → %s min.%s\n", n++ ? L"" : L"Indstillingerne i filen slår dette FRA:\n",
                   g_set.idleMin, _wtoi(v) <= 0 ? L"0" : v, _wtoi(v) <= 0 ? L" (aldrig)" : L"");
        warn_add(ii, b);
    }
    for (int d = 0; d < 2; d++) {
        v = ini_get(ii->ini, L"Security", d ? L"UploadDirPerm" : L"UploadFilePerm");
        unsigned cur = d ? g_set.upDirPerm : g_set.upFilePerm;
        if (v && !(cur & 02) && (wcstoul(v, NULL, 8) & 02)) {
            wchar_t b[160];
            _snwprintf(b, 160, L"%s  • Uploadede %s bliver skrivbare for alle (%s)\n", n++ ? L"" : L"Indstillingerne i filen slår dette FRA:\n",
                       TR(d ? L"mapper" : L"filer"), v);
            warn_add(ii, b);
        }
    }
    v = ini_get(ii->ini, L"Settings", L"ToolbarBlockPrograms");
    if (v && g_set.tbBlockPrograms && _wtoi(v) == 0) {
        wchar_t b[160];
        _snwprintf(b, 160, L"%s  • Start aldrig programfiler fra ikonlinjen\n", n++ ? L"" : L"Indstillingerne i filen slår dette FRA:\n");
        warn_add(ii, b);
    }
    if (n) warn_add(ii, L"\n");
    ii->nDown = n;
    tb_import_warn(ii);
}

/* læs og kontrollér en eksportfil. 0 = ok, ellers fejltekst i err */
static int imp_open(const wchar_t *path, ImpInfo *ii, wchar_t *err, int cap)
{
    memset(ii, 0, sizeof *ii);
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { _snwprintf(err, cap, L"Filen kunne ikke åbnes (fejl %lu).", GetLastError()); return -1; }
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart > XP_MAXFILE || sz.QuadPart < 10) {
        CloseHandle(f);
        wcpy(err, L"Filen er ikke en eksport fra OneSFTP (forkert størrelse).", cap);
        return -1;
    }
    DWORD n = (DWORD)sz.QuadPart, got = 0;
    char *buf = malloc(n + 4);
    if (!buf || !ReadFile(f, buf, n, &got, NULL) || got != n) {
        CloseHandle(f);
        free(buf);
        wcpy(err, L"Filen kunne ikke læses.", cap);
        return -1;
    }
    CloseHandle(f);
    memset(buf + n, 0, 4);
    ii->ini = ini_parse(buf, n, XP_MAXSEC, XP_MAXKEYS);
    SecureZeroMemory(buf, n);
    free(buf);
    const wchar_t *fmt = ini_get(ii->ini, L"OneSFTP", L"Format");
    int fv = fmt ? _wtoi(fmt) : 0;
    if (fv != 1 && fv != 2) {
        wcpy(err, fv > 2 ? L"Filen er lavet af en nyere OneSFTP. Opdatér OneSFTP og prøv igen."
                                                          : L"Filen er ikke en eksport fra OneSFTP.\n\n(Det skal være en fil lavet med Eksportér – "
                                                            L"ikke OneSFTP's egen settings.ini fra AppData.)", cap);
        return -1;
    }
    const wchar_t *v = ini_get(ii->ini, L"OneSFTP", L"Created");
    wcpy(ii->created, v ? v : L"?", 40);
    v = ini_get(ii->ini, L"OneSFTP", L"Version");
    wcpy(ii->version, v ? v : L"?", 24);
    for (wchar_t *p = ii->created; *p; p++) if (*p < 0x20) *p = L' ';
    for (wchar_t *p = ii->version; *p; p++) if (*p < 0x20) *p = L' ';

    wchar_t **k;
    int nk = ini_keys(ii->ini, L"Settings", &k);
    for (int i = 0; i < nk; i++) free(k[i]);
    free(k);
    int nz = ini_keys(ii->ini, L"Security", &k);
    for (int i = 0; i < nz; i++) free(k[i]);
    free(k);
    ii->hasSet = nk + nz > 0;

    /* adgangskode-hovedet */
    memset(&ii->kdf, 0, sizeof ii->kdf);
    if (fv == 2) {                                          /* Argon2id – parametrene skal være de forventede */
        v = ini_get(ii->ini, L"OneSFTP", L"KDF");
        ii->kdf.argon = v && !_wcsicmp(v, L"argon2id");
        v = ini_get(ii->ini, L"OneSFTP", L"Mem");
        ii->kdf.memKiB = v ? (unsigned)wcstoul(v, NULL, 10) : 0;
        v = ini_get(ii->ini, L"OneSFTP", L"Time");
        ii->kdf.iter = v ? (unsigned)wcstoul(v, NULL, 10) : 0;
        v = ini_get(ii->ini, L"OneSFTP", L"Lanes");
        ii->kdf.lanes = v ? (unsigned)wcstoul(v, NULL, 10) : 0;
        if (!ii->kdf.argon) ii->kdf.iter = 0;               /* format 2 er altid Argon2id */
    } else {                                                /* format 1: PBKDF2 */
        v = ini_get(ii->ini, L"OneSFTP", L"Iter");
        ii->kdf.iter = v ? (unsigned)wcstoul(v, NULL, 10) : 0;
    }
    ii->saltLen = b64r(ini_get(ii->ini, L"OneSFTP", L"Salt"), ii->salt, sizeof ii->salt);
    int cl = b64r(ini_get(ii->ini, L"OneSFTP", L"Check"), ii->check, sizeof ii->check);
    v = ini_get(ii->ini, L"OneSFTP", L"Passwords");
    ii->passHdr = v && _wtoi(v) == 1 && ii->saltLen >= 16 && cl == 32 && kdf_valid(&ii->kdf);

    /* forbindelser */
    wchar_t **secs, **have = NULL;
    int ns = ini_sections(ii->ini, &secs), nh = sites_list(&have);
    for (int i = 0; i < ns; i++) {
        if (is_site_sec(secs[i])) {
            const wchar_t *host = ini_get(ii->ini, secs[i], L"Host");
            const wchar_t *pr = ini_get(ii->ini, secs[i], L"Proto");
            if (host && host[0] && pr && proto_from_scheme(pr) >= 0) {
                ii->nSites++;
                for (int j = 0; j < nh; j++) if (!_wcsicmp(have[j], secs[i] + XP_PFXLEN)) { ii->nExisting++; break; }
                const wchar_t *pw = ini_get(ii->ini, secs[i], L"Pass");
                if (ii->passHdr && pw && pw[0]) ii->nPass++;
            }
        }
        free(secs[i]);
    }
    free(secs);
    for (int j = 0; j < nh; j++) free(have[j]);
    free(have);

    /* godkendte servere */
    nk = ini_keys(ii->ini, L"KnownHosts", &k);
    for (int i = 0; i < nk; i++) {
        const wchar_t *line = ini_get(ii->ini, L"KnownHosts", k[i]);
        char *u = line ? w2u(line) : NULL, h[512], ty[64], fp[256];
        if (u && xp_hostline_ok(u, h, ty, fp)) ii->nHosts++;
        free(u);
        free(k[i]);
    }
    free(k);

    if (ii->hasSet) find_downgrades(ii);
    if (!ii->hasSet && !ii->nSites && !ii->nHosts) { wcpy(err, L"Filen indeholder intet, der kan importeres.", cap); return -1; }
    return 0;
}

static void imp_close(ImpInfo *ii)
{
    ini_free(ii->ini);
    SecureZeroMemory(ii, sizeof *ii);
}

/* 0 = koden passer */
static int imp_key(ImpInfo *ii, const wchar_t *pw, BYTE key[32])
{
    BYTE c[32];
    if (!ii->passHdr || xp_derive(pw, ii->salt, ii->saltLen, &ii->kdf, key) || xp_check(key, c)) return -1;
    int diff = 0;
    for (int i = 0; i < 32; i++) diff |= c[i] ^ ii->check[i];
    if (diff) SecureZeroMemory(key, 32);
    return diff ? -1 : 0;
}

/* udfør importen. Returnerer 1, hvis noget er ændret */
static int imp_apply(ImpInfo *ii, int parts, const BYTE *key, wchar_t *sum, int cap)
{
    int changed = 0, nset = 0, nnew = 0, nupd = 0, nbad = 0, npass = 0, npbad = 0, hadd = 0, hknown = 0, hconf = 0;
    if ((parts & XP_SET) && ii->hasSet) {               /* kun kendte nøgler – samme liste som eksporten */
        Ini *ps = portable_settings();
        wchar_t real[MAX_PATH];
        settings_path(real);
        ini_create_unicode(real);
        static const wchar_t *const secs[] = {L"Settings", L"Security"};
        for (int i = 0; i < 2; i++) {
            wchar_t **keys;
            int n = ini_keys(ps, secs[i], &keys);
            for (int k = 0; k < n; k++) {
                const wchar_t *v = ini_get(ii->ini, secs[i], keys[k]);
                if (tb_key(keys[k]) || !_wcsicmp(keys[k], L"ToolbarInit")) { free(keys[k]); continue; }   /* nedenfor */
                if (v && wcslen(v) < MAX_PATH) { WritePrivateProfileStringW(secs[i], keys[k], v, real); nset++; }
                free(keys[k]);
            }
            free(keys);
        }
        ini_free(ps);
        int tbbad = 0, tbn = tb_import_apply(ii, real, &tbbad);
        if (tbn || tbbad) applogx(LC_SETTINGS, LOG_INFO, "Import: %d knap(per) på ikonlinjen, %d ugyldig(e) sprunget over", tbn, tbbad);
        settings_load();                                /* kontrollerer og retter værdierne */
        settings_save();
        changed = 1;
    }
    if ((parts & XP_SITES) && ii->nSites) {
        wchar_t **secs;
        int ns = ini_sections(ii->ini, &secs);
        Site *s = calloc(1, sizeof *s);
        for (int i = 0; i < ns && s; i++) {
            const wchar_t *sec = secs[i];
            if (!is_site_sec(sec)) { free(secs[i]); continue; }
            const wchar_t *name = sec + XP_PFXLEN;
            const wchar_t *host = ini_get(ii->ini, sec, L"Host"), *pr = ini_get(ii->ini, sec, L"Proto");
            int proto = pr ? proto_from_scheme(pr) : -1;
            if (!host || !host[0] || proto < 0 || wcslen(host) > 255) { nbad++; free(secs[i]); continue; }
            int exists = site_load(name, s) == 0;
            wchar_t seenkey[24] = L"";
            if (parts & XP_DEFAULTS) {                  /* fælles standarder: kun nye, og kun én gang pr. navn */
                unsigned char hh[32];
                char hx[65];
                sha256(name, wcslen(name) * sizeof(wchar_t), hh);
                hexstr(hh, 8, hx);
                u2wb(hx, seenkey, 24);
                wchar_t real[MAX_PATH];
                settings_path(real);
                if (exists || GetPrivateProfileIntW(L"DefaultSites", seenkey, 0, real)) {
                    SecureZeroMemory(s, sizeof *s);
                    free(secs[i]);
                    continue;
                }
            }
            if (!exists) { site_defaults(s); wcpy(s->name, name, 128); s->savepass = 0; }
#define GV(k) (ini_get(ii->ini, sec, k) ? ini_get(ii->ini, sec, k) : L"")
            s->proto = proto;
            s->port = _wtoi(GV(L"Port"));
            if (s->port < 1 || s->port > 65535) s->port = g_protoPorts[proto];
            wcpy(s->host, host, 256);
            wcpy(s->user, GV(L"User"), 128);
            s->useagent = _wtoi(GV(L"Agent")) == 1;
            wcpy(s->keyfile, GV(L"KeyFile"), MAX_PATH);
            wcpy(s->rdir, GV(L"RemoteDir"), 512);
            wcpy(s->ldir, GV(L"LocalDir"), MAX_PATH);
            wcpy(s->region, GV(L"Region"), 64);
            {                                           /* noter: \n -> linjeskift */
                const wchar_t *n = GV(L"Notes");
                int o = 0;
                for (; *n && o < 508; n++) {
                    if (n[0] == L'\\' && n[1] == L'n') { s->notes[o++] = L'\r'; s->notes[o++] = L'\n'; n++; }
                    else if (*n >= 0x20) s->notes[o++] = *n;
                }
                s->notes[o] = 0;
            }
            const wchar_t *enc = ini_get(ii->ini, sec, L"Pass");
            if ((parts & XP_PASS) && key && enc && enc[0]) {
                char *eu = w2u(enc);
                wchar_t plain[256];
                int pr2 = eu ? xp_open(key, name, eu, plain, 256) : -1;
                free(eu);
                if (pr2 == 0 && plain[0]) {
                    wcpy(s->pass, plain, 256);
                    s->passprot = 0;
                    s->passlocked = 0;
                    s->savepass = 1;
                    npass++;
                } else npbad++;
                SecureZeroMemory(plain, sizeof plain);
            } else if (!exists) s->savepass = 0;
#undef GV
            if (site_save(s) == 0) {
                if (exists) nupd++; else nnew++;
                changed = 1;
                if (seenkey[0]) {
                    wchar_t real[MAX_PATH];
                    settings_path(real);
                    WritePrivateProfileStringW(L"DefaultSites", seenkey, L"1", real);
                }
            } else nbad++;
            SecureZeroMemory(s, sizeof *s);
            free(secs[i]);
        }
        free(secs);
        free(s);
    }
    if ((parts & XP_HOSTS) && ii->nHosts) {
        wchar_t **k;
        int nk = ini_keys(ii->ini, L"KnownHosts", &k);
        for (int i = 0; i < nk; i++) {
            const wchar_t *line = ini_get(ii->ini, L"KnownHosts", k[i]);
            char *u = line ? w2u(line) : NULL, h[512], ty[64], fp[256];
            if (u && xp_hostline_ok(u, h, ty, fp)) {
                int r = kh_check(h, ty, fp);
                if (r == 0) hknown++;
                else if (r == 2) hconf++;                /* aldrig overskriv et fingeraftryk, du har godkendt */
                else { kh_add(h, ty, fp); hadd++; changed = 1; }
            }
            free(u);
            free(k[i]);
        }
        free(k);
    }
    wchar_t b[300];
    sum[0] = 0;
    if ((parts & XP_SET) && ii->hasSet) wcscat(sum, L"• Indstillinger er indlæst\n");
    if (parts & XP_SITES) {
        _snwprintf(b, 300, L"• Forbindelser: %d nye, %d opdateret%s\n", nnew, nupd, nbad ? L" (nogle var ugyldige og er sprunget over)" : L"");
        wcscat(sum, b);
    }
    if (parts & XP_PASS) {
        if (g_set.neverSavePass) _snwprintf(b, 300, L"• Adgangskoder er IKKE gemt, fordi \"Gem aldrig adgangskoder\" er slået til\n");
        else _snwprintf(b, 300, L"• Adgangskoder: %d%s\n", npass, npbad ? L" (nogle kunne ikke åbnes og er sprunget over)" : L"");
        wcscat(sum, b);
    }
    if (parts & XP_HOSTS) {
        _snwprintf(b, 300, L"• Godkendte servere: %d nye, %d fandtes i forvejen\n", hadd, hknown);
        wcscat(sum, b);
        if (hconf) {
            _snwprintf(b, 300, L"\n%d server(e) havde et andet fingeraftryk end det, du allerede har godkendt. "
                               L"De er IKKE ændret – OneSFTP spørger dig, næste gang du forbinder.\n", hconf);
            wcscat(sum, b);
        }
    }
    applog("Indstillinger importeret: %d indstillinger, %d nye + %d opdaterede forbindelser, %d adgangskoder, %d servere",
           nset, nnew, nupd, npass, hadd);
    return changed;
}

/* bruges af selvtesten: hvad indeholder filen, og hvad ville den slå fra */
int cfg_import_info(const wchar_t *path, wchar_t *warn, int cap, int *nsites, int *nhosts, int *npass)
{
    ImpInfo *ii = calloc(1, sizeof *ii);
    if (!ii) return -1;
    int r = imp_open(path, ii, warn, cap);
    if (!r) {
        wcpy(warn, ii->warn, cap);
        *nsites = ii->nSites;
        *nhosts = ii->nHosts;
        *npass = ii->nPass;
    }
    imp_close(ii);
    free(ii);
    return r;
}

/* bruges af selvtesten: importér alt fra en fil (pw = NULL: uden adgangskoder) */
int cfg_import_file(const wchar_t *path, int parts, const wchar_t *pw, wchar_t *sum, int cap)
{
    ImpInfo *ii = calloc(1, sizeof *ii);
    BYTE key[32];
    int r = -1;
    if (!ii) return -1;
    if (imp_open(path, ii, sum, cap)) { imp_close(ii); free(ii); return -1; }
    if ((parts & XP_PASS) && (!pw || imp_key(ii, pw, key))) wcpy(sum, L"Forkert kode til filen.", cap);
    else r = imp_apply(ii, parts, (parts & XP_PASS) ? key : NULL, sum, cap) ? 0 : 1;
    SecureZeroMemory(key, sizeof key);
    imp_close(ii);
    free(ii);
    return r;
}

/* fælles standarder: nye forbindelser fra standardfilen (aldrig adgangskoder, aldrig overskriv). Antal nye, -1 = fejl */
int cfg_import_defaults(const wchar_t *path, wchar_t *sum, int cap)
{
    ImpInfo *ii = calloc(1, sizeof *ii);
    if (!ii) return -1;
    int r = -1;
    if (!imp_open(path, ii, sum, cap)) {
        if (ii->nSites) {
            imp_apply(ii, XP_SITES | XP_DEFAULTS, NULL, sum, cap);
            const wchar_t *p = wcsstr(sum, L": ");
            r = p ? _wtoi(p + 2) : 0;
        } else r = 0;
    }
    imp_close(ii);
    free(ii);
    return r;
}

/* ---------------- dialoger ---------------- */
typedef struct { int parts; wchar_t pw[256]; } ExpP;

static void exp_enable(HWND h)
{
    int on = IsDlgButtonChecked(h, IDC_X_PASS) == BST_CHECKED;
    static const int ids[] = {IDC_X_L1, IDC_X_PW1, IDC_X_L2, IDC_X_PW2, IDC_X_L3};
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++) EnableWindow(GetDlgItem(h, ids[i]), on);
}

static INT_PTR CALLBACK exp_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    ExpP *p = (ExpP *)GetPropW(h, L"onesftp.exp");
    switch (m) {
    case WM_INITDIALOG: {
        p = (ExpP *)l;
        SetPropW(h, L"onesftp.exp", p);
        set_icon(h);
        protect_window(h);
        CheckDlgButton(h, IDC_X_SET, BST_CHECKED);
        CheckDlgButton(h, IDC_X_SITES, BST_CHECKED);
        CheckDlgButton(h, IDC_X_HOSTS, BST_CHECKED);
        SendDlgItemMessageW(h, IDC_X_PW1, EM_LIMITTEXT, 200, 0);
        SendDlgItemMessageW(h, IDC_X_PW2, EM_LIMITTEXT, 200, 0);
        int n = sites_saved_passwords();
        if (n <= 0) {
            EnableWindow(GetDlgItem(h, IDC_X_PASS), FALSE);
            SetDlgItemTextW(h, IDC_X_INFO, g_set.neverSavePass
                ? L"\"Gem aldrig adgangskoder\" er slået til, så der er ingen adgangskoder at tage med."
                : L"Der er ingen gemte adgangskoder at tage med.");
        } else {
            wchar_t t[600];
            _snwprintf(t, 600, L"Adgangskoder (%d gemt%s) kommer KUN med, hvis du sætter kryds. De krypteres så med en kode, "
                               L"du vælger her – den skal bruges, når filen importeres. Resten af filen er almindelig tekst. "
                               L"Nøglefiler kommer ikke med, kun stien til dem.", n, n == 1 ? L"" : L"e");
            SetDlgItemTextW(h, IDC_X_INFO, t);
        }
        exp_enable(h);
        center_on(h, GetParent(h));
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_X_PASS:
            if (HIWORD(w) == BN_CLICKED) {
                if (IsDlgButtonChecked(h, IDC_X_PASS) == BST_CHECKED) CheckDlgButton(h, IDC_X_SITES, BST_CHECKED);
                exp_enable(h);
                if (IsDlgButtonChecked(h, IDC_X_PASS) == BST_CHECKED) SetFocus(GetDlgItem(h, IDC_X_PW1));
            }
            break;
        case IDC_X_SITES:                                /* adgangskoder hører til forbindelserne */
            if (HIWORD(w) == BN_CLICKED && IsDlgButtonChecked(h, IDC_X_SITES) != BST_CHECKED) {
                CheckDlgButton(h, IDC_X_PASS, BST_UNCHECKED);
                exp_enable(h);
            }
            break;
        case IDOK: {
            int parts = (IsDlgButtonChecked(h, IDC_X_SET) == BST_CHECKED ? XP_SET : 0) |
                        (IsDlgButtonChecked(h, IDC_X_SITES) == BST_CHECKED ? XP_SITES : 0) |
                        (IsDlgButtonChecked(h, IDC_X_HOSTS) == BST_CHECKED ? XP_HOSTS : 0) |
                        (IsDlgButtonChecked(h, IDC_X_PASS) == BST_CHECKED ? XP_PASS : 0);
            if (!(parts & (XP_SET | XP_SITES | XP_HOSTS))) { msg_info(h, L"Eksportér", L"Vælg mindst én ting at eksportere."); break; }
            if (parts & XP_PASS) {
                wchar_t a[256], b[256];
                GetDlgItemTextW(h, IDC_X_PW1, a, 256);
                GetDlgItemTextW(h, IDC_X_PW2, b, 256);
                int bad = wcslen(a) < 10 ? 1 : wcscmp(a, b) ? 2 : 0;
                if (!bad) wcpy(p->pw, a, 256);
                SecureZeroMemory(a, sizeof a);
                SecureZeroMemory(b, sizeof b);
                if (bad) {
                    msg_info(h, L"Kode til filen", bad == 1 ? L"Koden til filen skal være mindst 10 tegn." : L"De to koder er ikke ens.");
                    SetFocus(GetDlgItem(h, bad == 1 ? IDC_X_PW1 : IDC_X_PW2));
                    break;
                }
            }
            p->parts = parts;
            EndDialog(h, 1);
            break;
        }
        case IDCANCEL: EndDialog(h, 0); break;
        }
        return TRUE;
    case WM_DESTROY:
        SetDlgItemTextW(h, IDC_X_PW1, L"");
        SetDlgItemTextW(h, IDC_X_PW2, L"");
        RemovePropW(h, L"onesftp.exp");
        break;
    }
    return FALSE;
}

/* sammenlign mapper (fuld sti, uden store/små bogstaver) */
static int same_dir(const wchar_t *file, const wchar_t *dir)
{
    wchar_t a[MAX_PATH], b[MAX_PATH], *fn = NULL;
    if (!GetFullPathNameW(file, MAX_PATH, a, &fn) || !fn) return 0;
    *fn = 0;
    size_t l = wcslen(a);
    if (l && a[l - 1] == L'\\') a[l - 1] = 0;
    if (!GetFullPathNameW(dir, MAX_PATH, b, NULL)) return 0;
    l = wcslen(b);
    if (l && b[l - 1] == L'\\') b[l - 1] = 0;
    return !_wcsicmp(a, b);
}

int cfg_export(HWND owner)
{
    ExpP *p = calloc(1, sizeof *p);
    if (!p) return 0;
    int done = 0;
    if (vault_level() == VL_FULL && !vault_unlocked() && !vault_ask_unlock(owner)) goto out;
    if (dlgbox(IDD_EXPORT, owner, exp_proc, (LPARAM)p) != 1) goto out;
    if ((p->parts & XP_PASS) && vault_enabled() && !vault_unlocked() && !vault_ask_unlock(owner)) {
        msg_info(owner, L"Eksportér", L"Adgangskoderne kan kun tages med, når master-adgangskoden er låst op. Intet er eksporteret.");
        goto out;
    }
    wchar_t file[MAX_PATH] = L"settings.ini", docs[MAX_PATH] = L"", app[MAX_PATH];
    SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, docs);
    app_dir(app, MAX_PATH);
    for (;;) {
        OPENFILENAMEW of;
        memset(&of, 0, sizeof of);
        of.lStructSize = sizeof of;
        of.hwndOwner = owner;
        of.lpstrFilter = L"Indstillinger (*.ini)\0*.ini\0Alle filer\0*.*\0";
        of.lpstrFile = file;
        of.nMaxFile = MAX_PATH;
        of.lpstrInitialDir = docs[0] ? docs : NULL;
        of.lpstrDefExt = L"ini";
        of.lpstrTitle = L"Eksportér indstillinger";
        of.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetSaveFileNameW(&of)) goto out;
        if (!same_dir(file, app)) break;
        msg_info(owner, L"Vælg en anden mappe", L"Den mappe er OneSFTP's egen (AppData), og filerne der må ikke overskrives. "
                                               L"Gem fx i Dokumenter eller på et USB-stik.");
        wcpy(file, L"settings.ini", MAX_PATH);
    }
    wchar_t sum[1200];
    HCURSOR old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    int r = cfg_export_file(file, p->parts, (p->parts & XP_PASS) ? p->pw : NULL, sum, 1200);
    SetCursor(old);
    if (r) msg_info(owner, L"Eksport mislykkedes", sum);
    else { msg_info(owner, L"Indstillinger eksporteret", sum); done = 1; }
out:
    SecureZeroMemory(p, sizeof *p);
    free(p);
    return done;
}

/* ---------------- eksport af én forbindelse (Site Manager) ---------------- */
typedef struct { const wchar_t *name; int haspass; int parts; wchar_t pw[256]; } SxP;

static void sx_enable(HWND h)
{
    int on = IsDlgButtonChecked(h, IDC_X_PASS) == BST_CHECKED;
    static const int ids[] = {IDC_X_L1, IDC_X_PW1, IDC_X_L2, IDC_X_PW2, IDC_X_L3};
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++) EnableWindow(GetDlgItem(h, ids[i]), on);
}

static INT_PTR CALLBACK sx_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    SxP *p = (SxP *)GetPropW(h, L"onesftp.sx");
    switch (m) {
    case WM_INITDIALOG: {
        p = (SxP *)l;
        SetPropW(h, L"onesftp.sx", p);
        set_icon(h);
        protect_window(h);
        wchar_t t[400];
        _snwprintf(t, 400, L"Gem forbindelsen \"%s\" i en fil – fx for at give en kollega adgang, eller som backup.", p->name);
        SetDlgItemTextW(h, IDC_X_INFO, t);
        CheckDlgButton(h, IDC_X_HOSTS, BST_CHECKED);
        if (!p->haspass) {
            EnableWindow(GetDlgItem(h, IDC_X_PASS), FALSE);
            SetDlgItemTextW(h, IDC_X_PASS, L"Medtag adgangskoden (der er ingen gemt kode)");
        }
        SetDlgItemTextW(h, IDC_X_WARN, L"Koden kommer KUN med, hvis du sætter kryds. Den krypteres (AES-256) med en kode, du vælger. "
                                       L"Giv koden til modtageren ad en anden vej end filen – fx en SMS eller et opkald, "
                                       L"ikke i samme mail. Nøglefiler kommer ikke med.");
        SendDlgItemMessageW(h, IDC_X_PW1, EM_LIMITTEXT, 200, 0);
        SendDlgItemMessageW(h, IDC_X_PW2, EM_LIMITTEXT, 200, 0);
        sx_enable(h);
        center_on(h, GetParent(h));
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_X_PASS:
            if (HIWORD(w) == BN_CLICKED) {
                sx_enable(h);
                if (IsDlgButtonChecked(h, IDC_X_PASS) == BST_CHECKED) SetFocus(GetDlgItem(h, IDC_X_PW1));
            }
            break;
        case IDOK: {
            int parts = XP_SITES | (IsDlgButtonChecked(h, IDC_X_HOSTS) == BST_CHECKED ? XP_HOSTS : 0) |
                        (IsDlgButtonChecked(h, IDC_X_PASS) == BST_CHECKED ? XP_PASS : 0);
            if (parts & XP_PASS) {
                wchar_t a[256], b[256];
                GetDlgItemTextW(h, IDC_X_PW1, a, 256);
                GetDlgItemTextW(h, IDC_X_PW2, b, 256);
                int bad = wcslen(a) < 10 ? 1 : wcscmp(a, b) ? 2 : 0;
                if (!bad) wcpy(p->pw, a, 256);
                SecureZeroMemory(a, sizeof a);
                SecureZeroMemory(b, sizeof b);
                if (bad) {
                    msg_info(h, L"Kode til filen", bad == 1 ? L"Koden til filen skal være mindst 10 tegn." : L"De to koder er ikke ens.");
                    SetFocus(GetDlgItem(h, bad == 1 ? IDC_X_PW1 : IDC_X_PW2));
                    break;
                }
            }
            p->parts = parts;
            EndDialog(h, 1);
            break;
        }
        case IDCANCEL: EndDialog(h, 0); break;
        }
        return TRUE;
    case WM_DESTROY:
        SetDlgItemTextW(h, IDC_X_PW1, L"");
        SetDlgItemTextW(h, IDC_X_PW2, L"");
        RemovePropW(h, L"onesftp.sx");
        break;
    }
    return FALSE;
}

int site_export(HWND owner, const wchar_t *name)
{
    Site *s = calloc(1, sizeof *s);
    SxP *p = calloc(1, sizeof *p);
    int done = 0;
    if (!s || !p) goto out;
    if (site_load(name, s)) { msg_info(owner, L"Eksportér", L"Gem forbindelsen først."); goto out; }
    p->name = name;
    p->haspass = s->savepass && (s->pass[0] || s->passlocked);
    if (dlgbox(IDD_SITEXP, owner, sx_proc, (LPARAM)p) != 1) goto out;
    if ((p->parts & XP_PASS) && vault_enabled() && !vault_unlocked() && !vault_ask_unlock(owner)) goto out;
    wchar_t file[MAX_PATH], docs[MAX_PATH] = L"", app[MAX_PATH];
    _snwprintf(file, MAX_PATH, L"OneSFTP-forbindelse %s.ini", name);
    for (wchar_t *c = file; *c; c++) if (wcschr(L"\\/:*?\"<>|", *c)) *c = L'-';
    SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, docs);
    app_dir(app, MAX_PATH);
    for (;;) {
        OPENFILENAMEW of;
        memset(&of, 0, sizeof of);
        of.lStructSize = sizeof of;
        of.hwndOwner = owner;
        of.lpstrFilter = L"OneSFTP-fil (*.ini)\0*.ini\0";
        of.lpstrFile = file;
        of.nMaxFile = MAX_PATH;
        of.lpstrInitialDir = docs[0] ? docs : NULL;
        of.lpstrDefExt = L"ini";
        of.lpstrTitle = L"Eksportér forbindelse";
        of.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetSaveFileNameW(&of)) goto out;
        if (!same_dir(file, app)) break;
        msg_info(owner, L"Vælg en anden mappe", L"Den mappe er OneSFTP's egen (AppData). Gem fx i Dokumenter.");
    }
    wchar_t sum[1200];
    HCURSOR old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    int r = cfg_export_file_ex(file, p->parts, (p->parts & XP_PASS) ? p->pw : NULL, name, sum, 1200);
    SetCursor(old);
    if (!r) {
        applog("Forbindelsen \"%ls\" er eksporteret%s", name, (p->parts & XP_PASS) ? " med krypteret adgangskode" : " uden adgangskode");
        wchar_t t[1600];
        _snwprintf(t, 1600, L"%s\n\nModtageren åbner filen med Site Manager → Importér → \"Fra en OneSFTP-fil\".", sum);
        msg_info(owner, L"Forbindelse eksporteret", t);
        done = 1;
    } else msg_info(owner, L"Eksport mislykkedes", sum);
out:
    if (s) { SecureZeroMemory(s, sizeof *s); free(s); }
    if (p) { SecureZeroMemory(p, sizeof *p); free(p); }
    return done;
}

typedef struct { ImpInfo *ii; int parts; BYTE key[32]; } ImpP;

static INT_PTR CALLBACK imp_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    ImpP *p = (ImpP *)GetPropW(h, L"onesftp.imp");
    switch (m) {
    case WM_INITDIALOG: {
        p = (ImpP *)l;
        SetPropW(h, L"onesftp.imp", p);
        ImpInfo *ii = p->ii;
        set_icon(h);
        protect_window(h);
        wchar_t t[300];
        _snwprintf(t, 300, L"Filen er lavet %s med OneSFTP %s. Vælg, hvad der skal importeres:", ii->created, ii->version);
        SetDlgItemTextW(h, IDC_X_INFO, t);
        SetDlgItemTextW(h, IDC_X_SET, ii->hasSet ? L"Indstillinger (alle tre faner, tema og kolonner)" : L"Indstillinger (ikke med i filen)");
        if (!ii->nSites) wcpy(t, L"Forbindelser (ikke med i filen)", 300);
        else if (ii->nExisting) _snwprintf(t, 300, L"Forbindelser: %d (heraf %d med samme navn, som opdateres)", ii->nSites, ii->nExisting);
        else _snwprintf(t, 300, L"Forbindelser: %d", ii->nSites);
        SetDlgItemTextW(h, IDC_X_SITES, t);
        if (ii->nHosts) _snwprintf(t, 300, L"Godkendte servere (fingeraftryk): %d", ii->nHosts);
        else wcpy(t, L"Godkendte servere (ikke med i filen)", 300);
        SetDlgItemTextW(h, IDC_X_HOSTS, t);
        if (ii->nPass) _snwprintf(t, 300, L"Adgangskoder: %d (krypteret – skriv filens kode)", ii->nPass);
        else wcpy(t, L"Adgangskoder (ikke med i filen)", 300);
        SetDlgItemTextW(h, IDC_X_PASS, t);
        static const int C[4] = {IDC_X_SET, IDC_X_SITES, IDC_X_HOSTS, IDC_X_PASS};
        int have[4] = {ii->hasSet, ii->nSites, ii->nHosts, ii->nPass};
        for (int i = 0; i < 4; i++) {
            EnableWindow(GetDlgItem(h, C[i]), have[i] > 0);
            CheckDlgButton(h, C[i], have[i] > 0 ? BST_CHECKED : BST_UNCHECKED);
        }
        EnableWindow(GetDlgItem(h, IDC_X_L1), ii->nPass > 0);
        EnableWindow(GetDlgItem(h, IDC_X_PW1), ii->nPass > 0);
        SendDlgItemMessageW(h, IDC_X_PW1, EM_LIMITTEXT, 200, 0);
        wchar_t warn[2000];
        wcpy(warn, ii->warn, 2000);
        if (ii->nHosts)
            wcscat(warn, L"Godkendte servere bliver stolet på uden at spørge – importér dem kun fra en fil, du selv har lavet. "
                         L"Et fingeraftryk, du allerede har godkendt, bliver aldrig ændret.\n");
        if (ii->nExisting) wcscat(warn, L"Forbindelser med samme navn overskrives (deres gemte adgangskode bevares, hvis filen ikke har en).");
        SetDlgItemTextW(h, IDC_X_WARN, warn);
        center_on(h, GetParent(h));
        if (ii->nPass) { SetFocus(GetDlgItem(h, IDC_X_PW1)); return FALSE; }
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_X_PASS:
            if (HIWORD(w) == BN_CLICKED) {
                int on = IsDlgButtonChecked(h, IDC_X_PASS) == BST_CHECKED;
                if (on) CheckDlgButton(h, IDC_X_SITES, BST_CHECKED);
                EnableWindow(GetDlgItem(h, IDC_X_L1), on);
                EnableWindow(GetDlgItem(h, IDC_X_PW1), on);
            }
            break;
        case IDC_X_SITES:
            if (HIWORD(w) == BN_CLICKED && IsDlgButtonChecked(h, IDC_X_SITES) != BST_CHECKED && p->ii->nPass) {
                CheckDlgButton(h, IDC_X_PASS, BST_UNCHECKED);
                EnableWindow(GetDlgItem(h, IDC_X_L1), FALSE);
                EnableWindow(GetDlgItem(h, IDC_X_PW1), FALSE);
            }
            break;
        case IDOK: {
            int parts = (IsDlgButtonChecked(h, IDC_X_SET) == BST_CHECKED ? XP_SET : 0) |
                        (IsDlgButtonChecked(h, IDC_X_SITES) == BST_CHECKED ? XP_SITES : 0) |
                        (IsDlgButtonChecked(h, IDC_X_HOSTS) == BST_CHECKED ? XP_HOSTS : 0) |
                        (IsDlgButtonChecked(h, IDC_X_PASS) == BST_CHECKED ? XP_PASS : 0);
            if (!(parts & (XP_SET | XP_SITES | XP_HOSTS))) { msg_info(h, L"Importér", L"Vælg mindst én ting at importere."); break; }
            if ((parts & XP_SET) && p->ii->nDown) {
                wchar_t q[300];
                _snwprintf(q, 300, L"Indstillingerne i filen slår %d sikkerhedsindstilling(er) fra (se listen).\n\n"
                                   L"Importér dem alligevel? Vælg Nej, og fjern krydset ved Indstillinger, hvis du er i tvivl.", p->ii->nDown);
                if (!confirm_no(h, L"Mindre sikkerhed", q)) break;
            }
            if (parts & XP_PASS) {
                if (vault_enabled() && !vault_unlocked() && !vault_ask_unlock(h)) {
                    msg_info(h, L"Importér", L"Adgangskoder kan kun gemmes, når master-adgangskoden er låst op. "
                                             L"Fjern krydset ved Adgangskoder, eller lås op.");
                    break;
                }
                wchar_t pw[256];
                GetDlgItemTextW(h, IDC_X_PW1, pw, 256);
                HCURSOR old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
                int bad = imp_key(p->ii, pw, p->key);
                SetCursor(old);
                SecureZeroMemory(pw, sizeof pw);
                if (bad) {
                    msg_info(h, L"Forkert kode", L"Koden til filen passer ikke. Det er den kode, der blev valgt, da filen blev eksporteret.");
                    SetDlgItemTextW(h, IDC_X_PW1, L"");
                    SetFocus(GetDlgItem(h, IDC_X_PW1));
                    break;
                }
            }
            p->parts = parts;
            EndDialog(h, 1);
            break;
        }
        case IDCANCEL: EndDialog(h, 0); break;
        }
        return TRUE;
    case WM_DESTROY:
        SetDlgItemTextW(h, IDC_X_PW1, L"");
        RemovePropW(h, L"onesftp.imp");
        break;
    }
    return FALSE;
}

int cfg_import(HWND owner)
{
    wchar_t file[MAX_PATH] = L"settings.ini", docs[MAX_PATH] = L"";
    SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, docs);
    OPENFILENAMEW of;
    memset(&of, 0, sizeof of);
    of.lStructSize = sizeof of;
    of.hwndOwner = owner;
    of.lpstrFilter = L"Indstillinger (*.ini)\0*.ini\0Alle filer\0*.*\0";
    of.lpstrFile = file;
    of.nMaxFile = MAX_PATH;
    of.lpstrInitialDir = docs[0] ? docs : NULL;
    of.lpstrTitle = L"Importér indstillinger";
    of.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&of)) return 0;
    if (vault_level() == VL_FULL && !vault_unlocked() && !vault_ask_unlock(owner)) return 0;
    ImpP *p = calloc(1, sizeof *p);
    ImpInfo *ii = calloc(1, sizeof *ii);
    int done = 0;
    wchar_t msg[1600];
    if (!p || !ii) goto out;
    if (imp_open(file, ii, msg, 1600)) { msg_info(owner, L"Kan ikke importere", msg); goto out; }
    p->ii = ii;
    if (dlgbox(IDD_IMPORT, owner, imp_proc, (LPARAM)p) == 1) {
        done = imp_apply(ii, p->parts, (p->parts & XP_PASS) ? p->key : NULL, msg, 1600);
        msg_info(owner, done ? L"Indstillinger importeret" : L"Intet blev ændret", msg);
    }
out:
    if (ii) { imp_close(ii); free(ii); }
    if (p) { SecureZeroMemory(p, sizeof *p); free(p); }
    return done;
}
