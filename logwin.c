/*
 * OneSFTP - logwin.c : logvinduet (Vis → Log, Ctrl+L)
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Viser alle hændelser med tid, niveau og kategori. Filter, søgning, sortering (klik på
 * en kolonneoverskrift – klik igen for omvendt rækkefølge), "følg med",
 * kopiér, eksport til .txt og .csv og "Rens loggen". Vinduet er ikke-modalt, så man kan
 * se loggen, mens man arbejder.
 */
#include "ui.h"
#include <shlobj.h>
#include <shlwapi.h>

typedef struct WEnt { FILETIME ft; unsigned char lvl, cat; wchar_t *msg; } WEnt;
static struct {
    HWND h, list;
    WEnt *v;
    int n, cap;
    int *idx, nidx;                      /* de viste poster (efter filter og søgning) */
    unsigned long long seq;
    unsigned gen;
    int filter;                          /* 0 alle, 1 advarsler og fejl, 2.. kategori */
    wchar_t search[200];
    int sortCol;                         /* 0 tid, 1 niveau, 2 kategori, 3 hændelse */
    int sortDesc;                        /* 1 = omvendt rækkefølge */
} W;

#define TIMER_LOG 1
#define TIMER_SEARCH 2

static void w_clear(void)
{
    for (int i = 0; i < W.n; i++) free(W.v[i].msg);
    W.n = 0;
    W.nidx = 0;
    W.seq = 0;
}

static int w_match(const WEnt *e)
{
    if (W.filter == 1 && e->lvl == LOG_INFO) return 0;
    if (W.filter >= 2 && e->cat != W.filter - 2) return 0;
    if (W.search[0] && !StrStrIW(e->msg, W.search)) return 0;
    return 1;
}

/* sammenligning til sortering; lige poster holdes i tidsrækkefølge (stabil sortering) */
static int w_cmp(const void *pa, const void *pb)
{
    int a = *(const int *)pa, b = *(const int *)pb;
    const WEnt *x = &W.v[a], *y = &W.v[b];
    int r = 0;
    switch (W.sortCol) {
    case 1: r = (int)x->lvl - (int)y->lvl; break;
    case 2: r = CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE, g_logCat[x->cat], -1, g_logCat[y->cat], -1, NULL, NULL, 0) - 2; break;
    case 3: r = CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE, x->msg, -1, y->msg, -1, NULL, NULL, 0) - 2; break;
    default: r = CompareFileTime(&x->ft, &y->ft); break;
    }
    if (W.sortDesc) r = -r;
    if (!r) r = a < b ? -1 : a > b;                       /* samme værdi: ældste først */
    return r;
}

static void w_rebuild(void)
{
    free(W.idx);
    W.idx = malloc(((size_t)W.n + 1) * sizeof(int));
    W.nidx = 0;
    for (int i = 0; i < W.n && W.idx; i++) if (w_match(&W.v[i])) W.idx[W.nidx++] = i;
    if (W.idx && W.nidx > 1 && (W.sortCol != 0 || W.sortDesc)) qsort(W.idx, (size_t)W.nidx, sizeof(int), w_cmp);
}

/* pil i kolonneoverskriften, der viser sorteringen */
static void w_sort_arrows(void)
{
    HWND hd = ListView_GetHeader(W.list);
    for (int i = 0; i < 4; i++) {
        HDITEMW it = {HDI_FORMAT};
        if (!Header_GetItem(hd, i, &it)) continue;
        it.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
        if (i == W.sortCol) it.fmt |= W.sortDesc ? HDF_SORTDOWN : HDF_SORTUP;
        Header_SetItem(hd, i, &it);
    }
}

static void w_status(void)
{
    wchar_t t[400], lp[MAX_PATH];
    log_path(lp, MAX_PATH);
    if (log_disk_on()) _snwprintf(t, 400, L"%d af %d hændelser vises. Gemmes i %s", W.nidx, W.n, lp);
    else _snwprintf(t, 400, L"%d af %d hændelser vises. Loggen findes kun i hukommelsen (%s).", W.nidx, W.n,
                    vault_level() == VL_FULL ? L"hele programmet er krypteret" : L"slået fra i Indstillinger → Sikkerhed");
    SetDlgItemTextW(W.h, IDC_L_STATUS, t);
}

