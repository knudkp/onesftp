/*
 * OneSFTP - theme.c : Lyst (standard), mørkt og høj kontrast-tema
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Mørkt tema bruger Windows 10/11's egne mørke kontroltemaer (DarkMode_Explorer m.fl.),
 * mørk titellinje via DWM og en selvtegnet mørk menulinje.
 * Høj kontrast følger Windows' høj kontrast-farver, hvis de er slået til i Windows.
 */
#include "ui.h"
#include <uxtheme.h>
#include <dwmapi.h>

Theme g_th;

/* ---------- udokumenterede, men stabile uxtheme-funktioner (bruges også af Notepad++ m.fl.) ---------- */
typedef int (WINAPI *fnSetPreferredAppMode)(int);
typedef BOOL (WINAPI *fnAllowDarkModeForWindow)(HWND, BOOL);
typedef void (WINAPI *fnVoid)(void);
static fnSetPreferredAppMode pSetPreferredAppMode;
static fnAllowDarkModeForWindow pAllowDarkModeForWindow;
static fnVoid pFlushMenuThemes, pRefreshPolicy;

static void load_ux(void)
{
    static int done = 0;
    if (done) return;
    done = 1;
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    OSVERSIONINFOW vi = {sizeof vi};
    typedef LONG (WINAPI *fnRtl)(OSVERSIONINFOW *);
    fnRtl rtl = (fnRtl)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    if (!rtl || rtl(&vi) || vi.dwMajorVersion < 10 || vi.dwBuildNumber < 18362) return;   /* kræver Windows 10 1903+ */
    pRefreshPolicy = (fnVoid)(void *)GetProcAddress(ux, MAKEINTRESOURCEA(104));
    pAllowDarkModeForWindow = (fnAllowDarkModeForWindow)(void *)GetProcAddress(ux, MAKEINTRESOURCEA(133));
    pSetPreferredAppMode = (fnSetPreferredAppMode)(void *)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    pFlushMenuThemes = (fnVoid)(void *)GetProcAddress(ux, MAKEINTRESOURCEA(136));
}

static int windows_hc(void)
{
    HIGHCONTRASTW hc = {sizeof hc};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
}

/* ---------- pensler ---------- */
HBRUSH theme_brush(COLORREF c)
{
    static struct { COLORREF c; HBRUSH b; } cache[24];
    static int n = 0;
    for (int i = 0; i < n; i++) if (cache[i].c == c) return cache[i].b;
    HBRUSH b = CreateSolidBrush(c);
    if (n < 24) { cache[n].c = c; cache[n].b = b; n++; }
    return b;
}

/* de farver, brugeren selv kan ændre (Vis → Tema → Tilpas egne farver) */
COLORREF *theme_slot(Theme *t, int i)
{
    COLORREF *s[TH_NCOL] = {&t->bg, &t->fg, &t->panelBg, &t->panelFg, &t->hidden, &t->mark, &t->selBg, &t->selFg,
                            &t->selInBg, &t->pathActBg, &t->pathBg, &t->pathFg, &t->statusBg, &t->statusFg, &t->line};
    return i >= 0 && i < TH_NCOL ? s[i] : NULL;
}

