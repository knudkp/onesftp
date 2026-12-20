/*
 * OneSFTP - dialogs.c : Site Manager, input, egenskaber, indstillinger, tekst, synk, spørgsmål
 * (c) 2026 Knud Kjølhede Petersen
 */
#include "ui.h"
#include <uxtheme.h>

/* ================= Tema-indpakning af alle dialoger ================= */
static DLGPROC g_pendingProc;

static INT_PTR CALLBACK wrap_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    DLGPROC p = (DLGPROC)GetPropW(h, L"onesftp.proc");
    if (m == WM_INITDIALOG) {
        p = g_pendingProc;
        SetPropW(h, L"onesftp.proc", (HANDLE)p);
        lang_dialog(h);                              /* faste tekster på det valgte sprog */
        INT_PTR r = p(h, m, w, l);
        theme_dialog(h);
        return r;
    }
    if (!p) return FALSE;
    if (m == WM_CTLCOLORSTATIC) {                    /* dialogen kan selv farve enkelte felter (fx links) */
        INT_PTR r = p(h, m, w, l);
        if (r) return r;
    }
    INT_PTR tr;
    if (theme_dlgmsg(h, m, w, l, &tr)) return tr;
    if (m == WM_NCDESTROY) {
        INT_PTR r = p(h, m, w, l);
        RemovePropW(h, L"onesftp.proc");
        return r;
    }
    return p(h, m, w, l);
}

INT_PTR dlgbox(int id, HWND owner, DLGPROC proc, LPARAM lp)
{
    g_pendingProc = proc;
    return DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(id), owner, wrap_proc, lp);
}

HWND dlgcreate(int id, HWND owner, DLGPROC proc, LPARAM lp)
{
    g_pendingProc = proc;
    return CreateDialogParamW(g_hInst, MAKEINTRESOURCEW(id), owner, wrap_proc, lp);
}

/* ================= Hjælpere ================= */
/* indstillingernes felter ligger i en rullebar rude: find den (eller dialogen selv) */
static HWND SP(HWND h)
{
    HWND p = (HWND)GetPropW(h, L"onesftp.pane");
    return p ? p : h;
}
void center_on(HWND dlg, HWND owner)
{
    RECT r, o;
    if (!owner || !IsWindowVisible(owner)) return;
    GetWindowRect(dlg, &r);
    GetWindowRect(owner, &o);
    int x = o.left + ((o.right - o.left) - (r.right - r.left)) / 2;
    int y = o.top + ((o.bottom - o.top) - (r.bottom - r.top)) / 3;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    SetWindowPos(dlg, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
}

void set_icon(HWND dlg)
{
    HICON hi = LoadIconW(g_hInst, MAKEINTRESOURCEW(IDI_APP));
    SendMessageW(dlg, WM_SETICON, ICON_BIG, (LPARAM)hi);
    SendMessageW(dlg, WM_SETICON, ICON_SMALL, (LPARAM)hi);
}

/* Skjul vinduet for skærmoptagelse, Teams-deling, fjernsupport m.m. */
void protect_window(HWND h)
{
    if (!g_set.captureProtect) return;
    if (!SetWindowDisplayAffinity(h, 0x11 /* WDA_EXCLUDEFROMCAPTURE */)) SetWindowDisplayAffinity(h, 1 /* WDA_MONITOR */);
}

void msg_error(HWND owner, const wchar_t *title, const char *utf8)
{
    wchar_t *w = u2w(utf8);
    applogx(LC_PROGRAM, LOG_ERR, "Fejlbesked vist: %ls – %s", title, utf8);
    if (g_testmode) { free(w); return; }
    TASKDIALOGCONFIG tc;
    memset(&tc, 0, sizeof tc);
    tc.cbSize = sizeof tc;
    tc.hwndParent = owner;
    tc.hInstance = g_hInst;
    tc.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT | TDF_POSITION_RELATIVE_TO_WINDOW;
    tc.pszWindowTitle = APP_NAME;
    tc.pszMainIcon = TD_ERROR_ICON;
    tc.pszMainInstruction = title;
    tc.pszContent = w;
    tc.dwCommonButtons = TDCBF_OK_BUTTON;
    if (FAILED(TaskDialogIndirect(&tc, NULL, NULL, NULL))) MessageBoxW(owner, w, title, MB_ICONERROR);
    free(w);
}

void msg_info(HWND owner, const wchar_t *title, const wchar_t *text)
{
    if (g_testmode) return;
    TASKDIALOGCONFIG tc;
    memset(&tc, 0, sizeof tc);
    tc.cbSize = sizeof tc;
    tc.hwndParent = owner;
    tc.hInstance = g_hInst;
    tc.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT | TDF_POSITION_RELATIVE_TO_WINDOW;
    tc.pszWindowTitle = APP_NAME;
    tc.pszMainIcon = TD_INFORMATION_ICON;
    tc.pszMainInstruction = title;
    tc.pszContent = text;
    tc.dwCommonButtons = TDCBF_OK_BUTTON;
    if (FAILED(TaskDialogIndirect(&tc, NULL, NULL, NULL))) MessageBoxW(owner, text, title, MB_ICONINFORMATION);
}

static int confirm_ex(HWND owner, const wchar_t *title, const wchar_t *text, int defNo)
{
    if (g_testmode) return 1;
    TASKDIALOGCONFIG tc;
    memset(&tc, 0, sizeof tc);
    tc.cbSize = sizeof tc;
    tc.hwndParent = owner;
    tc.hInstance = g_hInst;
    tc.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT | TDF_POSITION_RELATIVE_TO_WINDOW;
    tc.pszWindowTitle = APP_NAME;
    tc.pszMainIcon = TD_WARNING_ICON;
    tc.pszMainInstruction = title;
    tc.pszContent = text;
    tc.dwCommonButtons = TDCBF_YES_BUTTON | TDCBF_NO_BUTTON;
    if (defNo) tc.nDefaultButton = IDNO;
    int b = 0;
    if (FAILED(TaskDialogIndirect(&tc, &b, NULL, NULL)))
        b = MessageBoxW(owner, text, title, MB_YESNO | MB_ICONQUESTION | (defNo ? MB_DEFBUTTON2 : 0));
    return b == IDYES;
}

int confirm(HWND owner, const wchar_t *title, const wchar_t *text) { return confirm_ex(owner, title, text, 0); }

/* som confirm, men "Nej" er forvalgt (bruges, når "Ja" giver mindre sikkerhed) */
int confirm_no(HWND owner, const wchar_t *title, const wchar_t *text) { return confirm_ex(owner, title, text, 1); }

/* Spørgsmål fra arbejdstråden (værtsnøgle, overskriv, fejl) */
int ask_dialog(HWND owner, int kind, const wchar_t *text) { return ask_dialog_ex(owner, kind, text, NULL, NULL); }

int ask_dialog_ex(HWND owner, int kind, const wchar_t *text, const wchar_t *wintitle, const wchar_t *footer)
{
    TASKDIALOG_BUTTON b[8];
    int nb = 0, def = 0;
    const wchar_t *title = L"", *icon = TD_WARNING_ICON;
    DWORD flags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT | TDF_POSITION_RELATIVE_TO_WINDOW;
#define BTN(id, t) do { b[nb].nButtonID = 1000 + (id); b[nb].pszButtonText = (t); nb++; } while (0)
    switch (kind) {
    case ASK_HOSTKEY:
    case ASK_CERT:
        title = kind == ASK_HOSTKEY ? L"Ukendt eller ændret værtsnøgle" : L"Certifikatet kunne ikke verificeres";
        BTN(R_SAVE, L"&Acceptér og husk\nStol på serveren og spørg ikke igen");
        BTN(R_ONCE, L"&Kun denne gang\nForbind, men spørg igen næste gang");
        BTN(R_CANCEL, L"A&fbryd\nForbind ikke");
        def = 1000 + (wcsstr(text, L"ÆNDRET") ? R_CANCEL : R_SAVE);
        flags |= TDF_USE_COMMAND_LINKS;
        break;
    case ASK_OVERWRITE:
        title = L"Filen findes allerede";
        icon = TD_INFORMATION_ICON;
        BTN(OW_YES, L"&Overskriv");
        BTN(OW_ALL, L"Overskriv &alle");
        BTN(OW_NEWER, L"Kun &nyere (alle)\nOverskriv kun hvis kildefilen er nyere");
        BTN(OW_NO, L"&Spring over");
        BTN(OW_NONE, L"Spring a&lle over");
        BTN(OW_RESUME, L"&Genoptag\nFortsæt en afbrudt overførsel");
        BTN(OW_CANCEL, L"Annullér");
        def = 1000 + OW_YES;
        flags |= TDF_USE_COMMAND_LINKS;
        break;
    case ASK_ERROR:
        title = L"Der opstod en fejl";
        icon = TD_ERROR_ICON;
        BTN(ER_RETRY, L"&Prøv igen");
        BTN(ER_SKIP, L"&Spring over");
        BTN(ER_SKIPALL, L"Spring &alle fejl over");
        BTN(ER_CANCEL, L"Annullér");
        def = 1000 + ER_RETRY;
        break;
    default:
        title = L"OneSFTP";
        BTN(1, L"&Ja");
        BTN(0, L"&Nej");
        def = 1001;
    }
#undef BTN
    TASKDIALOGCONFIG tc;
    memset(&tc, 0, sizeof tc);
    tc.cbSize = sizeof tc;
    tc.hwndParent = owner;
    tc.hInstance = g_hInst;
    tc.dwFlags = flags;
    tc.pszWindowTitle = wintitle && wintitle[0] ? wintitle : APP_NAME;
    tc.pszMainIcon = icon;
    tc.pszMainInstruction = title;
    tc.pszContent = text;
    if (footer && footer[0]) tc.pszFooter = footer;
    tc.cButtons = (UINT)nb;
    tc.pButtons = b;
    tc.nDefaultButton = def;
    int pressed = 0;
    if (FAILED(TaskDialogIndirect(&tc, &pressed, NULL, NULL))) {
        int r = MessageBoxW(owner, text, title, MB_YESNOCANCEL | MB_ICONWARNING);
        switch (kind) {
        case ASK_HOSTKEY: case ASK_CERT: return r == IDYES ? R_SAVE : r == IDNO ? R_ONCE : R_CANCEL;
        case ASK_OVERWRITE: return r == IDYES ? OW_YES : r == IDNO ? OW_NO : OW_CANCEL;
        case ASK_ERROR: return r == IDYES ? ER_RETRY : r == IDNO ? ER_SKIP : ER_CANCEL;
        default: return r == IDYES;
        }
    }
    if (pressed >= 1000) return pressed - 1000;
    switch (kind) {    /* luk-kryds / Esc */
    case ASK_HOSTKEY: case ASK_CERT: return R_CANCEL;
    case ASK_OVERWRITE: return OW_CANCEL;
    case ASK_ERROR: return ER_CANCEL;
    default: return 0;
    }
}

/* ================= Input ================= */
typedef struct InParam { const wchar_t *title, *prompt; wchar_t *buf; int cap, flags; } InParam;

static INT_PTR CALLBACK input_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    InParam *p = (InParam *)GetWindowLongPtrW(h, DWLP_USER);
    switch (m) {
    case WM_INITDIALOG: {
        p = (InParam *)l;
        SetWindowLongPtrW(h, DWLP_USER, (LONG_PTR)p);
        set_icon(h);
        SetWindowTextW(h, p->title);
        SetDlgItemTextW(h, IDC_PROMPT, p->prompt);
        HWND e = GetDlgItem(h, IDC_INPUT);
        if (p->flags & IN_PASSWORD) { SendMessageW(e, EM_SETPASSWORDCHAR, 0x25CF, 0); protect_window(h); }
        SendMessageW(e, EM_LIMITTEXT, p->cap - 1, 0);
        SetWindowTextW(e, p->buf);
        int len = (int)wcslen(p->buf), sel = len;
        if (p->flags & IN_SELNAME) {
            wchar_t *dot = wcsrchr(p->buf, L'.');
            if (dot && dot != p->buf) sel = (int)(dot - p->buf);
        }
        SetFocus(e);
        SendMessageW(e, EM_SETSEL, 0, sel);
        center_on(h, GetParent(h));
        return FALSE;
    }
    case WM_COMMAND:
        if (LOWORD(w) == IDOK) { GetDlgItemTextW(h, IDC_INPUT, p->buf, p->cap); EndDialog(h, 1); return TRUE; }
        if (LOWORD(w) == IDCANCEL) { EndDialog(h, 0); return TRUE; }
        break;
    }
    return FALSE;
}

int dlg_input(HWND owner, const wchar_t *title, const wchar_t *prompt, wchar_t *buf, int cap, int flags)
{
    InParam p = {title, prompt, buf, cap, flags};
    return (int)dlgbox(IDD_INPUT, owner, input_proc, (LPARAM)&p) == 1;
}

/* ================= Site Manager ================= */
static Site *g_siteOut;
static wchar_t g_siteCur[128];
static int g_siteLocked;
static int g_lastProto;

static void sites_fill(HWND h, const wchar_t *select)
{
    HWND lb = GetDlgItem(h, IDC_SITELIST);
    SendMessageW(lb, LB_RESETCONTENT, 0, 0);
    wchar_t **names;
    int n = sites_list(&names);
    int sel = -1;
    for (int i = 0; i < n; i++) {
        int idx = (int)SendMessageW(lb, LB_ADDSTRING, 0, (LPARAM)names[i]);
        if (select && !_wcsicmp(names[i], select)) sel = idx;
        free(names[i]);
    }
    free(names);
    if (sel >= 0) SendMessageW(lb, LB_SETCURSEL, sel, 0);
}

/* forbindelser kan trækkes fra listen op på ikonlinjen (kun navnet gemmes – aldrig vært, bruger eller kode) */
static LRESULT CALLBACK sitelist_sub(HWND lb, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    static POINT down;
    static wchar_t name[128];
    static int armed;
    switch (m) {
    case WM_LBUTTONDOWN: {
        down.x = (short)LOWORD(l);
        down.y = (short)HIWORD(l);
        DWORD r = (DWORD)SendMessageW(lb, LB_ITEMFROMPOINT, 0, l);
        armed = 0;
        if (!HIWORD(r) && g_set.toolbar && tb_editable() &&
            SendMessageW(lb, LB_GETTEXTLEN, LOWORD(r), 0) < 128 && SendMessageW(lb, LB_GETTEXT, LOWORD(r), (LPARAM)name) > 0)
            armed = 1;
        break;
    }
    case WM_LBUTTONUP: armed = 0; break;
    case WM_MOUSEMOVE:
        if (armed && (w & MK_LBUTTON) &&
            (abs((short)LOWORD(l) - down.x) > GetSystemMetrics(SM_CXDRAG) || abs((short)HIWORD(l) - down.y) > GetSystemMetrics(SM_CYDRAG))) {
            armed = 0;
            int pos = tb_track_drag(lb);
            if (pos >= 0) tb_add_site(name, pos);
            return 0;
        }
        break;
    case WM_CONTEXTMENU: {
        POINT pt = {(short)LOWORD(l), (short)HIWORD(l)};
        if (pt.x == -1 && pt.y == -1) {
            RECT r;
            GetWindowRect(lb, &r);
            pt.x = r.left + 10;
            pt.y = r.top + 10;
        } else {
            POINT c = pt;
            ScreenToClient(lb, &c);
            DWORD r = (DWORD)SendMessageW(lb, LB_ITEMFROMPOINT, 0, MAKELPARAM(c.x, c.y));
            if (!HIWORD(r)) {
                SendMessageW(lb, LB_SETCURSEL, LOWORD(r), 0);
                SendMessageW(GetParent(lb), WM_COMMAND, MAKEWPARAM(IDC_SITELIST, LBN_SELCHANGE), (LPARAM)lb);
            }
        }
        int sel = (int)SendMessageW(lb, LB_GETCURSEL, 0, 0);
        if (sel < 0 || SendMessageW(lb, LB_GETTEXTLEN, sel, 0) >= 128) return 0;
        wchar_t nm[128];
        SendMessageW(lb, LB_GETTEXT, sel, (LPARAM)nm);
        HMENU mn = CreatePopupMenu();
        AppendMenuW(mn, MF_STRING | (g_set.toolbar && tb_editable() ? 0 : MF_GRAYED), IDM_TBADDSITE, L"&Føj til ikonlinje");
        int c = TrackPopupMenu(mn, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, lb, NULL);
        DestroyMenu(mn);
        if (c == IDM_TBADDSITE && tb_add_site(nm, -1) > 0) MessageBeep(MB_OK);
        return 0;
    }
    case WM_NCDESTROY:
        RemoveWindowSubclass(lb, sitelist_sub, id);
        break;
    }
    return DefSubclassProc(lb, m, w, l);
}

/* tilpas felternes navne og hvilke felter der giver mening til protokollen */
static void proto_fields(HWND h, int p)
{
    const wchar_t *host = L"Vært:", *user = L"Brugernavn:", *pass = L"Adgangskode:", *rdir = L"Fjernmappe:";
    switch (p) {
    case P_S3:    host = L"Endepunkt:"; user = L"Access key:"; pass = L"Secret key:"; rdir = L"Bucket/sti:"; break;
    case P_AZURE: host = L"Endepunkt:"; user = L"Konto:"; pass = L"Kontonøgle:"; rdir = L"Container:"; break;
    case P_SMB:   host = L"Server:"; user = L"Bruger:"; rdir = L"Deling/sti:"; break;
    case P_TFTP:  rdir = L"Filnavne:"; break;
    case P_HTTP: case P_HTTPS: rdir = L"Sti:"; break;
    }
    SetDlgItemTextW(h, IDC_LBL_HOST, host);
    SetDlgItemTextW(h, IDC_LBL_USER, user);
    SetDlgItemTextW(h, IDC_LBL_PASS, pass);
    SetDlgItemTextW(h, IDC_LBL_RDIR, rdir);
    int ssh = PROTO_IS_SSH(p), login = p != P_TFTP, region = p == P_S3;
    const int sshIds[] = {IDC_LBL_KEY, IDC_KEYFILE, IDC_BROWSEKEY, IDC_AGENT};
    for (int i = 0; i < 4; i++) EnableWindow(GetDlgItem(h, sshIds[i]), ssh);
    const int loginIds[] = {IDC_LBL_USER, IDC_USER, IDC_LBL_PASS, IDC_PASS, IDC_SHOWPASS, IDC_SAVEPASS};
    for (int i = 0; i < 6; i++) EnableWindow(GetDlgItem(h, loginIds[i]), login);
    EnableWindow(GetDlgItem(h, IDC_REGIONLBL), region);
    EnableWindow(GetDlgItem(h, IDC_REGION), region);
    if (g_set.neverSavePass) {                         /* Indstillinger → Sikkerhed → Gem aldrig adgangskoder */
        CheckDlgButton(h, IDC_SAVEPASS, BST_UNCHECKED);
        EnableWindow(GetDlgItem(h, IDC_SAVEPASS), FALSE);
    }
}

