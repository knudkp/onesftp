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
#include <math.h>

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
    COLORREF ac;
    g_th.accent = 0;
    if (!g_th.hc && accent_get(&ac)) {             /* accentfarve: markering og aktiv stilinje */
        g_th.accent = 1;
        if (g_th.dark) {
            g_th.selBg = RGB(GetRValue(ac) * 6 / 10, GetGValue(ac) * 6 / 10, GetBValue(ac) * 6 / 10);
            g_th.selFg = RGB(255, 255, 255);
            g_th.pathActBg = RGB((GetRValue(ac) * 4 + 32 * 6) / 10, (GetGValue(ac) * 4 + 32 * 6) / 10, (GetBValue(ac) * 4 + 32 * 6) / 10);
        } else {
            g_th.selBg = RGB(GetRValue(ac) + (255 - GetRValue(ac)) * 72 / 100, GetGValue(ac) + (255 - GetGValue(ac)) * 72 / 100,
                             GetBValue(ac) + (255 - GetBValue(ac)) * 72 / 100);
            g_th.selFg = GetSysColor(COLOR_WINDOWTEXT);
            g_th.pathActBg = RGB(GetRValue(ac) + (255 - GetRValue(ac)) * 80 / 100, GetGValue(ac) + (255 - GetGValue(ac)) * 80 / 100,
                                 GetBValue(ac) + (255 - GetBValue(ac)) * 80 / 100);
        }
    }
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

/* ================= Grøn Forbind-knap =================
   Grøn baggrund (#15803D, kontrast 5:1 mod hvid tekst – WCAG AA) med en svag, "åndende"
   glød i kanten – som en CSS box-shadow-animation. Glødens styrke følger en blød sinuskurve
   (periode ca. 2,6 s). Er Windows' "Vis animationer" slået fra, står gløden stille.
   Høj kontrast: ingen grøn – så følger knappen systemets farver. */
#define GREEN_BG     RGB(21, 128, 61)
#define GREEN_BG_HOT RGB(22, 101, 52)
#define GREEN_GLOW   RGB(74, 222, 128)
#define GREEN_TIMER  0x6E21
#define RED_BG       RGB(185, 28, 28)
#define RED_BG_HOT   RGB(153, 27, 27)
#define RED_GLOW     RGB(252, 129, 129)

static COLORREF mix(COLORREF a, COLORREF b, double t)
{
    return RGB((int)(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t), (int)(GetGValue(a) + (GetGValue(b) - GetGValue(a)) * t),
               (int)(GetBValue(a) + (GetBValue(b) - GetBValue(a)) * t));
}

static int green_animate(void)
{
    BOOL on = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
    return on;
}

static double green_phase(void)          /* 0..1, blød puls */
{
    if (!green_animate()) return 0.35;
    double t = (double)(GetTickCount() % 2600) / 2600.0;
    return 0.5 - 0.5 * cos(t * 6.283185307);
}