void theme_base(int which, Theme *out)
{
    Theme save = g_th;
    memset(&g_th, 0, sizeof g_th);
    switch (which) {
    case TH_DARK:
        g_th.dark = 1;
        g_th.bg = RGB(32, 32, 32);
        g_th.fg = RGB(228, 228, 228);
        g_th.panelBg = RGB(25, 25, 25);
        g_th.panelFg = RGB(222, 222, 222);
        g_th.hidden = RGB(128, 128, 128);
        g_th.mark = RGB(255, 105, 97);
        g_th.pathActBg = RGB(28, 66, 104);
        g_th.pathBg = RGB(43, 43, 43);
        g_th.pathFg = RGB(240, 240, 240);
        g_th.selBg = RGB(0, 95, 170);
        g_th.selFg = RGB(255, 255, 255);
        g_th.selInBg = RGB(62, 62, 62);
        g_th.statusBg = RGB(38, 38, 38);
        g_th.statusFg = RGB(210, 210, 210);
        g_th.line = RGB(60, 60, 60);
        break;
    case TH_HC:                                    /* egen høj kontrast (sort/hvid/gul/cyan) */
        g_th.dark = 1;
        g_th.hc = 1;
        g_th.bg = RGB(0, 0, 0);
        g_th.fg = RGB(255, 255, 255);
        g_th.panelBg = RGB(0, 0, 0);
        g_th.panelFg = RGB(255, 255, 255);
        g_th.hidden = RGB(0, 255, 255);
        g_th.mark = RGB(255, 255, 0);
        g_th.pathActBg = RGB(255, 255, 0);
        g_th.pathBg = RGB(0, 0, 0);
        g_th.pathFg = RGB(255, 255, 255);
        g_th.selBg = RGB(26, 235, 255);
        g_th.selFg = RGB(0, 0, 0);
        g_th.selInBg = RGB(96, 96, 96);
        g_th.statusBg = RGB(0, 0, 0);
        g_th.statusFg = RGB(255, 255, 255);
        g_th.line = RGB(255, 255, 255);
        break;
    case TH_HC + 10:                               /* Windows' høj kontrast: brug systemfarverne */
        g_th.hc = 2;
        g_th.dark = GetRValue(GetSysColor(COLOR_WINDOW)) < 128;
        g_th.bg = GetSysColor(COLOR_BTNFACE);
        g_th.fg = GetSysColor(COLOR_BTNTEXT);
        g_th.panelBg = GetSysColor(COLOR_WINDOW);
        g_th.panelFg = GetSysColor(COLOR_WINDOWTEXT);
        g_th.hidden = GetSysColor(COLOR_GRAYTEXT);
        g_th.mark = GetSysColor(COLOR_HOTLIGHT);
        g_th.pathActBg = GetSysColor(COLOR_HIGHLIGHT);
        g_th.pathBg = GetSysColor(COLOR_WINDOW);
        g_th.pathFg = GetSysColor(COLOR_WINDOWTEXT);
        g_th.selBg = GetSysColor(COLOR_HIGHLIGHT);
        g_th.selFg = GetSysColor(COLOR_HIGHLIGHTTEXT);
        g_th.selInBg = GetSysColor(COLOR_BTNFACE);
        g_th.statusBg = GetSysColor(COLOR_BTNFACE);
        g_th.statusFg = GetSysColor(COLOR_BTNTEXT);
        g_th.line = GetSysColor(COLOR_WINDOWTEXT);
        break;
    default:                                       /* lyst */
        g_th.bg = GetSysColor(COLOR_BTNFACE);
        g_th.fg = GetSysColor(COLOR_BTNTEXT);
        g_th.panelBg = GetSysColor(COLOR_WINDOW);
        g_th.panelFg = GetSysColor(COLOR_WINDOWTEXT);
        g_th.hidden = RGB(128, 128, 128);
        g_th.mark = RGB(210, 0, 0);
        g_th.pathActBg = RGB(204, 228, 247);
        g_th.pathBg = GetSysColor(COLOR_WINDOW);
        g_th.pathFg = GetSysColor(COLOR_WINDOWTEXT);
        g_th.selBg = RGB(204, 232, 255);
        g_th.selFg = GetSysColor(COLOR_WINDOWTEXT);
        g_th.selInBg = RGB(217, 217, 217);
        g_th.statusBg = GetSysColor(COLOR_BTNFACE);
        g_th.statusFg = GetSysColor(COLOR_BTNTEXT);
        g_th.line = GetSysColor(COLOR_3DSHADOW);
    }
    Theme r = g_th;
    g_th = save;
    *out = r;
}

void theme_init(int which)
{
    load_ux();
    if (windows_hc()) which = TH_HC + 10;          /* Windows' egen høj kontrast går altid forud */
    if (which == TH_USER) {                        /* egne farver oven på lyst eller mørkt tema */
        theme_base(g_set.themeBase ? TH_DARK : TH_LIGHT, &g_th);
        g_th.user = 1;
        for (int i = 0; i < TH_NCOL; i++)
            if (!(g_set.userCol[i] & TH_UNSET)) *theme_slot(&g_th, i) = g_set.userCol[i];
    } else theme_base(which, &g_th);
    int darkmenus = g_th.dark && g_th.hc != 2;
    if (pSetPreferredAppMode) pSetPreferredAppMode(darkmenus ? 2 /*ForceDark*/ : 3 /*ForceLight*/);
    if (pRefreshPolicy) pRefreshPolicy();
    if (pFlushMenuThemes) pFlushMenuThemes();
}

int theme_custom(void) { return TH_OWN(); }

