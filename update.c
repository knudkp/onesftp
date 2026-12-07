/* ============================================================
 *  OneSFTP – update.c
 *  Opdateringsbesked: henter en lille versionsfil fra knuds.net over
 *  HTTPS og fortæller brugeren, hvis der er en nyere version.
 *
 *  Sikkerhed:
 *  - fast adresse, kun HTTPS (TLS 1.2+), ingen omdirigeringer
 *  - højst 4 KB svar, streng fortolkning, beskeden renses
 *  - OneSFTP henter og kører ALDRIG noget selv: "Hent nu" åbner bare
 *    download-siden i browseren
 *  - sikkerhedsopdateringer kan ikke springes over
 *
 *  Versionsfilen (UTF-8, linjer med nøgle=værdi):
 *      version=1.2.2
 *      sikkerhed=ja
 *      besked=Kort tekst til brugeren
 *  (c) 2026 Knud Kjølhede Petersen
 * ============================================================ */
#define LOG_CAT LC_UPDATE
#include "ui.h"
#include <winhttp.h>
#include <commctrl.h>
#include <shellapi.h>

#ifndef UPD_TEST_HTTP_PORT                           /* kun i testbyg: hent fra lokal http-server */
#define UPD_HOST L"knuds.net"
#define UPD_PORT INTERNET_DEFAULT_HTTPS_PORT
#define UPD_SECURE WINHTTP_FLAG_SECURE
#else
#define UPD_HOST L"127.0.0.1"
#define UPD_PORT UPD_TEST_HTTP_PORT
#define UPD_SECURE 0
#endif
#define UPD_PATH L"/knudepunktet/programmer/onesftp-version.txt"
#define UPD_DOWNLOAD L"https://knuds.net/knudepunktet/programmer/onesftp.zip"
#define UPD_MAX 4096
#define UPD_INTERVAL (20 * 3600)                     /* højst ca. én gang i døgnet */

typedef struct {
    int silent;                                      /* 1 = automatisk tjek: sig intet hvis alt er i orden; 2 = fra Om-vinduet */
    int ok;                                          /* versionsfilen blev hentet og forstået */
    int v[3];
    int security;
    char ver[32];
    char msg[400];
    char err[200];
} UpdResult;

static volatile LONG g_updBusy;

/* "1.2.10" -> {1,2,10}. Kun cifre og to punktummer. */
int upd_parse_version(const char *s, int v[3])
{
    for (int i = 0; i < 3; i++) {
        int digits = 0;
        long n = 0;
        while (*s >= '0' && *s <= '9' && digits < 5) { n = n * 10 + (*s - '0'); s++; digits++; }
        if (!digits) return 0;
        v[i] = (int)n;
        if (i < 2) {
            if (*s != '.') return 0;
            s++;
        }
    }
    while (*s == ' ' || *s == '\t' || *s == '\r') s++;
    return *s == 0;
}

int upd_newer(const int a[3], const int b[3])          /* er a nyere end b? */
{
    for (int i = 0; i < 3; i++)
        if (a[i] != b[i]) return a[i] > b[i];
    return 0;
}

/* Ligner teksten et link, en webadresse eller en e-mailadresse? Så vises den ikke – hvis
   knuds.net blev hacket, må beskeden ikke kunne sende brugere hen et andet sted.
   Fanger "://", "www.", "@" og domæner som "eksempel.dk" (bogstav/tal, punktum, 2 bogstaver). */
int msg_has_link(const char *m)
{
    for (const char *p = m; *p; p++) {
        if (*p == '@' || !strncmp(p, "://", 3) || !_strnicmp(p, "www.", 4) || !_strnicmp(p, "http", 4)) return 1;
        if (*p == '.' && p > m && isalnum((unsigned char)p[-1]) && isalpha((unsigned char)p[1]) &&
            isalpha((unsigned char)p[2]))
            return 1;
    }
    return 0;
}

