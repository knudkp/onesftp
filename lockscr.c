/* lockscr.c – skærmlås (Ctrl+Alt+L)
 *
 * Låser OneSFTP's vindue, mens overførsler fortsætter i baggrunden:
 *   - alt indhold skjules (paneler, menu, statuslinje, andre OneSFTP-vinduer og titlen med servernavn)
 *   - kun fremskridtet vises (procent, antal filer – ingen filnavne)
 *   - programmet kan ikke lukkes, før det er låst op (men Windows kan stadig lukke ned)
 *
 * Lås op med (Indstillinger → Sikkerhed → Adgangskoder og låsning):
 *   0  Windows Hello – fingeraftryk, ansigt eller pinkode (WinRT UserConsentVerifier).
 *      OneSFTP gemmer intet; Windows bekræfter, at det er dig.
 *   1  master-adgangskoden (Argon2id, som boksen)
 *   2  egen låsekode (Argon2id, 256 MiB – kun hashen gemmes)
 * Findes den valgte måde ikke på pc'en, bruges den næste, der findes.
 * Forkerte forsøg giver en voksende ventetid (efter 3 forsøg: 1, 2, 4 … højst 300 sek.).
 */
#include "onesftp.h"
#include "ui.h"
#include "resource.h"
#include <shellapi.h>

/* ================= Windows Hello via WinRT ================= */
typedef struct OSHSTR_ *OSHSTR;
typedef HRESULT(WINAPI *PFN_RoGetActivationFactory)(OSHSTR, REFIID, void **);
typedef HRESULT(WINAPI *PFN_WindowsCreateString)(const wchar_t *, UINT32, OSHSTR *);
typedef HRESULT(WINAPI *PFN_WindowsDeleteString)(OSHSTR);

/* IID'er: interop-grænsefladen fra Windows SDK (userconsentverifierinterop.h), statics fra
   Windows.Security.Credentials.UI, og IAsyncOperation<UserConsentVerificationResult> er udregnet efter
   WinRT's algoritme (kontrolleret mod det kendte IID for IAsyncOperation<bool>). */