static void site_to_fields(HWND h, const Site *s)
{
    SetDlgItemTextW(h, IDC_NAME, s->name);
    SendDlgItemMessageW(h, IDC_PROTO, CB_SETCURSEL, s->proto, 0);
    g_lastProto = s->proto;
    SetDlgItemInt(h, IDC_PORT, s->port, FALSE);
    SetDlgItemTextW(h, IDC_HOST, s->host);
    SetDlgItemTextW(h, IDC_USER, s->user);
    SetDlgItemTextW(h, IDC_PASS, s->pass);
    CheckDlgButton(h, IDC_SAVEPASS, s->savepass ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(h, IDC_AGENT, s->useagent ? BST_CHECKED : BST_UNCHECKED);
    SetDlgItemTextW(h, IDC_KEYFILE, s->keyfile);
    SetDlgItemTextW(h, IDC_RDIR, s->rdir);
    SetDlgItemTextW(h, IDC_REGION, s->region);
    SetDlgItemTextW(h, IDC_LDIR, s->ldir);
    SetDlgItemTextW(h, IDC_NOTES, s->notes);
    proto_fields(h, s->proto);
}

static void fields_to_site(HWND h, Site *s)
{
    site_defaults(s);
    GetDlgItemTextW(h, IDC_NAME, s->name, 128);
    s->proto = (int)SendDlgItemMessageW(h, IDC_PROTO, CB_GETCURSEL, 0, 0);
    if (s->proto < 0) s->proto = P_SFTP;
    s->port = (int)GetDlgItemInt(h, IDC_PORT, NULL, FALSE);
    if (!s->port) s->port = g_protoPorts[s->proto];
    GetDlgItemTextW(h, IDC_HOST, s->host, 256);
    GetDlgItemTextW(h, IDC_USER, s->user, 128);
    GetDlgItemTextW(h, IDC_PASS, s->pass, 256);
    s->savepass = IsDlgButtonChecked(h, IDC_SAVEPASS) == BST_CHECKED;
    s->useagent = IsDlgButtonChecked(h, IDC_AGENT) == BST_CHECKED;
    GetDlgItemTextW(h, IDC_KEYFILE, s->keyfile, MAX_PATH);
    GetDlgItemTextW(h, IDC_RDIR, s->rdir, 512);
    GetDlgItemTextW(h, IDC_REGION, s->region, 64);
    GetDlgItemTextW(h, IDC_LDIR, s->ldir, MAX_PATH);
    GetDlgItemTextW(h, IDC_NOTES, s->notes, 512);
    /* trim mellemrum i værtsnavn – klassisk copy/paste-fejl */
    wchar_t *hs = s->host;
    while (*hs == L' ') hs++;
    memmove(s->host, hs, (wcslen(hs) + 1) * sizeof(wchar_t));
    size_t l = wcslen(s->host);
    while (l && s->host[l - 1] == L' ') s->host[--l] = 0;
    /* "sftp://vært" indtastet i værtsfeltet? */
    if (wcsstr(s->host, L"://")) {
        Site u;
        if (!site_from_url(s->host, &u)) {
            wcpy(s->host, u.host, 256);
            s->proto = u.proto;
            s->port = u.port;
            if (u.user[0]) wcpy(s->user, u.user, 128);
            if (u.rdir[0]) wcpy(s->rdir, u.rdir, 512);
        }
    }
    if (!s->name[0]) _snwprintf(s->name, 128, L"%s%s%s", s->user, s->user[0] ? L"@" : L"", s->host);
    for (wchar_t *w = s->name; *w; w++) if (*w == L'[' || *w == L']') *w = L'-';
}

static void repl_d(const wchar_t *pat, const wchar_t *dom, wchar_t *out, int cap)
{
    int o = 0;
    for (const wchar_t *p = pat; *p && o < cap - 1;) {
        if (!wcsncmp(p, L"{d}", 3)) {
            for (const wchar_t *d = dom; *d && o < cap - 1; d++) out[o++] = *d;
            p += 3;
        } else out[o++] = *p++;
    }
    out[o] = 0;
}

static void browse_folder(HWND h, int id)
{
    BROWSEINFOW bi;
    memset(&bi, 0, sizeof bi);
    bi.hwndOwner = h;
    bi.lpszTitle = TR(id == IDC_S_DDDIR ? L"Vælg mappe til dine OneSFTP-data" : L"Vælg lokal startmappe");
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pid = SHBrowseForFolderW(&bi);
    if (pid) {
        wchar_t p[MAX_PATH];
        if (SHGetPathFromIDListW(pid, p)) SetDlgItemTextW(SP(h), id, p);
        CoTaskMemFree(pid);
    }
}

/* Forbind er kun farvet, når der er en server at forbinde til (en vært i feltet);
   Afbryd forbindelse kun, når der er en aktiv forbindelse (ellers er den deaktiveret) */
static void sm_buttons(HWND h)
{
    HWND ok = GetDlgItem(h, IDOK);
    int was = GetPropW(ok, L"onesftp.unlit") != NULL, now = GetWindowTextLengthW(GetDlgItem(h, IDC_HOST)) == 0;
    if (now) SetPropW(ok, L"onesftp.unlit", (HANDLE)1);
    else RemovePropW(ok, L"onesftp.unlit");
    if (was != now) InvalidateRect(ok, NULL, TRUE);
    EnableWindow(GetDlgItem(h, IDC_SITEDISC), ui_remote_count() > 0);
}

static INT_PTR CALLBACK sites_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_APP + 77:                       /* efter temaet er lagt på: gør Forbind grøn */
        if (g_set.greenConnect) green_button(GetDlgItem(h, IDOK));
        if (g_set.redDisconnect) color_button(GetDlgItem(h, IDC_SITEDISC), 1);
        sm_buttons(h);
        return TRUE;
    case WM_INITDIALOG: {
        PostMessageW(h, WM_APP + 77, 0, 0);
        set_icon(h);
        protect_window(h);
        vault_ask_unlock(GetParent(h));
        HWND pc = GetDlgItem(h, IDC_PROVIDER);
        SendMessageW(pc, CB_ADDSTRING, 0, (LPARAM)TR(L"(vælg udbyder)"));
        for (int i = 0; i < g_nproviders; i++) SendMessageW(pc, CB_ADDSTRING, 0, (LPARAM)TR(g_providers[i].name));
        SendMessageW(pc, CB_SETCURSEL, 0, 0);
        SendDlgItemMessageW(h, IDC_DOMAIN, EM_SETCUEBANNER, TRUE, (LPARAM)TR(L"ditdomæne.dk"));
        for (int i = 0; i < P_COUNT; i++) SendDlgItemMessageW(h, IDC_PROTO, CB_ADDSTRING, 0, (LPARAM)TR(g_protoNames[i]));
        Site s;
        site_defaults(&s);
        g_siteCur[0] = 0;
        site_to_fields(h, &s);
        sites_fill(h, NULL);
        SetWindowSubclass(GetDlgItem(h, IDC_SITELIST), sitelist_sub, 1, 0);
        if (SendDlgItemMessageW(h, IDC_SITELIST, LB_GETCOUNT, 0, 0) > 0) {
            SendDlgItemMessageW(h, IDC_SITELIST, LB_SETCURSEL, 0, 0);
            SendMessageW(h, WM_COMMAND, MAKEWPARAM(IDC_SITELIST, LBN_SELCHANGE), 0);
            SetFocus(GetDlgItem(h, IDC_SITELIST));
        } else SetFocus(GetDlgItem(h, IDC_PROVIDER));
        center_on(h, GetParent(h));
        return FALSE;
    }
    case WM_COMMAND: {
        int id = LOWORD(w), code = HIWORD(w);
        if (id == IDC_HOST && code == EN_CHANGE) sm_buttons(h);
        switch (id) {
        case IDC_SITELIST:
            if (code == LBN_SELCHANGE) {
                int i = (int)SendDlgItemMessageW(h, IDC_SITELIST, LB_GETCURSEL, 0, 0);
                if (i < 0) break;
                SendDlgItemMessageW(h, IDC_SITELIST, LB_GETTEXT, i, (LPARAM)g_siteCur);
                Site s;
                site_load(g_siteCur, &s);
                g_siteLocked = s.passlocked;
                site_to_fields(h, &s);
                SecureZeroMemory(s.pass, sizeof s.pass);
            } else if (code == LBN_DBLCLK) SendMessageW(h, WM_COMMAND, IDOK, 0);
            break;
        case IDC_PROTO:
            if (code == CBN_SELCHANGE) {
                int np = (int)SendDlgItemMessageW(h, IDC_PROTO, CB_GETCURSEL, 0, 0);
                int port = (int)GetDlgItemInt(h, IDC_PORT, NULL, FALSE);
                if (!port || (g_lastProto >= 0 && port == g_protoPorts[g_lastProto])) SetDlgItemInt(h, IDC_PORT, g_protoPorts[np], FALSE);
                g_lastProto = np;
                if (np >= 0) proto_fields(h, np);
            }
            break;
        case IDC_PROVIDER:
            if (code == CBN_SELCHANGE) {
                int i = (int)SendDlgItemMessageW(h, IDC_PROVIDER, CB_GETCURSEL, 0, 0) - 1;
                if (i >= 0) SetDlgItemTextW(h, IDC_PROVNOTE, g_providers[i].note);
            }
            break;
        case IDC_FILL: {
            int i = (int)SendDlgItemMessageW(h, IDC_PROVIDER, CB_GETCURSEL, 0, 0) - 1;
            if (i < 0) { msg_info(h, L"Vælg en udbyder", L"Vælg først en udbyder-skabelon i listen."); break; }
            const Provider *p = &g_providers[i];
            wchar_t dom[256], tmp[512];
            GetDlgItemTextW(h, IDC_DOMAIN, dom, 256);
            int plainhttp = !_wcsnicmp(dom, L"http://", 7);   /* lokal MinIO/Azurite uden TLS */
            /* fjern evt. http(s):// og www. */
            wchar_t *d = dom;
            if (wcsstr(d, L"://")) d = wcsstr(d, L"://") + 3;
            if (!_wcsnicmp(d, L"www.", 4)) d += 4;
            wchar_t *slash = wcschr(d, L'/');
            if (slash) *slash = 0;
            if (p->proto == P_S3 || p->proto == P_AZURE || p->proto == P_SMB || p->proto == P_TFTP) {
                wcpy(dom, d, 256);           /* her er "domæne" fx en region eller et kontonavn */
                d = dom;
            }
            if (!d[0] && wcsstr(p->host, L"{d}")) {
                msg_info(h, L"Mangler domæne", L"Skriv dit domæne (fx knuds.net) i feltet ved siden af skabelonen.");
                SetFocus(GetDlgItem(h, IDC_DOMAIN));
                break;
            }
            SendDlgItemMessageW(h, IDC_PROTO, CB_SETCURSEL, p->proto, 0);
            g_lastProto = p->proto;
            proto_fields(h, p->proto);
            SetDlgItemInt(h, IDC_PORT, p->port, FALSE);
            repl_d(p->host, d, tmp, 512);
            if (plainhttp && (p->proto == P_S3 || p->proto == P_AZURE)) {
                wchar_t t2[520];
                _snwprintf(t2, 520, L"http://%s", tmp);
                wcpy(tmp, t2, 512);
            }
            SetDlgItemTextW(h, IDC_HOST, tmp);
            repl_d(p->user, d, tmp, 512);
            if (tmp[0]) SetDlgItemTextW(h, IDC_USER, tmp);
            SetDlgItemTextW(h, IDC_RDIR, p->rdir);
            if (p->region) { repl_d(p->region, d, tmp, 512); SetDlgItemTextW(h, IDC_REGION, tmp); }
            else SetDlgItemTextW(h, IDC_REGION, L"");
            const wchar_t *dash = wcsstr(p->name, L" – ");
            wchar_t pn[64];
            wcpy(pn, p->name, 64);
            if (dash) pn[dash - p->name] = 0;
            _snwprintf(tmp, 512, L"%s (%s)", d[0] ? d : L"ny", pn);
            SetDlgItemTextW(h, IDC_NAME, tmp);
            SetDlgItemTextW(h, IDC_PROVNOTE, p->note);
            g_siteCur[0] = 0;
            SendDlgItemMessageW(h, IDC_SITELIST, LB_SETCURSEL, (WPARAM)-1, 0);
            SetFocus(GetDlgItem(h, IDC_PASS));
            break;
        }
        case IDC_SHOWPASS: {
            HWND e = GetDlgItem(h, IDC_PASS);
            SendMessageW(e, EM_SETPASSWORDCHAR, IsDlgButtonChecked(h, IDC_SHOWPASS) ? 0 : 0x25CF, 0);
            InvalidateRect(e, NULL, TRUE);
            break;
        }
        case IDC_BROWSEKEY: {
            wchar_t f[MAX_PATH];
            GetDlgItemTextW(h, IDC_KEYFILE, f, MAX_PATH);
            OPENFILENAMEW of;
            memset(&of, 0, sizeof of);
            of.lStructSize = sizeof of;
            of.hwndOwner = h;
            of.lpstrFilter = L"Private nøgler (OpenSSH, PEM, PuTTY .ppk)\0*.*\0";
            of.lpstrFile = f;
            of.nMaxFile = MAX_PATH;
            of.lpstrTitle = L"Vælg privat SSH-nøgle";
            of.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
            if (GetOpenFileNameW(&of)) SetDlgItemTextW(h, IDC_KEYFILE, f);
            break;
        }
        case IDC_BROWSELDIR: browse_folder(h, IDC_LDIR); break;
        case IDC_NEW: {
            Site s;
            site_defaults(&s);
            site_to_fields(h, &s);
            g_siteCur[0] = 0;
            SendDlgItemMessageW(h, IDC_SITELIST, LB_SETCURSEL, (WPARAM)-1, 0);
            SetFocus(GetDlgItem(h, IDC_NAME));
            break;
        }
        case IDC_SAVE:
        case IDC_CLONE: {
            Site s;
            fields_to_site(h, &s);
            if (!s.host[0]) { msg_info(h, L"Mangler vært", L"Udfyld mindst feltet Vært."); break; }
            s.passlocked = g_siteLocked && !_wcsicmp(g_siteCur, s.name);
            if (id == IDC_CLONE) {
                wchar_t nn[128];
                _snwprintf(nn, 128, L"%s (kopi)", s.name);
                wcpy(s.name, nn, 128);
            } else if (g_siteCur[0] && _wcsicmp(g_siteCur, s.name)) site_delete(g_siteCur);   /* omdøbt */
            site_save(&s);
            wcpy(g_siteCur, s.name, 128);
            SetDlgItemTextW(h, IDC_NAME, s.name);
            sites_fill(h, s.name);
            break;
        }
        case IDC_DELSITE: {
            if (!g_siteCur[0]) break;
            wchar_t t[300];
            _snwprintf(t, 300, L"Slet forbindelsen \"%s\"?", g_siteCur);
            if (!confirm(h, L"Slet forbindelse", t)) break;
            site_delete(g_siteCur);
            g_siteCur[0] = 0;
            sites_fill(h, NULL);
            SendMessageW(h, WM_COMMAND, IDC_NEW, 0);
            break;
        }
        case IDC_SITEDISC:                  /* afbryd alle åbne forbindelser – dialogen bliver stående */
            ui_disconnect_all();
            sm_buttons(h);
            if (!ui_remote_count()) SetFocus(GetDlgItem(h, IDOK));
            return TRUE;
        case IDC_SITEEXP:
            if (!g_siteCur[0]) { msg_info(h, L"Eksportér", L"Vælg (eller gem) den forbindelse, der skal eksporteres."); break; }
            site_export(h, g_siteCur);
            break;
        case IDC_IMPORT: {
            HMENU pm = CreatePopupMenu();
            AppendMenuW(pm, MF_STRING, 1, L"Fra &andre programmer (Total Commander, WinSCP, FileZilla, PuTTY ...)...");
            AppendMenuW(pm, MF_STRING, 2, L"Fra en &OneSFTP-fil (eksporteret forbindelse eller indstillinger)...");
            RECT r;
            GetWindowRect(GetDlgItem(h, IDC_IMPORT), &r);
            int c = TrackPopupMenu(pm, TPM_RETURNCMD | TPM_LEFTALIGN, r.left, r.bottom, 0, h, NULL);
            DestroyMenu(pm);
            if (!c) break;
            if (vault_level() == VL_FULL && !vault_unlocked() && !vault_ask_unlock(h)) break;
            if (c == 1 ? dlg_import_apps(h) : cfg_import(h)) sites_fill(h, NULL);
            break;
        }
        case IDOK: {
            Site s;
            fields_to_site(h, &s);
            if (!s.host[0]) { msg_info(h, L"Mangler vært", L"Udfyld mindst feltet Vært."); break; }
            *g_siteOut = s;
            EndDialog(h, 1);
            break;
        }
        case IDCANCEL: EndDialog(h, 0); break;
        }
        return TRUE;
    }
    }
    return FALSE;
}

int dlg_sites(HWND owner, Site *out)
{
    g_siteOut = out;
    return (int)dlgbox(IDD_SITES, owner, sites_proc, 0) == 1;
}

/* ================= Egenskaber ================= */
typedef struct PropP { const wchar_t *name, *info; unsigned *mode; int *rec; int canrec; int busy; } PropP;
static const int g_permIds[9] = {IDC_P_UR, IDC_P_UW, IDC_P_UX, IDC_P_GR, IDC_P_GW, IDC_P_GX, IDC_P_OR, IDC_P_OW, IDC_P_OX};

static void props_show(HWND h, unsigned mode, int setoct)
{
    for (int i = 0; i < 9; i++) CheckDlgButton(h, g_permIds[i], (mode & (1u << (8 - i))) ? BST_CHECKED : BST_UNCHECKED);
    if (setoct) {
        wchar_t o[16];
        _snwprintf(o, 16, L"%04o", mode & 07777);
        SetDlgItemTextW(h, IDC_P_OCTAL, o);
    }
}

static INT_PTR CALLBACK props_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    PropP *p = (PropP *)GetWindowLongPtrW(h, DWLP_USER);
    switch (m) {
    case WM_INITDIALOG:
        p = (PropP *)l;
        SetWindowLongPtrW(h, DWLP_USER, (LONG_PTR)p);
        set_icon(h);
        SetDlgItemTextW(h, IDC_P_NAME, p->name);
        SetDlgItemTextW(h, IDC_P_INFO, p->info);
        p->busy = 1;
        props_show(h, *p->mode, 1);
        p->busy = 0;
        EnableWindow(GetDlgItem(h, IDC_P_RECURSE), p->canrec);
        center_on(h, GetParent(h));
        return TRUE;
    case WM_COMMAND: {
        int id = LOWORD(w);
        if (p && !p->busy && id >= IDC_P_UR && id <= IDC_P_OX) {
            unsigned mode = *p->mode & ~0777u;
            for (int i = 0; i < 9; i++) if (IsDlgButtonChecked(h, g_permIds[i]) == BST_CHECKED) mode |= 1u << (8 - i);
            *p->mode = mode;
            p->busy = 1;
            props_show(h, mode, 1);
            p->busy = 0;
        } else if (p && !p->busy && id == IDC_P_OCTAL && HIWORD(w) == EN_CHANGE) {
            wchar_t o[16];
            GetDlgItemTextW(h, IDC_P_OCTAL, o, 16);
            *p->mode = (unsigned)wcstoul(o, NULL, 8) & 07777;
            p->busy = 1;
            props_show(h, *p->mode, 0);
            p->busy = 0;
        } else if (id == IDOK && p) {
            *p->rec = IsDlgButtonChecked(h, IDC_P_RECURSE) == BST_CHECKED;
            EndDialog(h, 1);
        } else if (id == IDCANCEL) EndDialog(h, 0);
        return TRUE;
    }
    }
    return FALSE;
}

int dlg_props(HWND owner, const wchar_t *name, const wchar_t *info, unsigned *mode, int *recursive, int canrec)
{
    PropP p = {name, info, mode, recursive, canrec, 0};
    return (int)dlgbox(IDD_PROPS, owner, props_proc, (LPARAM)&p) == 1;
}

/* ================= Master-adgangskode ================= */
int vault_ask_unlock(HWND owner)
{
    if (!vault_enabled() || vault_unlocked()) return 1;
    for (int tries = 0; tries < 3; tries++) {
        wchar_t pw[256] = L"";
        const wchar_t *pr = tries ? L"Forkert master-adgangskode. Prøv igen:" :
                                    L"Dine gemte koder er beskyttet af en master-adgangskode.\nSkriv master-adgangskoden:";
        if (!dlg_input(owner, L"Master-adgangskode", pr, pw, 256, IN_PASSWORD)) return 0;
        int ok = vault_unlock(pw) == 0;
        SecureZeroMemory(pw, sizeof pw);
        if (ok) return 1;
    }
    msg_info(owner, L"Master-adgangskode", L"Forkert master-adgangskode tre gange. Gemte koder er ikke tilgængelige, før du låser op.");
    return 0;
}

static void master_label(HWND h)
{
    int lv = vault_level();
    SendDlgItemMessageW(SP(h), IDC_S_VLEVEL, CB_SETCURSEL, lv, 0);
    EnableWindow(GetDlgItem(SP(h), IDC_S_MASTERSET), lv > 0);
    SetDlgItemTextW(SP(h), IDC_S_MASTERST,
        lv == VL_FULL ? L"Hele programmet er låst: koden kræves ved start, og alle forbindelser, godkendte servere og loggen er krypteret. Glemt kode = alt skal nulstilles." :
        lv == VL_PASSWORDS ? L"Gemte koder kræver master-adgangskoden (oven i Windows' beskyttelse). Værter og brugernavne kan ses." :
                             L"Gemte koder er beskyttet af din Windows-bruger (DPAPI).");
}

/* Spørg om ny master-adgangskode to gange. Returnerer 0 ved succes. */
static int master_new(HWND h)
{
    wchar_t a[256] = L"", b[256] = L"";
    int r = -1;
    if (!dlg_input(h, L"Ny master-adgangskode",
                   L"Vælg en master-adgangskode (mindst 8 tegn).\nDen kan IKKE gendannes, hvis du glemmer den.", a, 256, IN_PASSWORD))
        return -1;
    if (wcslen(a) < 8) msg_info(h, L"For kort", L"Master-adgangskoden skal være mindst 8 tegn.");
    else if (!dlg_input(h, L"Gentag master-adgangskode", L"Skriv master-adgangskoden igen:", b, 256, IN_PASSWORD)) ;
    else if (wcscmp(a, b)) msg_info(h, L"Ikke ens", L"De to adgangskoder var ikke ens. Intet er ændret.");
    else if (vault_set(a)) msg_error(h, L"Fejl", "Master-adgangskoden kunne ikke sættes.");
    else r = 0;
    SecureZeroMemory(a, sizeof a);
    SecureZeroMemory(b, sizeof b);
    return r;
}

static void master_level_changed(HWND h)
{
    int want = (int)SendDlgItemMessageW(SP(h), IDC_S_VLEVEL, CB_GETCURSEL, 0, 0), have = vault_level();
    if (want == have || want < 0) return;
    if (want == VL_FULL && !confirm(h, L"Lås hele programmet",
        L"OneSFTP vil kræve master-adgangskoden ved hver start, og alle forbindelser, godkendte servere og overførselsloggen krypteres.\n\n"
        L"Glemmer du koden, er eneste udvej at nulstille OneSFTP – så slettes alle gemte forbindelser.\n\nFortsæt?")) { master_label(h); return; }
    if (have == VL_OFF) {
        if (master_new(h) == 0 && want == VL_FULL) vault_set_level(VL_FULL);
    } else if (vault_ask_unlock(h)) {
        if (want == VL_OFF) {
            if (confirm_no(h, L"Fjern master-adgangskode", L"Gemte koder beskyttes derefter kun af din Windows-bruger (DPAPI), og intet kræver kode ved start. Fortsæt?"))
                if (vault_remove()) msg_error(h, L"Fejl", "Master-adgangskoden kunne ikke fjernes.");
        } else if (vault_set_level(want)) msg_error(h, L"Fejl", "Beskyttelsesniveauet kunne ikke ændres.");
    }
    master_label(h);
}

static void master_change(HWND h)
{
    if (!vault_enabled() || !vault_ask_unlock(h)) return;
    if (master_new(h) == 0) msg_info(h, L"Master-adgangskode skiftet", L"Alt er nu krypteret med den nye master-adgangskode.");
    master_label(h);
}