/* versionsfilens indhold -> resultat. Ren funktion, fuzz-testet. */
int upd_parse(const char *txt, UpdResult *r)
{
    r->ok = 0;
    r->security = 0;
    r->msg[0] = r->ver[0] = 0;
    const char *p = txt;
    if (!strncmp(p, "\xEF\xBB\xBF", 3)) p += 3;      /* BOM */
    while (*p) {
        const char *e = strchr(p, '\n');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        char line[512];
        if (l < sizeof line) {
            memcpy(line, p, l);
            line[l] = 0;
            str_trim(line);
            char *eq = strchr(line, '=');
            if (line[0] != '#' && eq) {
                *eq = 0;
                char *k = line, *v = eq + 1;
                str_trim(k);
                str_trim(v);
                if (!_stricmp(k, "version")) {
                    if (upd_parse_version(v, r->v)) {
                        scpy(r->ver, v, sizeof r->ver);
                        r->ok = 1;
                    }
                } else if (!_stricmp(k, "sikkerhed")) {
                    r->security = !_stricmp(v, "ja") || !_stricmp(v, "yes") || !strcmp(v, "1");
                } else if (!_stricmp(k, "besked")) {
                    /* kun synlige tegn; afkort pænt (UTF-8 bevares) */
                    size_t o = 0;
                    for (const unsigned char *q = (const unsigned char *)v; *q && o < sizeof r->msg - 4; q++)
                        if (*q >= 0x20 && *q != 0x7F) r->msg[o++] = (char)*q;
                    while (o && ((unsigned char)r->msg[o - 1] & 0xC0) == 0x80) o--;   /* ingen halve UTF-8-tegn */
                    if (o && ((unsigned char)r->msg[o - 1] & 0xC0) == 0xC0) o--;
                    r->msg[o] = 0;
                    if (msg_has_link(r->msg)) r->msg[0] = 0;   /* aldrig links: kun den faste download-adresse */
                }
            }
        }
        if (!e) break;
        p = e + 1;
    }
    return r->ok;
}

static int fetch(char *out, int cap, char *err, int errn)
{
    int rc = -1;
    HINTERNET s = NULL, c = NULL, r = NULL;
    wchar_t ua[64];
    _snwprintf(ua, 64, L"OneSFTP/%s", APP_VER);
    s = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) { snprintf(err, errn, "WinHTTP kunne ikke startes"); goto out; }
    WinHttpSetTimeouts(s, 5000, 5000, 5000, 5000);
    DWORD prot = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
    prot |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
    if (!WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &prot, sizeof prot)) {
        prot = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &prot, sizeof prot);
    }
    c = WinHttpConnect(s, UPD_HOST, UPD_PORT, 0);
    if (!c) { snprintf(err, errn, "kunne ikke forbinde til knuds.net"); goto out; }
    r = WinHttpOpenRequest(c, L"GET", UPD_PATH, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                           UPD_SECURE | WINHTTP_FLAG_REFRESH);
    if (!r) goto neterr;
    DWORD pol = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(r, WINHTTP_OPTION_REDIRECT_POLICY, &pol, sizeof pol);
    if (!WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(r, NULL))
        goto neterr;
    DWORD st = 0, sl = sizeof st;
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &st, &sl,
                        WINHTTP_NO_HEADER_INDEX);
    if (st != 200) { snprintf(err, errn, "knuds.net svarede med HTTP-status %lu", (unsigned long)st); goto out; }
    int len = 0;
    for (;;) {
        DWORD got = 0;
        if (len >= cap - 1) { snprintf(err, errn, "versionsfilen er for stor"); goto out; }
        if (!WinHttpReadData(r, out + len, (DWORD)(cap - 1 - len), &got)) goto neterr;
        if (!got) break;
        len += (int)got;
    }
    out[len] = 0;
    if ((int)strlen(out) != len) { snprintf(err, errn, "versionsfilen indeholder ugyldige tegn"); goto out; }
    rc = 0;
    goto out;
neterr:
    snprintf(err, errn, "netværksfejl %lu", (unsigned long)GetLastError());
out:
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    return rc;
}

static DWORD WINAPI upd_thread(LPVOID arg)
{
    UpdResult *r = arg;
    char *buf = malloc(UPD_MAX + 1);
    if (buf && !fetch(buf, UPD_MAX + 1, r->err, sizeof r->err)) {
        if (!upd_parse(buf, r)) snprintf(r->err, sizeof r->err, "versionsfilen kunne ikke forstås");
    }
    free(buf);
    if (!PostMessageW(g_hwndMain, WM_APP_UPDATE, 0, (LPARAM)r)) free(r);
    InterlockedExchange(&g_updBusy, 0);
    return 0;
}

static void ini_file(wchar_t *ini)
{
    wchar_t d[MAX_PATH];
    app_dir(d, MAX_PATH);
    _snwprintf(ini, MAX_PATH, L"%s\\settings.ini", d);
    ini[MAX_PATH - 1] = 0;
}

/* silent=1: automatisk ved start (højst én gang i døgnet); 0: Hjælp → Søg efter opdateringer; 2: fra Om-vinduet */
void update_check(int silent)
{
    wchar_t ini[MAX_PATH];
    ini_file(ini);
    if (silent == 1) {
        if (!g_set.updateCheck) return;
        wchar_t last[32];
        GetPrivateProfileStringW(L"Update", L"LastCheck", L"0", last, 32, ini);
        long long t = _wtoi64(last), now = (long long)time(NULL);
        if (t > 0 && now - t < UPD_INTERVAL && now >= t) return;
    }
    if (InterlockedExchange(&g_updBusy, 1)) return;
    wchar_t nowv[32];
    _snwprintf(nowv, 32, L"%lld", (long long)time(NULL));
    WritePrivateProfileStringW(L"Update", L"LastCheck", nowv, ini);
    UpdResult *r = calloc(1, sizeof *r);
    if (!r) { InterlockedExchange(&g_updBusy, 0); return; }
    r->silent = silent;
    applog("Søger efter opdateringer på knuds.net ...");
    HANDLE th = CreateThread(NULL, 0, upd_thread, r, 0, NULL);
    if (th) CloseHandle(th);
    else { free(r); InterlockedExchange(&g_updBusy, 0); }
}