static void green_paint(HWND h, HDC dc, int red)
{
    COLORREF C_BG = red ? RED_BG : GREEN_BG, C_HOT = red ? RED_BG_HOT : GREEN_BG_HOT, C_GLOW = red ? RED_GLOW : GREEN_GLOW;
    RECT r;
    GetClientRect(h, &r);
    int dpi = (int)GetDpiForWindow(h);
    int s1 = MulDiv(1, dpi, 96), s3 = MulDiv(3, dpi, 96), rad = MulDiv(6, dpi, 96);
    LRESULT st = SendMessageW(h, BM_GETSTATE, 0, 0);
    int pushed = (st & BST_PUSHED) != 0, hot = (st & BST_HOT) != 0, focus = GetFocus() == h;
    int enabled = IsWindowEnabled(h);
    /* baggrund bag knappen = dialogens baggrund */
    HBRUSH bgb = (HBRUSH)SendMessageW(GetParent(h), WM_CTLCOLORBTN, (WPARAM)dc, (LPARAM)h);
    FillRect(dc, &r, bgb ? bgb : GetSysColorBrush(COLOR_BTNFACE));
    COLORREF fill = !enabled ? (red ? RGB(150, 120, 120) : RGB(120, 140, 125)) : (pushed || hot) ? C_HOT : C_BG;
    double g = enabled ? green_phase() : 0;
    COLORREF glow = mix(fill, C_GLOW, 0.25 + 0.6 * g);
    /* glød: en kant på 2 px rundt om fladen */
    HBRUSH gb = CreateSolidBrush(glow), fb = CreateSolidBrush(fill);
    HPEN np = (HPEN)GetStockObject(NULL_PEN);
    HGDIOBJ op = SelectObject(dc, np), ob = SelectObject(dc, gb);
    RoundRect(dc, r.left, r.top, r.right + 1, r.bottom + 1, rad * 2, rad * 2);
    SelectObject(dc, fb);
    RoundRect(dc, r.left + s3 - s1, r.top + s3 - s1, r.right - s3 + s1 + 1, r.bottom - s3 + s1 + 1, rad * 2 - s3, rad * 2 - s3);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(gb);
    DeleteObject(fb);
    /* teksten */
    wchar_t t[128];
    GetWindowTextW(h, t, 128);
    HFONT f = (HFONT)SendMessageW(h, WM_GETFONT, 0, 0);
    LOGFONTW lf;
    HFONT bold = NULL;
    if (f && GetObjectW(f, sizeof lf, &lf)) {
        lf.lfWeight = FW_SEMIBOLD;
        bold = CreateFontIndirectW(&lf);
    }
    HGDIOBJ of = SelectObject(dc, bold ? bold : f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    RECT tr = r;
    if (pushed) OffsetRect(&tr, s1, s1);
    UINT ui = (UINT)SendMessageW(h, WM_QUERYUISTATE, 0, 0);
    DrawTextW(dc, t, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | ((ui & UISF_HIDEACCEL) ? DT_HIDEPREFIX : 0));
    SelectObject(dc, of);
    if (bold) DeleteObject(bold);
    if (focus && !(ui & UISF_HIDEFOCUS)) {
        RECT fr = r;
        InflateRect(&fr, -s3 - MulDiv(2, dpi, 96), -s3 - MulDiv(2, dpi, 96));
        SetTextColor(dc, RGB(255, 255, 255));
        SetBkColor(dc, fill);
        DrawFocusRect(dc, &fr);
    }
}

static LRESULT CALLBACK green_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    /* Knappen er kun farvet, når den kan bruges: deaktiveret eller "slukket" (fx Forbind uden vært)
       tegnes den som en almindelig knap. */
    int plain = !IsWindowEnabled(h) || GetPropW(h, L"onesftp.unlit");
    switch (m) {
    case WM_PAINT: {
        if (plain) break;
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r;
        GetClientRect(h, &r);
        /* dobbelt-buffer: ingen flimmer, mens gløden ånder */
        HDC md = CreateCompatibleDC(dc);
        HBITMAP bm = CreateCompatibleBitmap(dc, r.right, r.bottom);
        HGDIOBJ obm = SelectObject(md, bm);
        green_paint(h, md, (int)ref);
        BitBlt(dc, 0, 0, r.right, r.bottom, md, 0, 0, SRCCOPY);
        SelectObject(md, obm);
        DeleteObject(bm);
        DeleteDC(md);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        if (plain) break;
        return 1;
    case WM_TIMER:
        if (w == GREEN_TIMER) {
            if (!plain && green_animate()) InvalidateRect(h, NULL, FALSE);
            return 0;
        }
        break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ENABLE: {
        LRESULT r = DefSubclassProc(h, m, w, l);
        InvalidateRect(h, NULL, TRUE);              /* skifter mellem farvet og almindelig knap */
        return r;
    }
    case BM_SETSTATE:
    case WM_UPDATEUISTATE:
    case WM_MOUSELEAVE: {
        LRESULT r = DefSubclassProc(h, m, w, l);
        InvalidateRect(h, NULL, FALSE);
        return r;
    }
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT te = {sizeof te, TME_LEAVE, h, 0};
        TrackMouseEvent(&te);
        InvalidateRect(h, NULL, FALSE);
        break;
    }
    case WM_NCDESTROY:
        KillTimer(h, GREEN_TIMER);
        RemoveWindowSubclass(h, green_proc, id);
        break;
    }
    return DefSubclassProc(h, m, w, l);
}

