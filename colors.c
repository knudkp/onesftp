/*
 * OneSFTP - colors.c : Egne farver (Vis → Tema → Tilpas egne farver)
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Brugeren kan ændre de 15 farver i temaet oven på det lyse eller det mørke tema.
 * Ændringerne vises med det samme; Annullér stiller alt tilbage.
 */
#include "ui.h"

typedef struct {
    void (*apply)(void);
    int oldTheme, oldBase;
    unsigned oldCol[16];
    COLORREF custom[16];          /* Windows' farvevælger: "Egne farver"-rækken */
} ColDlg;

/* hurtige valg: grundtema + de farver, der ændres (øvrige = grundtemaets) */
typedef struct { const wchar_t *name; int base; struct { int slot; COLORREF c; } set[8]; } Preset;
#define END {-1, 0}
static const Preset PRESETS[] = {
    {L"Rød markering", 0, {{6, RGB(200, 30, 30)}, {7, RGB(255, 255, 255)}, {8, RGB(244, 204, 204)}, {5, RGB(150, 0, 150)},
                           {9, RGB(250, 215, 215)}, END}},
    {L"Mørk med rød markering", 1, {{6, RGB(170, 25, 25)}, {7, RGB(255, 255, 255)}, {8, RGB(80, 40, 40)},
                                    {5, RGB(255, 210, 80)}, {9, RGB(110, 30, 30)}, END}},
    {L"Grøn terminal", 1, {{2, RGB(0, 0, 0)}, {3, RGB(0, 220, 90)}, {4, RGB(0, 130, 60)}, {5, RGB(255, 230, 0)},
                           {6, RGB(0, 110, 50)}, {7, RGB(255, 255, 255)}, {9, RGB(0, 80, 35)}, END}},
    {L"Havblå", 0, {{2, RGB(240, 247, 255)}, {6, RGB(0, 90, 180)}, {7, RGB(255, 255, 255)}, {8, RGB(200, 220, 240)},
                    {9, RGB(190, 220, 250)}, {5, RGB(200, 0, 90)}, END}},
    {L"Varm sepia", 0, {{0, RGB(240, 232, 218)}, {2, RGB(250, 244, 232)}, {3, RGB(70, 50, 30)}, {6, RGB(150, 100, 50)},
                        {7, RGB(255, 255, 255)}, {9, RGB(230, 210, 180)}, {12, RGB(235, 225, 208)}, END}},
};
#define NPRESET ((int)(sizeof PRESETS / sizeof PRESETS[0]))

static COLORREF cur_color(int i)
{
    if (!(g_set.userCol[i] & TH_UNSET)) return g_set.userCol[i];
    Theme b;
    theme_base(g_set.themeBase ? TH_DARK : TH_LIGHT, &b);
    return *theme_slot(&b, i);
}

static void refresh(HWND h, ColDlg *d)
{
    g_set.theme = TH_USER;
    if (d->apply) d->apply();
    for (int i = 0; i < TH_NCOL; i++) {
        InvalidateRect(GetDlgItem(h, IDC_C_COL0 + i), NULL, TRUE);
        EnableWindow(GetDlgItem(h, IDC_C_DEF0 + i), !(g_set.userCol[i] & TH_UNSET));
    }
    InvalidateRect(h, NULL, TRUE);
}