/* hent nye poster fra loggen; 1 = der kom nye */
static int w_pull(void)
{
    if (log_generation() != W.gen) {     /* renset eller historik indlæst: start forfra */
        W.gen = log_generation();
        w_clear();
    }
    LogEnt *e;
    int n = log_since(W.seq, &e);
    if (!n) return 0;
    if (W.n + n > W.cap) {
        int nc = (W.n + n) * 2;
        WEnt *nv = realloc(W.v, (size_t)nc * sizeof(WEnt));
        if (!nv) { log_free(e, n); return 0; }
        W.v = nv;
        W.cap = nc;
    }
    for (int i = 0; i < n; i++) {
        WEnt *d = &W.v[W.n++];
        d->ft = e[i].ft;
        d->lvl = e[i].lvl;
        d->cat = e[i].cat;
        d->msg = u2w(e[i].msg);
    }
    W.seq = e[n - 1].seq;
    log_free(e, n);
    return 1;
}

static void w_refresh(int all)
{
    int follow = IsDlgButtonChecked(W.h, IDC_L_FOLLOW) == BST_CHECKED;
    int changed = w_pull();
    if (!changed && !all) return;
    w_rebuild();
    ListView_SetItemCountEx(W.list, W.nidx, LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
    InvalidateRect(W.list, NULL, FALSE);
    if (follow && W.nidx && W.sortCol == 0)              /* "følg med": de nyeste er nederst – eller øverst ved omvendt */
        ListView_EnsureVisible(W.list, W.sortDesc ? 0 : W.nidx - 1, FALSE);
    w_status();
}

static void ft_str(const FILETIME *ft, wchar_t *out, int cap)
{
    SYSTEMTIME st;
    FileTimeToSystemTime(ft, &st);
    _snwprintf(out, cap, L"%02d-%02d-%04d %02d:%02d:%02d", st.wDay, st.wMonth, st.wYear, st.wHour, st.wMinute, st.wSecond);
}

/* ---------------- eksport ---------------- */
/* CSV: et felt, der starter med = + - @ kunne blive en formel i Excel; sæt ' foran */
static void csv_field(FILE *f, const char *s)
{
    fputc('"', f);
    if (*s == '=' || *s == '+' || *s == '-' || *s == '@') fputc('\'', f);
    for (; *s; s++) {
        if (*s == '"') fputc('"', f);
        fputc(*s, f);
    }
    fputc('"', f);
}

static int log_export_now(const wchar_t *path, int csv, int onlyShown);

/* eksportér loggen. Uden åbent logvindue eksporteres hele loggen (bruges også af selvtesten) */
int log_export_file(const wchar_t *path, int csv, int onlyShown)
{
    if (W.h) return log_export_now(path, csv, onlyShown);
    W.gen = log_generation();
    w_pull();
    w_rebuild();
    int r = log_export_now(path, csv, 0);
    w_clear();
    free(W.v);
    free(W.idx);
    memset(&W, 0, sizeof W);
    return r;
}

static int log_export_now(const wchar_t *path, int csv, int onlyShown)
{
    FILE *f = wfopen_own(path, L"wb", 0);      /* brugeren har valgt stedet: arv mappens rettigheder */
    if (!f) return -1;
    fputs("\xEF\xBB\xBF", f);
    if (csv) fputs("\"Dato\";\"Tid\";\"Niveau\";\"Kategori\";\"Hændelse\"\r\n", f);
    else {
        fprintf(f, "OneSFTP %s – log eksporteret ", APP_VER_A);
        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(f, "%02d-%02d-%04d %02d:%02d\r\n", st.wDay, st.wMonth, st.wYear, st.wHour, st.wMinute);
        fputs("==================================================================\r\n", f);
    }
    int n = onlyShown ? W.nidx : W.n;
    for (int k = 0; k < n; k++) {
        WEnt *e = &W.v[onlyShown ? W.idx[k] : k];
        SYSTEMTIME st;
        FileTimeToSystemTime(&e->ft, &st);
        char d[16], t[16], *m = w2u(e->msg), *lv = w2u(g_logLvl[e->lvl]), *ct = w2u(g_logCat[e->cat]);
        snprintf(d, sizeof d, "%02d-%02d-%04d", st.wDay, st.wMonth, st.wYear);
        snprintf(t, sizeof t, "%02d:%02d:%02d", st.wHour, st.wMinute, st.wSecond);
        if (csv) {
            csv_field(f, d); fputc(';', f);
            csv_field(f, t); fputc(';', f);
            csv_field(f, lv); fputc(';', f);
            csv_field(f, ct); fputc(';', f);
            csv_field(f, m);
            fputs("\r\n", f);
        } else fprintf(f, "%s %s  %-8s  %-13s  %s\r\n", d, t, lv, ct, m);
        free(m); free(lv); free(ct);
    }
    int bad = ferror(f);
    if (fclose(f) || bad) return -1;
    return n;
}

static void w_export(int csv)
{
    wchar_t file[MAX_PATH], docs[MAX_PATH] = L"";
    SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, docs);
    SYSTEMTIME st;
    GetLocalTime(&st);
    _snwprintf(file, MAX_PATH, L"OneSFTP-log %04d-%02d-%02d.%s", st.wYear, st.wMonth, st.wDay, csv ? L"csv" : L"txt");
    OPENFILENAMEW of;
    memset(&of, 0, sizeof of);
    of.lStructSize = sizeof of;
    of.hwndOwner = W.h;
    of.lpstrFilter = csv ? L"CSV til Excel (*.csv)\0*.csv\0" : L"Tekst (*.txt)\0*.txt\0";
    of.lpstrFile = file;
    of.nMaxFile = MAX_PATH;
    of.lpstrInitialDir = docs[0] ? docs : NULL;
    of.lpstrDefExt = csv ? L"csv" : L"txt";
    of.lpstrTitle = csv ? L"Eksportér loggen som CSV" : L"Eksportér loggen som tekst";
    of.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&of)) return;
    int all = W.nidx == W.n;
    int n = log_export_file(file, csv, 1);
    wchar_t t[MAX_PATH + 200];
    if (n < 0) {
        _snwprintf(t, MAX_PATH + 200, L"Filen kunne ikke gemmes:\n%s", file);
        msg_info(W.h, L"Eksport mislykkedes", t);
        return;
    }
    applogx(LC_PROGRAM, LOG_INFO, "Log eksporteret som %s: %d hændelser til %ls", csv ? "CSV" : "tekst", n, file);
    _snwprintf(t, MAX_PATH + 200, L"%d hændelser%s er gemt i:\n%s", n, all ? L"" : L" (det, der vises med filteret)", file);
    msg_info(W.h, L"Loggen er eksporteret", t);
}