/* Gør en trykknap grøn (Forbind) eller rød (Afbryd). Kaldes efter theme_dialog. */
void color_button(HWND b, int red)
{
    if (!b || g_th.hc) return;
    SetWindowSubclass(b, green_proc, 0x6E21, (DWORD_PTR)(red != 0));
    SetTimer(b, GREEN_TIMER, 50, NULL);
    InvalidateRect(b, NULL, TRUE);
}

void green_button(HWND b) { color_button(b, 0); }

/* ---- "Forbind / Site Manager" (grøn) og "Afbryd forbindelse" (rød) som egentegnede menupunkter ---- */
static wchar_t g_cmText[2][160];             /* [0] grøn, [1] rød – adressen identificerer punktet */
static int cm_slot(ULONG_PTR d) { return d == (ULONG_PTR)g_cmText[0] ? 0 : d == (ULONG_PTR)g_cmText[1] ? 1 : -1; }

static HFONT menu_font(void)
{
    NONCLIENTMETRICSW nm = {sizeof nm};
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof nm, &nm, 0);
    return CreateFontIndirectW(&nm.lfMenuFont);
}

/* on=1: gør punktet grønt/rødt (egentegnet); on=0: almindelig tekst igen. Teksten skal være oversat. */
void color_menu(HMENU m, UINT id, int on, int red)
{
    wchar_t *g_greenMenuText = g_cmText[red ? 1 : 0];
    MENUITEMINFOW mi = {sizeof mi};
    wchar_t t[160];
    mi.fMask = MIIM_FTYPE | MIIM_STRING | MIIM_DATA;
    mi.dwTypeData = t;
    mi.cch = 159;
    if (!GetMenuItemInfoW(m, id, FALSE, &mi)) return;
    int isod = (mi.fType & MFT_OWNERDRAW) != 0;
    on = on && !g_th.hc;
    if (on && !isod) {
        wcsncpy(g_greenMenuText, t, 159);
        g_greenMenuText[159] = 0;
        MENUITEMINFOW s = {sizeof s};
        s.fMask = MIIM_FTYPE | MIIM_DATA;
        s.fType = MFT_OWNERDRAW;
        s.dwItemData = (ULONG_PTR)g_greenMenuText;
        SetMenuItemInfoW(m, id, FALSE, &s);
    } else if (!on && isod) {
        MENUITEMINFOW s = {sizeof s};
        s.fMask = MIIM_FTYPE | MIIM_STRING;
        s.fType = MFT_STRING;
        s.dwTypeData = g_greenMenuText;
        SetMenuItemInfoW(m, id, FALSE, &s);
    }
}

void green_menu(HMENU m, UINT id, int on) { color_menu(m, id, on, 0); }

int green_menu_measure(MEASUREITEMSTRUCT *mi)
{
    if (mi->CtlType != ODT_MENU || cm_slot(mi->itemData) < 0) return 0;
    const wchar_t *g_greenMenuText = (const wchar_t *)mi->itemData;
    HDC dc = GetDC(NULL);
    HFONT f = menu_font();
    HGDIOBJ of = SelectObject(dc, f);
    RECT r = {0, 0, 0, 0};
    DrawTextW(dc, g_greenMenuText, -1, &r, DT_SINGLELINE | DT_CALCRECT | DT_EXPANDTABS);
    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);
    int dpi = GetDeviceCaps(dc, LOGPIXELSY);
    SelectObject(dc, of);
    DeleteObject(f);
    ReleaseDC(NULL, dc);
    mi->itemWidth = (UINT)(r.right + MulDiv(64, dpi, 96));
    mi->itemHeight = (UINT)(tm.tmHeight + MulDiv(10, dpi, 96));
    return 1;
}