/* ================= Låseskærm ================= */
static INT_PTR CALLBACK lock_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    (void)l;
    switch (m) {
    case WM_INITDIALOG:
        set_icon(h);
        protect_window(h);
        SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetTimer(h, 1, 250, NULL);
        SendMessageW(h, WM_TIMER, 1, 0);
        SetForegroundWindow(h);
        SetFocus(GetDlgItem(h, IDC_L_PASS));
        return FALSE;
    case WM_TIMER: {
        int d = vault_delay_ms();
        wchar_t t[160] = L"";
        if (d > 0) {
            _snwprintf(t, 160, L"Forkert kode (%d forsøg) – vent %d sek. før næste forsøg", vault_fail_count(), (d + 999) / 1000);
        }
        int was = IsWindowEnabled(GetDlgItem(h, IDC_L_PASS));
        if (d <= 0 && GetPropW(h, L"err")) wcscpy(t, L"Forkert kode – prøv igen.");
        wchar_t cur[160];
        GetDlgItemTextW(h, IDC_L_WAIT, cur, 160);
        if ((!GetPropW(h, L"err") || d > 0 || t[0]) && wcscmp(cur, t)) SetDlgItemTextW(h, IDC_L_WAIT, t);
        EnableWindow(GetDlgItem(h, IDOK), d <= 0);
        EnableWindow(GetDlgItem(h, IDC_L_PASS), d <= 0);
        if (!was && d <= 0) {                     /* klar igen: sæt markøren tilbage i feltet */
            SendDlgItemMessageW(h, IDC_L_PASS, EM_SETSEL, 0, -1);
            SetFocus(GetDlgItem(h, IDC_L_PASS));
        }
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDOK: {
            if (vault_delay_ms() > 0) return TRUE;
            wchar_t pw[256];
            GetDlgItemTextW(h, IDC_L_PASS, pw, 256);
            HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
            int ok = vault_unlock(pw) == 0;
            SetCursor(old);
            SecureZeroMemory(pw, sizeof pw);
            SetDlgItemTextW(h, IDC_L_PASS, L"");
            if (ok) { KillTimer(h, 1); EndDialog(h, 1); return TRUE; }
            SetPropW(h, L"err", (HANDLE)1);
            SetDlgItemTextW(h, IDC_L_WAIT, L"Forkert master-adgangskode.");
            SendMessageW(h, WM_TIMER, 1, 0);
            SetFocus(GetDlgItem(h, IDC_L_PASS));
            return TRUE;
        }
        case IDC_L_RESET: {
            wchar_t t[64] = L"";
            if (!dlg_input(h, L"Nulstil OneSFTP",
                           L"ALT slettes: gemte forbindelser og koder, godkendte servere, indstillinger og overførselslog.\nSkriv NULSTIL for at bekræfte:",
                           t, 64, 0)) return TRUE;
            if (wcscmp(t, L"NULSTIL") && wcscmp(t, TR(L"NULSTIL"))) { msg_info(h, L"Nulstil", L"Der blev ikke skrevet NULSTIL – intet er slettet."); return TRUE; }
            vault_reset_all();
            KillTimer(h, 1);
            RemovePropW(h, L"err");
            EndDialog(h, 2);
            return TRUE;
        }
        case IDCANCEL:
            KillTimer(h, 1);
            RemovePropW(h, L"err");
            EndDialog(h, 0);
            return TRUE;
        }
        break;
    case WM_DESTROY:
        RemovePropW(h, L"err");
        break;
    }
    return FALSE;
}

/* 1 = låst op, 0 = afslut, 2 = nulstillet */
int lock_screen(HWND owner)
{
    return (int)dlgbox(IDD_LOCK, owner, lock_proc, 0);
}

/* ================= Indstillinger ================= */
/* ================= Indstillinger: sider, rullebar rude og "?"-hjælp ================= */
/* Hvert punkt i menutræet er én side. Gruppepunkterne (Generelt, Sikkerhed, Forbindelse, System) er oversigter;
   underpunkterne viser kun deres egne felter. */
static const int C_GEN[] = {IDC_S_OVTEXT, 0};
static const int C_FILES[] = {IDC_S_GL1, IDC_S_EDITOR, IDC_S_BROWSE, IDC_S_CONFDEL, IDC_S_CONFOW, IDC_S_KEEPTIME, IDC_S_RECYCLE, IDC_S_REMPOS, IDC_S_SZL, IDC_S_SZUNIT, IDC_S_SZL2, IDC_S_SZDEC, IDC_S_SZEX, 0};
static const int C_START[] = {IDC_S_GL2, IDC_S_LMODE, IDC_S_LDIR, IDC_S_LBROWSE, IDC_S_GL3, IDC_S_RMODE, IDC_S_RDIR, IDC_S_RBROWSE, 0};
static const int C_VIEW[] = {IDC_S_VL1, IDC_S_THEME, IDC_S_THEMEEDIT, IDC_S_ACCL, IDC_S_ACCENT, IDC_S_ACCPICK, IDC_S_ACCSW, IDC_S_HIDDEN,
                             IDC_S_BTNL, IDC_S_GREENBTN, IDC_S_REDBTN, IDC_S_TYPECOL, IDC_S_TYPEL1, IDC_S_TYPEGRP, IDC_S_TYPEPICK,
                             IDC_S_TYPESW, IDC_S_TYPEL2, IDC_S_TYPEEXT, IDC_S_TYPEDEF, IDC_S_ZOOML, IDC_S_ZOOM, IDC_S_VL2, 0};
static const int C_SOUND[] = {IDC_S_SND0, IDC_S_SND1, IDC_S_SND2, IDC_S_SND3, IDC_S_SND4, IDC_S_SNDP0, IDC_S_SNDP1, IDC_S_SNDP2,
                              IDC_S_SNDP3, IDC_S_SNDP4, IDC_S_SNDNOTE, IDC_S_SNDWIN, IDC_S_VOLL, IDC_S_VOL, 0};
static const int C_FEAT[] = {IDC_S_FNOTIFY, IDC_S_FN1, IDC_S_FTABS, IDC_S_FN2, IDC_S_FFAV, IDC_S_FN3, IDC_S_FQV, IDC_S_FN4, IDC_S_FN5, 0};
static const int C_TBAR[] = {IDC_S_TBON, IDC_S_TBSIZEL, IDC_S_TBSIZE, IDC_S_TBCOLL, IDC_S_TBCOLOR, IDC_S_TBTEXT, IDC_S_TBLISTL, IDC_S_TBLIST, IDC_S_TBUP,
                             IDC_S_TBDOWN, IDC_S_TBREN, IDC_S_TBDEL, IDC_S_TBADD, IDC_S_TBRESET, IDC_S_TBLOCK, IDC_S_TBBLOCK, IDC_S_TBNOTE, 0};
static const int C_LANG[] = {IDC_S_LL1, IDC_S_LANG, IDC_S_LL2, IDC_S_DATEFMT, IDC_S_LL3, 0};
static const int C_SEC[] = {IDC_S_SECSCORE, IDC_S_SECLIST, IDC_S_SECREC, 0};
static const int C_CRYPT[] = {IDC_S_STRONG, IDC_S_TLSL, IDC_S_TLSVER, IDC_S_REVOKE, IDC_S_STRICT, IDC_S_WARNPLAIN, IDC_S_BLOCKPLAIN, IDC_S_PASV, 0};
static const int C_PASS[] = {IDC_S_SL6, IDC_S_VLEVEL, IDC_S_MASTERSET, IDC_S_MASTERST, IDC_S_NOSAVE, IDC_S_SL7, IDC_S_LOCKAUTH,
                             IDC_S_LOCKCODE, IDC_S_SL9, IDC_S_SCRLOCK, IDC_S_SL10, IDC_S_LOCKWIN, IDC_S_LOCKWINMODE, IDC_S_SL1,
                             IDC_S_IDLE, IDC_S_SL2, IDC_S_CLIP, IDC_S_CAPTURE, 0};
static const int C_PROT[] = {IDC_S_MOTW, IDC_S_EXEL, IDC_S_EXEDL, IDC_S_CLEARHIST, IDC_S_MSDLL, IDC_S_EXTRAHARD, 0};
static const int C_PERM[] = {IDC_S_SL3, IDC_S_PERMMODE, IDC_S_SL4, IDC_S_FPERM, IDC_S_SL5, IDC_S_DPERM, 0};
static const int C_LOG[] = {IDC_S_XLOG, IDC_S_OPENLOG, IDC_S_LOGDISK, IDC_S_EVLOG, IDC_S_EVREG, IDC_S_EVNOTE, 0};
static const int C_CON[] = {IDC_S_OVTEXT, 0};
static const int C_TIME[] = {IDC_S_FL1, IDC_S_CONNPANEL, IDC_S_FL2, IDC_S_TIMEOUT, IDC_S_FL3, IDC_S_FL4, IDC_S_KEEPALIVE, IDC_S_FL5, 0};
static const int C_SPEED[] = {IDC_S_FL6, IDC_S_LIMUP, IDC_S_FL7, IDC_S_FL8, IDC_S_LIMDN, IDC_S_FL9, 0};
static const int C_SYS[] = {IDC_S_OVTEXT, 0};
static const int C_DATA[] = {IDC_S_DDL1, IDC_S_DDPATH, IDC_S_DDOPEN, IDC_S_DDL2, IDC_S_DDMODE, IDC_S_DDDIR, IDC_S_DDBROWSE, IDC_S_DDMOVE, IDC_S_DDNOTE, 0};
static const int C_BACK[] = {IDC_S_BKAUTO, IDC_S_BKLIST, IDC_S_BKNOW, IDC_S_BKREST, IDC_S_BKOPEN, IDC_S_BKNOTE, 0};
static const int C_UPD[] = {IDC_S_UPDATE, IDC_S_UPNOW, IDC_S_UPVER, 0};
static const int C_ORG[] = {IDC_S_ORGSTAT, IDC_S_DEFL, IDC_S_DEFFILE, IDC_S_DEFBROWSE, IDC_S_DEFNOTE, IDC_S_DEFMAKE, 0};
static const int C_DICT[] = {IDC_S_ORDLIST, IDC_S_ORDTEXT, 0};
static const int C_WELCOME[] = {IDC_S_WBANNER, IDC_S_WHEAD, IDC_S_WELCOME, 0};
static const int C_DON[] = {IDC_S_DL1, IDC_S_DL2, IDC_S_DONATE, IDC_S_DL3, 0};

enum { N_WELCOME, N_GEN, N_FILES, N_START, N_VIEW, N_LANG, N_SOUND, N_FEAT, N_TBAR, N_SEC, N_CRYPT, N_PASS, N_PROT, N_PERM, N_LOG, N_CON, N_TIME, N_SPEED,
       N_SYS, N_DATA, N_BACK, N_UPD, N_ORG, N_DICT, N_DON };
typedef struct { int sub, siid; const wchar_t *name, *title, *desc; const int *ctl; } SetNode;
static const SetNode NODES[] = {
    {0, SIID_INFO, L"Velkommen", L"Velkommen til OneSFTP", L"", C_WELCOME},
    {0, SIID_SETTINGS, L"Generelt", NULL, L"Grundindstillinger for, hvordan OneSFTP arbejder med dine filer. Vælg et punkt i menuen for at ændre det.", C_GEN},
    {1, SIID_DOCNOASSOC, L"Filer og editor", NULL, L"Hvilket program F4 åbner filer i, og hvad OneSFTP spørger om, før noget slettes eller overskrives.", C_FILES},
    {1, SIID_FOLDER, L"Startmapper", NULL, L"Den mappe, hvert panel viser, når OneSFTP starter.", C_START},
    {1, SIID_DESKTOPPC, L"Udseende", NULL, L"Tema, accentfarve, farver efter filtype og hvilke filer der vises i panelerne.", C_VIEW},
    {1, SIID_WORLD, L"Sprog og format", NULL, L"Programmets sprog og hvordan datoer vises.", C_LANG},
    {1, SIID_AUDIOFILES, L"Lyd", NULL, L"Små lyde, når noget sker. Alle er slået fra fra start.", C_SOUND},
    {1, SIID_SETTINGS, L"Ekstra funktioner", NULL, L"Funktioner, du selv kan slå til. Alle er slået fra fra start.", C_FEAT},
    {1, SIID_APPLICATION, L"Ikonlinje", NULL, L"En linje med dine egne knapper under menuen. Den er slået fra fra start.", C_TBAR},
    {0, SIID_SHIELD, L"Sikkerhed", NULL, L"Overblik over din beskyttelse. Grønne punkter er som anbefalet – dobbeltklik på et punkt for at ændre det.", C_SEC},
    {1, SIID_KEY, L"Kryptering og servere", NULL, L"Hvordan forbindelserne krypteres, og hvilke servere og certifikater der godtages.", C_CRYPT},
    {1, SIID_LOCK, L"Adgangskoder og låsning", NULL, L"Beskyttelse af dine gemte adgangskoder, og hvornår OneSFTP låser sig selv.", C_PASS},
    {1, SIID_SHIELD, L"Beskyttelse", NULL, L"Beskyttelse mod skadelige filer og fremmed kode i OneSFTP.", C_PROT},
    {1, SIID_USERS, L"Rettigheder", NULL, L"Hvilke rettigheder filer og mapper får, når du uploader til en server.", C_PERM},
    {1, SIID_STACK, L"Log og revision", NULL, L"Hvad OneSFTP logger, og om hændelser sendes videre til Windows' hændelseslog.", C_LOG},
    {0, SIID_NETWORKCONNECT, L"Forbindelse", NULL, L"Hvor nye forbindelser åbnes, hvor længe der ventes, og hvor hurtigt der må overføres.", C_CON},
    {1, SIID_SERVER, L"Tidsgrænser", NULL, L"Hvor nye forbindelser åbnes, og hvor længe der ventes på serveren.", C_TIME},
    {1, SIID_NETWORKCONNECT, L"Hastighed", NULL, L"Begræns hastigheden, fx på en langsom eller delt forbindelse.", C_SPEED},
    {0, SIID_DRIVEFIXED, L"System", NULL, L"Hvor dine data ligger, backup, opdateringer, central styring og ordbog.", C_SYS},
    {1, SIID_FOLDER, L"Datamappe", NULL, L"Vælg, hvor OneSFTP gemmer indstillinger, forbindelser og godkendte servere.", C_DATA},
    {1, SIID_STACK, L"Backup og gendannelse", NULL, L"Sikkerhedskopier af dine indstillinger og forbindelser – og gendannelse af en ældre udgave.", C_BACK},
    {1, SIID_INFO, L"Opdateringer", NULL, L"OneSFTP kan selv finde ud af, om der er kommet en ny version.", C_UPD},
    {1, SIID_USERS, L"Organisation", NULL, L"Central styring fra din IT-afdeling (gruppepolitik/Intune) og fælles standarder fra netværket.", C_ORG},
    {1, SIID_HELP, L"Ordbog", NULL, L"Fagord forklaret på almindeligt dansk. Vælg et ord til venstre.", C_DICT},
    {0, -1, L"Donation", L"Støt OneSFTP", L"", C_DON},
};
#define NNODE ((int)(sizeof NODES / sizeof NODES[0]))
static const int C_COMMON[] = {IDC_S_PTITLE, IDC_S_PDESC, 0};

static int node_has(int node, int ctl)
{
    for (const int *p = NODES[node].ctl; *p; p++) if (*p == ctl) return 1;
    return 0;
}