/* kaldes i hovedtråden, når tjekket er færdigt (WM_APP_UPDATE) */
void update_result(LPARAM lp)
{
    UpdResult *r = (UpdResult *)lp;
    wchar_t ini[MAX_PATH];
    ini_file(ini);
    HWND owner = r->silent == 2 && about_hwnd() ? about_hwnd() : g_hwndMain;
    if (!r->ok) {
        applog("FEJL – opdateringstjek: %s", r->err[0] ? r->err : "ukendt fejl");
        if (r->silent == 2) {
            wchar_t t[300];
            wchar_t we[200];
            u2wb(r->err[0] ? r->err : "ukendt fejl", we, 200);
            _snwprintf(t, 300, L"Kunne ikke søge: %s. Prøv igen senere.", we);
            about_update_text(t);
        } else if (!r->silent) {
            wchar_t t[400];
            wchar_t we[200];
            u2wb(r->err, we, 200);
            _snwprintf(t, 400, L"Kunne ikke søge efter opdateringer: %s\n\nPrøv igen senere, eller se knuds.net.", we);
            msg_info(owner, L"Opdatering", t);
        }
        free(r);
        return;
    }
    int cur[3] = {0, 0, 0};
    upd_parse_version(APP_VER_A, cur);
    applog("Opdateringstjek: nyeste version er %s (denne er %s)", r->ver, APP_VER_A);
    if (!upd_newer(r->v, cur)) {
        if (r->silent == 2) {
            wchar_t t[200];
            _snwprintf(t, 200, L"✓ Du har den nyeste version (%s).", APP_VER);
            about_update_text(t);
        } else if (!r->silent) msg_info(g_hwndMain, L"Opdatering", L"Du har den nyeste version af OneSFTP.");
        free(r);
        return;
    }
    wchar_t skip[32], wver[32];
    u2wb(r->ver, wver, 32);
    GetPrivateProfileStringW(L"Update", L"SkipVersion", L"", skip, 32, ini);
    if (r->silent == 1 && !r->security && !wcscmp(skip, wver)) { free(r); return; }
    if (r->silent == 2) {
        wchar_t t[200];
        _snwprintf(t, 200, L"Version %s er klar%s.", wver, r->security ? L" – sikkerhedsopdatering" : L"");
        about_update_text(t);
    }

    wchar_t title[120], body[900], wmsg[400];
    u2wb(r->msg, wmsg, 400);
    _snwprintf(title, 120, r->security ? L"OneSFTP %s er klar – SIKKERHEDSOPDATERING" : L"OneSFTP %s er klar", wver);
    _snwprintf(body, 900, L"%s%sDu har version %s.\n\n%s", wmsg, wmsg[0] ? L"\n\n" : L"", APP_VER,
               r->security ? L"Den nye version retter sikkerhedshuller. Opdatér så hurtigt som muligt."
                           : L"\"Hent nu\" åbner download-linket på knuds.net i din browser.");
    TASKDIALOG_BUTTON btn[3] = {{100, L"Hent nu"}, {101, L"Senere"}, {102, L"Spring denne version over"}};
    TASKDIALOGCONFIG tc = {sizeof tc};
    tc.hwndParent = owner;
    tc.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    tc.pszWindowTitle = L"Ny version af OneSFTP";
    tc.pszMainIcon = r->security ? TD_WARNING_ICON : TD_INFORMATION_ICON;
    tc.pszMainInstruction = title;
    tc.pszContent = body;
    tc.pButtons = btn;
    tc.cButtons = r->security ? 2 : 3;               /* sikkerhed kan ikke springes over */
    tc.nDefaultButton = 100;
    int pressed = 0;
    if (FAILED(TaskDialogIndirect(&tc, &pressed, NULL, NULL))) pressed = 101;
    if (pressed == 100) {
        applog("Bruger valgte \"Hent nu\" – åbner %ls", UPD_DOWNLOAD);
        ShellExecuteW(owner, L"open", UPD_DOWNLOAD, NULL, NULL, SW_SHOWNORMAL);
    } else if (pressed == 102) applog("Bruger sprang version %s over", r->ver);
    if (pressed == 102) WritePrivateProfileStringW(L"Update", L"SkipVersion", wver, ini);
    free(r);
}