static const GUID IID_UCVInterop = {0x39e050c3, 0x4e74, 0x441a, {0x8d, 0xc0, 0xb8, 0x11, 0x04, 0xdf, 0x94, 0x9c}};
static const GUID IID_UCVStatics = {0xaf4f3f91, 0x564c, 0x4ddc, {0xb8, 0xb5, 0x97, 0x34, 0x47, 0x62, 0x7c, 0x65}};
static const GUID IID_AsyncOpResult = {0xfd596ffd, 0x2318, 0x558f, {0x9d, 0xbe, 0xd2, 0x1d, 0xf4, 0x37, 0x64, 0xa5}};
static const GUID IID_AsyncInfoX = {0x00000036, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

#define INSP_METHODS                                                        \
    HRESULT(STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);    \
    ULONG(STDMETHODCALLTYPE *AddRef)(void *);                               \
    ULONG(STDMETHODCALLTYPE *Release)(void *);                              \
    HRESULT(STDMETHODCALLTYPE *GetIids)(void *, ULONG *, IID **);           \
    HRESULT(STDMETHODCALLTYPE *GetRuntimeClassName)(void *, OSHSTR *);      \
    HRESULT(STDMETHODCALLTYPE *GetTrustLevel)(void *, int *);

typedef struct { INSP_METHODS } InspVtbl;
typedef struct { const InspVtbl *v; } Insp;
typedef struct {
    INSP_METHODS
    HRESULT(STDMETHODCALLTYPE *RequestVerificationForWindowAsync)(void *, HWND, OSHSTR, REFIID, void **);
} InteropVtbl;
typedef struct {
    INSP_METHODS
    HRESULT(STDMETHODCALLTYPE *CheckAvailabilityAsync)(void *, void **);
    HRESULT(STDMETHODCALLTYPE *RequestVerificationAsync)(void *, OSHSTR, void **);
} StaticsVtbl;
typedef struct {
    INSP_METHODS
    HRESULT(STDMETHODCALLTYPE *put_Completed)(void *, void *);
    HRESULT(STDMETHODCALLTYPE *get_Completed)(void *, void **);
    HRESULT(STDMETHODCALLTYPE *GetResults)(void *, int *);
} AsyncOpVtbl;
typedef struct {
    INSP_METHODS
    HRESULT(STDMETHODCALLTYPE *get_Id)(void *, UINT32 *);
    HRESULT(STDMETHODCALLTYPE *get_Status)(void *, int *);
    HRESULT(STDMETHODCALLTYPE *get_ErrorCode)(void *, HRESULT *);
    HRESULT(STDMETHODCALLTYPE *Cancel)(void *);
    HRESULT(STDMETHODCALLTYPE *Close)(void *);
} AsyncInfoVtbl;

static PFN_RoGetActivationFactory pRoGetActivationFactory;
static PFN_WindowsCreateString pWindowsCreateString;
static PFN_WindowsDeleteString pWindowsDeleteString;

static int winrt_load(void)
{
    static int tried, ok;
    if (tried) return ok;
    tried = 1;
    HMODULE m = LoadLibraryExW(L"combase.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m) return 0;
    pRoGetActivationFactory = (PFN_RoGetActivationFactory)(void *)GetProcAddress(m, "RoGetActivationFactory");
    pWindowsCreateString = (PFN_WindowsCreateString)(void *)GetProcAddress(m, "WindowsCreateString");
    pWindowsDeleteString = (PFN_WindowsDeleteString)(void *)GetProcAddress(m, "WindowsDeleteString");
    ok = pRoGetActivationFactory && pWindowsCreateString && pWindowsDeleteString;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);   /* S_FALSE, hvis den allerede er sat op */
    return ok;
}

static void *winrt_factory(const GUID *iid)
{
    static const wchar_t cls[] = L"Windows.Security.Credentials.UI.UserConsentVerifier";
    OSHSTR hs = NULL;
    void *f = NULL;
    if (!winrt_load() || pWindowsCreateString(cls, (UINT32)wcslen(cls), &hs)) return NULL;
    if (pRoGetActivationFactory(hs, iid, &f)) f = NULL;
    pWindowsDeleteString(hs);
    return f;
}

/* Vent på en asynkron WinRT-operation, mens vinduerne holdes i live (overførslerne opdaterer stadig).
   1 = færdig, 0 = fejl/annulleret */
static int winrt_wait(void *op)
{
    void *info = NULL;
    if (((Insp *)op)->v->QueryInterface(op, &IID_AsyncInfoX, &info) || !info) return 0;
    const AsyncInfoVtbl *iv = *(const AsyncInfoVtbl **)info;
    int st = 0;
    for (;;) {
        if (iv->get_Status(info, &st)) { st = 3; break; }
        if (st != 0) break;                           /* 0 = Started */
        MsgWaitForMultipleObjectsEx(0, NULL, 50, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) { PostQuitMessage((int)m.wParam); iv->Release(info); return 0; }
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    iv->Release(info);
    return st == 1;                                    /* 1 = Completed */
}

/* 1 = Windows Hello er klar på denne pc. Svaret huskes et minut. */
static int hello_available(void)
{
    static int cached = -1;
    static DWORD at;
    if (cached >= 0 && GetTickCount() - at < 60000) return cached;
    int r = 0;
    void *f = winrt_factory(&IID_UCVStatics);
    if (f) {
        void *op = NULL;
        if (!(*(const StaticsVtbl **)f)->CheckAvailabilityAsync(f, &op) && op) {
            int res = -1;
            if (winrt_wait(op) && !(*(const AsyncOpVtbl **)op)->GetResults(op, &res)) r = res == 0;   /* 0 = Available */
            (*(const AsyncOpVtbl **)op)->Release(op);
        }
        (*(const StaticsVtbl **)f)->Release(f);
    }
    cached = r;
    at = GetTickCount();
    return r;
}

/* 0 = bekræftet, 1 = annulleret/afvist, 2 = ikke tilgængelig, -1 = fejl */
static int hello_verify(HWND owner, const wchar_t *msg)
{
    void *f = winrt_factory(&IID_UCVInterop);
    if (!f) return 2;
    OSHSTR hs = NULL;
    int r = -1;
    if (!pWindowsCreateString(msg, (UINT32)wcslen(msg), &hs)) {
        void *op = NULL;
        if (!(*(const InteropVtbl **)f)->RequestVerificationForWindowAsync(f, owner, hs, &IID_AsyncOpResult, &op) && op) {
            int res = -1;
            if (winrt_wait(op) && !(*(const AsyncOpVtbl **)op)->GetResults(op, &res)) {
                /* 0 Verified, 1 DeviceNotPresent, 2 NotConfiguredForUser, 3 DisabledByPolicy,
                   4 DeviceBusy, 5 RetriesExhausted, 6 Canceled */
                r = res == 0 ? 0 : (res >= 1 && res <= 3) ? 2 : 1;
            }
            (*(const AsyncOpVtbl **)op)->Release(op);
        }
        pWindowsDeleteString(hs);
    }
    (*(const InteropVtbl **)f)->Release(f);
    return r;
}

/* ================= Selve låsen ================= */
enum { M_HELLO = 0, M_MASTER = 1, M_CODE = 2, M_NONE = -1 };

static int g_locked, g_method, g_fails, g_busy;
static DWORD g_waitUntil;
static HWND g_cur, g_edit, g_btn, g_alt;
static HMENU g_menu;
static int g_mainWasEnabled;
static HWND g_hidTop[64], g_hidChild[96];
static int g_nTop, g_nChild;
static HHOOK g_cbt;
static wchar_t g_prog[300], g_msg[300], g_why[200];
static int g_progPct = -1;
static HFONT g_fTitle, g_fText;
static ScrLockHooks g_hooks;

#define CUR_TIMER 0x5C1
#define ID_EDIT 101
#define ID_BTN 102
#define ID_ALT 103

int scrlock_active(void) { return g_locked; }

void scrlock_init(const ScrLockHooks *h) { if (h) g_hooks = *h; }

static int method_ok(int m)
{
    switch (m) {
    case M_HELLO: return hello_available();
    case M_MASTER: return vault_enabled();
    case M_CODE: return lockcode_present();
    }
    return 0;
}

/* den valgte måde, ellers den næste, der findes på pc'en */
static int pick_method(void)
{
    int want = g_set.lockAuth;
    if (want < 0 || want > 2) want = 0;
    if (method_ok(want)) return want;
    static const int order[] = {M_HELLO, M_MASTER, M_CODE};
    for (int i = 0; i < 3; i++)
        if (order[i] != want && method_ok(order[i])) return order[i];
    return M_NONE;
}

/* den anden måde (knappen "Brug … i stedet") */
static int alt_method(void)
{
    if (g_method == M_HELLO) return vault_enabled() ? M_MASTER : lockcode_present() ? M_CODE : M_NONE;
    return hello_available() ? M_HELLO : M_NONE;
}

/* Vælg/skift låsekode (2 gange, mindst 6 tegn). 1 = gemt */
int scrlock_choose_code(HWND owner)
{
    wchar_t a[128] = L"", b[128] = L"";
    int ok = 0;
    if (dlg_input(owner, L"Låsekode til skærmlåsen",
                  L"Vælg en låsekode (mindst 6 tegn). Den bruges til at låse OneSFTP op, hvis Windows Hello ikke findes.", a, 128,
                  IN_PASSWORD) &&
        dlg_input(owner, L"Låsekode til skærmlåsen", L"Skriv låsekoden igen:", b, 128, IN_PASSWORD)) {
        if (wcscmp(a, b)) msg_error(owner, L"Låsekode", "De to koder er ikke ens. Låsekoden er ikke ændret.");
        else if (wcslen(a) < 6) msg_error(owner, L"Låsekode", "Låsekoden skal være mindst 6 tegn.");
        else if (lockcode_set(a)) msg_error(owner, L"Låsekode", "Låsekoden kunne ikke gemmes.");
        else ok = 1;
    }
    SecureZeroMemory(a, sizeof a);
    SecureZeroMemory(b, sizeof b);
    return ok;
}

static int dpi_s(int x) { return MulDiv(x, (int)GetDpiForWindow(g_hwndMain), 96); }

static void cur_fonts(void)
{
    if (g_fTitle) DeleteObject(g_fTitle);
    if (g_fText) DeleteObject(g_fText);
    NONCLIENTMETRICSW nm = {sizeof nm};
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof nm, &nm, 0);
    LOGFONTW lf = nm.lfMessageFont;
    lf.lfHeight = -dpi_s(12);
    g_fText = CreateFontIndirectW(&lf);
    lf.lfHeight = -dpi_s(22);
    lf.lfWeight = FW_SEMIBOLD;
    g_fTitle = CreateFontIndirectW(&lf);
}

static const wchar_t *method_hint(void)
{
    switch (g_method) {
    case M_HELLO: return L"Lås op med Windows Hello (fingeraftryk, ansigt eller pinkode).";
    case M_MASTER: return L"Skriv din master-adgangskode for at låse op.";
    default: return L"Skriv din låsekode for at låse op.";
    }
}

static void cur_layout(void)
{
    if (!g_cur) return;
    RECT r;
    GetClientRect(g_hwndMain, &r);
    MoveWindow(g_cur, 0, 0, r.right, r.bottom, TRUE);
    int cx = r.right / 2, cy = r.bottom / 2, w = dpi_s(280), h = dpi_s(28);
    int needEdit = g_method != M_HELLO;
    ShowWindow(g_edit, needEdit ? SW_SHOW : SW_HIDE);
    MoveWindow(g_edit, cx - w / 2, cy - dpi_s(8), w, h, TRUE);
    MoveWindow(g_btn, cx - w / 2, cy + (needEdit ? dpi_s(28) : -dpi_s(8)), w, dpi_s(32), TRUE);
    int am = alt_method();
    ShowWindow(g_alt, am != M_NONE ? SW_SHOW : SW_HIDE);
    MoveWindow(g_alt, cx - w / 2, cy + (needEdit ? dpi_s(66) : dpi_s(30)), w, dpi_s(26), TRUE);
    SetWindowTextW(g_btn, TR(g_method == M_HELLO ? L"Lås op med &Windows Hello" : L"&Lås op"));
    SetWindowTextW(g_alt, TR(am == M_HELLO ? L"Brug Windows Hello i stedet" : am == M_MASTER ? L"Brug master-adgangskoden i stedet"
                                                                                                : L"Brug låsekoden i stedet"));
    InvalidateRect(g_cur, NULL, TRUE);
}

static void cur_paint(HWND h, HDC dc)
{
    RECT r;
    GetClientRect(h, &r);
    COLORREF bg = TH_OWN() ? g_th.bg : GetSysColor(COLOR_WINDOW), fg = TH_OWN() ? g_th.fg : GetSysColor(COLOR_WINDOWTEXT);
    FillRect(dc, &r, theme_brush(bg));
    int cx = r.right / 2, cy = r.bottom / 2;
    SHSTOCKICONINFO si = {sizeof si};
    int s = dpi_s(48);
    if (SUCCEEDED(SHGetStockIconInfo(SIID_LOCK, SHGSI_ICON | SHGSI_LARGEICON, &si)) && si.hIcon) {
        DrawIconEx(dc, cx - s / 2, cy - dpi_s(150), si.hIcon, s, s, 0, NULL, DI_NORMAL);
        DestroyIcon(si.hIcon);
    } else {                                           /* intet hængelås-ikon: brug programmets eget */
        HICON ic = (HICON)LoadImageW(g_hInst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, s, s, 0);
        if (ic) {
            DrawIconEx(dc, cx - s / 2, cy - dpi_s(150), ic, s, s, 0, NULL, DI_NORMAL);
            DestroyIcon(ic);
        }
    }
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, fg);
    HGDIOBJ of = SelectObject(dc, g_fTitle);
    RECT t = {0, cy - dpi_s(96), r.right, cy - dpi_s(64)};
    DrawTextW(dc, TR(L"OneSFTP er låst"), -1, &t, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SelectObject(dc, g_fText);
    t.top = cy - dpi_s(60);
    t.bottom = cy - dpi_s(20);
    DrawTextW(dc, TR(method_hint()), -1, &t, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
    /* fremskridt og beskeder under knapperne */
    int y = cy + dpi_s(g_method != M_HELLO ? 104 : 70);
    RECT p = {dpi_s(20), y, r.right - dpi_s(20), y + dpi_s(20)};
    SetTextColor(dc, TH_OWN() ? g_th.hidden : GetSysColor(COLOR_GRAYTEXT));
    wchar_t pl[400];
    if (g_progPct >= 0) _snwprintf(pl, 400, TR(L"Overførslen kører videre: %d %% – %s"), g_progPct, g_prog);
    else wcpy(pl, TR(L"Ingen overførsel i gang."), 400);
    pl[399] = 0;
    DrawTextW(dc, pl, -1, &p, DT_CENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (g_msg[0]) {
        OffsetRect(&p, 0, dpi_s(24));
        SetTextColor(dc, RGB(220, 38, 38));
        DrawTextW(dc, g_msg, -1, &p, DT_CENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    SelectObject(dc, of);
}

static void set_msg(const wchar_t *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(g_msg, 299, TR(fmt), ap);
    va_end(ap);
    g_msg[299] = 0;
    if (g_cur) InvalidateRect(g_cur, NULL, TRUE);
}

static BOOL CALLBACK hide_top(HWND w, LPARAM l)
{
    (void)l;
    wchar_t cls[64];
    GetClassNameW(w, cls, 64);
    /* kun rigtige vinduer (dialoger, beskeder, log, viser) – ikke værktøjstip, menuer og IME */
    int real = !wcscmp(cls, L"#32770") || (GetWindowLongW(w, GWL_STYLE) & WS_CAPTION) == WS_CAPTION;
    if (!wcscmp(cls, L"tooltips_class32") || !wcscmp(cls, L"#32768")) real = 0;
    for (int i = 0; i < g_nTop; i++)
        if (g_hidTop[i] == w) real = 0;
    if (w != g_hwndMain && real && IsWindowVisible(w) && g_nTop < 64) {
        ShowWindow(w, SW_HIDE);
        g_hidTop[g_nTop++] = w;
    }
    return TRUE;
}

/* nye vinduer (fx en besked, når en overførsel er færdig) skjules, til der er låst op */
static void sweep(void)
{
    EnumThreadWindows(GetCurrentThreadId(), hide_top, 0);
}

static LRESULT CALLBACK cbt_proc(int code, WPARAM w, LPARAM l)
{
    if (code == HCBT_ACTIVATE && g_locked && g_cur && (HWND)w != g_hwndMain && !IsChild(g_hwndMain, (HWND)w))
        PostMessageW(g_cur, WM_APP + 1, 0, 0);       /* skjul det med det samme */
    return CallNextHookEx(g_cbt, code, w, l);
}

static void do_unlock(int how);

static void try_unlock(void)
{
    if (g_busy) return;
    DWORD now = GetTickCount();
    if (g_waitUntil && (int)(g_waitUntil - now) > 0) {
        set_msg(L"Vent %u sek. før næste forsøg.", (unsigned)((g_waitUntil - now + 999) / 1000));
        return;
    }
    g_busy = 1;
    EnableWindow(g_btn, FALSE);
    int ok = 0;
    if (g_method == M_HELLO) {
        set_msg(L"");
        int r = hello_verify(g_hwndMain, TR(L"Lås OneSFTP op"));
        if (r == 0) ok = 1;
        else if (r == 2) {
            int am = alt_method();
            if (am != M_NONE) {
                g_method = am;
                cur_layout();
                SetFocus(g_edit);
                set_msg(L"Windows Hello er ikke tilgængelig – brug koden i stedet.");
            } else set_msg(L"Windows Hello er ikke tilgængelig på denne pc.");
            g_busy = 0;
            EnableWindow(g_btn, TRUE);
            return;
        } else if (r == 1) {
            set_msg(L"Annulleret – OneSFTP er stadig låst.");
            g_busy = 0;
            EnableWindow(g_btn, TRUE);
            return;
        }
    } else {
        wchar_t pw[256];
        GetWindowTextW(g_edit, pw, 256);
        SetWindowTextW(g_edit, L"");
        if (pw[0]) {
            HCURSOR oc = SetCursor(LoadCursor(NULL, IDC_WAIT));
            ok = g_method == M_MASTER ? vault_unlock(pw) == 0 : lockcode_check(pw) == 0;
            SetCursor(oc);
        }
        SecureZeroMemory(pw, sizeof pw);
    }
    g_busy = 0;
    EnableWindow(g_btn, TRUE);
    if (ok) { do_unlock(g_method); return; }
    g_fails++;
    applogx(LC_SECURITY, LOG_WARN, "Skærmlås: forkert kode eller afvist bekræftelse (forsøg %d)", g_fails);
    if (g_fails >= 3) {
        unsigned s = 1u << (g_fails - 3 > 8 ? 9 : g_fails - 3);
        if (s > 300) s = 300;
        g_waitUntil = GetTickCount() + s * 1000u;
        set_msg(L"Forkert – vent %u sek. før næste forsøg.", s);
    } else set_msg(L"Forkert – prøv igen.");
    if (g_method != M_HELLO) SetFocus(g_edit);
}

static LRESULT CALLBACK edit_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)ref;
    if (m == WM_KEYDOWN && w == VK_RETURN) { try_unlock(); return 0; }
    if (m == WM_CHAR && (w == L'\r' || w == L'\n')) return 0;
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, edit_sub, id);
    return DefSubclassProc(h, m, w, l);
}

static LRESULT CALLBACK cur_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        cur_paint(h, dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORBTN:
        if (TH_OWN()) {
            SetTextColor((HDC)w, g_th.fg);
            SetBkColor((HDC)w, m == WM_CTLCOLOREDIT ? g_th.panelBg : g_th.bg);
            return (LRESULT)theme_brush(m == WM_CTLCOLOREDIT ? g_th.panelBg : g_th.bg);
        }
        break;
    case WM_COMMAND:
        if (LOWORD(w) == ID_BTN || LOWORD(w) == IDOK) { try_unlock(); return 0; }
        if (LOWORD(w) == ID_ALT) {
            int am = alt_method();
            if (am != M_NONE) {
                g_method = am;
                set_msg(L"");
                cur_layout();
                SetFocus(g_method == M_HELLO ? g_btn : g_edit);
            }
            return 0;
        }
        break;
    case WM_TIMER:
        if (w == CUR_TIMER) {
            sweep();
            if (g_waitUntil && (int)(g_waitUntil - GetTickCount()) <= 0) {
                g_waitUntil = 0;
                set_msg(L"");
            }
            if (g_hooks.progress) {
                int pct = -1;
                wchar_t t[300];
                t[0] = 0;
                g_hooks.progress(&pct, t, 300);
                if (pct != g_progPct || wcscmp(t, g_prog)) {
                    g_progPct = pct;
                    wcpy(g_prog, t, 300);
                    InvalidateRect(h, NULL, TRUE);
                }
            }
        }
        return 0;
    case WM_APP + 1:
        sweep();
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static BOOL CALLBACK hide_child(HWND c, LPARAM l)
{
    (void)l;
    if (GetParent(c) == g_hwndMain && c != g_cur && IsWindowVisible(c) && g_nChild < 96) {
        ShowWindow(c, SW_HIDE);
        g_hidChild[g_nChild++] = c;
    }
    return TRUE;
}

/* Lås. interactive=1: brugeren har selv bedt om det (må spørge om en låsekode).
   0 = låst, -1 = ingen måde at låse op på (ikke låst) */
int scrlock_engage(const wchar_t *why, int interactive)
{
    if (g_locked || !g_hwndMain) return 0;
    g_method = pick_method();
    if (g_method == M_NONE) {
        if (!interactive || !scrlock_choose_code(g_hwndMain)) {
            applogx(LC_SECURITY, LOG_WARN, "Skærmlås: kunne ikke låse – vælg en låsekode, eller sæt Windows Hello op");
            return -1;
        }
        g_method = M_CODE;
    }
    static int reg;
    if (!reg) {
        WNDCLASSW wc = {0};
        wc.lpfnWndProc = cur_proc;
        wc.hInstance = g_hInst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = L"OneSFTPSkaermlaas";
        RegisterClassW(&wc);
        reg = 1;
    }
    g_locked = 1;
    g_fails = 0;
    g_waitUntil = 0;
    g_msg[0] = 0;
    g_progPct = -1;
    g_prog[0] = 0;
    wcpy(g_why, why ? why : L"", 200);
    /* skjul alle andre OneSFTP-vinduer (dialoger, log, fremskridt, viser) */
    g_nTop = 0;
    sweep();
    g_mainWasEnabled = IsWindowEnabled(g_hwndMain);
    EnableWindow(g_hwndMain, TRUE);
    g_menu = GetMenu(g_hwndMain);
    SetMenu(g_hwndMain, NULL);
    g_nChild = 0;
    EnumChildWindows(g_hwndMain, hide_child, 0);
    SetWindowTextW(g_hwndMain, TR(L"OneSFTP – låst"));
    cur_fonts();
    RECT r;
    GetClientRect(g_hwndMain, &r);
    g_cur = CreateWindowExW(WS_EX_CONTROLPARENT, L"OneSFTPSkaermlaas", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, r.right,
                            r.bottom, g_hwndMain, NULL, g_hInst, NULL);
    g_edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL, 0, 0, 10, 10, g_cur,
                             (HMENU)(INT_PTR)ID_EDIT, g_hInst, NULL);
    g_btn = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 0, 10, 10, g_cur,
                            (HMENU)(INT_PTR)ID_BTN, g_hInst, NULL);
    g_alt = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON | BS_FLAT, 0, 0, 10, 10, g_cur,
                            (HMENU)(INT_PTR)ID_ALT, g_hInst, NULL);
    SendMessageW(g_edit, EM_SETPASSWORDCHAR, 0x25CF, 0);
    SendMessageW(g_edit, EM_LIMITTEXT, 255, 0);
    SendMessageW(g_edit, WM_SETFONT, (WPARAM)g_fText, FALSE);
    SendMessageW(g_btn, WM_SETFONT, (WPARAM)g_fText, FALSE);
    SendMessageW(g_alt, WM_SETFONT, (WPARAM)g_fText, FALSE);
    SetWindowSubclass(g_edit, edit_sub, 1, 0);
    theme_control(g_edit, TC_EDIT);
    theme_control(g_btn, TC_BUTTON);
    theme_control(g_alt, TC_BUTTON);
    cur_layout();
    SetFocus(g_method == M_HELLO ? g_btn : g_edit);
    SetTimer(g_cur, CUR_TIMER, 400, NULL);
    g_cbt = SetWindowsHookExW(WH_CBT, cbt_proc, NULL, GetCurrentThreadId());
    applogx(LC_SECURITY, LOG_INFO, "Skærmlås: OneSFTP er låst (%ls) – overførsler fortsætter", g_why);
    return 0;
}