static void w_copy(void)
{
    int nsel = ListView_GetSelectedCount(W.list);
    size_t cap = 1;
    int n = nsel ? nsel : W.nidx;
    if (!n) return;
    for (int k = 0, i = -1; k < n; k++) {
        i = nsel ? ListView_GetNextItem(W.list, i, LVNI_SELECTED) : k;
        if (i < 0) break;
        cap += wcslen(W.v[W.idx[i]].msg) + 64;
    }
    wchar_t *buf = malloc(cap * sizeof(wchar_t)), *o = buf;
    if (!buf) return;
    *o = 0;
    for (int k = 0, i = -1; k < n; k++) {
        i = nsel ? ListView_GetNextItem(W.list, i, LVNI_SELECTED) : k;
        if (i < 0) break;
        WEnt *e = &W.v[W.idx[i]];
        wchar_t tm[32];
        ft_str(&e->ft, tm, 32);
        o += swprintf(o, cap - (size_t)(o - buf), L"%s  %s  %s  %s\r\n", tm, g_logLvl[e->lvl], g_logCat[e->cat], e->msg);
    }
    if (OpenClipboard(W.h)) {
        EmptyClipboard();
        size_t bytes = (wcslen(buf) + 1) * sizeof(wchar_t);
        HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (g) {
            memcpy(GlobalLock(g), buf, bytes);
            GlobalUnlock(g);
            SetClipboardData(CF_UNICODETEXT, g);
        }
        CloseClipboard();
    }
    free(buf);
}