static void draw_swatch(const DRAWITEMSTRUCT *di)
{
    int i = (int)di->CtlID - IDC_C_COL0;
    COLORREF c = cur_color(i);
    RECT r = di->rcItem;
    FillRect(di->hDC, &r, theme_brush(TH_OWN() ? g_th.bg : GetSysColor(COLOR_BTNFACE)));
    InflateRect(&r, -1, -1);
    HBRUSH b = CreateSolidBrush(c);
    FillRect(di->hDC, &r, b);
    DeleteObject(b);
    FrameRect(di->hDC, &r, theme_brush((di->itemState & ODS_FOCUS) ? GetSysColor(COLOR_HIGHLIGHT) : RGB(128, 128, 128)));
    if (di->itemState & ODS_FOCUS) {
        RECT f = r;
        InflateRect(&f, -2, -2);
        DrawFocusRect(di->hDC, &f);
    }
    wchar_t t[16];
    _snwprintf(t, 16, L"#%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
    int lum = (GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114) / 1000;
    SetBkMode(di->hDC, TRANSPARENT);
    SetTextColor(di->hDC, lum > 140 ? RGB(0, 0, 0) : RGB(255, 255, 255));
    DrawTextW(di->hDC, t, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

static INT_PTR CALLBACK colors_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    ColDlg *d = (ColDlg *)GetPropW(h, L"onesftp.col");
    switch (m) {
    case WM_INITDIALOG: {
        d = (ColDlg *)l;
        SetPropW(h, L"onesftp.col", d);
        set_icon(h);
        HWND cb = GetDlgItem(h, IDC_C_BASE);
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Lyst tema"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Mørkt tema"));
        SendMessageW(cb, CB_SETCURSEL, g_set.themeBase ? 1 : 0, 0);
        cb = GetDlgItem(h, IDC_C_PRESET);
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"(vælg for at prøve)"));
        for (int i = 0; i < NPRESET; i++) SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(PRESETS[i].name));
        SendMessageW(cb, CB_SETCURSEL, 0, 0);
        refresh(h, d);
        center_on(h, GetParent(h));
        return TRUE;
    }
    case WM_DRAWITEM: {
        const DRAWITEMSTRUCT *di = (const DRAWITEMSTRUCT *)l;
        if (di->CtlID >= IDC_C_COL0 && di->CtlID < IDC_C_COL0 + TH_NCOL) {
            draw_swatch(di);
            SetWindowLongPtrW(h, DWLP_MSGRESULT, TRUE);
            return TRUE;
        }
        break;
    }
    case WM_COMMAND: {
        int id = LOWORD(w);
        if (id >= IDC_C_COL0 && id < IDC_C_COL0 + TH_NCOL && HIWORD(w) == BN_CLICKED) {
            int i = id - IDC_C_COL0;
            CHOOSECOLORW cc;
            memset(&cc, 0, sizeof cc);
            cc.lStructSize = sizeof cc;
            cc.hwndOwner = h;
            cc.rgbResult = cur_color(i);
            cc.lpCustColors = d->custom;
            cc.Flags = CC_RGBINIT | CC_FULLOPEN | CC_ANYCOLOR;
            if (ChooseColorW(&cc)) {
                g_set.userCol[i] = cc.rgbResult & 0xFFFFFF;
                refresh(h, d);
            }
            return TRUE;
        }
        if (id >= IDC_C_DEF0 && id < IDC_C_DEF0 + TH_NCOL) {
            g_set.userCol[id - IDC_C_DEF0] = TH_UNSET;
            refresh(h, d);
            return TRUE;
        }
        switch (id) {
        case IDC_C_BASE:
            if (HIWORD(w) == CBN_SELCHANGE) {
                g_set.themeBase = (int)SendDlgItemMessageW(h, IDC_C_BASE, CB_GETCURSEL, 0, 0) == 1;
                refresh(h, d);
            }
            return TRUE;
        case IDC_C_PRESET:
            if (HIWORD(w) == CBN_SELCHANGE) {
                int s = (int)SendDlgItemMessageW(h, IDC_C_PRESET, CB_GETCURSEL, 0, 0) - 1;
                if (s >= 0 && s < NPRESET) {
                    for (int i = 0; i < 16; i++) g_set.userCol[i] = TH_UNSET;
                    g_set.themeBase = PRESETS[s].base;
                    for (int k = 0; k < 8 && PRESETS[s].set[k].slot >= 0; k++)
                        g_set.userCol[PRESETS[s].set[k].slot] = PRESETS[s].set[k].c;
                    SendDlgItemMessageW(h, IDC_C_BASE, CB_SETCURSEL, g_set.themeBase, 0);
                    refresh(h, d);
                }
            }
            return TRUE;
        case IDC_C_RESET:
            for (int i = 0; i < 16; i++) g_set.userCol[i] = TH_UNSET;
            refresh(h, d);
            return TRUE;
        case IDOK:
            EndDialog(h, 1);
            return TRUE;
        case IDCANCEL:
            g_set.theme = d->oldTheme;
            g_set.themeBase = d->oldBase;
            memcpy(g_set.userCol, d->oldCol, sizeof d->oldCol);
            if (d->apply) d->apply();
            EndDialog(h, 0);
            return TRUE;
        }
        break;
    }
    case WM_NCDESTROY:
        RemovePropW(h, L"onesftp.col");
        break;
    }
    return FALSE;
}

/* 1 = gemt (egne farver er nu valgt), 0 = annulleret (alt som før) */
int dlg_colors(HWND owner, void (*apply)(void))
{
    ColDlg *d = calloc(1, sizeof *d);
    if (!d) return 0;
    d->apply = apply;
    d->oldTheme = g_set.theme;
    d->oldBase = g_set.themeBase;
    memcpy(d->oldCol, g_set.userCol, sizeof d->oldCol);
    for (int i = 0; i < 16; i++) d->custom[i] = RGB(255, 255, 255);
    if (g_set.theme != TH_USER) {                       /* start fra det tema, brugeren har nu */
        g_set.themeBase = g_set.theme == TH_DARK;
    }
    int r = (int)dlgbox(IDD_COLORS, owner, colors_proc, (LPARAM)d);
    if (r) {
        g_set.theme = TH_USER;
        settings_save();
        applog("Egne farver gemt (grundlag: %s)", g_set.themeBase ? "mørkt tema" : "lyst tema");
    }
    free(d);
    return r;
}