void theme_window(HWND h)
{
    BOOL d = g_th.dark;
    if (pAllowDarkModeForWindow) pAllowDarkModeForWindow(h, d);
    if (FAILED(DwmSetWindowAttribute(h, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &d, sizeof d)))
        DwmSetWindowAttribute(h, 19, &d, sizeof d);                 /* ældre Windows 10 */
    SetWindowPos(h, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
}

void theme_control(HWND c, int kind)
{
    int custom = TH_OWN();
    int darkui = g_th.dark && g_th.hc != 2;
    switch (kind) {
    case TC_LIST: {
        if (g_th.hc) SetWindowTheme(c, L"", L"");                    /* klassisk, så vores farver bruges helt */
        else SetWindowTheme(c, darkui ? L"DarkMode_Explorer" : L"Explorer", NULL);
        if (pAllowDarkModeForWindow) pAllowDarkModeForWindow(c, darkui);
        ListView_SetBkColor(c, g_th.panelBg);
        ListView_SetTextBkColor(c, g_th.panelBg);
        ListView_SetTextColor(c, g_th.panelFg);
        HWND hdr = ListView_GetHeader(c);
        if (hdr) {
            if (pAllowDarkModeForWindow) pAllowDarkModeForWindow(hdr, darkui);
            SetWindowTheme(hdr, darkui ? L"DarkMode_ItemsView" : (g_th.hc ? L"" : NULL), g_th.hc ? L"" : NULL);
            InvalidateRect(hdr, NULL, TRUE);
        }
        break;
    }
    case TC_EDIT:
        if (pAllowDarkModeForWindow) pAllowDarkModeForWindow(c, darkui);
        SetWindowTheme(c, darkui ? L"DarkMode_CFD" : NULL, NULL);
        break;
    case TC_BUTTON:
        if (pAllowDarkModeForWindow) pAllowDarkModeForWindow(c, darkui);
        SetWindowTheme(c, darkui ? L"DarkMode_Explorer" : (g_th.hc == 1 ? L"" : NULL), g_th.hc == 1 ? L"" : NULL);
        break;
    case TC_STATUS:
        if (custom) {
            SetWindowTheme(c, L"", L"");
            SendMessageW(c, SB_SETBKCOLOR, 0, (LPARAM)g_th.statusBg);
        } else {
            SetWindowTheme(c, NULL, NULL);
            SendMessageW(c, SB_SETBKCOLOR, 0, (LPARAM)CLR_DEFAULT);
        }
        break;
    }
    InvalidateRect(c, NULL, TRUE);
}

/* ---------- dialoger ---------- */
static BOOL CALLBACK theme_child(HWND c, LPARAM l)
{
    (void)l;
    wchar_t cls[32];
    GetClassNameW(c, cls, 32);
    int darkui = g_th.dark && g_th.hc != 2;
    if (!_wcsicmp(cls, L"Button")) {
        LONG st = GetWindowLongW(c, GWL_STYLE) & BS_TYPEMASK;
        int pushbtn = st == BS_PUSHBUTTON || st == BS_DEFPUSHBUTTON;
        if (pushbtn) theme_control(c, TC_BUTTON);
        else if (TH_OWN()) {
            SetWindowTheme(c, L"", L"");   /* afkrydsningsfelter: så teksten får vores farve */
            if (st == BS_GROUPBOX) {        /* gruppeoverskrift: erstat med et tekstfelt, der følger temaet */
                wchar_t t[128];
                GetWindowTextW(c, t, 128);
                if (t[0]) {
                    RECT r;
                    GetWindowRect(c, &r);
                    HWND parent = GetParent(c);
                    MapWindowPoints(NULL, parent, (POINT *)&r, 2);
                    HDC dc = GetDC(c);
                    HFONT f = (HFONT)SendMessageW(c, WM_GETFONT, 0, 0), of = SelectObject(dc, f);
                    SIZE sz;
                    GetTextExtentPoint32W(dc, t, (int)wcslen(t), &sz);
                    SelectObject(dc, of);
                    ReleaseDC(c, dc);
                    SetWindowTextW(c, L"");
                    SetWindowLongW(c, GWL_STYLE, GetWindowLongW(c, GWL_STYLE) | WS_CLIPSIBLINGS);
                    HWND lab = CreateWindowExW(0, L"STATIC", t, WS_CHILD | WS_VISIBLE | SS_NOPREFIX, r.left + 8, r.top,
                                               sz.cx + 6, sz.cy, parent, NULL, g_hInst, NULL);
                    SendMessageW(lab, WM_SETFONT, (WPARAM)f, FALSE);
                    SetWindowPos(lab, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
                    SetWindowPos(c, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                }
            }
        }
    } else if (!_wcsicmp(cls, L"Edit") || !_wcsicmp(cls, L"ComboBox") || !_wcsicmp(cls, L"ListBox")) {
        if (pAllowDarkModeForWindow) pAllowDarkModeForWindow(c, darkui);
        if (darkui) SetWindowTheme(c, !_wcsicmp(cls, L"ListBox") ? L"DarkMode_Explorer" : L"DarkMode_CFD", NULL);
    } else if (!_wcsicmp(cls, L"msctls_progress32") && TH_OWN()) {
        SetWindowTheme(c, L"", L"");
        SendMessageW(c, PBM_SETBKCOLOR, 0, (LPARAM)g_th.panelBg);
        SendMessageW(c, PBM_SETBARCOLOR, 0, (LPARAM)g_th.selBg);
    }
    return TRUE;
}

void theme_dialog(HWND h)
{
    if (!TH_OWN()) return;
    theme_window(h);
    EnumChildWindows(h, theme_child, 0);
    InvalidateRect(h, NULL, TRUE);
}

int theme_dlgmsg(HWND h, UINT m, WPARAM w, LPARAM l, INT_PTR *res)
{
    (void)h;
    (void)l;
    if (!TH_OWN()) return 0;
    switch (m) {
    case WM_CTLCOLORDLG:
        *res = (INT_PTR)theme_brush(g_th.bg);
        return 1;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        SetTextColor((HDC)w, g_th.fg);
        SetBkColor((HDC)w, g_th.bg);
        *res = (INT_PTR)theme_brush(g_th.bg);
        return 1;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        SetTextColor((HDC)w, g_th.panelFg);
        SetBkColor((HDC)w, g_th.panelBg);
        *res = (INT_PTR)theme_brush(g_th.panelBg);
        return 1;
    }
    return 0;
}

/* ---------- mørk menulinje (Win32-menulinjen tegnes ellers altid lys) ---------- */
#define WM_UAHDRAWMENU     0x0091
#define WM_UAHDRAWMENUITEM 0x0092
typedef union { struct { DWORD cx, cy; } rgsizeBar[2]; struct { DWORD cx, cy; } rgsizePopup[4]; } UAHMENUITEMMETRICS;
typedef struct { DWORD rgcx[4]; DWORD fUpdateMaxWidths : 2; } UAHMENUPOPUPMETRICS;
typedef struct { HMENU hmenu; HDC hdc; DWORD dwFlags; } UAHMENU;
typedef struct { int iPosition; UAHMENUITEMMETRICS umim; UAHMENUPOPUPMETRICS umpm; } UAHMENUITEM;
typedef struct { DRAWITEMSTRUCT dis; UAHMENU um; UAHMENUITEM umi; } UAHDRAWMENUITEM;

static void menubar_rect(HWND h, RECT *rc)
{
    MENUBARINFO mbi = {sizeof mbi};
    GetMenuBarInfo(h, OBJID_MENU, 0, &mbi);
    RECT wr;
    GetWindowRect(h, &wr);
    *rc = mbi.rcBar;
    OffsetRect(rc, -wr.left, -wr.top);
}

int theme_menubar(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT *res)
{
    if (!(g_th.dark || g_th.hc == 1 || g_th.user)) return 0;
    switch (m) {
    case WM_UAHDRAWMENU: {
        UAHMENU *um = (UAHMENU *)l;
        RECT rc;
        menubar_rect(h, &rc);
        FillRect(um->hdc, &rc, theme_brush(g_th.bg));
        *res = 1;
        return 1;
    }
    case WM_UAHDRAWMENUITEM: {
        UAHDRAWMENUITEM *di = (UAHDRAWMENUITEM *)l;
        wchar_t text[128] = L"";
        MENUITEMINFOW mi = {sizeof mi};
        mi.fMask = MIIM_STRING;
        mi.dwTypeData = text;
        mi.cch = 127;
        GetMenuItemInfoW(di->um.hmenu, di->umi.iPosition, TRUE, &mi);
        UINT st = di->dis.itemState;
        COLORREF bg = g_th.bg, fg = g_th.fg;
        if (st & (ODS_HOTLIGHT | ODS_SELECTED)) {
            int own = g_th.hc || g_th.user;
            bg = own ? g_th.selBg : RGB(65, 65, 65);
            fg = own ? g_th.selFg : g_th.fg;
        }
        if (st & (ODS_INACTIVE | ODS_DISABLED | ODS_GRAYED)) fg = g_th.hidden;
        FillRect(di->um.hdc, &di->dis.rcItem, theme_brush(bg));
        SetBkMode(di->um.hdc, TRANSPARENT);
        SetTextColor(di->um.hdc, fg);
        DrawTextW(di->um.hdc, text, -1, &di->dis.rcItem,
                  DT_CENTER | DT_SINGLELINE | DT_VCENTER | ((st & ODS_NOACCEL) ? DT_HIDEPREFIX : 0));
        *res = 1;
        return 1;
    }
    case WM_NCPAINT:
    case WM_NCACTIVATE: {
        *res = DefWindowProcW(h, m, w, l);
        /* fjern den lyse streg under menulinjen */
        RECT rc, cr;
        menubar_rect(h, &rc);
        GetClientRect(h, &cr);
        MapWindowPoints(h, NULL, (POINT *)&cr, 2);
        RECT wr;
        GetWindowRect(h, &wr);
        OffsetRect(&cr, -wr.left, -wr.top);
        RECT line = {cr.left, cr.top - 1, cr.right, cr.top};
        HDC dc = GetWindowDC(h);
        FillRect(dc, &line, theme_brush(g_th.bg));
        ReleaseDC(h, dc);
        return 1;
    }
    }
    return 0;
}