/* ---------------- layout ---------------- */
static void w_layout(void)
{
    RECT c;
    GetClientRect(W.h, &c);
    RECT u = {0, 0, 7, 15};
    MapDialogRect(W.h, &u);
    int m = u.right, bh = u.bottom;
    int bw[5] = {50, 70, 70, 70, 50};
    int ids[5] = {IDC_L_COPY, IDC_L_TXT, IDC_L_CSV, IDC_L_CLEAR, IDCANCEL};
    int x = c.right - m, y = c.bottom - m - bh;
    for (int i = 4; i >= 0; i--) {
        RECT r = {0, 0, bw[i], 0};
        MapDialogRect(W.h, &r);
        x -= r.right;
        SetWindowPos(GetDlgItem(W.h, ids[i]), NULL, x, y, r.right, bh, SWP_NOZORDER);
        x -= m / 2;
    }
    SetWindowPos(GetDlgItem(W.h, IDC_L_STATUS), NULL, m, y, x - m * 2 > 50 ? x - m * 2 : 50, bh + m, SWP_NOZORDER);
    RECT lr;
    GetWindowRect(W.list, &lr);
    MapWindowPoints(NULL, W.h, (POINT *)&lr, 2);
    SetWindowPos(W.list, NULL, m, lr.top, c.right - 2 * m, y - m - lr.top, SWP_NOZORDER);
}