int green_menu_draw(DRAWITEMSTRUCT *di)
{
    if (di->CtlType != ODT_MENU || cm_slot(di->itemData) < 0) return 0;
    const wchar_t *g_greenMenuText = (const wchar_t *)di->itemData;
    int red = cm_slot(di->itemData) == 1;
    COLORREF C_BG = red ? RED_BG : GREEN_BG, C_HOT = red ? RED_BG_HOT : GREEN_BG_HOT, C_GLOW = red ? RED_GLOW : GREEN_GLOW;
    if (di->itemState & (ODS_GRAYED | ODS_DISABLED)) {      /* ikke muligt lige nu: dæmpet */
        C_BG = mix(C_BG, RGB(140, 140, 140), 0.65);
        C_HOT = C_BG;
        C_GLOW = mix(C_GLOW, RGB(170, 170, 170), 0.65);
    }
    HDC dc = di->hDC;
    RECT r = di->rcItem;
    int dpi = GetDeviceCaps(dc, LOGPIXELSY);
    int s2 = MulDiv(2, dpi, 96), s4 = MulDiv(4, dpi, 96), rad = MulDiv(5, dpi, 96);
    FillRect(dc, &r, theme_brush(g_th.dark ? RGB(43, 43, 43) : GetSysColor(COLOR_MENU)));
    int sel = (di->itemState & ODS_SELECTED) != 0;
    HBRUSH fb = CreateSolidBrush(sel ? C_HOT : C_BG);
    HPEN pen = CreatePen(PS_SOLID, MulDiv(1, dpi, 96), sel ? C_GLOW : mix(C_BG, C_GLOW, 0.45));
    HGDIOBJ ob = SelectObject(dc, fb), op = SelectObject(dc, pen);
    RoundRect(dc, r.left + s4, r.top + s2, r.right - s4, r.bottom - s2, rad * 2, rad * 2);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(fb);
    DeleteObject(pen);
    HFONT f = menu_font();
    HGDIOBJ of = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    UINT hide = (di->itemState & ODS_NOACCEL) ? DT_HIDEPREFIX : 0;
    wchar_t left[160];
    wcsncpy(left, g_greenMenuText, 159);
    left[159] = 0;
    wchar_t *tab = wcschr(left, L'\t'), *acc = NULL;
    if (tab) { *tab = 0; acc = tab + 1; }
    RECT tr = r;
    tr.left += MulDiv(28, dpi, 96);
    tr.right -= MulDiv(14, dpi, 96);
    DrawTextW(dc, left, -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_LEFT | hide);
    if (acc) DrawTextW(dc, acc, -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
    SelectObject(dc, of);
    DeleteObject(f);
    return 1;
}

/* Tastaturgenvej (&F) for det egentegnede menupunkt */
int green_menu_char(HMENU popup, wchar_t ch, LRESULT *res)
{
    int n = GetMenuItemCount(popup);
    for (int i = 0; i < n; i++) {
        MENUITEMINFOW mi = {sizeof mi};
        mi.fMask = MIIM_DATA | MIIM_FTYPE;
        if (!GetMenuItemInfoW(popup, (UINT)i, TRUE, &mi) || !(mi.fType & MFT_OWNERDRAW) || cm_slot(mi.dwItemData) < 0) continue;
        const wchar_t *a = wcschr((const wchar_t *)mi.dwItemData, L'&');
        if (a && a[1] && CharLowerW((LPWSTR)(ULONG_PTR)(WORD)a[1]) == CharLowerW((LPWSTR)(ULONG_PTR)(WORD)ch)) {
            *res = MAKELRESULT(i, MNC_EXECUTE);
            return 1;
        }
    }
    return 0;
}
