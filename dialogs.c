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
int ask_dialog(HWND owner, int kind, const wchar_t *text)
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
    tc.pszWindowTitle = APP_NAME;
    tc.pszMainIcon = icon;
    tc.pszMainInstruction = title;
    tc.pszContent = text;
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
    bi.lpszTitle = TR(L"Vælg lokal startmappe");
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pid = SHBrowseForFolderW(&bi);
    if (pid) {
        wchar_t p[MAX_PATH];
        if (SHGetPathFromIDListW(pid, p)) SetDlgItemTextW(SP(h), id, p);
        CoTaskMemFree(pid);
    }
}

static INT_PTR CALLBACK sites_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_INITDIALOG: {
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
static const int PAGE_GEN[] = {IDC_S_GL1, IDC_S_EDITOR, IDC_S_BROWSE, IDC_S_CONFDEL, IDC_S_CONFOW, IDC_S_HIDDEN,
                               IDC_S_KEEPTIME, IDC_S_RECYCLE, IDC_S_REMPOS, IDC_S_GL2, IDC_S_LMODE, IDC_S_LDIR, IDC_S_LBROWSE,
                               IDC_S_GL3, IDC_S_RMODE, IDC_S_RDIR, IDC_S_RBROWSE, 0};
static const int PAGE_SEC[] = {IDC_S_STRONG, IDC_S_TLS13, IDC_S_STRICT, IDC_S_WARNPLAIN, IDC_S_PASV, IDC_S_MOTW,
                               IDC_S_CAPTURE, IDC_S_CLIP, IDC_S_UPDATE, IDC_S_LOCKWIN, IDC_S_NOSAVE, IDC_S_XLOG, IDC_S_OPENLOG, IDC_S_LOGDISK, IDC_S_MSDLL, IDC_S_EXTRAHARD,
                               IDC_S_SL1, IDC_S_IDLE, IDC_S_SL2, IDC_S_SL3, IDC_S_PERMMODE, IDC_S_SL4, IDC_S_FPERM, IDC_S_SL5,
                               IDC_S_DPERM, IDC_S_SL6, IDC_S_VLEVEL, IDC_S_MASTERSET, IDC_S_MASTERST, 0};
static const int PAGE_CON[] = {IDC_S_FL1, IDC_S_CONNPANEL, IDC_S_FL2, IDC_S_TIMEOUT, IDC_S_FL3, IDC_S_FL4, IDC_S_KEEPALIVE,
                               IDC_S_FL5, IDC_S_FL6, IDC_S_LIMUP, IDC_S_FL7, IDC_S_FL8, IDC_S_LIMDN, IDC_S_FL9, 0};
static const int *const PAGES[3] = {PAGE_GEN, PAGE_SEC, PAGE_CON};
static const int PAGEBTN[3] = {IDC_S_PGGEN, IDC_S_PGSEC, IDC_S_PGCON};
static const wchar_t *const PAGENAME[3] = {L"Generelt", L"Sikkerhed", L"Forbindelse"};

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
    {IDC_S_LMODE, 0, L"Den mappe, venstre panel viser, når OneSFTP starter: "
                     L"den mappe du brugte sidst, eller altid en fast mappe (fx dit projekt)."},
    {IDC_S_RMODE, 0, L"Den mappe, højre panel viser, når OneSFTP starter: "
                     L"den mappe du brugte sidst, eller altid en fast mappe."},
    {IDC_S_STRONG, 1, L"Afviser forældet og svag kryptering (SHA1, CBC og DSA). "
                      L"Bør altid være slået til. Slå kun fra midlertidigt, hvis en meget gammel server ikke vil forbinde."},
    {IDC_S_TLS13, 1, L"Bruger den nyeste og sikreste TLS-version til FTPS, når serveren kan. "
                     L"Slå kun fra, hvis en bestemt server har problemer med TLS 1.3."},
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
    {IDC_S_LOCKWIN, 1, L"Når du låser Windows (Win+L), eller pc'en går i dvale, afbryder OneSFTP forbindelserne "
                       L"og låser master-adgangskoden. Kører der en overførsel, låses der, når den er færdig."},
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
                    L"i så mange minutter. 0 = aldrig."},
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
        return SendMessageW(GetParent(h), m, w, l);
    }
    case WM_COMMAND: {
        int code = HIWORD(w);
        if (code == BN_SETFOCUS || code == EN_SETFOCUS || code == CBN_SETFOCUS) pane_show(h, (HWND)l);
        return SendMessageW(GetParent(h), m, w, l);
    }
    case WM_NOTIFY:
        return SendMessageW(GetParent(h), m, w, l);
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
    RECT pr = {7, 26, 355, 272};
    MapDialogRect(h, &pr);
    HWND pane = CreateWindowExW(WS_EX_CONTROLPARENT, L"OneSFTPPane", NULL, WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPCHILDREN,
                                pr.left, pr.top, pr.right - pr.left, pr.bottom - pr.top, h, (HMENU)(INT_PTR)IDC_S_PANE, g_hInst, NULL);
    SetWindowPos(pane, GetDlgItem(h, IDC_S_PGCON), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetPropW(h, L"onesftp.pane", pane);
    if (g_th.dark && g_th.hc != 2) SetWindowTheme(pane, L"DarkMode_Explorer", NULL);   /* mørk rullebjælke */
    HFONT font = (HFONT)SendMessageW(h, WM_GETFONT, 0, 0);
    SendMessageW(pane, WM_SETFONT, (WPARAM)font, FALSE);
    for (int pg = 0; pg < 3; pg++)
        for (const int *p = PAGES[pg]; *p; p++) {
            HWND c = GetDlgItem(h, *p);
            if (!c) continue;
            RECT r;
            GetWindowRect(c, &r);
            MapWindowPoints(NULL, pane, (POINT *)&r, 2);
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

static void settings_page(HWND h, int pg)
{
    HWND pane = SP(h);
    pane_scroll_to(pane, 0);
    for (int i = 0; i < 3; i++) {
        for (const int *p = PAGES[i]; *p; p++) ShowWindow(GetDlgItem(pane, *p), i == pg ? SW_SHOW : SW_HIDE);
        wchar_t t[40];
        _snwprintf(t, 40, i == pg ? L"» %s" : L"%s", TR(PAGENAME[i]));
        SetDlgItemTextW(h, PAGEBTN[i], t);
    }
    for (int i = 0; i < NHELP; i++) ShowWindow(GetDlgItem(pane, IDC_S_HELP0 + i), HELP[i].page == pg ? SW_SHOW : SW_HIDE);
    pane_update(pane);
    InvalidateRect(pane, NULL, TRUE);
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
        SetPropW(h, L"page", (HANDLE)2); settings_page(h, 2); SetFocus(GetDlgItem(s, IDC_S_TIMEOUT));
        return -1;
    }
    if (!ok2 || kal > 3600 || (kal > 0 && kal < 10)) {
        msg_info(h, L"Forbindelse", L"Livstegn: skriv 0 (fra) eller mellem 10 og 3600 sekunder.");
        SetPropW(h, L"page", (HANDLE)2); settings_page(h, 2); SetFocus(GetDlgItem(s, IDC_S_KEEPALIVE));
        return -1;
    }
    if (!ok3 || !ok4 || lup > 1000000 || ldn > 1000000) {
        msg_info(h, L"Forbindelse", L"Hastighedsgrænsen skal være et tal i KB/s (0 = ubegrænset).");
        SetPropW(h, L"page", (HANDLE)2); settings_page(h, 2);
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
    g_set.strongCrypto = IsDlgButtonChecked(s, IDC_S_STRONG) == BST_CHECKED;
    g_set.allowTls13 = IsDlgButtonChecked(s, IDC_S_TLS13) == BST_CHECKED;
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
    for (int i = 0; i < 2; i++) {
        SendDlgItemMessageW(s, i ? IDC_S_RMODE : IDC_S_LMODE, CB_SETCURSEL, g_set.startMode[i], 0);
        SetDlgItemTextW(s, i ? IDC_S_RDIR : IDC_S_LDIR, g_set.startDir[i]);
    }
    startdir_enable(h);
    CheckDlgButton(s, IDC_S_STRONG, g_set.strongCrypto);
    CheckDlgButton(s, IDC_S_TLS13, g_set.allowTls13);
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
        cb = GetDlgItem(s, IDC_S_VLEVEL);
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Fra"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Kun gemte koder"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Hele programmet (kode ved start)"));
        cb = GetDlgItem(s, IDC_S_CONNPANEL);
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Højre panel"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Venstre panel"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)TR(L"Det aktive panel"));
        settings_fill(h);
        SetPropW(h, L"page", (HANDLE)0);
        PostMessageW(h, WM_APP + 50, 0, 0);       /* efter temaet er lagt på */
        center_on(h, GetParent(h));
        return TRUE;
    }
    case WM_APP + 50:
        settings_page(h, (int)(INT_PTR)GetPropW(h, L"page"));
        return TRUE;
    case WM_DESTROY: {
        HWND tt = (HWND)GetPropW(h, L"onesftp.tip");
        if (tt) DestroyWindow(tt);
        RemovePropW(h, L"onesftp.tip");
        RemovePropW(h, L"onesftp.pane");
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
        case IDC_S_PGGEN: case IDC_S_PGSEC: case IDC_S_PGCON: {
            int pg = id == IDC_S_PGGEN ? 0 : id == IDC_S_PGSEC ? 1 : 2;
            SetPropW(h, L"page", (HANDLE)(INT_PTR)pg);
            settings_page(h, pg);
            break;
        }
        case IDC_S_LMODE: case IDC_S_RMODE: if (HIWORD(w) == CBN_SELCHANGE) startdir_enable(h); break;
        case IDC_S_LBROWSE: browse_folder(h, IDC_S_LDIR); break;
        case IDC_S_RBROWSE: browse_folder(h, IDC_S_RDIR); break;
        case IDC_S_VLEVEL: if (HIWORD(w) == CBN_SELCHANGE) master_level_changed(h); break;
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