static INT_PTR CALLBACK log_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_INITDIALOG: {
        W.h = h;
        W.list = GetDlgItem(h, IDC_L_LIST);
        set_icon(h);
        HWND cb = GetDlgItem(h, IDC_L_FILTER);
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Alle hændelser"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Kun advarsler og fejl"));
        for (int i = 0; i < LC_N; i++) {
            wchar_t t[64];
            _snwprintf(t, 64, TR(L"Kategori: %s"), g_logCat[i]);      /* kategorierne står på dansk som i loggen */
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)t);
        }
        SendMessageW(cb, CB_SETCURSEL, 0, 0);
        CheckDlgButton(h, IDC_L_FOLLOW, BST_CHECKED);
        ListView_SetExtendedListViewStyle(W.list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        static const wchar_t *const cols[] = {L"Tid", L"Niveau", L"Kategori", L"Hændelse"};
        static const int cw[] = {134, 64, 90, 640};
        UINT dpi = GetDpiForWindow(h);
        for (int i = 0; i < 4; i++) {
            LVCOLUMNW c = {LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM};
            c.pszText = (LPWSTR)cols[i];
            c.cx = MulDiv(cw[i], dpi ? (int)dpi : 96, 96);
            c.iSubItem = i;
            ListView_InsertColumn(W.list, i, &c);
        }
        theme_control(W.list, TC_LIST);
        W.sortCol = 0;
        W.sortDesc = 0;
        w_sort_arrows();
        W.gen = log_generation();
        w_clear();
        w_refresh(1);
        w_layout();
        SetTimer(h, TIMER_LOG, 700, NULL);
        center_on(h, GetParent(h));
        return TRUE;
    }
    case WM_SIZE: w_layout(); return TRUE;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)lp;
        mm->ptMinTrackSize.x = 700;
        mm->ptMinTrackSize.y = 300;
        return TRUE;
    }
    case WM_TIMER:
        if (wp == TIMER_LOG) w_refresh(0);
        else if (wp == TIMER_SEARCH) {
            KillTimer(h, TIMER_SEARCH);
            GetDlgItemTextW(h, IDC_L_SEARCH, W.search, 200);
            w_refresh(1);
        }
        return TRUE;
    case WM_NOTIFY: {
        NMHDR *nh = (NMHDR *)lp;
        if (nh->hwndFrom != W.list) break;
        if (nh->code == LVN_GETDISPINFOW) {
            NMLVDISPINFOW *di = (NMLVDISPINFOW *)lp;
            if (!(di->item.mask & LVIF_TEXT) || di->item.iItem < 0 || di->item.iItem >= W.nidx) return TRUE;
            WEnt *e = &W.v[W.idx[di->item.iItem]];
            switch (di->item.iSubItem) {
            case 0: ft_str(&e->ft, di->item.pszText, di->item.cchTextMax); break;
            case 1: wcpy(di->item.pszText, g_logLvl[e->lvl], di->item.cchTextMax); break;
            case 2: wcpy(di->item.pszText, g_logCat[e->cat], di->item.cchTextMax); break;
            default: wcpy(di->item.pszText, e->msg, di->item.cchTextMax); break;
            }
            return TRUE;
        }
        if (nh->code == LVN_COLUMNCLICK) {              /* sortér efter kolonnen; klik igen = omvendt */
            int col = ((NMLISTVIEW *)lp)->iSubItem;
            if (col < 0 || col > 3) return TRUE;
            if (col == W.sortCol) W.sortDesc = !W.sortDesc;
            else { W.sortCol = col; W.sortDesc = 0; }
            ListView_SetItemState(W.list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
            w_sort_arrows();
            w_refresh(1);
            if (W.nidx) ListView_EnsureVisible(W.list, 0, FALSE);
            return TRUE;
        }
        if (nh->code == NM_CUSTOMDRAW) {                 /* fejl røde, advarsler orange */
            NMLVCUSTOMDRAW *cd = (NMLVCUSTOMDRAW *)lp;
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) { SetWindowLongPtrW(h, DWLP_MSGRESULT, CDRF_NOTIFYITEMDRAW); return TRUE; }
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                int i = (int)cd->nmcd.dwItemSpec;
                if (i >= 0 && i < W.nidx) {
                    int lvl = W.v[W.idx[i]].lvl;
                    if (lvl == LOG_ERR) cd->clrText = g_th.hc ? RGB(255, 128, 128) : g_th.dark ? RGB(255, 120, 120) : RGB(190, 0, 0);
                    else if (lvl == LOG_WARN) cd->clrText = g_th.hc ? RGB(255, 255, 0) : g_th.dark ? RGB(255, 190, 90) : RGB(170, 90, 0);
                }
                SetWindowLongPtrW(h, DWLP_MSGRESULT, CDRF_DODEFAULT);
                return TRUE;
            }
        }
        break;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_L_FILTER:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                W.filter = (int)SendDlgItemMessageW(h, IDC_L_FILTER, CB_GETCURSEL, 0, 0);
                w_refresh(1);
            }
            break;
        case IDC_L_SEARCH:
            if (HIWORD(wp) == EN_CHANGE) SetTimer(h, TIMER_SEARCH, 250, NULL);
            break;
        case IDC_L_COPY: w_copy(); break;
        case IDC_L_TXT: w_export(0); break;
        case IDC_L_CSV: w_export(1); break;
        case IDC_L_CLEAR:
            if (confirm_no(h, L"Rens loggen",
                           L"Alle hændelser slettes – både her og i logfilen på disken. Det kan ikke fortrydes.\n\n"
                           L"Tip: eksportér loggen først, hvis du vil gemme den.\n\nRens loggen?")) {
                log_clear();
                w_refresh(1);
            }
            break;
        case IDCANCEL: DestroyWindow(h); break;
        }
        return TRUE;
    case WM_DESTROY:
        KillTimer(h, TIMER_LOG);
        w_clear();
        free(W.v);
        free(W.idx);
        memset(&W, 0, sizeof W);
        return TRUE;
    }
    return FALSE;
}

/* åbn (eller vis) logvinduet */
void log_window(HWND owner)
{
    if (W.h && IsWindow(W.h)) {
        ShowWindow(W.h, SW_RESTORE);
        SetForegroundWindow(W.h);
        return;
    }
    HWND h = dlgcreate(IDD_LOG, owner, log_proc, 0);
    if (h) ShowWindow(h, SW_SHOW);
}

HWND log_window_hwnd(void) { return W.h; }