/* hjælpetekst til hver indstilling ("?"-ikonet og tooltip på selve feltet) */
typedef struct { int id, page; const wchar_t *txt; } SetHelp;
static const SetHelp HELP[] = {
    {IDC_S_EDITOR, 0, L"Programmet, der åbner filer, når du trykker F4 (Rediger) – fx VS Code eller Notesblok. "
                      L"Når du gemmer i editoren, uploader OneSFTP filen automatisk igen."},
    {IDC_S_CONFDEL, 0, L"Spørger \"Er du sikker?\", før filer og mapper slettes. "
                       L"Anbefales: en fil, der er slettet på serveren, kan ikke fortrydes."},
    {IDC_S_CONFOW, 0, L"Spørger, før en eksisterende fil med samme navn overskrives. "
                      L"Slå kun fra, hvis du ofte lægger hele hjemmesider op og ved, hvad du gør."},
    {IDC_S_HIDDEN, 0, L"Viser filer, der starter med punktum (fx .htaccess og .env), og skjulte Windows-filer. "
                      L"Brug det, når du skal rette serverindstillinger på et webhotel."},
    {IDC_S_KEEPTIME, 0, L"Den kopierede fil får samme \"Ændret\"-tidspunkt som originalen. "
                        L"Gør Synkronisér (Ctrl+S) præcis, så kun ændrede filer kopieres."},
    {IDC_S_RECYCLE, 0, L"Lokale filer, du sletter, havner i Windows' papirkurv, så de kan fortrydes. "
                       L"Gælder ikke filer på serveren – dem kan man ikke fortryde."},
    {IDC_S_REMPOS, 0, L"OneSFTP åbner samme sted på skærmen og i samme størrelse, som da du lukkede den."},
    {IDC_S_SZUNIT, 0, L"Hvordan kolonnen Størrelse viser filerne. Automatisk vælger B, KB, MB eller GB efter størrelsen. Bytes viser det præcise tal. 1 KB = 1024 bytes, som i Windows' Stifinder. Statuslinjen og fremskridtet bruger samme decimaler."},
    {IDC_S_SZDEC, 0, L"Antal decimaler ved KB, MB og GB. 0 = afrundet til hele tal."},
    {IDC_S_LMODE, 0, L"Den mappe, venstre panel viser, når OneSFTP starter: "
                     L"den mappe du brugte sidst, eller altid en fast mappe (fx dit projekt)."},
    {IDC_S_RMODE, 0, L"Den mappe, højre panel viser, når OneSFTP starter: "
                     L"den mappe du brugte sidst, eller altid en fast mappe."},
    {IDC_S_STRONG, 1, L"Afviser forældet og svag kryptering (SHA1, CBC og DSA). "
                      L"Bør altid være slået til. Slå kun fra midlertidigt, hvis en meget gammel server ikke vil forbinde."},
    {IDC_S_TLSVER, 1, L"Hvilke TLS-versioner der bruges til FTPS, WebDAV, S3 og Azure. \"TLS 1.2 og 1.3\" passer til alle "
                      L"moderne servere. \"Kun TLS 1.3\" er strengest, men gamle servere kan ikke forbinde. \"Kun TLS 1.2\" bruges kun, "
                      L"hvis en bestemt server har problemer med TLS 1.3."},
    {IDC_S_REVOKE, 1, L"Normalt godtages et certifikat, hvis udstederens tilbagekaldelsesliste ikke kan nås (som i browsere) – "
                      L"et tilbagekaldt certifikat afvises altid. Med streng kontrol afvises forbindelsen også, når status ikke kan "
                      L"tjekkes. Kan give problemer med interne servere og uden internet."},
    {IDC_S_BLOCKPLAIN, 1, L"Forbindelser uden kryptering (FTP uden TLS, WebDAV/HTTP over http og TFTP) kan slet ikke oprettes. "
                          L"Anbefales i firmaer: så kan ingen ved et uheld sende koder og filer i klartekst."},
    {IDC_S_EXEDL, 1, L"Hvad der sker, når du henter programfiler (.exe, .msi, .ps1, .bat, .js osv.) fra en server: "
                     L"\"Advar\" spørger først, \"Bloker\" springer dem over. Programfiler fra en server kan indeholde skadelig kode."},
    {IDC_S_CLEARHIST, 1, L"Når OneSFTP lukkes, glemmes de mapper, du sidst brugte. Godt på en delt pc, så den næste ikke kan se, "
                         L"hvor du har arbejdet."},
    {IDC_S_EVLOG, 1, L"Logins, overførsler, sletninger og sikkerhedshændelser skrives også til Windows' hændelseslog (Program). "
                     L"Så kan firmaets overvågning (SIEM, fx Microsoft Sentinel eller Splunk) samle dem op. Adgangskoder logges aldrig."},
    {IDC_S_THEME, 0, L"Lyst, mørkt eller høj kontrast – eller dine egne farver (Tilpas egne farver)."},
    {IDC_S_ACCENT, 0, L"Farven på markeringen i panelerne og den aktive stilinje. \"Windows' accentfarve\" følger den farve, du har valgt i Windows (Indstillinger → Personlige indstillinger → Farver)."},
    {IDC_S_GREENBTN, 0, L"Forbind- og Afbryd forbindelse-knapperne i Site Manager kan være grøn og rød med en svag glød. Gløden følger Windows' indstilling for animationer."},
    {IDC_S_ZOOM, 0, L"Skriftstørrelsen i fillisterne. Du kan også holde Ctrl nede og rulle med musehjulet over et panel."},
    {IDC_S_VOL, 0, L"Lydstyrken for OneSFTP's indbyggede lyde. Lyde, du har valgt i Windows' Lyde-panel, afspilles i deres egen styrke."},
    {IDC_S_TYPECOL, 0, L"Filnavne farves efter filtypen – fx programfiler røde og arkiver lilla. Vælg en gruppe for at ændre dens farve og endelser (adskilt af mellemrum). Markerede og skjulte filer har altid deres egen farve."},
    {IDC_S_SND0, 0, L"OneSFTP's lyde er små og indbyggede. Du kan også vælge andre lyde i Windows' Lyde-panel under \"OneSFTP\" – det, du vælger dér, bruges i stedet."},
    {IDC_S_FTABS, 0, L"Med faneblade kan hvert panel have flere mapper og forbindelser åbne. Forbindelser i skjulte faneblade holdes åbne. Slår du faneblade fra igen, lukkes de ekstra faneblade."},
    {IDC_S_TBON, 0, L"Ikonlinjen ligger under menuen. Træk filer, mapper (lokale og på servere), forbindelser fra Site Manager og menupunkter op på den – hver bliver en knap. Højreklik på en knap for at omdøbe, flytte eller slette den. Linjen gør intet af sig selv, når OneSFTP starter – kun når du klikker."},
    {IDC_S_TBLIST, 0, L"Knapperne i den rækkefølge, de står på linjen. Forbindelser gemmes kun med navnet fra Site Manager – aldrig adgangskode, vært eller brugernavn. Du kan også trække knapperne rundt direkte på linjen."},
    {IDC_S_TBBLOCK, 1, L"Programfiler (.exe, .bat, .cmd, .ps1, .vbs, .js, .msi, .lnk osv.) kan køre kode på din pc. Uden dette valg skal de bekræftes med fuld sti, hver gang de startes fra ikonlinjen. Med valget startes de slet ikke."},
    {IDC_S_FQV, 0, L"Hurtigvisning viser tekstfiler som tekst og andre filer som hex (de første 256 KB). Filer på en server hentes kun, hvis de fylder højst 1 MB. Indholdet vises aldrig som andet end tekst."},
    {IDC_S_LANG, 0, L"Sproget i menuer, vinduer og hjælp. \"Automatisk\" følger Windows (dansk, tysk – ellers engelsk). Loggen er altid på dansk."},
    {IDC_S_DATEFMT, 0, L"Hvordan \"Ændret\"-tidspunkter vises i panelerne: dansk (07-12-2026), ISO (2026-12-07) eller som i Windows."},
    {IDC_S_BKAUTO, 0, L"Hver gang du ændrer indstillinger eller forbindelser, gemmes en kopi. De 10 seneste beholdes, og du kan gendanne "
                      L"en af dem nedenfor. Små ting som vinduets placering udløser ikke en ny backup."},
    {IDC_S_DDMODE, 0, L"AppData: kun din Windows-bruger på denne pc (standard). Ved siden af programmet: bærbar tilstand, fx på et USB-stik. "
                      L"En mappe, du vælger: fx dit hjemmedrev på netværket, så dine forbindelser følger dig."},
    {IDC_S_DEFFILE, 0, L"En fil på netværket med firmaets standarder (lav den med knappen nedenfor). Standarderne bruges, hvor du ikke selv "
                       L"har valgt noget, og nye forbindelser fra filen lægges i Site Manager. Filen kan aldrig slå sikkerhed fra."},
    {IDC_S_STRICT, 1, L"Forbinder kun til servere, du har godkendt før – nye servere afvises i stedet for at spørge. "
                      L"Brug det på pc'er, hvor andre også arbejder."},
    {IDC_S_WARNPLAIN, 1, L"Advarer, før du logger ind uden kryptering (FTP uden TLS eller http). "
                         L"Uden kryptering kan andre på netværket se både adgangskode og filer."},
    {IDC_S_PASV, 1, L"Ved FTP sendes data altid til den server, du er forbundet til – aldrig til en anden adresse, "
                    L"som serveren foreslår. Beskytter mod et kendt FTP-angreb (\"FTP bounce\")."},
    {IDC_S_MOTW, 1, L"Markerer downloadede filer som \"hentet fra internettet\". "
                    L"Så advarer Windows, hvis du senere prøver at køre en downloadet fil."},
    {IDC_S_CAPTURE, 1, L"Kodevinduer kan ikke ses på skærmoptagelser, ved skærmdeling i Teams eller af fjernsupport. "
                       L"Anbefales – især hvis du deler skærm."},
    {IDC_S_CLIP, 1, L"Når du har kopieret en sti, ryddes udklipsholderen igen efter 30 sekunder, "
                    L"så den ikke ligger og flyder."},
    {IDC_S_UPDATE, 1, L"Spørger knuds.net højst én gang i døgnet, om der er en ny version (fx med sikkerhedsrettelser). "
                      L"Der sendes kun versionsnummeret – intet hentes eller køres automatisk."},
    {IDC_S_LOCKWIN, 1, L"Hvad OneSFTP gør, når du låser Windows (Win+L), eller pc'en går i dvale. \"Skærmlås\" skjuler alt "
                       L"og lader overførsler køre videre. \"Afbryd alt\" lukker forbindelserne og glemmer master-adgangskoden "
                       L"(kører der en overførsel, sker det, når den er færdig)."},
    {IDC_S_LOCKWINMODE, 1, L"\"Skærmlås\" skjuler alt og lader overførsler køre videre. \"Afbryd alt\" lukker forbindelserne og "
                           L"glemmer master-adgangskoden (kører der en overførsel, sker det, når den er færdig)."},
    {IDC_S_LOCKAUTH, 1, L"Skærmlåsen (Ctrl+Alt+L) skjuler alt i OneSFTP, mens overførsler kører videre. Du låser op med "
                        L"Windows Hello (fingeraftryk, ansigt eller pinkode – det sikreste, intet gemmes i OneSFTP), "
                        L"master-adgangskoden eller en låsekode. Findes den valgte måde ikke, bruges den næste, der findes."},
    {IDC_S_LOCKCODE, 1, L"Vælg eller skift låsekoden (mindst 6 tegn). Den gemmes kun som en Argon2id-hash – aldrig som tekst."},
    {IDC_S_SCRLOCK, 1, L"Låser skærmen, når du ikke har rørt OneSFTP i så mange minutter. Overførsler kører videre. 0 = aldrig."},
    {IDC_S_NOSAVE, 1, L"Adgangskoder gemmes aldrig – du skriver koden, hver gang du forbinder. "
                      L"Det sikreste valg på en delt eller bærbar pc. Allerede gemte koder kan slettes, når du slår det til."},
    {IDC_S_XLOG, 1, L"Fører en liste over alt, der uploades, downloades, omdøbes og slettes – hvornår og hvor. "
                    L"Godt til at finde ud af, hvad der skete. Krypteres med \"Hele programmet\"."},
    {IDC_S_LOGDISK, 1, L"Gemmer programmets log (alt, hvad OneSFTP gør) i onesftp.log, så du kan se tilbage, også efter "
                       L"en genstart. Fra: loggen findes kun, mens programmet kører, og filen slettes. Med \"Hele programmet\" "
                       L"(master-adgangskode) gemmes loggen aldrig på disken. Adgangskoder logges aldrig."},
    {IDC_S_MSDLL, 1, L"OneSFTP nægter at indlæse programdele (DLL'er), som ikke er signeret af Microsoft – fx fremmede "
                     L"tilføjelser i filvælgeren eller programmer, der forsøger at snige sig ind i OneSFTP. Kan skjule "
                     L"fremmede ikoner/genveje i \"Gennemse\"-vinduer. Slå fra, hvis en skærmlæser eller et andet "
                     L"hjælpeprogram ikke virker i OneSFTP. Gælder fra næste start."},
    {IDC_S_EXTRAHARD, 1, L"Slår Windows' stærkeste beskyttelse til for OneSFTP: ingen ny kørbar kode i hukommelsen (ACG), "
                         L"filtre mod skadelig kode (EAF/IAF/ROP), stop ved ugyldige håndtag, isolation mod Spectre-lignende "
                         L"angreb, kun DLL'er med Control Flow Guard og ingen brugeroprettede genveje (junctions). "
                         L"Gælder fra næste start. Kan OneSFTP ikke starte, så start den med /uden-haerdning og slå dette fra."},
    {IDC_S_IDLE, 1, L"Afbryder forbindelserne og låser master-adgangskoden, når du ikke har rørt OneSFTP "
                    L"i så mange minutter (kun når intet er i gang). 0 = aldrig."},
    {IDC_S_PERMMODE, 1, L"Hvilke rettigheder uploadede filer får på serveren: "
                        L"serverens standard, de faste rettigheder nedenfor, eller samme som originalen."},
    {IDC_S_FPERM, 1, L"Faste rettigheder som oktaltal. Typisk 644 for filer og 755 for mapper på et webhotel. "
                     L"Undgå 666/777 – så kan alle på serveren ændre filerne."},
    {IDC_S_VLEVEL, 1, L"Master-adgangskode:\n"
                      L"\"Kun gemte koder\" beskytter dine gemte koder.\n"
                      L"\"Hele programmet\" kræver koden ved start og krypterer alt – også hvilke servere du har.\n"
                      L"Glemmer du koden, skal OneSFTP nulstilles."},
    {IDC_S_CONNPANEL, 2, L"Hvilket panel en ny forbindelse åbner i. "
                         L"Står der allerede en forbindelse i det valgte panel, bruges det andet panel."},
    {IDC_S_TIMEOUT, 2, L"Hvor længe OneSFTP venter på, at en server svarer, før den giver op. "
                       L"Sæt den op på en langsom forbindelse – ned, hvis du vil have hurtig besked om, at en server er nede."},
    {IDC_S_KEEPALIVE, 2, L"Sender et lille livstegn til serveren, når du ikke laver noget, så webhotellet ikke "
                         L"lukker forbindelsen. 0 = fra."},
    {IDC_S_LIMUP, 2, L"Begrænser upload-hastigheden, så resten af netværket (fx videomøder) ikke går i stå, "
                     L"mens store filer sendes. 0 = så hurtigt som muligt."},
    {IDC_S_LIMDN, 2, L"Begrænser download-hastigheden, så resten af netværket ikke går i stå, "
                     L"mens store filer hentes. 0 = så hurtigt som muligt."},
};
#define NHELP ((int)(sizeof HELP / sizeof HELP[0]))