static void do_unlock(int how)
{
    static const char *const hn[] = {"Windows Hello", "master-adgangskoden", "låsekoden"};
    if (!g_locked) return;
    if (g_cbt) UnhookWindowsHookEx(g_cbt);
    g_cbt = NULL;
    KillTimer(g_cur, CUR_TIMER);
    DestroyWindow(g_cur);
    g_cur = g_edit = g_btn = g_alt = NULL;
    g_locked = 0;
    if (g_menu) SetMenu(g_hwndMain, g_menu);
    g_menu = NULL;
    for (int i = 0; i < g_nChild; i++)
        if (IsWindow(g_hidChild[i])) ShowWindow(g_hidChild[i], SW_SHOWNA);
    for (int i = 0; i < g_nTop; i++)
        if (IsWindow(g_hidTop[i])) ShowWindow(g_hidTop[i], SW_SHOWNA);
    g_nChild = g_nTop = 0;
    g_msg[0] = 0;
    applogx(LC_SECURITY, LOG_INFO, "Skærmlås: låst op med %s", how >= 0 && how <= 2 ? hn[how] : "?");
    if (g_hooks.after_unlock) g_hooks.after_unlock(g_mainWasEnabled);
    DrawMenuBar(g_hwndMain);
}

/* WM_SIZE i hovedvinduet */
void scrlock_resize(void)
{
    if (g_locked) cur_layout();
}

/* Beskeder i hovedløkken. 1 = håndteret (send ikke videre) */
int scrlock_msg(MSG *m)
{
    if (!g_locked || !g_cur) return 0;
    if (IsDialogMessageW(g_cur, m)) return 1;   /* Tab mellem felterne */
    return 0;
}