/* --- den rullebare rude, som sidernes felter ligger i --- */
static void pane_scroll_to(HWND pane, int pos)
{
    SCROLLINFO si = {sizeof si, SIF_ALL};
    GetScrollInfo(pane, SB_VERT, &si);
    int maxpos = si.nMax - (int)si.nPage + 1;
    if (pos > maxpos) pos = maxpos;
    if (pos < 0) pos = 0;
    int old = (int)(INT_PTR)GetWindowLongPtrW(pane, GWLP_USERDATA);
    if (pos == old) return;
    SetWindowLongPtrW(pane, GWLP_USERDATA, pos);
    ScrollWindowEx(pane, 0, old - pos, NULL, NULL, NULL, NULL, SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
    si.fMask = SIF_POS;
    si.nPos = pos;
    SetScrollInfo(pane, SB_VERT, &si, TRUE);
    UpdateWindow(pane);
}

/* sæt rullebjælken efter de synlige felters højde */
static void pane_update(HWND pane)
{
    int pos = (int)(INT_PTR)GetWindowLongPtrW(pane, GWLP_USERDATA), bottom = 0;
    for (HWND c = GetWindow(pane, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        if (!IsWindowVisible(c)) continue;
        RECT r;
        GetWindowRect(c, &r);
        MapWindowPoints(NULL, pane, (POINT *)&r, 2);
        if (r.bottom + pos > bottom) bottom = r.bottom + pos;
    }
    RECT cr;
    GetClientRect(pane, &cr);
    RECT m = {0, 0, 0, 6};
    MapDialogRect(GetParent(pane), &m);
    SCROLLINFO si = {sizeof si, SIF_RANGE | SIF_PAGE};
    si.nMin = 0;
    si.nMax = bottom + m.bottom - 1;
    si.nPage = (UINT)(cr.bottom > 0 ? cr.bottom : 1);
    SetScrollInfo(pane, SB_VERT, &si, TRUE);
    if (si.nMax < (int)si.nPage) pane_scroll_to(pane, 0);
}

/* rul så et felt, der får fokus (fx med Tab), er synligt */
static void pane_show(HWND pane, HWND c)
{
    if (!c || GetParent(c) != pane) return;
    RECT r, cr;
    GetWindowRect(c, &r);
    MapWindowPoints(NULL, pane, (POINT *)&r, 2);
    GetClientRect(pane, &cr);
    int pos = (int)(INT_PTR)GetWindowLongPtrW(pane, GWLP_USERDATA);
    if (r.top < 0) pane_scroll_to(pane, pos + r.top - 4);
    else if (r.bottom > cr.bottom) pane_scroll_to(pane, pos + (r.bottom - cr.bottom) + 4);
}

static void draw_help_icon(const DRAWITEMSTRUCT *d)
{
    HDC dc = d->hDC;
    RECT r = d->rcItem;
    COLORREF bg = TH_OWN() ? g_th.bg : GetSysColor(COLOR_3DFACE);
    COLORREF circle = TH_OWN() ? g_th.selBg : GetSysColor(COLOR_HIGHLIGHT);
    COLORREF mark = TH_OWN() ? g_th.selFg : GetSysColor(COLOR_HIGHLIGHTTEXT);
    FillRect(dc, &r, theme_brush(bg));
    int s = (r.right - r.left) < (r.bottom - r.top) ? (r.right - r.left) : (r.bottom - r.top);
    RECT c = {r.left + ((r.right - r.left) - s) / 2, r.top + ((r.bottom - r.top) - s) / 2, 0, 0};
    c.right = c.left + s;
    c.bottom = c.top + s;
    HGDIOBJ ob = SelectObject(dc, theme_brush(circle));
    HPEN pen = CreatePen(PS_SOLID, 1, circle);
    HGDIOBJ op = SelectObject(dc, pen);
    Ellipse(dc, c.left, c.top, c.right, c.bottom);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(pen);
    HFONT f = (HFONT)SendMessageW(GetParent(d->hwndItem), WM_GETFONT, 0, 0);
    LOGFONTW lf;
    if (!f) f = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    GetObjectW(f, sizeof lf, &lf);
    lf.lfWeight = FW_BOLD;
    lf.lfHeight = -(s * 3 / 4);
    HFONT bf = CreateFontIndirectW(&lf);
    HGDIOBJ of = SelectObject(dc, bf);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, mark);
    DrawTextW(dc, L"?", 1, &c, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, of);
    DeleteObject(bf);
}

static LRESULT CALLBACK pane_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_ERASEBKGND: {
        RECT r;
        GetClientRect(h, &r);
        FillRect((HDC)w, &r, TH_OWN() ? theme_brush(g_th.bg) : GetSysColorBrush(COLOR_3DFACE));
        return 1;
    }
    case WM_CTLCOLORSTATIC: case WM_CTLCOLORBTN: case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX:
        return SendMessageW(GetParent(h), m, w, l);          /* temaets farver kommer fra dialogen */
    case WM_DRAWITEM: {
        const DRAWITEMSTRUCT *d = (const DRAWITEMSTRUCT *)l;
        if (d->CtlID >= IDC_S_HELP0 && d->CtlID < IDC_S_HELP0 + NHELP) { draw_help_icon(d); return TRUE; }
        if (d->CtlID == IDC_S_WBANNER) { welcome_draw((DRAWITEMSTRUCT *)d); return TRUE; }
        return SendMessageW(GetParent(h), m, w, l);
    }
    case WM_COMMAND: {
        int code = HIWORD(w);
        if (code == BN_SETFOCUS || code == EN_SETFOCUS || code == CBN_SETFOCUS) pane_show(h, (HWND)l);
        return SendMessageW(GetParent(h), m, w, l);
    }
    case WM_NOTIFY:
        return SendMessageW(GetParent(h), m, w, l);
    case WM_TIMER:
        if (welcome_tick(h, w, IDC_S_WBANNER)) return 0;      /* Velkommen: logoet drejer */
        break;
    case WM_VSCROLL: {
        SCROLLINFO si = {sizeof si, SIF_ALL};
        GetScrollInfo(h, SB_VERT, &si);
        RECT line = {0, 0, 0, 13};
        MapDialogRect(GetParent(h), &line);
        int pos = si.nPos;
        switch (LOWORD(w)) {
        case SB_LINEUP: pos -= line.bottom; break;
        case SB_LINEDOWN: pos += line.bottom; break;
        case SB_PAGEUP: pos -= (int)si.nPage; break;
        case SB_PAGEDOWN: pos += (int)si.nPage; break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: pos = si.nTrackPos; break;
        case SB_TOP: pos = 0; break;
        case SB_BOTTOM: pos = si.nMax; break;
        }
        pane_scroll_to(h, pos);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        RECT line = {0, 0, 0, 13};
        MapDialogRect(GetParent(h), &line);
        int pos = (int)(INT_PTR)GetWindowLongPtrW(h, GWLP_USERDATA);
        pane_scroll_to(h, pos - GET_WHEEL_DELTA_WPARAM(w) * 3 * line.bottom / WHEEL_DELTA);
        return 0;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

/* flyt sidernes felter ind i ruden, lav "?"-ikoner og tooltips */
static void settings_build(HWND h)
{
    static int reg;
    if (!reg) {
        WNDCLASSW wc = {0};
        wc.lpfnWndProc = pane_proc;
        wc.hInstance = g_hInst;
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.lpszClassName = L"OneSFTPPane";
        RegisterClassW(&wc);
        reg = 1;
    }
    RECT pr = {139, 7, 479, 284};
    MapDialogRect(h, &pr);
    HWND pane = CreateWindowExW(WS_EX_CONTROLPARENT, L"OneSFTPPane", NULL, WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPCHILDREN,
                                pr.left, pr.top, pr.right - pr.left, pr.bottom - pr.top, h, (HMENU)(INT_PTR)IDC_S_PANE, g_hInst, NULL);
    SetWindowPos(pane, GetDlgItem(h, IDC_S_TREE), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetPropW(h, L"onesftp.pane", pane);
    if (g_th.dark && g_th.hc != 2) SetWindowTheme(pane, L"DarkMode_Explorer", NULL);   /* mørk rullebjælke */
    HFONT font = (HFONT)SendMessageW(h, WM_GETFONT, 0, 0);
    SendMessageW(pane, WM_SETFONT, (WPARAM)font, FALSE);
    RECT org = {7, 26, 0, 0};                        /* felterne i .rc står, som om ruden lå her */
    MapDialogRect(h, &org);
    int ovMoved = 0;
    for (int pg = -1; pg < NNODE; pg++)
        for (const int *p = pg < 0 ? C_COMMON : NODES[pg].ctl; *p; p++) {
            if (*p == IDC_S_OVTEXT && ovMoved++) continue;      /* fælles for flere oversigter: flyttes kun én gang */
            HWND c = GetDlgItem(h, *p);
            if (!c) continue;
            RECT r;
            GetWindowRect(c, &r);
            MapWindowPoints(NULL, h, (POINT *)&r, 2);
            OffsetRect(&r, -org.left, -org.top);
            SetParent(c, pane);
            SetWindowPos(c, HWND_BOTTOM, r.left, r.top, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
            wchar_t cls[16];
            GetClassNameW(c, cls, 16);
            if (!_wcsicmp(cls, L"Button")) SetWindowLongW(c, GWL_STYLE, GetWindowLongW(c, GWL_STYLE) | BS_NOTIFY);
        }
    /* "?"-ikoner til venstre for hvert felt + tooltip, der følger temaet.
       Felterne starter i x=26 (dialogenheder); ikonet står lige foran, i samme højde som feltet. */
    RECT ic = {0, 0, 26 - 7, 7};                     /* 26-7 = feltets x inde i ruden; 7 = ikonets højde */
    MapDialogRect(h, &ic);
    int isz = ic.bottom;                             /* kvadratisk i pixels – lidt mindre end en tekstlinje */
    if (isz < 11) isz = 11;
    int x = ic.right - isz - (isz / 3);
    HWND tt = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                              CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, h, NULL, g_hInst, NULL);
    RECT tw = {0, 0, 250, 0};
    MapDialogRect(h, &tw);
    SendMessageW(tt, TTM_SETMAXTIPWIDTH, 0, tw.right);
    SendMessageW(tt, TTM_SETDELAYTIME, TTDT_AUTOPOP, 30000);
    SendMessageW(tt, TTM_SETDELAYTIME, TTDT_INITIAL, 250);
    if (TH_OWN()) {
        SetWindowTheme(tt, L"", L"");                       /* så vores farver bruges */
        SendMessageW(tt, TTM_SETTIPBKCOLOR, (WPARAM)g_th.panelBg, 0);
        SendMessageW(tt, TTM_SETTIPTEXTCOLOR, (WPARAM)g_th.panelFg, 0);
    }
    for (int i = 0; i < NHELP; i++) {
        HWND c = GetDlgItem(pane, HELP[i].id);
        if (!c) continue;
        RECT r;
        GetWindowRect(c, &r);
        MapWindowPoints(NULL, pane, (POINT *)&r, 2);
        int y = r.top + ((r.bottom - r.top) - isz) / 2;
        if ((r.bottom - r.top) > 3 * isz) y = r.top + 2;         /* høje felter: ud for første linje */
        HWND q = CreateWindowExW(0, L"STATIC", L"?", WS_CHILD | SS_OWNERDRAW | SS_NOTIFY, x, y, isz, isz, pane,
                                 (HMENU)(INT_PTR)(IDC_S_HELP0 + i), g_hInst, NULL);
        TOOLINFOW ti = {sizeof ti};
        ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        ti.hwnd = pane;
        ti.lpszText = (LPWSTR)HELP[i].txt;
        ti.uId = (UINT_PTR)q;
        SendMessageW(tt, TTM_ADDTOOLW, 0, (LPARAM)&ti);
        ti.uId = (UINT_PTR)c;                               /* også når musen står på selve feltet */
        SendMessageW(tt, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    }
    /* knapperne nederst */
    static const struct { int id; const wchar_t *txt; } BT[] = {
        {IDC_S_EXPORT, L"Gem dine indstillinger i en fil (settings.ini) – fx som backup eller for at flytte OneSFTP "
                       L"til en anden pc. Adgangskoder kommer KUN med, hvis du sætter kryds – og så krypteret med en kode, du vælger."},
        {IDC_S_IMPORT, L"Hent indstillinger, forbindelser og godkendte servere fra en fil, der er lavet med Eksportér. "
                       L"Du ser, hvad filen indeholder, før noget ændres."},
    };
    for (size_t i = 0; i < sizeof BT / sizeof BT[0]; i++) {
        TOOLINFOW ti = {sizeof ti};
        ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        ti.hwnd = h;
        ti.uId = (UINT_PTR)GetDlgItem(h, BT[i].id);
        ti.lpszText = (LPWSTR)BT[i].txt;
        SendMessageW(tt, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    }
    SetPropW(h, L"onesftp.tip", tt);
}

/* rødt hjerte til "Donation" – tegnes som tekst og får alfakanal ud fra den røde farve (blød kant) */
static HICON heart_icon(int sz)
{
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = sz;
    bi.bmiHeader.biHeight = -sz;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void *bits = NULL;
    HDC sc = GetDC(NULL);
    HBITMAP col = CreateDIBSection(sc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HDC dc = CreateCompatibleDC(sc);
    ReleaseDC(NULL, sc);
    HICON ic = NULL;
    if (col && dc && bits) {
        memset(bits, 0, (size_t)sz * (size_t)sz * 4);
        HGDIOBJ ob = SelectObject(dc, col);
        HFONT f = CreateFontW(-sz, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI Symbol");
        HGDIOBJ of = SelectObject(dc, f);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        RECT r = {0, 0, sz, sz};
        DrawTextW(dc, L"\x2665", 1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, of);
        DeleteObject(f);
        GdiFlush();
        BYTE *px = bits;
        for (int i = 0; i < sz * sz; i++) {          /* hvid tekst -> rød med alfa (præmultipliceret) */
            BYTE a = px[i * 4 + 1];
            px[i * 4] = (BYTE)(a * 0x3c / 255);
            px[i * 4 + 1] = (BYTE)(a * 0x2b / 255);
            px[i * 4 + 2] = (BYTE)(a * 0xe0 / 255);
            px[i * 4 + 3] = a;
        }
        SelectObject(dc, ob);
        HBITMAP mask = CreateBitmap(sz, sz, 1, 1, NULL);
        ICONINFO ii = {TRUE, 0, 0, mask, col};
        ic = CreateIconIndirect(&ii);
        DeleteObject(mask);
    }
    if (dc) DeleteDC(dc);
    if (col) DeleteObject(col);
    return ic;
}

static HWND settings_tree(HWND h) { return GetDlgItem(h, IDC_S_TREE); }

/* farvet tegn (✓ / !) som ikon til sikkerhedslisten – samme teknik som hjertet */
static HICON glyph_icon(int sz, wchar_t ch, COLORREF col)
{
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = sz;
    bi.bmiHeader.biHeight = -sz;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void *bits = NULL;
    HDC sc = GetDC(NULL);
    HBITMAP bm = CreateDIBSection(sc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HDC dc = CreateCompatibleDC(sc);
    ReleaseDC(NULL, sc);
    HICON ic = NULL;
    if (bm && dc && bits) {
        memset(bits, 0, (size_t)sz * (size_t)sz * 4);
        HGDIOBJ ob = SelectObject(dc, bm);
        HFONT f = CreateFontW(-sz, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI Symbol");
        HGDIOBJ of = SelectObject(dc, f);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        RECT r = {0, 0, sz, sz};
        DrawTextW(dc, &ch, 1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, of);
        DeleteObject(f);
        GdiFlush();
        BYTE *px = bits;
        for (int i = 0; i < sz * sz; i++) {
            BYTE a = px[i * 4 + 1];
            px[i * 4] = (BYTE)(a * GetBValue(col) / 255);
            px[i * 4 + 1] = (BYTE)(a * GetGValue(col) / 255);
            px[i * 4 + 2] = (BYTE)(a * GetRValue(col) / 255);
            px[i * 4 + 3] = a;
        }
        SelectObject(dc, ob);
        HBITMAP mask = CreateBitmap(sz, sz, 1, 1, NULL);
        ICONINFO ii = {TRUE, 0, 0, mask, bm};
        ic = CreateIconIndirect(&ii);
        DeleteObject(mask);
    }
    if (dc) DeleteDC(dc);
    if (bm) DeleteObject(bm);
    return ic;
}

static void settings_tree_build(HWND h)
{
    HWND tv = settings_tree(h);
    int isz = GetSystemMetrics(SM_CXSMICON);
    HIMAGELIST il = ImageList_Create(isz, isz, ILC_COLOR32, NNODE, 0);
    SetPropW(h, L"onesftp.il", il);
    if (g_th.dark && g_th.hc != 2) SetWindowTheme(tv, L"DarkMode_Explorer", NULL);
    else if (g_th.hc != 2) SetWindowTheme(tv, L"Explorer", NULL);      /* moderne udseende: ingen streger, blød markering */
    if (TH_OWN()) {
        TreeView_SetBkColor(tv, g_th.panelBg);
        TreeView_SetTextColor(tv, g_th.panelFg);
    }
    TreeView_SetExtendedStyle(tv, TVS_EX_DOUBLEBUFFER | TVS_EX_FADEINOUTEXPANDOS, TVS_EX_DOUBLEBUFFER | TVS_EX_FADEINOUTEXPANDOS);
    TreeView_SetImageList(tv, il, TVSIL_NORMAL);
    int ih = TreeView_GetItemHeight(tv);
    TreeView_SetItemHeight(tv, ih + ih / 4);          /* lidt luft mellem punkterne */
    TreeView_SetIndent(tv, isz);
    HTREEITEM parent = TVI_ROOT;
    for (int i = 0; i < NNODE; i++) {
        HICON ic = NULL;
        if (NODES[i].siid >= 0) {
            SHSTOCKICONINFO si = {sizeof si};
            if (SHGetStockIconInfo((SHSTOCKICONID)NODES[i].siid, SHGSI_ICON | SHGSI_SMALLICON, &si) == S_OK) ic = si.hIcon;
        } else ic = heart_icon(isz);
        int img = ic ? ImageList_AddIcon(il, ic) : I_IMAGENONE;
        if (ic) DestroyIcon(ic);
        TVINSERTSTRUCTW ins;
        memset(&ins, 0, sizeof ins);
        ins.hParent = NODES[i].sub ? parent : TVI_ROOT;
        ins.hInsertAfter = TVI_LAST;
        ins.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_IMAGE | TVIF_SELECTEDIMAGE | TVIF_STATE;
        ins.item.pszText = (LPWSTR)TR(NODES[i].name);
        ins.item.lParam = i;
        ins.item.iImage = ins.item.iSelectedImage = img;
        ins.item.state = ins.item.stateMask = NODES[i].sub ? 0 : TVIS_BOLD;
        HTREEITEM it = (HTREEITEM)SendMessageW(tv, TVM_INSERTITEMW, 0, (LPARAM)&ins);
        if (!NODES[i].sub) parent = it;
    }
    for (HTREEITEM it = TreeView_GetRoot(tv); it; it = TreeView_GetNextSibling(tv, it)) TreeView_Expand(tv, it, TVE_EXPAND);
}

/* ---- oversigter ---- */
static void cb_text(HWND s, int id, wchar_t *out, int cap)
{
    out[0] = 0;
    int i = (int)SendDlgItemMessageW(s, id, CB_GETCURSEL, 0, 0);
    if (i >= 0 && SendDlgItemMessageW(s, id, CB_GETLBTEXTLEN, (WPARAM)i, 0) < cap) SendDlgItemMessageW(s, id, CB_GETLBTEXT, (WPARAM)i, (LPARAM)out);
}

static const wchar_t *onoff(HWND s, int id) { return TR(IsDlgButtonChecked(s, id) == BST_CHECKED ? L"til" : L"fra"); }

/* de anbefalede sikkerhedsindstillinger: felt, side og om den er opfyldt */
typedef struct { const wchar_t *txt; int node; } SecItem;
static const SecItem SECI[] = {
    {L"Kun stærk kryptografi (SSH)", N_CRYPT}, {L"Moderne TLS (1.2 og 1.3, eller kun 1.3)", N_CRYPT},
    {L"Advarsel eller blokering ved ukrypterede forbindelser", N_CRYPT}, {L"Master-adgangskode", N_PASS},
    {L"Lås, når Windows låses", N_PASS}, {L"Automatisk lås efter højst 60 minutters inaktivitet", N_PASS},
    {L"Kodevinduer beskyttet mod skærmoptagelse", N_PASS}, {L"Downloadede filer markeres (SmartScreen)", N_PROT},
    {L"Advarsel eller blokering ved programfiler", N_PROT}, {L"Kun DLL'er fra Microsoft", N_PROT},
    {L"Ekstra hærdning", N_PROT}, {L"Overførselslog", N_LOG},
};
#define NSECI ((int)(sizeof SECI / sizeof SECI[0]))

static int sec_ok(HWND s, int i)
{
    BOOL ok;
    int idle;
    switch (i) {
    case 0: return IsDlgButtonChecked(s, IDC_S_STRONG) == BST_CHECKED;
    case 1: return SendDlgItemMessageW(s, IDC_S_TLSVER, CB_GETCURSEL, 0, 0) != 2;
    case 2: return IsDlgButtonChecked(s, IDC_S_WARNPLAIN) == BST_CHECKED || IsDlgButtonChecked(s, IDC_S_BLOCKPLAIN) == BST_CHECKED;
    case 3: return SendDlgItemMessageW(s, IDC_S_VLEVEL, CB_GETCURSEL, 0, 0) > 0;
    case 4: return IsDlgButtonChecked(s, IDC_S_LOCKWIN) == BST_CHECKED;
    case 5: idle = (int)GetDlgItemInt(s, IDC_S_IDLE, &ok, FALSE); return ok && idle > 0 && idle <= 60;
    case 6: return IsDlgButtonChecked(s, IDC_S_CAPTURE) == BST_CHECKED;
    case 7: return IsDlgButtonChecked(s, IDC_S_MOTW) == BST_CHECKED;
    case 8: return SendDlgItemMessageW(s, IDC_S_EXEDL, CB_GETCURSEL, 0, 0) >= 1;
    case 9: return IsDlgButtonChecked(s, IDC_S_MSDLL) == BST_CHECKED;
    case 10: return IsDlgButtonChecked(s, IDC_S_EXTRAHARD) == BST_CHECKED;
    case 11: return IsDlgButtonChecked(s, IDC_S_XLOG) == BST_CHECKED;
    }
    return 0;
}

static void sec_refresh(HWND h)
{
    HWND s = SP(h), lv = GetDlgItem(s, IDC_S_SECLIST);
    ListView_DeleteAllItems(lv);
    int n = 0;
    for (int i = 0; i < NSECI; i++) {
        int ok = sec_ok(s, i);
        n += ok;
        LVITEMW it;
        memset(&it, 0, sizeof it);
        it.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM;
        it.iItem = i;
        it.iImage = ok ? 0 : 1;
        it.lParam = i;
        it.pszText = (LPWSTR)TR(SECI[i].txt);
        SendMessageW(lv, LVM_INSERTITEMW, 0, (LPARAM)&it);
    }
    wchar_t t[200];
    _snwprintf(t, 200, TR(L"%d af %d anbefalede beskyttelser er slået til"), n, NSECI);
    if (n == NSECI) wcscat(t, TR(L" – flot!"));
    SetDlgItemTextW(s, IDC_S_SECSCORE, t);
    RECT r;
    GetClientRect(lv, &r);
    ListView_SetColumnWidth(lv, 0, r.right - GetSystemMetrics(SM_CXVSCROLL));
}

/* sæt de anbefalede værdier i felterne (gemmes først ved OK). Låste felter røres ikke. */
static void sec_recommend(HWND h)
{
    HWND s = SP(h);
#define CHK(id) do { if (!policy_locked_ctl(id)) CheckDlgButton(s, id, BST_CHECKED); } while (0)
    CHK(IDC_S_STRONG); CHK(IDC_S_WARNPLAIN); CHK(IDC_S_LOCKWIN); CHK(IDC_S_CAPTURE); CHK(IDC_S_MOTW);
    CHK(IDC_S_MSDLL); CHK(IDC_S_EXTRAHARD); CHK(IDC_S_XLOG);
#undef CHK
    if (!policy_locked_ctl(IDC_S_TLSVER) && SendDlgItemMessageW(s, IDC_S_TLSVER, CB_GETCURSEL, 0, 0) == 2)
        SendDlgItemMessageW(s, IDC_S_TLSVER, CB_SETCURSEL, 0, 0);
    if (!policy_locked_ctl(IDC_S_EXEDL) && SendDlgItemMessageW(s, IDC_S_EXEDL, CB_GETCURSEL, 0, 0) < 1)
        SendDlgItemMessageW(s, IDC_S_EXEDL, CB_SETCURSEL, 1, 0);
    BOOL ok;
    int idle = (int)GetDlgItemInt(s, IDC_S_IDLE, &ok, FALSE);
    if (!policy_locked_ctl(IDC_S_IDLE) && (!ok || idle <= 0 || idle > 60)) SetDlgItemInt(s, IDC_S_IDLE, 60, FALSE);
    sec_refresh(h);
    if (SendDlgItemMessageW(s, IDC_S_VLEVEL, CB_GETCURSEL, 0, 0) <= 0)
        msg_info(h, L"Anbefalede indstillinger",
                 L"De anbefalede indstillinger er sat (gemmes, når du trykker OK).\n\nMangler: en master-adgangskode. "
                 L"Den vælger du selv under Sikkerhed → Adgangskoder og låsning.");
}

static void bk_fill(HWND h)
{
    HWND lb = GetDlgItem(SP(h), IDC_S_BKLIST);
    SendMessageW(lb, LB_RESETCONTENT, 0, 0);
    wchar_t **v;
    int n = backup_list(&v);
    for (int i = 0; i < n; i++) {
        wchar_t t[80];
        int y, mo, d, hh, mi, ss;
        if (swscanf(v[i], L"%4d-%2d-%2d_%2d%2d%2d", &y, &mo, &d, &hh, &mi, &ss) == 6)
            _snwprintf(t, 80, L"%02d-%02d-%04d  %02d:%02d:%02d%s", d, mo, y, hh, mi, ss, i == 0 ? TR(L"   (nyeste)") : L"");
        else wcpy(t, v[i], 80);
        int idx = (int)SendMessageW(lb, LB_ADDSTRING, 0, (LPARAM)t);
        if (idx >= 0) SendMessageW(lb, LB_SETITEMDATA, (WPARAM)idx, (LPARAM)i);
        free(v[i]);
    }
    free(v);
    if (!n) SendMessageW(lb, LB_ADDSTRING, 0, (LPARAM)TR(L"(ingen backup endnu)"));
    EnableWindow(GetDlgItem(SP(h), IDC_S_BKREST), n > 0);
}

static void ev_note(HWND h)
{
    SetDlgItemTextW(SP(h), IDC_S_EVNOTE, TR(evlog_registered()
        ? L"OneSFTP er registreret i hændelsesloggen."
        : L"Ikke registreret: hændelserne skrives alligevel, men Hændelsesviser viser en note om manglende beskrivelse. Kræver administrator."));
}

static void data_page(HWND h)
{
    HWND s = SP(h);
    wchar_t d[MAX_PATH];
    app_dir(d, MAX_PATH);
    SetDlgItemTextW(s, IDC_S_DDPATH, d);
    int mode = data_mode(), lockd = policy_locked(L"DataDir") || mode == 3;
    if (mode < 3) SendDlgItemMessageW(s, IDC_S_DDMODE, CB_SETCURSEL, (WPARAM)mode, 0);
    int sel = (int)SendDlgItemMessageW(s, IDC_S_DDMODE, CB_GETCURSEL, 0, 0);
    if (sel == 2 && mode == 2) SetDlgItemTextW(s, IDC_S_DDDIR, d);
    EnableWindow(GetDlgItem(s, IDC_S_DDMODE), !lockd);
    EnableWindow(GetDlgItem(s, IDC_S_DDDIR), !lockd && sel == 2);
    EnableWindow(GetDlgItem(s, IDC_S_DDBROWSE), !lockd && sel == 2);
    EnableWindow(GetDlgItem(s, IDC_S_DDMOVE), !lockd);
}

static void overview(HWND h, int node)
{
    HWND s = SP(h);
    wchar_t t[3000], a[200], b[200], c[200], dd[MAX_PATH];
    t[0] = 0;
    if (node == N_GEN) {
        wchar_t ed[MAX_PATH];
        GetDlgItemTextW(s, IDC_S_EDITOR, ed, MAX_PATH);
        cb_text(s, IDC_S_LANG, a, 200);
        cb_text(s, IDC_S_THEME, b, 200);
        cb_text(s, IDC_S_DATEFMT, c, 200);
        _snwprintf(t, 3000, TR(L"Editor (F4):  %s\r\nSprog:  %s\r\nTema:  %s\r\nDatoformat:  %s\r\n"
                               L"Bekræft før sletning:  %s\r\nSlet til papirkurven:  %s\r\nVis skjulte filer:  %s\r\n\r\n"
                               L"Vælg Filer og editor, Startmapper, Udseende, Sprog og format, Lyd eller Ekstra funktioner i menuen for at ændre noget."),
                   ed, a, b, c, onoff(s, IDC_S_CONFDEL), onoff(s, IDC_S_RECYCLE), onoff(s, IDC_S_HIDDEN));
    } else if (node == N_CON) {
        cb_text(s, IDC_S_CONNPANEL, a, 200);
        wchar_t to[16], ka[16], up[16], dn[16];
        GetDlgItemTextW(s, IDC_S_TIMEOUT, to, 16);
        GetDlgItemTextW(s, IDC_S_KEEPALIVE, ka, 16);
        GetDlgItemTextW(s, IDC_S_LIMUP, up, 16);
        GetDlgItemTextW(s, IDC_S_LIMDN, dn, 16);
        _snwprintf(t, 3000, TR(L"Nye forbindelser åbnes i:  %s\r\nOpgiv at forbinde efter:  %s sek.\r\nLivstegn efter:  %s sek. (0 = fra)\r\n"
                               L"Maks. upload:  %s KB/s\r\nMaks. download:  %s KB/s   (0 = ubegrænset)\r\n\r\n"
                               L"Forbindelserne selv (servere, brugere, nøgler) styres i Site Manager (Ctrl+N)."),
                   a, to, ka, up, dn);
    } else if (node == N_SYS) {
        app_dir(dd, MAX_PATH);
        static const wchar_t *const DM[] = {L"AppData (standard)", L"bærbar – ved siden af programmet", L"egen mappe", L"fastsat af din organisation"};
        wchar_t **v;
        int n = backup_list(&v);
        wchar_t last[40] = L"–";
        if (n) {
            int y, mo, d, hh, mi, ss;
            if (swscanf(v[0], L"%4d-%2d-%2d_%2d%2d%2d", &y, &mo, &d, &hh, &mi, &ss) == 6)
                _snwprintf(last, 40, L"%02d-%02d-%04d %02d:%02d", d, mo, y, hh, mi);
        }
        for (int i = 0; i < n; i++) free(v[i]);
        free(v);
        defaults_status(a, 200);
        int np = policy_count();
        _snwprintf(b, 200, np ? TR(L"%d indstilling(er) er låst af din organisation") : TR(L"ingen (du bestemmer selv)"), np);
        _snwprintf(t, 3000, TR(L"Datamappe:  %s\r\n    %s\r\nBackup:  %d gemt, seneste %s (automatisk: %s)\r\nCentral styring:  %s\r\n"
                               L"Fælles standarder:  %s\r\nRevisionslog til Windows:  %s\r\nOpdateringer:  %s\r\n\r\nOneSFTP %s"),
                   TR(DM[data_mode() & 3]), dd, n, last, onoff(s, IDC_S_BKAUTO), b, a, onoff(s, IDC_S_EVLOG), onoff(s, IDC_S_UPDATE), APP_VER);
    }
    t[2999] = 0;
    SetDlgItemTextW(s, IDC_S_OVTEXT, t);
}

static void org_page(HWND h)
{
    HWND s = SP(h);
    wchar_t t[2400], l[1800], st[400];
    int n = policy_list(l, 1800);
    if (n) _snwprintf(t, 2400, TR(L"Din organisation styrer %d indstilling(er) centralt (gruppepolitik/Intune). De vises gråt og kan ikke ændres her:\r\n%s"), n, l);
    else wcpy(t, TR(L"Ingen indstillinger er låst af din organisation.\r\n\r\nIT-afdelinger kan styre OneSFTP med gruppepolitik eller Intune. "
                    L"Skabelonerne (ADMX) og en vejledning ligger i kildekoden i mappen admx."), 2400);
    t[2399] = 0;
    SetDlgItemTextW(s, IDC_S_ORGSTAT, t);
    defaults_status(st, 400);
    _snwprintf(t, 2400, TR(L"Status: %s\r\nStandarderne bruges, hvor du ikke selv har valgt noget, og nye forbindelser fra filen lægges i Site Manager. "
                           L"Filen kan aldrig slå sikkerhed fra, og adgangskoder hentes aldrig derfra. Ændringer gælder fra næste start."), st);
    t[2399] = 0;
    SetDlgItemTextW(s, IDC_S_DEFNOTE, t);
}

/* ---- Udseende: accentfarve og farve efter filtype (ændringer gælder først ved OK) ---- */
static unsigned s_typeCol[6], s_accCol;
static wchar_t s_typeExt[6][200];
static int s_typeCur;

static void swatch(HWND pane, int id, COLORREF c)
{
    HWND st = GetDlgItem(pane, id);
    RECT r;
    GetClientRect(st, &r);
    int w = (int)(INT_PTR)GetPropW(st, L"sw.w"), hh = (int)(INT_PTR)GetPropW(st, L"sw.h");
    if (!w) { w = r.right > 4 ? r.right : 20; hh = r.bottom > 4 ? r.bottom : 16; SetPropW(st, L"sw.w", (HANDLE)(INT_PTR)w); SetPropW(st, L"sw.h", (HANDLE)(INT_PTR)hh); }
    HBITMAP old = (HBITMAP)SendMessageW(st, STM_SETIMAGE, IMAGE_BITMAP, (LPARAM)swatch_bitmap(c, w, hh));
    if (old) DeleteObject(old);
}

/* eksempel under valget af filstørrelser: viser en rigtig størrelse med de valgte indstillinger */
static void size_example(HWND s)
{
    int ou = g_set.sizeUnit, od = g_set.sizeDec;
    int u = (int)SendDlgItemMessageW(s, IDC_S_SZUNIT, CB_GETCURSEL, 0, 0), d = (int)SendDlgItemMessageW(s, IDC_S_SZDEC, CB_GETCURSEL, 0, 0);
    if (u >= 0 && u <= 4) g_set.sizeUnit = u;
    if (d >= 0 && d <= 2) g_set.sizeDec = d;
    wchar_t a[40], b[40], c[40], t[200];
    fmt_size_list(603866471ull, a, 40);
    fmt_size_list(36969ull, b, 40);
    fmt_size_list(1400ull, c, 40);
    g_set.sizeUnit = ou;
    g_set.sizeDec = od;
    _snwprintf(t, 200, TR(L"Eksempel: %s · %s · %s"), a, b, c);
    t[199] = 0;
    lang_set_raw_text(GetDlgItem(s, IDC_S_SZEX), t);
}

static void look_sync(HWND h)
{
    HWND s = SP(h);
    int am = (int)SendDlgItemMessageW(s, IDC_S_ACCENT, CB_GETCURSEL, 0, 0);
    swatch(s, IDC_S_ACCSW, am == 2 ? (COLORREF)s_accCol : am == 1 ? accent_windows() : GetSysColor(COLOR_BTNFACE));
    ShowWindow(GetDlgItem(s, IDC_S_ACCSW), am > 0 && IsWindowVisible(GetDlgItem(s, IDC_S_ACCENT)) ? SW_SHOW : SW_HIDE);
    int on = IsDlgButtonChecked(s, IDC_S_TYPECOL) == BST_CHECKED;
    const int ids[] = {IDC_S_TYPEL1, IDC_S_TYPEGRP, IDC_S_TYPEPICK, IDC_S_TYPEL2, IDC_S_TYPEEXT, IDC_S_TYPEDEF};
    for (int i = 0; i < 6; i++) EnableWindow(GetDlgItem(s, ids[i]), on);
    swatch(s, IDC_S_TYPESW, s_typeCol[s_typeCur] & 0xFF000000u ? typecol_default(s_typeCur) : (COLORREF)s_typeCol[s_typeCur]);
}

static void type_store(HWND h)                  /* endelserne i feltet hører til den viste gruppe */
{
    GetDlgItemTextW(SP(h), IDC_S_TYPEEXT, s_typeExt[s_typeCur], 200);
    if (!wcscmp(s_typeExt[s_typeCur], typecol_default_ext(s_typeCur))) s_typeExt[s_typeCur][0] = 0;
}

static void type_show(HWND h)
{
    SetDlgItemTextW(SP(h), IDC_S_TYPEEXT, s_typeExt[s_typeCur][0] ? s_typeExt[s_typeCur] : typecol_default_ext(s_typeCur));
    look_sync(h);
}

static int pick_color(HWND owner, unsigned *col)
{
    static COLORREF cust[16];
    CHOOSECOLORW cc;
    memset(&cc, 0, sizeof cc);
    cc.lStructSize = sizeof cc;
    cc.hwndOwner = owner;
    cc.rgbResult = (COLORREF)(*col & 0xFFFFFFu);
    cc.lpCustColors = cust;
    cc.Flags = CC_RGBINIT | CC_FULLOPEN;
    if (!ChooseColorW(&cc)) return 0;
    *col = cc.rgbResult;
    return 1;
}

static int g_setStart;                          /* side, Indstillinger åbner på (0 = Generelt) */

/* ---- siden Ikonlinje: arbejder på en kopi af knapperne, som først gemmes ved OK ---- */
static wchar_t s_tb[TB_MAX][TB_LINE];
static int s_tbN, s_tbDirty;

static void tb_page_list(HWND h, int sel)
{
    HWND lb = GetDlgItem(SP(h), IDC_S_TBLIST);
    SendMessageW(lb, LB_RESETCONTENT, 0, 0);
    for (int i = 0; i < s_tbN; i++) {
        wchar_t lab[64], d[1200], t[1300];
        tb_line_label(s_tb[i], lab, 64);
        tb_line_desc(s_tb[i], d, 1200);
        _snwprintf(t, 1300, L"%s   \x2013   %s", lab, d);
        t[1299] = 0;
        SendMessageW(lb, LB_ADDSTRING, 0, (LPARAM)t);
    }
    if (sel >= s_tbN) sel = s_tbN - 1;
    if (sel >= 0) SendMessageW(lb, LB_SETCURSEL, (WPARAM)sel, 0);
    SendMessageW(lb, LB_SETHORIZONTALEXTENT, 2000, 0);
}

static void tb_page_enable(HWND h)
{
    HWND s = SP(h);
    int lockedPol = policy_locked_ctl(IDC_S_TBLOCK) && g_set.tbLocked;
    int ed = !lockedPol && IsDlgButtonChecked(s, IDC_S_TBLOCK) != BST_CHECKED;
    int sel = (int)SendDlgItemMessageW(s, IDC_S_TBLIST, LB_GETCURSEL, 0, 0);
    EnableWindow(GetDlgItem(s, IDC_S_TBUP), ed && sel > 0);
    EnableWindow(GetDlgItem(s, IDC_S_TBDOWN), ed && sel >= 0 && sel < s_tbN - 1);
    EnableWindow(GetDlgItem(s, IDC_S_TBREN), ed && sel >= 0);
    EnableWindow(GetDlgItem(s, IDC_S_TBDEL), ed && sel >= 0);
    EnableWindow(GetDlgItem(s, IDC_S_TBADD), ed && s_tbN < TB_MAX);
    EnableWindow(GetDlgItem(s, IDC_S_TBRESET), ed);
}

static void tb_page_fill(HWND h)
{
    HWND s = SP(h);
    s_tbN = 0;
    s_tbDirty = 0;
    if (!g_set.tbInit) s_tbN = tb_defaults(s_tb, TB_MAX);      /* standardlinjen er klar, når den slås til */
    else
        for (int i = 0; i < TB_MAX; i++)
            if (g_set.tbItem[i][0] && tb_line_ok(g_set.tbItem[i])) wcpy(s_tb[s_tbN++], g_set.tbItem[i], TB_LINE);
    CheckDlgButton(s, IDC_S_TBON, g_set.toolbar);
    CheckDlgButton(s, IDC_S_TBTEXT, g_set.tbText);
    CheckDlgButton(s, IDC_S_TBLOCK, g_set.tbLocked);
    CheckDlgButton(s, IDC_S_TBBLOCK, g_set.tbBlockPrograms);
    SendDlgItemMessageW(s, IDC_S_TBSIZE, CB_SETCURSEL, (WPARAM)(g_set.tbSize >= 0 && g_set.tbSize <= 2 ? g_set.tbSize : 1), 0);
    SendDlgItemMessageW(s, IDC_S_TBCOLOR, CB_SETCURSEL, (WPARAM)(g_set.tbColor ? 0 : 1), 0);
    tb_page_list(h, 0);
    tb_page_enable(h);
}

static void tb_page_apply(HWND h)
{
    HWND s = SP(h);
    g_set.toolbar = IsDlgButtonChecked(s, IDC_S_TBON) == BST_CHECKED;
    g_set.tbText = IsDlgButtonChecked(s, IDC_S_TBTEXT) == BST_CHECKED;
    g_set.tbLocked = IsDlgButtonChecked(s, IDC_S_TBLOCK) == BST_CHECKED;
    g_set.tbBlockPrograms = IsDlgButtonChecked(s, IDC_S_TBBLOCK) == BST_CHECKED;
    int sz = (int)SendDlgItemMessageW(s, IDC_S_TBSIZE, CB_GETCURSEL, 0, 0);
    if (sz >= 0 && sz <= 2) g_set.tbSize = sz;
    int col = (int)SendDlgItemMessageW(s, IDC_S_TBCOLOR, CB_GETCURSEL, 0, 0);
    if (col >= 0) g_set.tbColor = col == 0;
    if (s_tbDirty || g_set.tbInit || g_set.toolbar) {
        for (int i = 0; i < TB_MAX; i++) {
            if (i < s_tbN) wcpy(g_set.tbItem[i], s_tb[i], TB_LINE);
            else g_set.tbItem[i][0] = 0;
        }
        g_set.tbInit = 1;
    }
}

static void tb_page_cmd(HWND h, int id)
{
    HWND s = SP(h);
    int sel = (int)SendDlgItemMessageW(s, IDC_S_TBLIST, LB_GETCURSEL, 0, 0);
    wchar_t t[TB_LINE];
    switch (id) {
    case IDC_S_TBUP:
    case IDC_S_TBDOWN: {
        int o = id == IDC_S_TBUP ? sel - 1 : sel + 1;
        if (sel < 0 || o < 0 || o >= s_tbN) return;
        wcpy(t, s_tb[sel], TB_LINE);
        wcpy(s_tb[sel], s_tb[o], TB_LINE);
        wcpy(s_tb[o], t, TB_LINE);
        sel = o;
        break;
    }
    case IDC_S_TBDEL:
        if (sel < 0) return;
        memmove(s_tb[sel], s_tb[sel + 1], sizeof s_tb[0] * (size_t)(s_tbN - sel - 1));
        s_tbN--;
        break;
    case IDC_S_TBREN: {
        if (sel < 0) return;
        /* felterne: K \t navn \t resten */
        wchar_t *tab1 = wcschr(s_tb[sel], L'\t'), *tab2 = tab1 ? wcschr(tab1 + 1, L'\t') : NULL;
        if (!tab2) return;
        wchar_t nm[64], cur[64];
        tb_line_label(s_tb[sel], cur, 64);
        wcpy(nm, cur, 64);
        if (!dlg_input(h, L"Omdøb knap", L"Knappens navn (tomt = standardnavnet):", nm, 64, 0)) return;
        size_t l = wcslen(nm);
        while (l && nm[l - 1] == L' ') nm[--l] = 0;
        if (!wcscmp(nm, cur)) return;
        _snwprintf(t, TB_LINE, L"%c\t%s%s", s_tb[sel][0], nm, tab2);
        t[TB_LINE - 1] = 0;
        if (!tb_line_ok(t)) { msg_info(h, L"Ikonlinje", L"Navnet indeholder tegn, der ikke er tilladt."); return; }
        wcpy(s_tb[sel], t, TB_LINE);
        break;
    }
    case IDC_S_TBADD: {
        if (s_tbN >= TB_MAX) return;
        RECT r;
        GetWindowRect(GetDlgItem(s, IDC_S_TBADD), &r);
        POINT pt = {r.left, r.bottom};
        int cmd = tb_pick_command(h, pt);
        if (!cmd || tb_make_cmd(cmd, t, TB_LINE)) return;
        for (int i = 0; i < s_tbN; i++) if (!wcscmp(s_tb[i], t)) { sel = i; goto done; }
        int at = sel < 0 ? s_tbN : sel + 1;
        memmove(s_tb[at + 1], s_tb[at], sizeof s_tb[0] * (size_t)(s_tbN - at));
        wcpy(s_tb[at], t, TB_LINE);
        s_tbN++;
        sel = at;
        break;
    }
    case IDC_S_TBRESET:
        if (!confirm(h, L"Nulstil ikonlinjen", L"Erstat alle knapperne med standardlinjen (Forbind, Opdatér, Kopiér, Flyt, Ny mappe, Slet og Søg)?"))
            return;
        s_tbN = tb_defaults(s_tb, TB_MAX);
        sel = 0;
        break;
    default: return;
    }
done:
    s_tbDirty = 1;
    tb_page_list(h, sel);
    tb_page_enable(h);
}

static void settings_page(HWND h, int pg)
{
    if (pg < 0 || pg >= NNODE) pg = 0;
    HWND pane = SP(h);
    pane_scroll_to(pane, 0);
    for (int i = 0; i < NNODE; i++)
        for (const int *p = NODES[i].ctl; *p; p++)
            if (!node_has(pg, *p)) ShowWindow(GetDlgItem(pane, *p), SW_HIDE);
    for (const int *p = NODES[pg].ctl; *p; p++) ShowWindow(GetDlgItem(pane, *p), SW_SHOW);
    for (int i = 0; i < NHELP; i++) ShowWindow(GetDlgItem(pane, IDC_S_HELP0 + i), node_has(pg, HELP[i].id) ? SW_SHOW : SW_HIDE);
    SetDlgItemTextW(pane, IDC_S_PTITLE, TR(NODES[pg].title ? NODES[pg].title : NODES[pg].name));
    SetDlgItemTextW(pane, IDC_S_PDESC, NODES[pg].desc[0] ? TR(NODES[pg].desc) : L"");
    if (pg == N_GEN || pg == N_CON || pg == N_SYS) overview(h, pg);
    else if (pg == N_SEC) sec_refresh(h);
    else if (pg == N_BACK) bk_fill(h);
    else if (pg == N_LOG) ev_note(h);
    else if (pg == N_DATA) data_page(h);
    else if (pg == N_ORG) org_page(h);
    else if (pg == N_VIEW) look_sync(h);
    else if (pg == N_TBAR) tb_page_enable(h);
    pane_update(pane);
    InvalidateRect(pane, NULL, TRUE);
    HWND tv = settings_tree(h);                       /* træet følger med, hvis siden skiftes fra koden */
    HTREEITEM sel = TreeView_GetSelection(tv);
    TVITEMW ti = {TVIF_PARAM};
    ti.hItem = sel;
    if (!sel || !TreeView_GetItem(tv, &ti) || ti.lParam != pg) {
        for (HTREEITEM it = TreeView_GetRoot(tv); it; it = TreeView_GetNextSibling(tv, it)) {
            for (HTREEITEM c = it; c; c = c == it ? TreeView_GetChild(tv, it) : TreeView_GetNextSibling(tv, c)) {
                ti.hItem = c;
                if (TreeView_GetItem(tv, &ti) && ti.lParam == pg) {
                    SetPropW(h, L"tvsync", (HANDLE)1);
                    TreeView_SelectItem(tv, c);
                    RemovePropW(h, L"tvsync");
                    break;
                }
            }
        }
    }
}

static void settings_tree_sel(HWND h, LPARAM node)
{
    if (node < 0 || node >= NNODE || GetPropW(h, L"startpage")) return;
    SetPropW(h, L"page", (HANDLE)(INT_PTR)node);
    settings_page(h, (int)node);
}

/* låste felter (gruppepolitik/Intune): grå + forklaring i tooltip */
static void settings_locks(HWND h)
{
    HWND s = SP(h), tt = (HWND)GetPropW(h, L"onesftp.tip");
    for (int n = 0; n < NNODE; n++)
        for (const int *p = NODES[n].ctl; *p; p++) {
            if (!policy_locked_ctl(*p)) continue;
            HWND c = GetDlgItem(s, *p);
            if (!c || !IsWindowEnabled(c)) continue;
            EnableWindow(c, FALSE);
            if (*p == IDC_S_TLSVER || *p == IDC_S_EDITOR) EnableWindow(GetDlgItem(s, *p == IDC_S_EDITOR ? IDC_S_BROWSE : IDC_S_TLSL), *p == IDC_S_TLSL);
            if (*p == IDC_S_DEFFILE) EnableWindow(GetDlgItem(s, IDC_S_DEFBROWSE), FALSE);
            if (tt) {
                TOOLINFOW ti = {sizeof ti};
                ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
                ti.hwnd = s;
                ti.uId = (UINT_PTR)c;
                ti.lpszText = (LPWSTR)TR(L"Låst af din organisation (gruppepolitik/Intune).");
                SendMessageW(tt, TTM_DELTOOLW, 0, (LPARAM)&ti);
                SendMessageW(tt, TTM_ADDTOOLW, 0, (LPARAM)&ti);
            }
        }
}

static void startdir_enable(HWND h)
{
    int l = (int)SendDlgItemMessageW(SP(h), IDC_S_LMODE, CB_GETCURSEL, 0, 0) == 1;
    int r = (int)SendDlgItemMessageW(SP(h), IDC_S_RMODE, CB_GETCURSEL, 0, 0) == 1;
    EnableWindow(GetDlgItem(SP(h), IDC_S_LDIR), l);
    EnableWindow(GetDlgItem(SP(h), IDC_S_LBROWSE), l);
    EnableWindow(GetDlgItem(SP(h), IDC_S_RDIR), r);
    EnableWindow(GetDlgItem(SP(h), IDC_S_RBROWSE), r);
}

/* læs felterne, kontrollér dem og gem i g_set + settings.ini. 0 = gemt, -1 = fejl (besked er vist) */
static int settings_apply(HWND h)
{
    HWND s = SP(h);
    wchar_t fp[16], dp[16];
    GetDlgItemTextW(s, IDC_S_FPERM, fp, 16);
    GetDlgItemTextW(s, IDC_S_DPERM, dp, 16);
    unsigned f = (unsigned)wcstoul(fp, NULL, 8), d = (unsigned)wcstoul(dp, NULL, 8);
    if (!fp[0] || !dp[0] || f > 07777 || d > 07777 || wcsspn(fp, L"01234567") != wcslen(fp) || wcsspn(dp, L"01234567") != wcslen(dp)) {
        msg_info(h, L"Ugyldige rettigheder", L"Skriv rettighederne som oktaltal, fx 644 for filer og 755 for mapper.");
        return -1;
    }
    if ((f & 02) || (d & 02))
        if (!confirm_no(h, L"Skrivbart for alle?", L"Rettighederne gør filer/mapper skrivbare for ALLE brugere på serveren (fx 666/777). Det er sjældent en god idé. Fortsæt?")) return -1;
    BOOL ok1, ok2, ok3, ok4;
    int tmo = (int)GetDlgItemInt(s, IDC_S_TIMEOUT, &ok1, FALSE);
    int kal = (int)GetDlgItemInt(s, IDC_S_KEEPALIVE, &ok2, FALSE);
    int lup = (int)GetDlgItemInt(s, IDC_S_LIMUP, &ok3, FALSE);
    int ldn = (int)GetDlgItemInt(s, IDC_S_LIMDN, &ok4, FALSE);
    if (!ok1 || tmo < 5 || tmo > 120) {
        msg_info(h, L"Forbindelse", L"Tidsgrænsen skal være mellem 5 og 120 sekunder.");
        SetPropW(h, L"page", (HANDLE)N_TIME); settings_page(h, N_TIME); SetFocus(GetDlgItem(s, IDC_S_TIMEOUT));
        return -1;
    }
    if (!ok2 || kal > 3600 || (kal > 0 && kal < 10)) {
        msg_info(h, L"Forbindelse", L"Livstegn: skriv 0 (fra) eller mellem 10 og 3600 sekunder.");
        SetPropW(h, L"page", (HANDLE)N_TIME); settings_page(h, N_TIME); SetFocus(GetDlgItem(s, IDC_S_KEEPALIVE));
        return -1;
    }
    if (!ok3 || !ok4 || lup > 1000000 || ldn > 1000000) {
        msg_info(h, L"Forbindelse", L"Hastighedsgrænsen skal være et tal i KB/s (0 = ubegrænset).");
        SetPropW(h, L"page", (HANDLE)N_SPEED); settings_page(h, N_SPEED);
        return -1;
    }
    for (int i = 0; i < 2; i++) {
        int mode = (int)SendDlgItemMessageW(s, i ? IDC_S_RMODE : IDC_S_LMODE, CB_GETCURSEL, 0, 0);
        wchar_t dir[MAX_PATH];
        GetDlgItemTextW(s, i ? IDC_S_RDIR : IDC_S_LDIR, dir, MAX_PATH);
        if (mode == 1 && (!dir[0] || !(GetFileAttributesW(dir) & FILE_ATTRIBUTE_DIRECTORY) || GetFileAttributesW(dir) == INVALID_FILE_ATTRIBUTES)) {
            msg_info(h, L"Startmappe", L"Den faste startmappe findes ikke. Vælg en eksisterende mappe.");
            return -1;
        }
        g_set.startMode[i] = mode < 0 ? 0 : mode;
        wcpy(g_set.startDir[i], dir, MAX_PATH);
    }
    int nosave = IsDlgButtonChecked(s, IDC_S_NOSAVE) == BST_CHECKED;
    if (nosave && !g_set.neverSavePass) {           /* slået til nu: tilbyd at slette gemte koder */
        int n = sites_saved_passwords();
        if (n > 0) {
            wchar_t t[300];
            _snwprintf(t, 300, L"Der er gemt adgangskoder til %d forbindelse(r).\n\nVil du slette dem nu? "
                               L"(Anbefales – ellers ligger de stadig krypteret på disken.)", n);
            if (confirm(h, L"Gem aldrig adgangskoder", t) && sites_forget_passwords())
                msg_info(h, L"Gem aldrig adgangskoder", L"De gemte koder kunne ikke slettes (er master-adgangskoden låst?).");
        }
    }
    GetDlgItemTextW(s, IDC_S_EDITOR, g_set.editor, MAX_PATH);
    g_set.confirmDelete = IsDlgButtonChecked(s, IDC_S_CONFDEL) == BST_CHECKED;
    g_set.confirmOverwrite = IsDlgButtonChecked(s, IDC_S_CONFOW) == BST_CHECKED;
    g_set.showHidden = IsDlgButtonChecked(s, IDC_S_HIDDEN) == BST_CHECKED;
    g_set.keepTime = IsDlgButtonChecked(s, IDC_S_KEEPTIME) == BST_CHECKED;
    g_set.recycle = IsDlgButtonChecked(s, IDC_S_RECYCLE) == BST_CHECKED;
    g_set.rememberPos = IsDlgButtonChecked(s, IDC_S_REMPOS) == BST_CHECKED;
    {
        int u = (int)SendDlgItemMessageW(s, IDC_S_SZUNIT, CB_GETCURSEL, 0, 0), dd = (int)SendDlgItemMessageW(s, IDC_S_SZDEC, CB_GETCURSEL, 0, 0);
        if (u >= 0 && u <= 4) g_set.sizeUnit = u;
        if (dd >= 0 && dd <= 2) g_set.sizeDec = dd;
    }
    g_set.strongCrypto = IsDlgButtonChecked(s, IDC_S_STRONG) == BST_CHECKED;
    {
        int tv = (int)SendDlgItemMessageW(s, IDC_S_TLSVER, CB_GETCURSEL, 0, 0);
        g_set.tls13Only = tv == 1;
        g_set.allowTls13 = tv != 2;
    }
    g_set.strictRevocation = IsDlgButtonChecked(s, IDC_S_REVOKE) == BST_CHECKED;
    g_set.blockPlain = IsDlgButtonChecked(s, IDC_S_BLOCKPLAIN) == BST_CHECKED;
    g_set.exeDownload = (int)SendDlgItemMessageW(s, IDC_S_EXEDL, CB_GETCURSEL, 0, 0);
    if (g_set.exeDownload < 0 || g_set.exeDownload > 2) g_set.exeDownload = 1;
    g_set.clearHistory = IsDlgButtonChecked(s, IDC_S_CLEARHIST) == BST_CHECKED;
    g_set.eventLog = IsDlgButtonChecked(s, IDC_S_EVLOG) == BST_CHECKED;
    g_set.autoBackup = IsDlgButtonChecked(s, IDC_S_BKAUTO) == BST_CHECKED;
    {
        int th = (int)SendDlgItemMessageW(s, IDC_S_THEME, CB_GETCURSEL, 0, 0);
        if (th >= 0 && th <= 3) g_set.theme = th;
        int am = (int)SendDlgItemMessageW(s, IDC_S_ACCENT, CB_GETCURSEL, 0, 0);
        if (am >= 0 && am <= 2) g_set.accentMode = am;
        g_set.accentCol = s_accCol & 0xFFFFFFu;
        g_set.greenConnect = IsDlgButtonChecked(s, IDC_S_GREENBTN) == BST_CHECKED;
        g_set.redDisconnect = IsDlgButtonChecked(s, IDC_S_REDBTN) == BST_CHECKED;
        g_set.typeColors = IsDlgButtonChecked(s, IDC_S_TYPECOL) == BST_CHECKED;
        type_store(h);
        memcpy(g_set.typeCol, s_typeCol, sizeof s_typeCol);
        memcpy(g_set.typeExt, s_typeExt, sizeof s_typeExt);
        for (int i = 0; i < 5; i++) g_set.snd[i] = IsDlgButtonChecked(s, IDC_S_SND0 + i) == BST_CHECKED;
        {
            int zi = (int)SendDlgItemMessageW(s, IDC_S_ZOOM, CB_GETCURSEL, 0, 0), vi = (int)SendDlgItemMessageW(s, IDC_S_VOL, CB_GETCURSEL, 0, 0);
            if (zi >= 0) g_set.listZoom = (int)SendDlgItemMessageW(s, IDC_S_ZOOM, CB_GETITEMDATA, (WPARAM)zi, 0);
            if (vi >= 0) g_set.sndVol = (int)SendDlgItemMessageW(s, IDC_S_VOL, CB_GETITEMDATA, (WPARAM)vi, 0);
        }
        g_set.notify = IsDlgButtonChecked(s, IDC_S_FNOTIFY) == BST_CHECKED;
        g_set.tabs = IsDlgButtonChecked(s, IDC_S_FTABS) == BST_CHECKED;
        g_set.favorites = IsDlgButtonChecked(s, IDC_S_FFAV) == BST_CHECKED;
        g_set.quickView = IsDlgButtonChecked(s, IDC_S_FQV) == BST_CHECKED;
        int df = (int)SendDlgItemMessageW(s, IDC_S_DATEFMT, CB_GETCURSEL, 0, 0);
        if (df >= 0 && df <= 2) g_set.dateFormat = df;
        static const wchar_t *const LC[] = {L"", L"da", L"de", L"en"};
        int lg = (int)SendDlgItemMessageW(s, IDC_S_LANG, CB_GETCURSEL, 0, 0);
        if (lg >= 0 && lg <= 3) wcpy(g_set.language, LC[lg], 8);
        if (!policy_locked(L"DefaultsFile")) {
            GetDlgItemTextW(s, IDC_S_DEFFILE, g_set.defaultsFile, MAX_PATH);
            size_t dl = wcslen(g_set.defaultsFile);
            while (dl && iswspace(g_set.defaultsFile[dl - 1])) g_set.defaultsFile[--dl] = 0;
        }
    }
    g_set.strictHost = IsDlgButtonChecked(s, IDC_S_STRICT) == BST_CHECKED;
    g_set.warnPlain = IsDlgButtonChecked(s, IDC_S_WARNPLAIN) == BST_CHECKED;
    g_set.pasvControlIp = IsDlgButtonChecked(s, IDC_S_PASV) == BST_CHECKED;
    g_set.motw = IsDlgButtonChecked(s, IDC_S_MOTW) == BST_CHECKED;
    g_set.captureProtect = IsDlgButtonChecked(s, IDC_S_CAPTURE) == BST_CHECKED;
    g_set.clipClear = IsDlgButtonChecked(s, IDC_S_CLIP) == BST_CHECKED;
    g_set.updateCheck = IsDlgButtonChecked(s, IDC_S_UPDATE) == BST_CHECKED;
    g_set.lockOnWinLock = IsDlgButtonChecked(s, IDC_S_LOCKWIN) == BST_CHECKED;
    g_set.neverSavePass = nosave;
    g_set.xferLog = IsDlgButtonChecked(s, IDC_S_XLOG) == BST_CHECKED;
    g_set.logToDisk = IsDlgButtonChecked(s, IDC_S_LOGDISK) == BST_CHECKED;
    g_set.msDllsOnly = IsDlgButtonChecked(s, IDC_S_MSDLL) == BST_CHECKED;
    g_set.extraHardening = IsDlgButtonChecked(s, IDC_S_EXTRAHARD) == BST_CHECKED;
    g_set.idleMin = (int)GetDlgItemInt(s, IDC_S_IDLE, NULL, FALSE);
    g_set.upPermMode = (int)SendDlgItemMessageW(s, IDC_S_PERMMODE, CB_GETCURSEL, 0, 0);
    if (g_set.upPermMode < 0) g_set.upPermMode = 0;
    g_set.upFilePerm = f;
    g_set.upDirPerm = d;
    g_set.connPanel = (int)SendDlgItemMessageW(s, IDC_S_CONNPANEL, CB_GETCURSEL, 0, 0);
    if (g_set.connPanel < 0 || g_set.connPanel > 2) g_set.connPanel = 0;
    g_set.lockAuth = (int)SendDlgItemMessageW(s, IDC_S_LOCKAUTH, CB_GETCURSEL, 0, 0);
    if (g_set.lockAuth < 0 || g_set.lockAuth > 2) g_set.lockAuth = 0;
    if (g_set.lockAuth == 2 && !lockcode_present() && !policy_locked_ctl(IDC_S_LOCKAUTH))
        scrlock_choose_code(h);                     /* "Egen låsekode" valgt, men ingen kode endnu */
    g_set.winLockMode = (int)SendDlgItemMessageW(s, IDC_S_LOCKWINMODE, CB_GETCURSEL, 0, 0);
    if (g_set.winLockMode < 0 || g_set.winLockMode > 1) g_set.winLockMode = 0;
    {
        BOOL okn;
        int sl = (int)GetDlgItemInt(s, IDC_S_SCRLOCK, &okn, FALSE);
        g_set.screenLockMin = okn && sl >= 0 && sl <= 1440 ? sl : 0;
    }
    tb_page_apply(h);
    g_set.connTimeout = tmo;
    g_set.keepaliveSec = kal;
    g_set.limitUpKB = lup;
    g_set.limitDownKB = ldn;
    settings_save();
    return 0;
}


/* sæt felternes værdier ud fra g_set (bruges ved åbning og efter import) */
static void settings_fill(HWND h)
{
    HWND s = SP(h);
    SetDlgItemTextW(s, IDC_S_EDITOR, g_set.editor);
    CheckDlgButton(s, IDC_S_CONFDEL, g_set.confirmDelete);
    CheckDlgButton(s, IDC_S_CONFOW, g_set.confirmOverwrite);
    CheckDlgButton(s, IDC_S_HIDDEN, g_set.showHidden);
    CheckDlgButton(s, IDC_S_KEEPTIME, g_set.keepTime);
    CheckDlgButton(s, IDC_S_RECYCLE, g_set.recycle);
    CheckDlgButton(s, IDC_S_REMPOS, g_set.rememberPos);
    {
        HWND cu = GetDlgItem(s, IDC_S_SZUNIT), cd = GetDlgItem(s, IDC_S_SZDEC);
        SendMessageW(cu, CB_RESETCONTENT, 0, 0);
        SendMessageW(cd, CB_RESETCONTENT, 0, 0);
        static const wchar_t *U[] = {L"Automatisk (B, KB, MB, GB)", L"Bytes (præcist tal)", L"KB", L"MB", L"GB"};
        for (int i = 0; i < 5; i++) SendMessageW(cu, CB_ADDSTRING, 0, (LPARAM)TR(U[i]));
        for (int i = 0; i < 3; i++) { wchar_t t[4] = {(wchar_t)(L'0' + i), 0}; SendMessageW(cd, CB_ADDSTRING, 0, (LPARAM)t); }
        SendMessageW(cu, CB_SETCURSEL, (WPARAM)g_set.sizeUnit, 0);
        SendMessageW(cd, CB_SETCURSEL, (WPARAM)g_set.sizeDec, 0);
        size_example(s);
    }
    for (int i = 0; i < 2; i++) {
        SendDlgItemMessageW(s, i ? IDC_S_RMODE : IDC_S_LMODE, CB_SETCURSEL, g_set.startMode[i], 0);
        SetDlgItemTextW(s, i ? IDC_S_RDIR : IDC_S_LDIR, g_set.startDir[i]);
    }
    startdir_enable(h);
    CheckDlgButton(s, IDC_S_STRONG, g_set.strongCrypto);
    SendDlgItemMessageW(s, IDC_S_TLSVER, CB_SETCURSEL, g_set.tls13Only ? 1 : g_set.allowTls13 ? 0 : 2, 0);
    CheckDlgButton(s, IDC_S_REVOKE, g_set.strictRevocation);
    CheckDlgButton(s, IDC_S_BLOCKPLAIN, g_set.blockPlain);
    SendDlgItemMessageW(s, IDC_S_EXEDL, CB_SETCURSEL, (WPARAM)g_set.exeDownload, 0);
    CheckDlgButton(s, IDC_S_CLEARHIST, g_set.clearHistory);
    CheckDlgButton(s, IDC_S_EVLOG, g_set.eventLog);
    CheckDlgButton(s, IDC_S_BKAUTO, g_set.autoBackup);
    SendDlgItemMessageW(s, IDC_S_THEME, CB_SETCURSEL, (WPARAM)g_set.theme, 0);
    SendDlgItemMessageW(s, IDC_S_ACCENT, CB_SETCURSEL, (WPARAM)g_set.accentMode, 0);
    s_accCol = g_set.accentCol;
    CheckDlgButton(s, IDC_S_GREENBTN, g_set.greenConnect);
    CheckDlgButton(s, IDC_S_REDBTN, g_set.redDisconnect);
    CheckDlgButton(s, IDC_S_TYPECOL, g_set.typeColors);
    memcpy(s_typeCol, g_set.typeCol, sizeof s_typeCol);
    memcpy(s_typeExt, g_set.typeExt, sizeof s_typeExt);
    s_typeCur = 0;
    SendDlgItemMessageW(s, IDC_S_TYPEGRP, CB_SETCURSEL, 0, 0);
    type_show(h);
    for (int i = 0; i < 5; i++) CheckDlgButton(s, IDC_S_SND0 + i, g_set.snd[i]);
    {
        HWND zc = GetDlgItem(s, IDC_S_ZOOM), vc = GetDlgItem(s, IDC_S_VOL);
        int best = 2;
        for (int z = 0; z < 8; z++) if (abs((int)SendMessageW(zc, CB_GETITEMDATA, (WPARAM)z, 0) - g_set.listZoom) <
                                        abs((int)SendMessageW(zc, CB_GETITEMDATA, (WPARAM)best, 0) - g_set.listZoom)) best = z;
        SendMessageW(zc, CB_SETCURSEL, (WPARAM)best, 0);
        SendMessageW(vc, CB_SETCURSEL, (WPARAM)(g_set.sndVol / 10 - 1), 0);
    }
    CheckDlgButton(s, IDC_S_FNOTIFY, g_set.notify);
    CheckDlgButton(s, IDC_S_FTABS, g_set.tabs);
    CheckDlgButton(s, IDC_S_FFAV, g_set.favorites);
    CheckDlgButton(s, IDC_S_FQV, g_set.quickView);
    tb_page_fill(h);
    SendDlgItemMessageW(s, IDC_S_DATEFMT, CB_SETCURSEL, (WPARAM)g_set.dateFormat, 0);
    SendDlgItemMessageW(s, IDC_S_LANG, CB_SETCURSEL, !g_set.language[0] ? 0 : !wcscmp(g_set.language, L"da") ? 1 : !wcscmp(g_set.language, L"de") ? 2 : 3, 0);
    SetDlgItemTextW(s, IDC_S_DEFFILE, g_set.defaultsFile);
    {
        wchar_t v[300];
        _snwprintf(v, 300, TR(L"Du har OneSFTP %s. Nye versioner hentes fra knuds.net – der sendes kun versionsnummeret, og intet installeres uden din accept."), APP_VER);
        SetDlgItemTextW(s, IDC_S_UPVER, v);
    }
    CheckDlgButton(s, IDC_S_STRICT, g_set.strictHost);
    CheckDlgButton(s, IDC_S_WARNPLAIN, g_set.warnPlain);
    CheckDlgButton(s, IDC_S_PASV, g_set.pasvControlIp);
    CheckDlgButton(s, IDC_S_MOTW, g_set.motw);
    CheckDlgButton(s, IDC_S_CAPTURE, g_set.captureProtect);
    CheckDlgButton(s, IDC_S_CLIP, g_set.clipClear);
    CheckDlgButton(s, IDC_S_UPDATE, g_set.updateCheck);
    CheckDlgButton(s, IDC_S_LOCKWIN, g_set.lockOnWinLock);
    CheckDlgButton(s, IDC_S_NOSAVE, g_set.neverSavePass);
    CheckDlgButton(s, IDC_S_XLOG, g_set.xferLog);
    CheckDlgButton(s, IDC_S_LOGDISK, g_set.logToDisk);
    CheckDlgButton(s, IDC_S_MSDLL, g_set.msDllsOnly);
    CheckDlgButton(s, IDC_S_EXTRAHARD, g_set.extraHardening);
    SetDlgItemInt(s, IDC_S_IDLE, g_set.idleMin, FALSE);
    SendDlgItemMessageW(s, IDC_S_PERMMODE, CB_SETCURSEL, g_set.upPermMode, 0);
    wchar_t o[16];
    _snwprintf(o, 16, L"%o", g_set.upFilePerm);
    SetDlgItemTextW(s, IDC_S_FPERM, o);
    _snwprintf(o, 16, L"%o", g_set.upDirPerm);
    SetDlgItemTextW(s, IDC_S_DPERM, o);
    SendDlgItemMessageW(s, IDC_S_CONNPANEL, CB_SETCURSEL, g_set.connPanel, 0);
    SetDlgItemInt(s, IDC_S_TIMEOUT, g_set.connTimeout, FALSE);
    SetDlgItemInt(s, IDC_S_KEEPALIVE, g_set.keepaliveSec, FALSE);
    SetDlgItemInt(s, IDC_S_LIMUP, g_set.limitUpKB, FALSE);
    SetDlgItemInt(s, IDC_S_LIMDN, g_set.limitDownKB, FALSE);
    SendDlgItemMessageW(s, IDC_S_LOCKAUTH, CB_SETCURSEL, g_set.lockAuth, 0);
    SendDlgItemMessageW(s, IDC_S_LOCKWINMODE, CB_SETCURSEL, g_set.winLockMode, 0);
    SetDlgItemInt(s, IDC_S_SCRLOCK, g_set.screenLockMin, FALSE);
    EnableWindow(GetDlgItem(s, IDC_S_LOCKWINMODE), g_set.lockOnWinLock && !policy_locked_ctl(IDC_S_LOCKWINMODE));
    master_label(h);
}

static INT_PTR CALLBACK settings_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    (void)l;
    switch (m) {
    case WM_INITDIALOG: {
        set_icon(h);
        settings_build(h);
        HWND s = SP(h);
        for (int i = 0; i < 2; i++) {
            HWND cb = GetDlgItem(s, i ? IDC_S_RMODE : IDC_S_LMODE);
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Sidst brugte mappe"));
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Fast mappe:"));
        }
        HWND cb = GetDlgItem(s, IDC_S_PERMMODE);
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Serverens standard"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Faste rettigheder (nedenfor)"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Bevar fra kilden (ellers faste)"));
        cb = GetDlgItem(s, IDC_S_LOCKAUTH);
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Windows Hello (fingeraftryk, ansigt, pinkode)"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Master-adgangskoden"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Egen låsekode"));
        cb = GetDlgItem(s, IDC_S_ACCENT);
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Temaets egne farver"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Windows' accentfarve"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Egen farve"));
        cb = GetDlgItem(s, IDC_S_ZOOM);
        static const int zz[] = {80, 90, 100, 110, 125, 150, 175, 200};
        for (int z = 0; z < 8; z++) {
            wchar_t t[16];
            _snwprintf(t, 16, L"%d %%", zz[z]);
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)t);
            SendMessageW(cb, CB_SETITEMDATA, (WPARAM)z, zz[z]);
        }
        cb = GetDlgItem(s, IDC_S_VOL);
        for (int v = 10; v <= 100; v += 10) {
            wchar_t t[16];
            _snwprintf(t, 16, L"%d %%", v);
            SendMessageW(cb, CB_SETITEMDATA, (WPARAM)SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)t), v);
        }
        cb = GetDlgItem(s, IDC_S_TYPEGRP);
        for (int g = 0; g < 6; g++) SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(typecol_name(g)));
        cb = GetDlgItem(s, IDC_S_LOCKWINMODE);
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Skærmlås – overførsler fortsætter (anbefalet)"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Afbryd alt og glem master-adgangskoden"));
        cb = GetDlgItem(s, IDC_S_VLEVEL);
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Fra"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Kun gemte koder"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Hele programmet (kode ved start)"));
        cb = GetDlgItem(s, IDC_S_CONNPANEL);
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Højre panel"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Venstre panel"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Det aktive panel"));
        static const struct { int id; const wchar_t *v[4]; } CBS[] = {
            {IDC_S_THEME, {L"Lyst (standard)", L"Mørkt", L"Høj kontrast", L"Egne farver"}},
            {IDC_S_LANG, {L"Automatisk (følg Windows)", L"Dansk", L"Deutsch", L"English"}},
            {IDC_S_DATEFMT, {L"07-12-2026 14:30 (dansk)", L"2026-12-07 14:30 (ISO)", L"Som i Windows", NULL}},
            {IDC_S_TLSVER, {L"TLS 1.2 og 1.3 (anbefalet)", L"Kun TLS 1.3 (strengest)", L"Kun TLS 1.2 (kompatibilitet)", NULL}},
            {IDC_S_EXEDL, {L"Tillad", L"Advar før download (anbefalet)", L"Bloker", NULL}},
            {IDC_S_TBSIZE, {L"Lille", L"Mellem", L"Stor", NULL}},
            {IDC_S_TBCOLOR, {L"Farve", L"Sort/hvid", NULL, NULL}},
            {IDC_S_DDMODE, {L"AppData – kun denne Windows-bruger (standard)", L"Ved siden af programmet (bærbar, fx USB-stik)",
                            L"En mappe, du vælger (fx dit netværksdrev)", NULL}},
        };
        for (size_t k = 0; k < sizeof CBS / sizeof CBS[0]; k++)
            for (int j = 0; j < 4 && CBS[k].v[j]; j++)
                SendDlgItemMessageW(s, CBS[k].id, CB_ADDSTRING, 0, (LPARAM)(CBS[k].id == IDC_S_LANG && j ? CBS[k].v[j] : TR(CBS[k].v[j])));
        {                                             /* sikkerhedslisten: ✓ grøn / ! orange */
            HWND lv = GetDlgItem(s, IDC_S_SECLIST);
            int isz = GetSystemMetrics(SM_CXSMICON);
            HIMAGELIST sil = ImageList_Create(isz, isz, ILC_COLOR32, 2, 0);
            HICON i1 = glyph_icon(isz, 0x2714, RGB(0x1E, 0x9E, 0x4A)), i2 = glyph_icon(isz, L'!', RGB(0xE0, 0x7A, 0x10));
            if (i1) { ImageList_AddIcon(sil, i1); DestroyIcon(i1); }
            if (i2) { ImageList_AddIcon(sil, i2); DestroyIcon(i2); }
            ListView_SetImageList(lv, sil, LVSIL_SMALL);
            SetPropW(h, L"onesftp.sil", sil);
            ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
            if (g_th.dark && g_th.hc != 2) SetWindowTheme(lv, L"DarkMode_Explorer", NULL);
            else SetWindowTheme(lv, L"Explorer", NULL);
            if (TH_OWN()) {
                ListView_SetBkColor(lv, g_th.panelBg);
                ListView_SetTextBkColor(lv, g_th.panelBg);
                ListView_SetTextColor(lv, g_th.panelFg);
            }
            LVCOLUMNW col = {LVCF_WIDTH, 0, 300};
            SendMessageW(lv, LVM_INSERTCOLUMNW, 0, (LPARAM)&col);
        }
        for (int k = 0; k < glossary_count(); k++) SendDlgItemMessageW(s, IDC_S_ORDLIST, LB_ADDSTRING, 0, (LPARAM)glossary_term(k));
        SendDlgItemMessageW(s, IDC_S_ORDLIST, LB_SETCURSEL, 0, 0);
        SetDlgItemTextW(s, IDC_S_ORDTEXT, glossary_text(0));
        settings_fill(h);
        {                                             /* overskriften på donationssiden: større og fed */
            LOGFONTW lf;
            HFONT df = (HFONT)SendMessageW(h, WM_GETFONT, 0, 0);
            if (df && GetObjectW(df, sizeof lf, &lf)) {
                lf.lfHeight = lf.lfHeight * 3 / 2;
                lf.lfWeight = FW_SEMIBOLD;
                HFONT hf = CreateFontIndirectW(&lf);
                if (hf) {
                    SendDlgItemMessageW(s, IDC_S_PTITLE, WM_SETFONT, (WPARAM)hf, FALSE);
                    SetPropW(h, L"onesftp.hfont", hf);
                }
            }
        }
        welcome_setup(s, IDC_S_WBANNER, IDC_S_WHEAD);
        settings_tree_build(h);
        settings_locks(h);
        SetPropW(h, L"page", (HANDLE)(INT_PTR)g_setStart);
        SetPropW(h, L"startpage", (HANDLE)(INT_PTR)(g_setStart + 1));   /* træet vælger selv roden, når det får fokus */
        g_setStart = 0;
        PostMessageW(h, WM_APP + 50, 0, 0);       /* efter temaet er lagt på */
        center_on(h, GetParent(h));
        return TRUE;
    }
    case WM_APP + 50:
        if (GetPropW(h, L"startpage")) {
            SetPropW(h, L"page", (HANDLE)((INT_PTR)RemovePropW(h, L"startpage") - 1));
        }
        settings_page(h, (int)(INT_PTR)GetPropW(h, L"page"));
        return TRUE;
    case WM_NOTIFY: {
        const NMHDR *nh = (const NMHDR *)l;
        if (nh->idFrom == IDC_S_TREE && nh->code == TVN_SELCHANGEDW && !GetPropW(h, L"tvsync")) {
            settings_tree_sel(h, ((const NMTREEVIEWW *)l)->itemNew.lParam);
            return TRUE;
        }
        if (nh->idFrom == IDC_S_SECLIST && (nh->code == NM_DBLCLK || nh->code == NM_RETURN)) {   /* gå til punktets side */
            int i = ListView_GetNextItem(nh->hwndFrom, -1, LVNI_SELECTED);
            if (i >= 0 && i < NSECI) settings_tree_sel(h, SECI[i].node);
            return TRUE;
        }
        break;
    }
    case WM_DESTROY: {
        HWND tt = (HWND)GetPropW(h, L"onesftp.tip");
        if (tt) DestroyWindow(tt);
        RemovePropW(h, L"onesftp.tip");
        RemovePropW(h, L"onesftp.pane");
        HFONT hf = (HFONT)RemovePropW(h, L"onesftp.hfont");
        if (hf) DeleteObject(hf);
        welcome_free();
        HIMAGELIST il = (HIMAGELIST)RemovePropW(h, L"onesftp.il");
        if (il) ImageList_Destroy(il);
        il = (HIMAGELIST)RemovePropW(h, L"onesftp.sil");     /* listviewet ejer ikke sin billedliste (ingen LVS_SHAREIMAGELISTS – men vi rydder selv) */
        (void)il;
        RemovePropW(h, L"page");
        RemovePropW(h, L"imported");
        break;
    }
    case WM_COMMAND: {
        int id = LOWORD(w);
        if (id >= IDC_S_HELP0 && id < IDC_S_HELP0 + NHELP) {     /* klik på "?" */
            if (HIWORD(w) == STN_CLICKED) msg_info(h, L"Hjælp", HELP[id - IDC_S_HELP0].txt);
            return TRUE;
        }
        HWND s = SP(h);
        switch (id) {
        case IDC_S_SECREC: if (HIWORD(w) == BN_CLICKED) sec_recommend(h); break;
        case IDC_S_DDMODE: if (HIWORD(w) == CBN_SELCHANGE) data_page(h); break;
        case IDC_S_DDBROWSE: if (HIWORD(w) == BN_CLICKED) browse_folder(h, IDC_S_DDDIR); break;
        case IDC_S_DDOPEN: case IDC_S_BKOPEN:
            if (HIWORD(w) == BN_CLICKED) {
                wchar_t d[MAX_PATH];
                if (id == IDC_S_DDOPEN) app_dir(d, MAX_PATH);
                else { backup_dir(d, MAX_PATH); CreateDirectoryW(d, NULL); }
                ShellExecuteW(h, L"open", d, NULL, NULL, SW_SHOWNORMAL);
            }
            break;
        case IDC_S_DDMOVE: {
            if (HIWORD(w) != BN_CLICKED) break;
            int mode = (int)SendDlgItemMessageW(s, IDC_S_DDMODE, CB_GETCURSEL, 0, 0);
            wchar_t dir[MAX_PATH] = L"", q[900];
            if (mode == 2) {
                GetDlgItemTextW(s, IDC_S_DDDIR, dir, MAX_PATH);
                if (!dir[0]) { msg_info(h, L"Datamappe", L"Vælg den mappe, dine data skal flyttes til."); break; }
            }
            if (mode == data_mode() && mode != 2) { msg_info(h, L"Datamappe", L"Dine data ligger allerede dér."); break; }
            if (mode == 1) {                         /* bærbar tilstand har sine egne advarsler i menuen */
                SendMessageW(g_hwndMain, WM_COMMAND, IDM_PORTABLE, 0);
                data_page(h);
                break;
            }
            _snwprintf(q, 900, TR(L"Alle dine data (indstillinger, forbindelser, gemte koder, godkendte servere og backupper) flyttes til:\n%s\n\n"
                                  L"De gamle filer overskrives og slettes bagefter. Fortsæt?"),
                       mode == 2 ? dir : TR(L"AppData (standard)"));
            q[899] = 0;
            if (!confirm(h, L"Flyt data?", q)) break;
            if (!vault_ask_unlock(h)) break;
            char err[700];
            HCURSOR oc = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
            int r = data_move(mode, dir, err, sizeof err);
            SetCursor(oc);
            if (r) { wchar_t we[700]; u2wb(err, we, 700); msg_info(h, L"Datamappe", we); }
            if (r >= 0) msg_info(h, L"Datamappe", L"Dine data er flyttet. OneSFTP bruger den nye mappe fra nu af.");
            data_page(h);
            break;
        }
        case IDC_S_BKNOW:
            if (HIWORD(w) == BN_CLICKED) {
                wchar_t nm[40];
                int r = backup_take(1, nm, 40);
                if (r < 0) msg_info(h, L"Backup", L"Backuppen kunne ikke tages (er der plads på drevet?).");
                bk_fill(h);
            }
            break;
        case IDC_S_BKREST: {
            if (HIWORD(w) != BN_CLICKED) break;
            int sel = (int)SendDlgItemMessageW(s, IDC_S_BKLIST, LB_GETCURSEL, 0, 0);
            if (sel < 0) { msg_info(h, L"Gendan", L"Vælg den backup, du vil gendanne."); break; }
            int idx = (int)SendDlgItemMessageW(s, IDC_S_BKLIST, LB_GETITEMDATA, (WPARAM)sel, 0);
            wchar_t **v;
            int n = backup_list(&v);
            if (idx >= 0 && idx < n) {
                wchar_t t[600], lbl[80];
                SendDlgItemMessageW(s, IDC_S_BKLIST, LB_GETTEXT, (WPARAM)sel, (LPARAM)lbl);
                _snwprintf(t, 600, TR(L"Gendan indstillinger og forbindelser fra %s?\n\nDe nuværende data gemmes først som en ny backup, "
                                      L"så du kan fortryde. OneSFTP genstarter bagefter.\n\nHar du skiftet master-adgangskode siden, "
                                      L"skal den gamle kode bruges til de gendannede koder."), lbl);
                t[599] = 0;
                if (confirm_no(h, L"Gendan backup?", t)) {
                    char err[400];
                    if (backup_restore(v[idx], err, sizeof err)) { wchar_t we[400]; u2wb(err, we, 400); msg_info(h, L"Gendan", we); }
                    else {
                        for (int i = 0; i < n; i++) free(v[i]);
                        free(v);
                        EndDialog(h, 3);              /* kalderen genstarter OneSFTP */
                        return TRUE;
                    }
                }
            }
            for (int i = 0; i < n; i++) free(v[i]);
            free(v);
            bk_fill(h);
            break;
        }
        case IDC_S_UPNOW: if (HIWORD(w) == BN_CLICKED) SendMessageW(g_hwndMain, WM_COMMAND, IDM_UPDATE, 0); break;
        case IDC_S_EVREG:
            if (HIWORD(w) == BN_CLICKED) {
                wchar_t exe[MAX_PATH];
                GetModuleFileNameW(NULL, exe, MAX_PATH);
                SHELLEXECUTEINFOW se = {sizeof se};
                se.fMask = SEE_MASK_NOCLOSEPROCESS;
                se.hwnd = h;
                se.lpVerb = L"runas";                 /* Windows spørger om administrator (UAC) */
                se.lpFile = exe;
                se.lpParameters = L"/registrer-haendelseslog";
                se.nShow = SW_SHOWNORMAL;
                if (ShellExecuteExW(&se) && se.hProcess) {
                    WaitForSingleObject(se.hProcess, 60000);
                    CloseHandle(se.hProcess);
                }
                ev_note(h);
            }
            break;
        case IDC_S_DEFBROWSE: {
            if (HIWORD(w) != BN_CLICKED) break;
            wchar_t f[MAX_PATH];
            GetDlgItemTextW(s, IDC_S_DEFFILE, f, MAX_PATH);
            OPENFILENAMEW of;
            memset(&of, 0, sizeof of);
            of.lStructSize = sizeof of;
            of.hwndOwner = h;
            of.lpstrFilter = L"OneSFTP-standarder (*.ini)\0*.ini\0Alle filer\0*.*\0";
            of.lpstrFile = f;
            of.nMaxFile = MAX_PATH;
            of.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
            if (GetOpenFileNameW(&of)) SetDlgItemTextW(s, IDC_S_DEFFILE, f);
            break;
        }
        case IDC_S_DEFMAKE: {
            if (HIWORD(w) != BN_CLICKED) break;
            if (settings_apply(h)) break;             /* filen laves ud fra det, der står i vinduet */
            wchar_t f[MAX_PATH] = L"onesftp-standard.ini", sum[600];
            OPENFILENAMEW of;
            memset(&of, 0, sizeof of);
            of.lStructSize = sizeof of;
            of.hwndOwner = h;
            of.lpstrFilter = L"OneSFTP-standarder (*.ini)\0*.ini\0";
            of.lpstrFile = f;
            of.nMaxFile = MAX_PATH;
            of.lpstrDefExt = L"ini";
            of.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_PATHMUSTEXIST;
            if (!GetSaveFileNameW(&of)) break;
            if (cfg_export_file(f, 1 | 2, NULL, sum, 600))      /* indstillinger + forbindelser, aldrig adgangskoder */
                msg_info(h, L"Standardfil", L"Filen kunne ikke gemmes.");
            else msg_info(h, L"Standardfil", L"Standardfilen er gemt – uden adgangskoder.\n\nLæg den på et netværksdrev, alle kan læse "
                                             L"(men kun IT kan skrive), og angiv stien her eller via gruppepolitik (DefaultsFile).");
            break;
        }
        case IDC_S_ORDLIST:
            if (HIWORD(w) == LBN_SELCHANGE) {
                int i = (int)SendDlgItemMessageW(s, IDC_S_ORDLIST, LB_GETCURSEL, 0, 0);
                SetDlgItemTextW(s, IDC_S_ORDTEXT, glossary_text(i));
            }
            break;
        case IDC_S_DONATE:
            if (HIWORD(w) == BN_CLICKED) {
                applogx(LC_PROGRAM, LOG_INFO, "Donationssiden (paypal.me/knudkp) åbnet i browseren");
                ShellExecuteW(h, L"open", L"https://paypal.me/knudkp", NULL, NULL, SW_SHOWNORMAL);
            }
            break;
        case IDC_S_LMODE: case IDC_S_RMODE: if (HIWORD(w) == CBN_SELCHANGE) startdir_enable(h); break;
        case IDC_S_THEMEEDIT: if (HIWORD(w) == BN_CLICKED) { dlg_colors(h, ui_apply_theme); ui_apply_theme(); } break;
        case IDC_S_ACCENT: if (HIWORD(w) == CBN_SELCHANGE) look_sync(h); break;
        case IDC_S_SZUNIT: case IDC_S_SZDEC: if (HIWORD(w) == CBN_SELCHANGE) size_example(SP(h)); break;
        case IDC_S_ACCPICK:
            if (HIWORD(w) == BN_CLICKED && pick_color(h, &s_accCol)) {
                SendDlgItemMessageW(SP(h), IDC_S_ACCENT, CB_SETCURSEL, 2, 0);
                look_sync(h);
            }
            break;
        case IDC_S_TYPECOL: if (HIWORD(w) == BN_CLICKED) look_sync(h); break;
        case IDC_S_TBLIST:
            if (HIWORD(w) == LBN_SELCHANGE) tb_page_enable(h);
            else if (HIWORD(w) == LBN_DBLCLK && IsWindowEnabled(GetDlgItem(s, IDC_S_TBREN))) tb_page_cmd(h, IDC_S_TBREN);
            break;
        case IDC_S_TBLOCK: if (HIWORD(w) == BN_CLICKED) tb_page_enable(h); break;
        case IDC_S_TBUP: case IDC_S_TBDOWN: case IDC_S_TBREN: case IDC_S_TBDEL: case IDC_S_TBADD: case IDC_S_TBRESET:
            if (HIWORD(w) == BN_CLICKED) tb_page_cmd(h, id);
            break;
        case IDC_S_TYPEGRP:
            if (HIWORD(w) == CBN_SELCHANGE) {
                type_store(h);
                int g = (int)SendDlgItemMessageW(SP(h), IDC_S_TYPEGRP, CB_GETCURSEL, 0, 0);
                s_typeCur = g >= 0 && g < 6 ? g : 0;
                type_show(h);
            }
            break;
        case IDC_S_TYPEPICK: {
            if (HIWORD(w) != BN_CLICKED) break;
            unsigned c = s_typeCol[s_typeCur] & 0xFF000000u ? typecol_default(s_typeCur) : s_typeCol[s_typeCur];
            if (pick_color(h, &c)) { s_typeCol[s_typeCur] = c & 0xFFFFFFu; look_sync(h); }
            break;
        }
        case IDC_S_TYPEDEF:
            if (HIWORD(w) == BN_CLICKED) { s_typeCol[s_typeCur] = 0xFF000000u; s_typeExt[s_typeCur][0] = 0; type_show(h); }
            break;
        case IDC_S_SNDP0: case IDC_S_SNDP1: case IDC_S_SNDP2: case IDC_S_SNDP3: case IDC_S_SNDP4:
            if (HIWORD(w) == BN_CLICKED) {          /* med den valgte lydstyrke */
                int old = g_set.sndVol, vi = (int)SendDlgItemMessageW(SP(h), IDC_S_VOL, CB_GETCURSEL, 0, 0);
                if (vi >= 0) g_set.sndVol = (vi + 1) * 10;
                sound_play(id - IDC_S_SNDP0, 1);
                g_set.sndVol = old;
            }
            break;
        case IDC_S_SNDWIN:
            if (HIWORD(w) == BN_CLICKED) {
                sound_register();                   /* så OneSFTP står i listen */
                ShellExecuteW(h, L"open", L"control.exe", L"mmsys.cpl,,2", NULL, SW_SHOWNORMAL);
            }
            break;
        case IDC_S_LBROWSE: browse_folder(h, IDC_S_LDIR); break;
        case IDC_S_RBROWSE: browse_folder(h, IDC_S_RDIR); break;
        case IDC_S_VLEVEL: if (HIWORD(w) == CBN_SELCHANGE) master_level_changed(h); break;
        case IDC_S_LOCKCODE:
            if (scrlock_choose_code(h)) msg_info(h, L"Låsekode", L"Låsekoden er gemt.");
            break;
        case IDC_S_LOCKWIN:
            EnableWindow(GetDlgItem(SP(h), IDC_S_LOCKWINMODE),
                         IsDlgButtonChecked(SP(h), IDC_S_LOCKWIN) == BST_CHECKED && !policy_locked_ctl(IDC_S_LOCKWINMODE));
            break;
        case IDC_S_MASTERSET: if (HIWORD(w) == BN_CLICKED) master_change(h); break;
        case IDC_S_BROWSE: {
            if (HIWORD(w) != BN_CLICKED) break;
            wchar_t f[MAX_PATH];
            GetDlgItemTextW(s, IDC_S_EDITOR, f, MAX_PATH);
            OPENFILENAMEW of;
            memset(&of, 0, sizeof of);
            of.lStructSize = sizeof of;
            of.hwndOwner = h;
            of.lpstrFilter = L"Programmer (*.exe)\0*.exe\0Alle filer\0*.*\0";
            of.lpstrFile = f;
            of.nMaxFile = MAX_PATH;
            of.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
            if (GetOpenFileNameW(&of)) SetDlgItemTextW(s, IDC_S_EDITOR, f);
            break;
        }
        case IDC_S_OPENLOG:
            if (HIWORD(w) == BN_CLICKED) SendMessageW(g_hwndMain, WM_COMMAND, IDM_XLOG, 0);
            break;
        case IDOK:
            if (settings_apply(h) == 0) EndDialog(h, GetPropW(h, L"imported") ? 2 : 1);
            break;
        case IDC_S_EXPORT:                     /* gem det, der står i vinduet, og eksportér det */
            if (HIWORD(w) == BN_CLICKED && settings_apply(h) == 0) cfg_export(h);
            break;
        case IDC_S_IMPORT:
            if (HIWORD(w) == BN_CLICKED && cfg_import(h)) {
                settings_fill(h);
                SetPropW(h, L"imported", (HANDLE)1);
            }
            break;

        case IDCANCEL: EndDialog(h, GetPropW(h, L"imported") ? 2 : 0); break;   /* import er allerede gemt */
        }
        return TRUE;
    }
    }
    return FALSE;
}

int dlg_settings_at(HWND owner, int page)
{
    g_setStart = page == 1 ? N_VIEW : page == 2 ? N_SOUND : page == 3 ? N_FEAT : page == 4 ? N_TBAR : 0;
    return (int)dlgbox(IDD_SETTINGS, owner, settings_proc, 0);
}

int dlg_settings(HWND owner)
{
    return (int)dlgbox(IDD_SETTINGS, owner, settings_proc, 0);     /* 0 annulleret, 1 gemt, 2 gemt + importeret */
}

/* ================= Tekstvindue ================= */
typedef struct TextP { const wchar_t *title, *text; int islog; } TextP;

static void text_layout(HWND h)
{
    RECT r;
    GetClientRect(h, &r);
    RECT b = {0, 0, 7, 21};
    MapDialogRect(h, &b);
    int m = b.right, bh = b.bottom - 6;
    RECT bb = {0, 0, 55, 15};
    MapDialogRect(h, &bb);
    SetWindowPos(GetDlgItem(h, IDC_T_EDIT), NULL, m, m, r.right - 2 * m, r.bottom - 3 * m - bb.bottom, SWP_NOZORDER);
    int y = r.bottom - m - bb.bottom;
    (void)bh;
    SetWindowPos(GetDlgItem(h, IDC_T_COPY), NULL, m, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    RECT cr;
    GetWindowRect(GetDlgItem(h, IDC_T_COPY), &cr);
    SetWindowPos(GetDlgItem(h, IDC_T_CLEAR), NULL, m + (cr.right - cr.left) + 6, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    GetWindowRect(GetDlgItem(h, IDCANCEL), &cr);
    SetWindowPos(GetDlgItem(h, IDCANCEL), NULL, r.right - m - (cr.right - cr.left), y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    InvalidateRect(h, NULL, TRUE);
}

static INT_PTR CALLBACK text_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    TextP *p = (TextP *)GetWindowLongPtrW(h, DWLP_USER);
    switch (m) {
    case WM_INITDIALOG: {
        p = (TextP *)l;
        SetWindowLongPtrW(h, DWLP_USER, (LONG_PTR)p);
        set_icon(h);
        SetWindowTextW(h, p->title);
        HFONT mono = CreateFontW(-MulDiv(9, GetDpiForWindow(h), 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                                 CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
        SendDlgItemMessageW(h, IDC_T_EDIT, WM_SETFONT, (WPARAM)mono, TRUE);
        SetPropW(h, L"mono", mono);
        SendDlgItemMessageW(h, IDC_T_EDIT, EM_LIMITTEXT, 0, 0);
        SetDlgItemTextW(h, IDC_T_EDIT, p->text);
        ShowWindow(GetDlgItem(h, IDC_T_CLEAR), p->islog ? SW_SHOW : SW_HIDE);
        RECT r;
        GetWindowRect(GetParent(h) ? GetParent(h) : h, &r);
        center_on(h, GetParent(h));
        text_layout(h);
        if (p->islog) {
            int n = GetWindowTextLengthW(GetDlgItem(h, IDC_T_EDIT));
            SendDlgItemMessageW(h, IDC_T_EDIT, EM_SETSEL, n, n);
            SendDlgItemMessageW(h, IDC_T_EDIT, EM_SCROLLCARET, 0, 0);
        } else {                                      /* tekster (hjælp, teknik) starter øverst */
            SendDlgItemMessageW(h, IDC_T_EDIT, EM_SETSEL, 0, 0);
            SendDlgItemMessageW(h, IDC_T_EDIT, EM_SCROLLCARET, 0, 0);
            SendDlgItemMessageW(h, IDC_T_EDIT, WM_VSCROLL, SB_TOP, 0);
        }
        SetFocus(GetDlgItem(h, IDCANCEL));
        return FALSE;
    }
    case WM_SIZE: text_layout(h); return TRUE;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)l;
        mm->ptMinTrackSize.x = 400;
        mm->ptMinTrackSize.y = 250;
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_T_COPY: {
            HWND e = GetDlgItem(h, IDC_T_EDIT);
            SendMessageW(e, EM_SETSEL, 0, -1);
            SendMessageW(e, WM_COPY, 0, 0);
            SendMessageW(e, EM_SETSEL, 0, 0);
            break;
        }
        case IDC_T_CLEAR: log_clear(); SetDlgItemTextW(h, IDC_T_EDIT, L""); break;
        case IDCANCEL: case IDOK: EndDialog(h, 0); break;
        }
        return TRUE;
    case WM_DESTROY: {
        HFONT f = GetPropW(h, L"mono");
        if (f) DeleteObject(f);
        RemovePropW(h, L"mono");
        break;
    }
    }
    return FALSE;
}

void dlg_text(HWND owner, const wchar_t *title, const wchar_t *text, int islog)
{
    TextP p = {title, text, islog};
    dlgbox(IDD_TEXT, owner, text_proc, (LPARAM)&p);
}

/* ================= Synkronisering ================= */
typedef struct SyncP { const wchar_t *text; int *del, *sizeonly; } SyncP;

static INT_PTR CALLBACK sync_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    SyncP *p = (SyncP *)GetWindowLongPtrW(h, DWLP_USER);
    switch (m) {
    case WM_INITDIALOG:
        p = (SyncP *)l;
        SetWindowLongPtrW(h, DWLP_USER, (LONG_PTR)p);
        set_icon(h);
        SetDlgItemTextW(h, IDC_Y_TEXT, p->text);
        CheckDlgButton(h, IDC_Y_DELETE, *p->del);
        CheckDlgButton(h, IDC_Y_SIZEONLY, *p->sizeonly);
        center_on(h, GetParent(h));
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(w) == IDOK) {
            *p->del = IsDlgButtonChecked(h, IDC_Y_DELETE) == BST_CHECKED;
            *p->sizeonly = IsDlgButtonChecked(h, IDC_Y_SIZEONLY) == BST_CHECKED;
            EndDialog(h, 1);
        } else if (LOWORD(w) == IDCANCEL) EndDialog(h, 0);
        return TRUE;
    }
    return FALSE;
}

int dlg_sync(HWND owner, const wchar_t *text, int *del, int *sizeonly)
{
    SyncP p = {text, del, sizeonly};
    return (int)dlgbox(IDD_SYNC, owner, sync_proc, (LPARAM)&p) == 1;
}
