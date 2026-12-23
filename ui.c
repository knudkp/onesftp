/*
 * OneSFTP - ui.c : hovedvindue med to paneler (WinSCP / Total Commander-stil)
 * (c) 2026 Knud Kjølhede Petersen
 */
#include "ui.h"
#include <uxtheme.h>
#include <shlwapi.h>
#include <libssh2.h>
#include <wtsapi32.h>
#include <dbt.h>
#include <winnetwk.h>
#include <shlobj.h>
#include <ctype.h>

HWND g_hwndMain;
HINSTANCE g_hInst;
int g_testmode = 0;
int g_selftestEnv = 0;

DWORD selftest_env(const wchar_t *name, wchar_t *buf, DWORD n)
{
    if (!g_selftestEnv) { if (buf && n) buf[0] = 0; return 0; }
    return GetEnvironmentVariableW(name, buf, n);
}

typedef struct ArcFrame { Conn *conn; char path[1024], name[512]; } ArcFrame;

typedef struct Panel {
    int id;
    HWND hList, hPath, hInfo, hDrive;
    Conn *conn;
    char path[1024];
    RList files;
    unsigned char *marks;
    int *icons;
    int hasParent;
    int sortCol, sortDesc;
    char localPath[1024];
    int vis[8], nvis;          /* kolonne-indeks -> logisk kolonne */
    int curItem, prevItem;     /* markørens række nu og før (til Shift+klik) */
    ArcFrame stk[4];           /* arkiver: hvor vi kom fra */
    int depth;                 /* antal arkiver, panelet er inde i */
} Panel;

typedef struct Watch {
    Conn *conn;
    char remote[1024];
    wchar_t local[MAX_PATH];
    FILETIME ft;
    int pending;
} Watch;

static Panel P[2];
static int g_active = 0;
static HWND g_hStatus, g_hFbar[8], g_hProg;
static HFONT g_font, g_listFont;
static HIMAGELIST g_il;
static int g_dirIcon = 0;
static Job *g_job;
static Job *g_queue[64];
static int g_nq;
static UINT g_dpi = 96;
static DWORD g_progShowAt;
static Watch g_watch[64];
static int g_nwatch;
static wchar_t g_status[512];
static DWORD g_lastActivity;
static WNDPROC g_oldEditProc;
static wchar_t *g_tmpdirs[256];
static int g_ntmp;
static DWORD g_lastInput;
static HWND g_hTab[2], g_hQV[2], g_hQI[2];   /* faneblade, hurtigvisning (tekst / billede) */
static int g_qvImg[2];                  /* hurtigvisningen viser lige nu et billede */        /* faneblade og hurtigvisning (ekstra funktioner) */
static int g_qvOn;
static int g_connTarget = -1;          /* do_connect: dette panel i stedet for det sædvanlige */
static char g_favPend[1024];        /* favorit: mappe, der skal åbnes, når forbindelsen er oprettet */
static char g_favFocus[512];        /* ikonlinjen: fil, der skal markeres i den mappe */
static HFONT g_qvFont;
#define TIMER_QV       5
#define TIMER_NOTIFY   0x5F7

#define S(x) MulDiv((x), (int)g_dpi, 96)
#define TIMER_PROGRESS 1
#define TIMER_WATCH    2
#define TIMER_KEEP     3
#define TIMER_CLIP     4
static DWORD g_clipSeq;

static void panel_load(Panel *p, const char *path, const char *focus);
static void tab_label_update(Panel *p);
static void qv_retarget(void);
static void qv_schedule(void);
static void job_feedback(Job *j, int cancelled);
static void qv_peek_done(Job *j);
static void qv_update(void);
static void tabs_apply(void);
static void qv_toggle(void);
static void search_open(void);
static void dirsize_start(Panel *p, int idx);
static void dirsize_done(Job *j, int cancelled);
static void tabs_rebuild(int side);
static void qv_mode(int side, int img);
static void search_done(Job *j, int cancelled);
static void list_zoom(int delta);
static void tabs_save(void);
static void panel_reload(Panel *p, const char *focus);
static void dnd_begin(Panel *p, int item);
static void update_status(void);
static void menu_states(void);
static void menu_prepare(HMENU m);
static void ui_relang(void);
static void cmd_portable(void);
static void save_columns(Panel *p);
static void layout(void);
static void toolbar_show(void);
static void do_command(int id);
static void split_set(int pm);
static void panel_drivebtn(struct Panel *p);
static void submit(Job *j);

static const wchar_t *const FBAR[8] = {L"F3 Vis", L"F4 Rediger", L"F5 Kopiér", L"F6 Flyt", L"F7 Ny mappe", L"F8 Slet",
                                       L"F9 Egenskaber", L"Alt+F4 Afslut"};

/* ================= Hjælpere ================= */
static wchar_t g_sbtext[2][700];
static void sb_text(int part, const wchar_t *t)
{
    tr_into(t[0] ? t : L" ", g_sbtext[part], 700);   /* aldrig tom: så tegnes delen altid i temaets farver */
    if (TH_OWN()) SendMessageW(g_hStatus, SB_SETTEXTW, part | SBT_OWNERDRAW, (LPARAM)g_sbtext[part]);
    else SendMessageW(g_hStatus, SB_SETTEXTW, part, (LPARAM)g_sbtext[part]);
}

static void set_status(const wchar_t *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(g_status, 511, fmt, ap);
    va_end(ap);
    g_status[511] = 0;
    update_status();
}

static int busy_check(void)
{
    if (g_job) {
        MessageBeep(MB_ICONWARNING);
        set_status(L"Vent – en handling er i gang (Esc afbryder)");
        return 1;
    }
    return 0;
}

static Panel *AP(void) { return &P[g_active]; }
static Panel *OP(void) { return &P[1 - g_active]; }

static char psep(Panel *p) { return p->conn->ops->sep; }

static void panel_label(Panel *p, wchar_t *out, int cap)
{
    if (p->conn->isarchive) {
        wchar_t t[1200], *pw = u2w(p->path);
        arc_title(p->conn, t, 1200);
        _snwprintf(out, cap, L"%s › %s", t, pw);
        out[cap - 1] = 0;
        free(pw);
        return;
    }
    if (p->conn->islocal) {
        if (!p->path[0]) wcpy(out, TR(L"Denne pc (drev)"), cap);
        else u2wb(p->path, out, cap);
        return;
    }
    wchar_t *pw = u2w(p->path);
    const Site *s = &p->conn->site;
    if (s->port && s->port != g_protoPorts[s->proto])
        _snwprintf(out, cap, L"%s://%s%s%s:%d%s", g_protoSchemes[s->proto], s->user, s->user[0] ? L"@" : L"", s->host, s->port, pw);
    else
        _snwprintf(out, cap, L"%s://%s%s%s%s", g_protoSchemes[s->proto], s->user, s->user[0] ? L"@" : L"", s->host, pw);
    out[cap - 1] = 0;
    free(pw);
}

static void update_title(void)
{
    if (scrlock_active()) return;            /* titlen kan afsløre servernavnet */
    wchar_t t[512];
    Conn *b0 = P[0].depth ? P[0].stk[0].conn : P[0].conn, *b1 = P[1].depth ? P[1].stk[0].conn : P[1].conn;
    Conn *c = !b1->islocal ? b1 : !b0->islocal ? b0 : NULL;
    if (c) _snwprintf(t, 512, L"%s – %s – OneSFTP %s", c->site.name, c->site.host, APP_VER);
    else _snwprintf(t, 512, L"OneSFTP %s", APP_VER);
    SetWindowTextW(g_hwndMain, t);
}

/* ================= Ikoner og sortering ================= */
typedef struct IconCache { wchar_t ext[24]; int idx; } IconCache;
static IconCache g_ic[256];
static int g_nic;

static int icon_for(Panel *p, const RFile *f)
{
    SHFILEINFOW sfi;
    if (p->conn->islocal && !p->path[0]) {      /* drev */
        wchar_t d[8];
        _snwprintf(d, 8, L"%c:\\", f->name[0]);
        if (SHGetFileInfoW(d, 0, &sfi, sizeof sfi, SHGFI_SYSICONINDEX | SHGFI_SMALLICON)) return sfi.iIcon;
        return g_dirIcon;
    }
    if (f->isdir) return g_dirIcon;
    const char *dot = strrchr(f->name, '.');
    wchar_t ext[24] = L".";
    if (dot && strlen(dot) < 20) u2wb(dot, ext, 24);
    for (int i = 0; i < g_nic; i++) if (!_wcsicmp(g_ic[i].ext, ext)) return g_ic[i].idx;
    wchar_t fake[40];
    _snwprintf(fake, 40, L"fil%s", ext);
    int idx = 0;
    if (SHGetFileInfoW(fake, FILE_ATTRIBUTE_NORMAL, &sfi, sizeof sfi, SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES))
        idx = sfi.iIcon;
    if (g_nic < 256 && _wcsicmp(ext, L".exe") && _wcsicmp(ext, L".ico") && _wcsicmp(ext, L".lnk")) {
        wcpy(g_ic[g_nic].ext, ext, 24);
        g_ic[g_nic++].idx = idx;
    }
    return idx;
}

static Panel *g_sp;
static const char *ext_of(const char *n)
{
    const char *d = strrchr(n, '.');
    return (d && d != n) ? d + 1 : "";
}

static int cmp_files(const void *a, const void *b)
{
    const RFile *x = a, *y = b;
    if (x->isdir != y->isdir) return x->isdir ? -1 : 1;
    int r = 0;
    switch (g_sp->sortCol) {
    case 1: if (!x->isdir) r = _stricmp(ext_of(x->name), ext_of(y->name)); break;
    case 2: r = x->mtime < y->mtime ? -1 : x->mtime > y->mtime ? 1 : 0; break;
    case 3: if (!x->isdir) r = x->size < y->size ? -1 : x->size > y->size ? 1 : 0; break;
    case 4: r = (int)(x->perm & 07777) - (int)(y->perm & 07777); break;
    case 5: r = (int)x->attr - (int)y->attr; break;
    case 6: r = _stricmp(x->owner, y->owner); break;
    case 7: r = _stricmp(x->group, y->group); break;
    }
    if (!r) r = _stricmp(x->name, y->name);
    if (!r) r = strcmp(x->name, y->name);
    return g_sp->sortDesc ? -r : r;
}

/* ================= Panel ================= */
static int panel_cursor(Panel *p)
{
    return ListView_GetNextItem(p->hList, -1, LVNI_FOCUSED);
}

static RFile *panel_file(Panel *p, int row)
{
    int i = row - p->hasParent;
    if (row < 0 || i < 0 || i >= p->files.n) return NULL;
    return &p->files.v[i];
}

static int panel_rows(Panel *p) { return p->files.n + p->hasParent; }

static void panel_info(Panel *p)
{
    int nf = 0, nd = 0, mf = 0, md = 0;
    u64 sz = 0, msz = 0;
    for (int i = 0; i < p->files.n; i++) {
        RFile *f = &p->files.v[i];
        if (f->isdir) {
            nd++;
            if (p->marks[i]) md++;
            if (f->sizecalc) { sz += f->size; if (p->marks[i]) msz += f->size; }   /* beregnet mappestørrelse */
        } else { nf++; sz += f->size; if (p->marks[i]) { mf++; msz += f->size; } }
    }
    wchar_t a[40], b[40], t[300];
    fmt_size_short(msz, a, 40);
    fmt_size_short(sz, b, 40);
    if (p->conn->islocal && !p->path[0]) _snwprintf(t, 300, L"  %d drev", p->files.n);
    else _snwprintf(t, 300, L"  Markeret: %d af %d filer (%s af %s), %d af %d mapper", mf, nf, a, b, md, nd);
    SetWindowTextW(p->hInfo, t);
}

static void panel_pathbar(Panel *p)
{
    wchar_t t[1200];
    panel_label(p, t, 1200);
    SetWindowTextW(p->hPath, t);
    panel_drivebtn(p);
}

static void panel_focus_name(Panel *p, const char *focus)
{
    int row = 0;
    if (focus && focus[0]) {
        for (int i = 0; i < p->files.n; i++)
            if (!strcmp(p->files.v[i].name, focus)) { row = i + p->hasParent; break; }
        if (!row)
            for (int i = 0; i < p->files.n; i++)
                if (!_stricmp(p->files.v[i].name, focus)) { row = i + p->hasParent; break; }
    }
    if (row >= panel_rows(p)) row = panel_rows(p) - 1;
    if (row < 0) return;
    ListView_SetItemState(p->hList, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetItemState(p->hList, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(p->hList, row, FALSE);
}

static void panel_resort(Panel *p)
{
    int row = panel_cursor(p);
    RFile *cf = panel_file(p, row);
    char *keep = cf ? xstrdup(cf->name) : NULL;
    /* marks følger filerne: brug hidden-feltet midlertidigt som bærer */
    for (int i = 0; i < p->files.n; i++) p->files.v[i].hasperm = (unsigned char)((p->files.v[i].hasperm & 1) | (p->marks && p->marks[i] ? 2 : 0));
    g_sp = p;
    qsort(p->files.v, p->files.n, sizeof(RFile), cmp_files);
    for (int i = 0; i < p->files.n; i++) {
        if (p->marks) p->marks[i] = (p->files.v[i].hasperm & 2) ? 1 : 0;
        p->files.v[i].hasperm &= 1;
        p->icons[i] = icon_for(p, &p->files.v[i]);
    }
    InvalidateRect(p->hList, NULL, FALSE);
    if (keep) { panel_focus_name(p, keep); free(keep); }
}

/* Overtager listen (l nulstilles) */
static void panel_set_list(Panel *p, const char *path, RList *l, const char *focus)
{
    rlist_free(&p->files);
    free(p->marks);
    free(p->icons);
    p->files = *l;
    memset(l, 0, sizeof *l);
    if (!g_set.showHidden) {
        int o = 0;
        for (int i = 0; i < p->files.n; i++) {
            if (p->files.v[i].hidden) free(p->files.v[i].name);
            else p->files.v[o++] = p->files.v[i];
        }
        p->files.n = o;
    }
    scpy(p->path, path, sizeof p->path);
    p->marks = calloc(p->files.n + 1, 1);
    p->icons = calloc(p->files.n + 1, sizeof(int));
    if (p->conn->islocal) p->hasParent = p->path[0] != 0;
    else p->hasParent = p->depth > 0 || strcmp(p->path, "/") != 0;   /* i arkivets rod: ".." går ud af arkivet */
    g_sp = p;
    qsort(p->files.v, p->files.n, sizeof(RFile), cmp_files);
    for (int i = 0; i < p->files.n; i++) p->icons[i] = icon_for(p, &p->files.v[i]);
    ListView_SetItemCountEx(p->hList, panel_rows(p), 0);
    InvalidateRect(p->hList, NULL, TRUE);
    panel_focus_name(p, focus);
    panel_pathbar(p);
    panel_info(p);
    if (p->conn->islocal && p->path[0]) {
        wchar_t *w = u2w(p->path);
        wcpy(g_set.lastLocal[p->id], w, MAX_PATH);
        free(w);
    }
    update_title();
    update_status();
    tab_label_update(p);
    if (p == AP()) qv_schedule();
}

static void panel_load(Panel *p, const char *path, const char *focus)
{
    if (p->conn->islocal) {
        RList l = {0};
        HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
        if (g_localOps.list(&g_localConn, path, &l)) {
            SetCursor(old);
            msg_error(g_hwndMain, L"Mappen kan ikke åbnes", g_localConn.err);
            rlist_free(&l);
            return;
        }
        SetCursor(old);
        applogx(LC_NAV, LOG_INFO, "%s panel: %s (%d element%s)", p->id ? "Højre" : "Venstre", path[0] ? path : "drevlisten", l.n,
                l.n == 1 ? "" : "er");
        panel_set_list(p, path, &l, focus);
        return;
    }
    Job *j = job_new(J_LIST);
    j->src = p->conn;
    j->panel = p->id;
    scpy(j->arg, path, sizeof j->arg);
    scpy(j->focus, focus ? focus : "", sizeof j->focus);
    submit(j);
}

static void panel_reload(Panel *p, const char *focus)
{
    char keep[512] = "";
    if (focus) scpy(keep, focus, sizeof keep);
    else {
        RFile *f = panel_file(p, panel_cursor(p));
        if (f) scpy(keep, f->name, sizeof keep);
    }
    char path[1024];
    scpy(path, p->path, sizeof path);
    panel_load(p, path, keep);
}

static void panel_open_dir(Panel *p, const char *name)
{
    char np[2048];
    path_join(np, sizeof np, p->path, name, psep(p));
    panel_load(p, np, NULL);
}

static void arc_leave(Panel *p, int all);

static void panel_parent(Panel *p)
{
    if (!p->hasParent) return;
    if (p->conn->isarchive && !strcmp(p->path, "/")) { arc_leave(p, 0); return; }
    char np[1024], last[512];
    scpy(np, p->path, sizeof np);
    path_parent(np, psep(p), last, sizeof last);
    panel_load(p, np, last);
}

static void set_active(int i)
{
    if (g_active == i) return;
    g_active = i;
    qv_retarget();
    InvalidateRect(P[0].hPath, NULL, TRUE);
    InvalidateRect(P[1].hPath, NULL, TRUE);
    update_status();
}

/* Markerede elementer – eller elementet under markøren */
static int get_sel(Panel *p, RFile **out)
{
    int n = 0;
    for (int i = 0; i < p->files.n; i++) if (p->marks[i]) n++;
    if (n) {
        *out = calloc(n, sizeof(RFile));
        int k = 0;
        for (int i = 0; i < p->files.n; i++)
            if (p->marks[i]) { (*out)[k] = p->files.v[i]; (*out)[k].name = xstrdup(p->files.v[i].name); k++; }
        return n;
    }
    RFile *f = panel_file(p, panel_cursor(p));
    if (!f || (p->conn->islocal && !p->path[0])) { *out = NULL; return 0; }
    *out = calloc(1, sizeof(RFile));
    **out = *f;
    (*out)->name = xstrdup(f->name);
    return 1;
}

static void free_sel(RFile *v, int n)
{
    for (int i = 0; i < n; i++) free(v[i].name);
    free(v);
}

static void sel_desc(RFile *v, int n, wchar_t *out, int cap)
{
    if (n == 1) {
        wchar_t *w = u2w(v[0].name);
        _snwprintf(out, cap, L"\"%s\"", w);
        free(w);
    } else {
        int d = 0;
        for (int i = 0; i < n; i++) d += v[i].isdir;
        _snwprintf(out, cap, TR(L"%d filer og %d mapper"), n - d, d);
    }
    out[cap - 1] = 0;
}

/* ================= Job-kø og fremdrift ================= */
static const wchar_t *job_name_da(Job *j)
{
    switch (j->type) {
    case J_CONNECT: return L"Forbinder";
    case J_LIST: return L"Henter mappeliste";
    case J_COPY:
        if (j->move) return L"Flytter";
        if (j->src && j->src->isarchive && j->dst && !j->dst->isarchive) return L"Udpakker";
        if (j->dst && j->dst->isarchive) return L"Pakker";
        if (j->src && j->dst && j->src->islocal && !j->dst->islocal) return L"Uploader";
        if (j->src && j->dst && !j->src->islocal && j->dst->islocal) return L"Downloader";
        return L"Kopierer";
    case J_DELETE: return L"Sletter";
    case J_ARCOPEN: return L"Åbner arkiv";
    case J_ARCNEW: return L"Pakker i nyt arkiv";
    case J_MKDIR: return L"Opretter mappe";
    case J_RENAME: return L"Omdøber";
    case J_CHMOD: return L"Ændrer rettigheder";
    case J_EDITGET: return L"Henter fil";
    case J_EDITPUT: return L"Uploader ændringer";
    case J_EXEC: return L"Kører kommando";
    case J_SYNCSCAN: return L"Sammenligner mapper";
    case J_SYNCRUN: return L"Synkroniserer";
    case J_NEWFILE: return L"Opretter fil";
    default: return L"Arbejder";
    }
}
static const wchar_t *job_name(Job *j) { return TR(job_name_da(j)); }   /* kun til skærmen */

static void start_job(Job *j)
{
    g_job = j;
    DWORD delay = 700;
    if (j->type == J_COPY || j->type == J_DELETE || j->type == J_SYNCRUN || j->type == J_CHMOD) delay = 150;
    if (j->type == J_DELETE && j->src && j->src->islocal) delay = 800;   /* lokal sletning: intet vindue, der blinker */
    if (j->type == J_CONNECT) delay = 300;
    if (j->silent || j->type == J_EDITPUT || j->type == J_KEEPALIVE) delay = 0xFFFFFFFF;
    g_progShowAt = delay == 0xFFFFFFFF ? 0 : GetTickCount() + delay;
    wchar_t op[600];
    if (j->type == J_CONNECT) _snwprintf(op, 600, L"Forbinder til %s ...", j->src->site.host);
    else if (j->type == J_COPY || j->type == J_SYNCRUN) {
        wchar_t t[1200];
        panel_label(&P[j->other], t, 1200);
        if (j->type == J_COPY && j->dstdir[0] && j->dst && j->dst->islocal) u2wb(j->dstdir, t, 1200);   /* den faktiske målmappe */
        else if (j->type == J_COPY && j->src == j->dst) panel_label(&P[j->panel], t, 1200);
        _snwprintf(op, 600, L"%s til: %s", job_name(j), t);
    } else _snwprintf(op, 600, L"%s ...", job_name(j));
    op[599] = 0;
    SetDlgItemTextW(g_hProg, IDC_G_OP, op);
    SetDlgItemTextW(g_hProg, IDC_G_FILE, L"");
    SetDlgItemTextW(g_hProg, IDC_G_STAT, L"");
    SetDlgItemTextW(g_hProg, IDCANCEL, L"Annullér (Esc)");
    EnableWindow(GetDlgItem(g_hProg, IDCANCEL), TRUE);
    SendDlgItemMessageW(g_hProg, IDC_G_BAR1, PBM_SETPOS, 0, 0);
    SendDlgItemMessageW(g_hProg, IDC_G_BAR2, PBM_SETPOS, 0, 0);
    SetWindowTextW(g_hProg, job_name(j));
    job_start(j);
    update_status();
}

static void submit(Job *j)
{
    g_lastActivity = GetTickCount();
    if (g_job) {
        if (g_nq < 64) g_queue[g_nq++] = j;
        else job_free(j);
        return;
    }
    start_job(j);
}

static int g_progAsking;      /* fremskridtsvinduet er midlertidigt skjult, mens et spørgsmål vises i dets sted */

static void prog_hide(void)
{
    if (IsWindowVisible(g_hProg)) {
        EnableWindow(g_hwndMain, TRUE);
        ShowWindow(g_hProg, SW_HIDE);
        SetForegroundWindow(g_hwndMain);
        SetFocus(AP()->hList);
    }
}

/* ---- skærmlåsen (lockscr.c) ---- */
/* tid uden aktivitet i OneSFTP. Er et af OneSFTP's vinduer i forgrunden (fx en dialog med sin egen
   beskedløkke), tæller Windows' egen sidste input med. */
static DWORD lock_idle_ms(void)
{
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) {
        LASTINPUTINFO li = {sizeof li};
        if (GetLastInputInfo(&li) && (int)(li.dwTime - g_lastInput) > 0) g_lastInput = li.dwTime;
    }
    return GetTickCount() - g_lastInput;
}

static void update_title(void);
static BOOL CALLBACK find_modal(HWND w, LPARAM l)
{
    wchar_t c[16];
    HWND lw = log_window_hwnd();
    if (w != g_hProg && w != lw && IsWindowVisible(w) && GetWindow(w, GW_OWNER) == g_hwndMain && GetClassNameW(w, c, 16) &&
        !wcscmp(c, L"#32770")) {
        *(int *)l = 1;
        return FALSE;
    }
    return TRUE;
}

static void lock_after_unlock(int wasEnabled)
{
    if (g_hProg && IsWindowVisible(g_hProg) && !g_job) ShowWindow(g_hProg, SW_HIDE);   /* overførslen blev færdig imens */
    int modal = 0;
    if (!wasEnabled) EnumThreadWindows(GetCurrentThreadId(), find_modal, (LPARAM)&modal);
    int dis = (g_job && g_hProg && IsWindowVisible(g_hProg)) || modal;
    EnableWindow(g_hwndMain, !dis);
    update_title();
    layout();
    if (!dis) SetFocus(AP()->hList);
    else if (g_job && g_hProg) SetForegroundWindow(g_hProg);
    g_lastInput = GetTickCount();
}

static void lock_progress(int *pct, wchar_t *txt, int cap)
{
    Job *j = g_job;
    *pct = -1;
    txt[0] = 0;
    if (!j) return;
    u64 bd = j->bytesdone, bt = j->bytestotal;
    if (bd > bt) bt = bd;
    *pct = bt ? (int)(bd * 100 / bt) : 0;
    if (j->type == J_DELETE) _snwprintf(txt, cap, TR(L"%ld slettet"), j->filesdone);
    else _snwprintf(txt, cap, TR(L"fil %ld af %ld"), j->filesdone + 1 > j->filestotal ? j->filestotal : j->filesdone + 1, j->filestotal);
    txt[cap - 1] = 0;
}

static void prog_update(void)
{
    Job *j = g_job;
    if (!j) return;
    if (scrlock_active()) return;            /* låst: låseskærmen viser selv fremskridtet (uden filnavne) */
    DWORD now = GetTickCount();
    if (g_progShowAt && now >= g_progShowAt && !IsWindowVisible(g_hProg) && !g_progAsking) {
        RECT r, m;
        GetWindowRect(g_hProg, &r);
        GetWindowRect(g_hwndMain, &m);
        SetWindowPos(g_hProg, HWND_TOP, m.left + ((m.right - m.left) - (r.right - r.left)) / 2,
                     m.top + ((m.bottom - m.top) - (r.bottom - r.top)) / 3, 0, 0, SWP_NOSIZE);
        EnableWindow(g_hwndMain, FALSE);
        ShowWindow(g_hProg, SW_SHOW);
    }
    wchar_t cur[512];
    EnterCriticalSection(&j->cs);
    wcpy(cur, j->curfile, 512);
    LeaveCriticalSection(&j->cs);
    u64 bd = j->bytesdone, bt = j->bytestotal, fb = j->filebytes, ft = j->filetotal;
    if (bd > bt) bt = bd;
    double el = (now - j->started) / 1000.0;
    double spd = el > 0.3 ? bd / el : 0;
    wchar_t a[40], b[40], sp[40], st[400];
    fmt_size_short(bd, a, 40);
    fmt_size_short(bt, b, 40);
    fmt_size_short((u64)spd, sp, 40);
    int p1 = ft ? (int)(fb * 1000 / ft) : 0, p2 = bt ? (int)(bd * 1000 / bt) : 0;
    if (j->type == J_COPY || j->type == J_SYNCRUN || j->type == J_EDITGET || j->type == J_EDITPUT) {
        wchar_t eta[64] = L"";
        if (spd > 1 && bt > bd) {
            int s = (int)((bt - bd) / spd);
            _snwprintf(eta, 64, L" – ca. %d:%02d tilbage", s / 60, s % 60);
        }
        _snwprintf(st, 400, L"%s af %s – %s/s – fil %ld af %ld%s", a, b, sp, j->filesdone + 1 > j->filestotal ? j->filestotal : j->filesdone + 1,
                   j->filestotal, eta);
    } else if (j->type == J_DELETE) _snwprintf(st, 400, L"%ld slettet", j->filesdone);
    else _snwprintf(st, 400, L"%.0f sek.", el);
    if (IsWindowVisible(g_hProg)) {
        SetDlgItemTextW(g_hProg, IDC_G_FILE, cur);
        SetDlgItemTextW(g_hProg, IDC_G_STAT, st);
        SendDlgItemMessageW(g_hProg, IDC_G_BAR1, PBM_SETRANGE32, 0, 1000);
        SendDlgItemMessageW(g_hProg, IDC_G_BAR2, PBM_SETRANGE32, 0, 1000);
        SendDlgItemMessageW(g_hProg, IDC_G_BAR1, PBM_SETPOS, p1, 0);
        SendDlgItemMessageW(g_hProg, IDC_G_BAR2, PBM_SETPOS, p2, 0);
    }
    wchar_t s2[600];
    if (j->type == J_COPY || j->type == J_SYNCRUN || j->type == J_EDITPUT || j->type == J_EDITGET)
        _snwprintf(s2, 600, L"%s %d%%  %s", job_name(j), p2 / 10, st);
    else _snwprintf(s2, 600, L"%s ...", job_name(j));
    sb_text(1, s2);
}

/* Spørgsmål (filen findes allerede / fejl) vises INDE i fremskridtsvinduet – ét samlet vindue */
static int g_pqOn, g_pqAns, g_pqCancel, g_pqVal[7];

static INT_PTR CALLBACK prog_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    (void)l;
    if (g_pqOn && m == WM_COMMAND && HIWORD(w) == BN_CLICKED) {
        int id = LOWORD(w);
        if (id >= IDC_G_B0 && id < IDC_G_B0 + 7) { g_pqAns = g_pqVal[id - IDC_G_B0]; return TRUE; }
        if (id == IDCANCEL) { g_pqAns = g_pqCancel; return TRUE; }          /* Esc / luk-kryds */
    }
    if (m == WM_COMMAND && LOWORD(w) == IDCANCEL) {
        InterlockedExchange(&g_cancel, 1);
        SetDlgItemTextW(h, IDCANCEL, L"Afbryder ...");
        EnableWindow(GetDlgItem(h, IDCANCEL), FALSE);
        return TRUE;
    }
    if (m == WM_INITDIALOG) return TRUE;
    return FALSE;
}

static void prog_center(void)
{
    RECT r, mr;
    GetWindowRect(g_hProg, &r);
    GetWindowRect(g_hwndMain, &mr);
    SetWindowPos(g_hProg, HWND_TOP, mr.left + ((mr.right - mr.left) - (r.right - r.left)) / 2,
                 mr.top + ((mr.bottom - mr.top) - (r.bottom - r.top)) / 3, 0, 0, SWP_NOSIZE);
}

static int prog_ask(int kind, const wchar_t *text)
{
    static const struct { int val; const wchar_t *t; } OW[7] = {
        {OW_YES, L"&Overskriv"}, {OW_ALL, L"Overskriv &alle"}, {OW_NEWER, L"Kun &nyere (alle)"}, {OW_RESUME, L"&Genoptag"},
        {OW_NO, L"&Spring over"}, {OW_NONE, L"Spring a&lle over"}, {OW_CANCEL, L"Annullér"}};
    static const struct { int val; const wchar_t *t; } ER[4] = {
        {ER_RETRY, L"&Prøv igen"}, {ER_SKIP, L"&Spring over"}, {ER_SKIPALL, L"Spring &alle fejl over"}, {ER_CANCEL, L"Annullér"}};
    HWND d = g_hProg;
    int n = kind == ASK_OVERWRITE ? 7 : 4;
    for (int i = 0; i < 7; i++) {
        HWND b = GetDlgItem(d, IDC_G_B0 + i);
        if (i < n) {
            g_pqVal[i] = kind == ASK_OVERWRITE ? OW[i].val : ER[i].val;
            SetWindowTextW(b, kind == ASK_OVERWRITE ? OW[i].t : ER[i].t);
        }
        ShowWindow(b, i < n ? SW_SHOW : SW_HIDE);
    }
    g_pqCancel = kind == ASK_OVERWRITE ? OW_CANCEL : ER_CANCEL;
    /* overskrift = første linje, resten under (oversat som helhed først, så sammensatte tekster genkendes) */
    wchar_t *tr = tr_text(text), *buf = _wcsdup(tr ? tr : text);
    free(tr);
    const wchar_t *head = buf, *body = L"";
    wchar_t *nl = wcschr(buf, L'\n');
    if (nl) {
        *nl = 0;
        body = nl + 1;
        while (*body == L'\n') body++;
        size_t hl = wcslen(buf);
        if (hl && buf[hl - 1] == L':') buf[hl - 1] = 0;
    } else { head = kind == ASK_ERROR ? TR(L"Der opstod en fejl") : TR(L"Filen findes allerede"); body = buf; }
    lang_set_raw_text(GetDlgItem(d, IDC_G_ASKH), head);
    lang_set_raw_text(GetDlgItem(d, IDC_G_ASKT), body);
    static HFONT bold;
    if (!bold) {
        LOGFONTW lf;
        HFONT f = (HFONT)SendMessageW(d, WM_GETFONT, 0, 0);
        if (f && GetObjectW(f, sizeof lf, &lf)) { lf.lfWeight = FW_BOLD; bold = CreateFontIndirectW(&lf); }
    }
    if (bold) SendDlgItemMessageW(d, IDC_G_ASKH, WM_SETFONT, (WPARAM)bold, TRUE);
    ShowWindow(GetDlgItem(d, IDCANCEL), SW_HIDE);
    ShowWindow(GetDlgItem(d, IDC_G_ASKH), SW_SHOW);
    ShowWindow(GetDlgItem(d, IDC_G_ASKT), SW_SHOW);
    /* gør vinduet højere (dialogenheder 102 -> 186; med én knaprække 167) */
    RECT r0, ru = {0, 0, 0, kind == ASK_OVERWRITE ? 186 - 102 : 167 - 102};
    GetWindowRect(d, &r0);
    MapDialogRect(d, &ru);
    SetWindowPos(d, NULL, 0, 0, r0.right - r0.left, r0.bottom - r0.top + ru.bottom, SWP_NOMOVE | SWP_NOZORDER);
    if (!IsWindowVisible(d)) {               /* spørgsmålet kom før fremskridtsvinduet: vis det nu */
        prog_center();
        EnableWindow(g_hwndMain, FALSE);
        ShowWindow(d, SW_SHOW);
    }
    SetForegroundWindow(d);
    SendMessageW(d, DM_SETDEFID, IDC_G_B0, 0);
    SetFocus(GetDlgItem(d, IDC_G_B0));
    MessageBeep(MB_ICONQUESTION);
    g_pqAns = -1;
    g_pqOn = 1;
    MSG msg;
    while (g_pqAns < 0) {
        int gm = GetMessageW(&msg, NULL, 0, 0);
        if (gm <= 0) { if (gm == 0) PostQuitMessage((int)msg.wParam); g_pqAns = g_pqCancel; break; }
        if (IsDialogMessageW(d, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_pqOn = 0;
    int ans = g_pqAns;
    for (int i = 0; i < 7; i++) ShowWindow(GetDlgItem(d, IDC_G_B0 + i), SW_HIDE);
    ShowWindow(GetDlgItem(d, IDC_G_ASKH), SW_HIDE);
    ShowWindow(GetDlgItem(d, IDC_G_ASKT), SW_HIDE);
    ShowWindow(GetDlgItem(d, IDCANCEL), SW_SHOW);
    SendMessageW(d, DM_SETDEFID, IDCANCEL, 0);
    SetWindowPos(d, NULL, 0, 0, r0.right - r0.left, r0.bottom - r0.top, SWP_NOMOVE | SWP_NOZORDER);
    free(buf);
    return ans;
}

static void update_status(void)
{
    if (!g_hStatus) return;
    Panel *p = AP();
    wchar_t t[700];
    if (g_status[0]) wcpy(t, g_status, 700);
    else if (p->conn->islocal) wcpy(t, L"Lokalt panel", 700);
    else if (p->conn->isarchive) {
        wchar_t *w = u2w(p->conn->info);
        _snwprintf(t, 700, L"%s%s", TR(L"Arkiv: "), w);
        free(w);
    } else {
        wchar_t *w = u2w(p->conn->info);
        _snwprintf(t, 700, L"%s%s  –  %s", p->conn->lost ? L"[afbrudt] " : L"", p->conn->site.host, w);
        free(w);
    }
    sb_text(0, t);
    if (!g_job) {
        wchar_t r[200] = L"";
        if (g_nwatch) _snwprintf(r, 200, L"Overvåger %d redigerede fil(er)", g_nwatch);
        sb_text(1, r);
    }
}

/* ================= Redigering med automatisk upload ================= */
static void temp_root(wchar_t *out, int cap)
{
    wchar_t t[MAX_PATH];
    GetTempPathW(MAX_PATH, t);       /* %TEMP% ligger i din egen profil – kun du har adgang */
    _snwprintf(out, cap, L"%sOneSFTP", t);
    out[cap - 1] = 0;
}

static void temp_dir_for(wchar_t *out, int cap)
{
    static int cnt = 0;
    wchar_t r[MAX_PATH];
    temp_root(r, MAX_PATH);
    CreateDirectoryW(r, NULL);
    _snwprintf(out, cap, L"%s\\%lu-%d", r, (unsigned long)GetCurrentProcessId(), ++cnt);
    CreateDirectoryW(out, NULL);
    if (g_ntmp < 256) g_tmpdirs[g_ntmp++] = _wcsdup(out);
}

static void rm_tree(const wchar_t *dir)
{
    size_t l = wcslen(dir);
    wchar_t *from = calloc(l + 2, sizeof(wchar_t));
    wcscpy(from, dir);
    SHFILEOPSTRUCTW op;
    memset(&op, 0, sizeof op);
    op.wFunc = FO_DELETE;
    op.pFrom = from;
    op.fFlags = FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    SHFileOperationW(&op);
    free(from);
}

/* Ved start: fjern rester fra OneSFTP-processer, der ikke kører længere */
static void temp_cleanup_stale(void)
{
    wchar_t r[MAX_PATH], pat[MAX_PATH];
    temp_root(r, MAX_PATH);
    _snwprintf(pat, MAX_PATH, L"%s\\*", r);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
        DWORD pid = wcstoul(fd.cFileName, NULL, 10);
        HANDLE ph = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : NULL;
        if (ph) { CloseHandle(ph); continue; }
        wchar_t d[MAX_PATH];
        _snwprintf(d, MAX_PATH, L"%s\\%s", r, fd.cFileName);
        rm_tree(d);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static void temp_cleanup_all(void)
{
    for (int i = 0; i < g_ntmp; i++) { rm_tree(g_tmpdirs[i]); free(g_tmpdirs[i]); }
    g_ntmp = 0;
}

static void launch_editor(const wchar_t *file)
{
    wchar_t q[MAX_PATH + 4];
    _snwprintf(q, MAX_PATH + 4, L"\"%s\"", file);
    HINSTANCE r = (HINSTANCE)32;
    if (g_set.editor[0]) r = ShellExecuteW(g_hwndMain, L"open", g_set.editor, q, NULL, SW_SHOWNORMAL);
    if ((INT_PTR)r <= 32) ShellExecuteW(g_hwndMain, L"open", L"notepad.exe", q, NULL, SW_SHOWNORMAL);
}

static void open_local_file(const char *path)
{
    wchar_t *w = u2w(path);
    INT_PTR r = (INT_PTR)ShellExecuteW(g_hwndMain, L"open", w, NULL, NULL, SW_SHOWNORMAL);
    if (r <= 32) {
        SHELLEXECUTEINFOW se;
        memset(&se, 0, sizeof se);
        se.cbSize = sizeof se;
        se.lpVerb = L"openas";
        se.lpFile = w;
        se.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&se);
    }
    free(w);
}

static void watch_add(Conn *c, const char *remote, const wchar_t *local)
{
    for (int i = 0; i < g_nwatch; i++)
        if (g_watch[i].conn == c && !strcmp(g_watch[i].remote, remote)) {   /* opdater */
            wcpy(g_watch[i].local, local, MAX_PATH);
            WIN32_FILE_ATTRIBUTE_DATA fa;
            if (GetFileAttributesExW(local, GetFileExInfoStandard, &fa)) g_watch[i].ft = fa.ftLastWriteTime;
            return;
        }
    if (g_nwatch >= 64) return;
    Watch *w = &g_watch[g_nwatch++];
    memset(w, 0, sizeof *w);
    w->conn = c;
    scpy(w->remote, remote, sizeof w->remote);
    wcpy(w->local, local, MAX_PATH);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (GetFileAttributesExW(local, GetFileExInfoStandard, &fa)) w->ft = fa.ftLastWriteTime;
    update_status();
}

static void watch_remove_conn(Conn *c)
{
    int o = 0;
    for (int i = 0; i < g_nwatch; i++) if (g_watch[i].conn != c) g_watch[o++] = g_watch[i];
    g_nwatch = o;
}

static void watch_tick(void)
{
    for (int i = 0; i < g_nwatch; i++) {
        Watch *w = &g_watch[i];
        if (w->pending || !w->conn->connected) continue;
        WIN32_FILE_ATTRIBUTE_DATA fa;
        if (!GetFileAttributesExW(w->local, GetFileExInfoStandard, &fa)) continue;
        if (CompareFileTime(&fa.ftLastWriteTime, &w->ft) == 0) continue;
        /* vent til editoren har sluppet filen */
        HANDLE h = CreateFileW(w->local, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        CloseHandle(h);
        w->ft = fa.ftLastWriteTime;
        w->pending = 1;
        Job *j = job_new(J_EDITPUT);
        j->src = w->conn;
        j->other = i;
        j->silent = 1;
        scpy(j->arg, w->remote, sizeof j->arg);
        w2ub(w->local, j->arg2, sizeof j->arg2);
        applog("Ændring opdaget – uploader %s", w->remote);
        g_lastInput = GetTickCount();
        submit(j);
    }
}

static int arc_big_check(Conn *c);
static void start_edit(Panel *p, RFile *f, int edit)
{
    if (edit && !arc_big_check(p->conn)) return;
    char full[2048];
    path_join(full, sizeof full, p->path, f->name, psep(p));
    if (p->conn->islocal) {
        if (edit || is_risky_ext(f->name)) {   /* F3 må aldrig KØRE et program */
            wchar_t *w = u2w(full);
            launch_editor(w);
            free(w);
            if (!edit) set_status(L"Programfil – vises i editoren i stedet for at blive kørt");
        } else open_local_file(full);
        return;
    }
    wchar_t dir[MAX_PATH], lf[MAX_PATH];
    temp_dir_for(dir, MAX_PATH);
    const char *safe = name_ok(f->name, 1) ? f->name : "fil.txt";
    wchar_t *wn = u2w(safe);
    _snwprintf(lf, MAX_PATH, L"%s\\%s", dir, wn);
    free(wn);
    Job *j = job_new(J_EDITGET);
    j->src = p->conn;
    j->panel = p->id;
    j->other = edit;
    j->nitems = 1;
    j->items = calloc(1, sizeof(RFile));
    j->items[0] = *f;
    j->items[0].name = xstrdup(f->name);
    scpy(j->arg, full, sizeof j->arg);
    w2ub(lf, j->arg2, sizeof j->arg2);
    wcpy(j->localfile, lf, MAX_PATH);
    submit(j);
}

/* ================= Arkiver som mapper (arkiv.c) ================= */
/* ind i arkivet under markøren (force: også uden kendt endelse, fx .docx, .jar, .apk) */
static void arc_enter(Panel *p, const RFile *f, int force)
{
    if (!f || f->isdir || (p->conn->islocal && !p->path[0])) return;
    if (!force && !arc_is_archive_name(f->name)) return;
    if (p->depth >= 3) { msg_info(g_hwndMain, L"Arkiv", L"Højst 3 arkiver inden i hinanden."); return; }
    if (busy_check()) return;
    Job *j = job_new(J_ARCOPEN);
    j->src = p->conn;
    j->panel = p->id;
    path_join(j->arg, sizeof j->arg, p->path, f->name, psep(p));
    scpy(j->srcdir, p->path, sizeof j->srcdir);
    j->nitems = 1;
    j->items = calloc(1, sizeof(RFile));
    j->items[0] = *f;
    j->items[0].name = xstrdup(f->name);
    scpy(j->focus, f->name, sizeof j->focus);
    submit(j);
}

static void arc_entered(Panel *p, Job *j)
{
    if (p->depth >= 4) { j->dst->ops->disconnect(j->dst); free(j->dst); return; }
    if (!p->depth && p->conn->islocal) scpy(p->localPath, p->path, sizeof p->localPath);
    p->stk[p->depth].conn = p->conn;
    scpy(p->stk[p->depth].path, p->path, sizeof p->stk[0].path);
    scpy(p->stk[p->depth].name, j->focus, sizeof p->stk[0].name);
    p->depth++;
    p->conn = j->dst;
    j->dst = NULL;
    panel_set_list(p, "/", &j->list, NULL);
    panel_drivebtn(p);
    set_status(L"%s", TR(L"Arkivet er åbnet – Backspace i roden går ud igen"));
}

/* ud af arkivet. all: 0 = ét niveau (og vis mappen), 1 = alle niveauer (og vis), 2 = alle, uden at vise noget */
static void arc_leave(Panel *p, int all)
{
    while (p->depth) {
        Conn *c = p->conn;
        if (arc_dirty(c)) {
            if (all == 2) applogx(LC_FILE, LOG_WARN, "Ugemte ændringer i et arkiv blev kasseret ved afbrydelse");
            else if (!confirm_no(g_hwndMain, L"Ugemte ændringer",
                                 TR(L"Ændringer i arkivet kunne ikke gemmes (se loggen).\n\nForlad arkivet og kassér ændringerne?\n"
                                    L"(Vælg Nej og tryk Ctrl+R for at prøve at gemme igen.)"))) return;
            arc_discard(c);
        }
        watch_remove_conn(c);
        if (c->priv) c->ops->disconnect(c);
        free(c);
        p->depth--;
        p->conn = p->stk[p->depth].conn;
        scpy(p->path, p->stk[p->depth].path, sizeof p->path);
        if (!all) break;
    }
    if (all == 2) return;
    rlist_free(&p->files);
    panel_load(p, p->path, p->stk[p->depth].name);
    panel_drivebtn(p);
    update_title();
}

/* ================= Forbind / afbryd ================= */
static void panel_disconnect(Panel *p);
/* til Site Manager: antal paneler med en åben fjernforbindelse (også inde i et arkiv på serveren) */
int ui_remote_count(void)
{
    int n = 0;
    for (int i = 0; i < 2; i++) {
        Conn *b = P[i].depth ? P[i].stk[0].conn : P[i].conn;
        if (!b->islocal) n++;
    }
    return n;
}

void ui_disconnect_all(void)
{
    if (busy_check()) return;
    for (int i = 0; i < 2; i++) {
        Conn *b = P[i].depth ? P[i].stk[0].conn : P[i].conn;
        if (!b->islocal) panel_disconnect(&P[i]);
    }
    update_title();
}

static void panel_disconnect(Panel *p)
{
    if (p->depth) {                       /* først ud af alle arkiver */
        arc_leave(p, 2);
        if (p->conn->islocal) { panel_load(p, p->path, p->stk[0].name); update_title(); return; }
    }
    if (p->conn->islocal) return;
    Conn *c = p->conn;
    watch_remove_conn(c);
    applogx(LC_CONN, LOG_INFO, "Forbindelsen til %ls (%ls) er afbrudt", c->site.host, g_protoSchemes[c->site.proto]);
    sound_play(3, 0);
    if (c->priv) c->ops->disconnect(c);
    free(c);
    p->conn = &g_localConn;
    char lp[1024];
    scpy(lp, p->localPath[0] ? p->localPath : "", sizeof lp);
    if (!lp[0]) g_localOps.home(&g_localConn, lp, sizeof lp);
    rlist_free(&p->files);
    panel_load(p, lp, NULL);
    if (!p->files.v && p->files.n == 0) {   /* hvis mappen ikke kunne åbnes */
        RList l = {0};
        g_localOps.list(&g_localConn, "", &l);
        panel_set_list(p, "", &l, NULL);
    }
    update_title();
}

static void do_connect(Site *s)
{
    int needpw;
    switch (s->proto) {
    case P_SFTP: case P_SCP: needpw = !s->useagent; break;
    case P_FTP: case P_FTPES: case P_FTPS: needpw = s->user[0] != 0; break;     /* tomt = anonym */
    case P_S3: case P_AZURE: needpw = 1; break;
    case P_TFTP: needpw = 0; break;
    default: needpw = s->user[0] != 0;                                        /* WebDAV, HTTP, SMB */
    }
    if (!s->pass[0] && needpw) {
        wchar_t prompt[400];
        _snwprintf(prompt, 400, L"%s for %s@%s:", s->keyfile[0] ? L"Adgangssætning til nøglen (tom hvis ingen)" :
                                               s->proto == P_S3 ? L"Secret Access Key" : s->proto == P_AZURE ? L"Kontonøgle" : L"Adgangskode",
                   s->user, s->host);
        if (!dlg_input(g_hwndMain, L"Log ind", prompt, s->pass, 256, IN_PASSWORD)) return;
    }
    int plainhttp = (s->proto == P_S3 || s->proto == P_AZURE) && !_wcsnicmp(s->host, L"http://", 7);
    if (g_set.blockPlain && (s->proto == P_FTP || s->proto == P_DAV || s->proto == P_HTTP || s->proto == P_TFTP || plainhttp)) {
        applogx(LC_SECURITY, LOG_WARN, "Ukrypteret forbindelse til %ls blokeret (%ls)", s->host, g_protoSchemes[s->proto]);
        msg_info(g_hwndMain, L"Ukrypteret forbindelse blokeret",
                 policy_locked(L"BlockPlain")
                     ? L"Din organisation har slået ukrypterede forbindelser fra (FTP uden TLS, http og TFTP).\n\nBrug SFTP, FTP med TLS eller https."
                     : L"Ukrypterede forbindelser (FTP uden TLS, http og TFTP) er slået fra under Indstillinger → Sikkerhed → Kryptering og servere.\n\n"
                       L"Brug SFTP, FTP med TLS eller https – eller slå blokeringen fra, hvis du er sikker.");
        SecureZeroMemory(s->pass, sizeof s->pass);
        return;
    }
    if (g_set.warnPlain && (s->proto == P_FTP || s->proto == P_DAV || s->proto == P_HTTP || plainhttp) && (s->user[0] || s->pass[0])) {
        wchar_t t[600];
        _snwprintf(t, 600, L"Forbindelsen til %s er UKRYPTERET (%s). Brugernavn, adgangskode og alle filer sendes i "
                           L"klartekst og kan læses af andre på netværket.\n\nVælg hellere SFTP eller FTP med TLS, hvis serveren "
                           L"understøtter det. Vil du forbinde alligevel?", s->host, s->proto == P_FTP ? L"FTP" : L"http");
        if (!confirm_no(g_hwndMain, L"Ukrypteret forbindelse", t)) { SecureZeroMemory(s->pass, sizeof s->pass); return; }
    }
    /* Indstillinger → Forbindelse: højre (standard), venstre eller det aktive panel.
       Er det valgte panel optaget af en anden forbindelse, bruges det andet panel. */
    int pref = g_set.connPanel == 1 ? 0 : g_set.connPanel == 2 ? g_active : 1;
    int target = pref;
    if (!P[pref].conn->islocal) target = P[1 - pref].conn->islocal ? 1 - pref : g_active;
    if (g_connTarget >= 0) { target = g_connTarget; g_connTarget = -1; }       /* et faneblad, der forbinder */
    Conn *c = calloc(1, sizeof *c);
    c->site = *s;
    SecureZeroMemory(s->pass, sizeof s->pass);
    pass_protect(&c->site);                 /* koden krypteres i hukommelsen mens forbindelsen er åben */
    c->ops = ops_for_proto(s->proto);
    Job *j = job_new(J_CONNECT);
    j->src = c;
    j->panel = target;
    submit(j);
}

static void relaunch_self(void)
{
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi;
    if (CreateProcessW(exe, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
}

static void lock_all(const wchar_t *why)
{
    for (int i = 0; i < 2; i++) if (!P[i].conn->islocal) panel_disconnect(&P[i]);
    vault_lock();
    applog("Låst: %ls", why);
    set_status(L"%s", why);
    if (vault_level() == VL_FULL && !scrlock_active()) {   /* hele programmet: vis låseskærmen */
        ShowWindow(g_hwndMain, SW_HIDE);
        int r = lock_screen(NULL);
        if (r == 1) {
            ShowWindow(g_hwndMain, SW_SHOW);
            SetForegroundWindow(g_hwndMain);
            g_lastInput = GetTickCount();
            return;
        }
        if (r == 2) relaunch_self();               /* nulstillet: start forfra */
        g_nwatch = 0;
        DestroyWindow(g_hwndMain);
    }
}

/* Windows låses eller går i dvale (Indstillinger → Sikkerhed). Under en overførsel venter vi,
   til den er færdig – ellers ville en stor upload blive afbrudt, bare fordi man går fra pc'en. */
static int g_lockPending;
static void win_lock_event(const wchar_t *why)
{
    if (!g_set.lockOnWinLock) return;
    if (g_set.winLockMode == 0) {                       /* skærmlås – overførsler fortsætter */
        if (scrlock_active() || scrlock_engage(why, 0) == 0) return;
        applog("Skærmlåsen kunne ikke bruges (ingen måde at låse op på) – afbryder i stedet");
    }
    if (P[0].conn->islocal && P[1].conn->islocal && !vault_unlocked()) return;   /* intet at låse */
    if (g_job) {
        g_lockPending = 1;
        applog("Windows blev låst – OneSFTP låses, når den igangværende overførsel er færdig");
        return;
    }
    lock_all(why);
}

static void cmd_connect(void)
{
    if (busy_check()) return;
    Site s;
    if (dlg_sites(g_hwndMain, &s)) do_connect(&s);
}

/* ================= Job færdigt ================= */
static void on_job_done(Job *j)
{
    g_job = NULL;
    prog_hide();
    if (j->type != J_LIST && j->type != J_KEEPALIVE) g_status[0] = 0;
    Panel *p = &P[j->panel], *o = &P[j->other & 1];
    int cancelled = CANCELLED();
    job_feedback(j, cancelled);
    switch (j->type) {
    case J_PEEK: qv_peek_done(j); break;
    case J_SEARCH: search_done(j, cancelled); break;
    case J_DIRSIZE: dirsize_done(j, cancelled); break;
    case J_CONNECT:
        if (j->result) {
            msg_error(g_hwndMain, L"Kunne ikke forbinde", j->err);
            if (j->src->priv) j->src->ops->disconnect(j->src);
            free(j->src);
            break;
        }
        if (p->conn->islocal) scpy(p->localPath, p->path, sizeof p->localPath);
        else panel_disconnect(p);
        if (p->conn->islocal) scpy(p->localPath, p->path, sizeof p->localPath);
        p->conn = j->src;
        panel_set_list(p, j->listpath, &j->list, NULL);
        if (j->src->site.ldir[0]) {
            Panel *other = &P[1 - j->panel];
            if (other->conn->islocal) {
                char ld[1024];
                w2ub(j->src->site.ldir, ld, sizeof ld);
                panel_load(other, ld, NULL);
            }
        }
        g_active = -1;
        set_active(j->panel);
        SetFocus(p->hList);
        if (g_favPend[0]) {                            /* favorit på en server: gå til mappen */
            if (strcmp(g_favPend, p->path) || g_favFocus[0]) panel_load(p, g_favPend, g_favFocus[0] ? g_favFocus : NULL);
            g_favPend[0] = 0;
            g_favFocus[0] = 0;
        }
        set_status(L"Forbundet til %s", j->src->site.host);
        break;
    case J_ARCOPEN:
        if (j->result) { if (!cancelled) msg_error(g_hwndMain, L"Arkivet kunne ikke åbnes", j->err); break; }
        if (p->conn == j->src) arc_entered(p, j);
        else if (j->dst) { j->dst->ops->disconnect(j->dst); free(j->dst); }
        break;
    case J_LIST:
        if (j->result) {
            if (!cancelled) msg_error(g_hwndMain, L"Mappen kunne ikke vises", j->err);
            if (p->conn == j->src && !j->src->connected) panel_disconnect(p);
        } else if (p->conn == j->src) panel_set_list(p, j->listpath, &j->list, j->focus);
        break;
    case J_COPY:
        if (j->result && j->err[0] && !cancelled) {
            char t[1300];
            if (j->failcount > 1) snprintf(t, sizeof t, "%d element(er) fejlede. Sidste fejl:\n%s", j->failcount, j->err);
            else scpy(t, j->err, sizeof t);
            msg_error(g_hwndMain, j->move ? L"Flytning gav fejl" : L"Kopiering gav fejl", t);
        }
        if (j->src == j->dst && j->panel == j->other) panel_reload(p, j->arg2[0] ? j->arg2 : NULL);
        else {
            if (j->move) panel_reload(p, NULL);
            else { memset(p->marks, 0, p->files.n); InvalidateRect(p->hList, NULL, FALSE); panel_info(p); }
            panel_reload(o, NULL);
        }
        set_status(L"%s: %d fil(er) færdig%s", job_name(j), j->okcount, cancelled ? L" (afbrudt)" : L"");
        break;
    case J_ARCNEW:
        if (j->result && j->err[0] && !cancelled) msg_error(g_hwndMain, L"Pak i nyt arkiv", j->err);
        memset(p->marks, 0, p->files.n);
        InvalidateRect(p->hList, NULL, FALSE);
        panel_info(p);
        panel_reload(o, j->focus);
        if (!j->result) {
            wchar_t *fw = u2w(j->focus);
            set_status(L"%s: %d fil(er) pakket i %s", TR(L"Nyt arkiv"), j->okcount, fw);
            free(fw);
        }
        break;
    case J_DELETE:
        if (j->result && j->err[0] && !cancelled) msg_error(g_hwndMain, L"Sletning gav fejl", j->err);
        panel_reload(p, j->focus[0] ? j->focus : NULL);          /* markøren bliver hvor den var */
        {
            Panel *o = &P[1 - p->id];                             /* viser det andet panel samme mappe? */
            if (o->conn == p->conn && !strcmp(o->path, p->path) && (o->conn->islocal || o->depth == p->depth)) panel_reload(o, NULL);
        }
        break;
    case J_MKDIR:
    case J_RENAME:
    case J_NEWFILE:
        if (j->result) msg_error(g_hwndMain, j->type == J_MKDIR ? L"Mappen kunne ikke oprettes" :
                                             j->type == J_RENAME ? L"Kunne ikke omdøbe" : L"Filen kunne ikke oprettes", j->err);
        panel_reload(p, j->focus);
        if (!j->result && j->type == J_NEWFILE) {
            RFile f;
            memset(&f, 0, sizeof f);
            f.name = j->focus;
            start_edit(p, &f, 1);
        }
        break;
    case J_CHMOD:
        if (j->result && j->err[0]) msg_error(g_hwndMain, L"Rettighederne kunne ikke ændres", j->err);
        panel_reload(p, NULL);
        break;
    case J_EDITGET:
        if (j->result) { if (!cancelled) msg_error(g_hwndMain, L"Filen kunne ikke hentes", j->err); break; }
        if (j->other) {
            watch_add(j->src, j->arg, j->localfile);
            launch_editor(j->localfile);
            set_status(L"Redigerer %s – gemte ændringer uploades automatisk", j->localfile);
        } else {
            char *u = w2u(j->localfile);
            if (is_risky_ext(u)) {                    /* F3 på .exe/.bat/.js osv.: vis, kør aldrig */
                launch_editor(j->localfile);
                set_status(L"Programfil fra serveren – vises i editoren i stedet for at blive kørt");
            } else open_local_file(u);
            free(u);
        }
        break;
    case J_EDITPUT: {
        if (j->other >= 0 && j->other < g_nwatch) g_watch[j->other].pending = 0;
        if (j->result) {
            msg_error(g_hwndMain, L"Ændringen kunne IKKE uploades", j->err);
        } else {
            wchar_t *w = u2w(j->arg);
            SYSTEMTIME st;
            GetLocalTime(&st);
            _snwprintf(g_status, 511, L"%02d:%02d:%02d  Uploadet: %s", st.wHour, st.wMinute, st.wSecond, w);
            free(w);
            update_status();
            /* opdatér panelet hvis det viser mappen */
            char dir[1024];
            scpy(dir, j->arg, sizeof dir);
            path_parent(dir, '/', NULL, 0);
            for (int i = 0; i < 2; i++)
                if (P[i].conn == j->src && !strcmp(P[i].path, dir)) panel_reload(&P[i], NULL);
        }
        break;
    }
    case J_EXEC:
        if (j->result) msg_error(g_hwndMain, L"Kommandoen fejlede", j->err);
        else {
            wchar_t *w = u2w(j->output ? j->output : "");
            /* \n -> \r\n til edit-kontrollen */
            size_t l = wcslen(w), nl = 0;
            for (size_t i = 0; i < l; i++) if (w[i] == L'\n') nl++;
            wchar_t *o2 = malloc((l + nl + 1) * sizeof(wchar_t));
            size_t k = 0;
            for (size_t i = 0; i < l; i++) {
                if (w[i] == L'\n' && (i == 0 || w[i - 1] != L'\r')) o2[k++] = L'\r';
                o2[k++] = w[i];
            }
            o2[k] = 0;
            wchar_t t[1100];
            wchar_t *cmdw = u2w(j->arg2);
            _snwprintf(t, 1100, L"Resultat af: %s", cmdw);
            free(cmdw);
            dlg_text(g_hwndMain, t, o2, 0);
            free(o2);
            free(w);
        }
        panel_reload(p, NULL);
        break;
    case J_SYNCSCAN: {
        if (j->result) { if (!cancelled) msg_error(g_hwndMain, L"Sammenligningen fejlede", j->err); break; }
        if (!j->nsync) { msg_info(g_hwndMain, L"Alt er synkroniseret", L"Der er ingen forskelle – intet skal kopieres."); break; }
        size_t cap = 8192;
        wchar_t *t = malloc(cap * sizeof(wchar_t)), sz[40];
        fmt_size_short(j->syncbytes, sz, 40);
        int o2 = _snwprintf(t, cap, L"%d fil(er) kopieres (%s)%s", j->nsynccopy, sz, j->nsyncdel ? L"" : L".");
        if (j->nsyncdel) o2 += _snwprintf(t + o2, cap - o2, L", og %d element(er) SLETTES i målet.", j->nsyncdel);
        o2 += _snwprintf(t + o2, cap - o2, L"\n\n");
        int shown = 0;
        for (int i = 0; i < j->nsync && shown < 25; i++) {
            SyncItem *it = &j->sync[i];
            if (it->action == 2) continue;
            wchar_t *w = u2w(it->action == 1 ? it->src : it->dst);
            o2 += _snwprintf(t + o2, cap - o2, L"%s  %s\n", it->action == 1 ? L"→" : L"SLET", w);
            free(w);
            shown++;
            if (o2 > (int)cap - 600) break;
        }
        if (j->nsynccopy + j->nsyncdel > shown) _snwprintf(t + o2, cap - o2, L"... og %d mere\n", j->nsynccopy + j->nsyncdel - shown);
        if (confirm(g_hwndMain, L"Synkronisér nu?", t)) {
            Job *r = job_new(J_SYNCRUN);
            r->src = j->src;
            r->dst = j->dst;
            r->panel = j->panel;
            r->other = j->other;
            r->sync = j->sync;
            r->nsync = j->nsync;
            r->nsynccopy = j->nsynccopy;
            r->nsyncdel = j->nsyncdel;
            r->syncbytes = j->syncbytes;
            j->sync = NULL;
            j->nsync = 0;
            free(t);
            job_free(j);
            if (g_nq) { g_queue[g_nq++] = r; }   /* sjældent */
            else start_job(r);
            update_status();
            return;
        }
        free(t);
        break;
    }
    case J_SYNCRUN:
        if (j->result && j->err[0] && !cancelled) msg_error(g_hwndMain, L"Synkroniseringen gav fejl", j->err);
        panel_reload(o, NULL);
        set_status(L"Synkroniseret: %d element(er)", j->okcount);
        break;
    case J_KEEPALIVE:
        break;
    }
    job_free(j);
    if (!g_job && g_nq) {
        Job *n = g_queue[0];
        memmove(g_queue, g_queue + 1, (--g_nq) * sizeof(Job *));
        start_job(n);
    }
    update_status();
}

/* ================= Kommandoer ================= */
static int is_ftp(Conn *c) { return c->ops == &g_ftpOps; }

/* store arkiver: hver ændring skriver hele arkivet – advar én gang pr. arkiv */
static int arc_big_check(Conn *c)
{
    int secs = 0;
    u64 sz = c && c->isarchive ? arc_bigwarn(c, &secs) : 0;
    if (!sz) return 1;
    wchar_t t[700], ss[40], tt[60];
    fmt_size(sz, ss, 40);
    if (secs < 90) _snwprintf(tt, 60, TR(L"ca. %d sekunder"), secs);
    else _snwprintf(tt, 60, TR(L"ca. %d minutter"), (secs + 59) / 60);
    _snwprintf(t, 700, TR(L"Arkivet fylder %s.\n\nNår noget i et arkiv ændres, skrives hele arkivet igen. Det tager %s pr. ændring "
                         L"(flere filer i samme kopiering tæller som én ændring).\n\nFortsæt?"), ss, tt);
    t[699] = 0;
    if (!confirm(g_hwndMain, L"Stort arkiv", t)) return 0;
    arc_bigwarn_ok(c);
    return 1;
}

/* Alt+F5: pak de markerede filer i et nyt arkiv i det andet panel */
static char g_arcExt[16] = ".zip";
static void cmd_arcnew(void)
{
    if (busy_check()) return;
    Panel *s = AP(), *d = OP();
    if (d->conn->islocal && !d->path[0]) { msg_info(g_hwndMain, L"Intet mål", L"Åbn et drev eller en mappe i det andet panel først."); return; }
    RFile *items;
    int n = get_sel(s, &items);
    if (!n) return;
    if (d->conn->isarchive && !arc_big_check(d->conn)) { free_sel(items, n); return; }
    char base[512];
    if (n == 1) {
        scpy(base, items[0].name, sizeof base);
        char *dot = items[0].isdir ? NULL : strrchr(base, '.');
        if (dot && dot != base) *dot = 0;
    } else {
        const char *pn = path_name(s->path, psep(s));
        scpy(base, pn[0] && strcmp(pn, "/") ? pn : "arkiv", sizeof base);
        size_t bl = strlen(base);
        if (bl == 3 && base[1] == ':') scpy(base, "arkiv", sizeof base);
        else if (bl && (base[bl - 1] == '\\' || base[bl - 1] == '/')) base[bl - 1] = 0;
    }
    char nm8[600];
    snprintf(nm8, sizeof nm8, "%s%s", base, g_arcExt);
    wchar_t name[600], desc[300], prompt[700], where[1200];
    u2wb(nm8, name, 600);
    sel_desc(items, n, desc, 300);
    panel_label(d, where, 1200);
    _snwprintf(prompt, 700, TR(L"Pak %s i et nyt arkiv i %s\n(endelsen vælger formatet: .zip .7z .tar .tar.gz .tar.xz .tar.zst .tar.bz2):"), desc, where);
    prompt[699] = 0;
    for (;;) {
        if (!dlg_input(g_hwndMain, L"Pak i nyt arkiv", prompt, name, 600, IN_SELNAME) || !name[0]) { free_sel(items, n); return; }
        w2ub(name, nm8, sizeof nm8);
        if (!arc_new_format_ok(nm8)) { msg_info(g_hwndMain, L"Pak i nyt arkiv", L"Navnet skal slutte på .zip, .7z, .tar, .tar.gz, .tar.xz, .tar.zst eller .tar.bz2."); continue; }
        if (!name_ok(nm8, d->conn->islocal)) { msg_info(g_hwndMain, L"Pak i nyt arkiv", L"Navnet indeholder tegn, der ikke må bruges."); continue; }
        int exists = 0;
        for (int i = 0; i < d->files.n; i++) if (!(d->conn->islocal ? _stricmp : strcmp)(d->files.v[i].name, nm8)) exists = 1;
        if (exists) { msg_info(g_hwndMain, L"Pak i nyt arkiv", L"Der findes allerede en fil med det navn. Vælg et andet navn."); continue; }
        break;
    }
    const char *dot = strchr(nm8, '.');
    if (dot) {
        const char *e = nm8 + strlen(nm8);   /* husk endelsen (fx .tar.gz) til næste gang */
        const char *p2 = strrchr(nm8, '.');
        if (p2 > nm8 + 4 && !_strnicmp(p2 - 4, ".tar", 4)) p2 -= 4;
        if ((size_t)(e - p2) < sizeof g_arcExt) scpy(g_arcExt, p2, sizeof g_arcExt);
    }
    Job *j = job_new(J_ARCNEW);
    j->src = s->conn;
    j->panel = s->id;
    j->items = items;
    j->nitems = n;
    scpy(j->srcdir, s->path, sizeof j->srcdir);
    j->dst = d->conn;
    j->other = d->id;
    path_join(j->arg, sizeof j->arg, d->path, nm8, psep(d));
    scpy(j->dstdir, d->path, sizeof j->dstdir);
    scpy(j->focus, nm8, sizeof j->focus);
    submit(j);
}

static void cmd_copy_items(int move, int as, RFile *items, int n);
static void cmd_copy(int move, int as)
{
    if (busy_check()) return;
    RFile *items;
    int n = get_sel(AP(), &items);
    if (!n) return;
    cmd_copy_items(move, as, items, n);
}

/* kopiér/flyt de givne elementer fra det aktive panel til det andet (overtager items) */
static void copy_items_ex(Panel *s, Panel *d, const char *srcdir, int flat, int move, int as, RFile *items, int n);
static void cmd_copy_items(int move, int as, RFile *items, int n)
{
    copy_items_ex(AP(), OP(), AP()->path, 0, move, as, items, n);
}

/* flat: items er stier i forhold til srcdir (søgeresultater) og lægges direkte i målmappen */
static void copy_items_ex(Panel *s, Panel *d, const char *srcdir, int flat, int move, int as, RFile *items, int n)
{
    if (!arc_big_check(as ? s->conn : d->conn) || (move && !arc_big_check(s->conn))) { free_sel(items, n); return; }
    Job *j = job_new(J_COPY);
    j->move = move;
    j->flat = flat;
    j->items = items;
    j->nitems = n;
    j->src = s->conn;
    j->panel = s->id;
    scpy(j->srcdir, srcdir, sizeof j->srcdir);
    wchar_t desc[300], prompt[500], target[1200];
    sel_desc(items, n, desc, 300);
    if (as) {
        if (n > 1) { msg_info(g_hwndMain, L"Kopiér som", L"Vælg én fil (uden markeringer) for at kopiere den med nyt navn."); job_free(j); return; }
        if (is_ftp(s->conn)) { msg_info(g_hwndMain, L"Ikke muligt via FTP", L"FTP kan ikke kopiere filer direkte på serveren. Kopiér via det lokale panel i stedet."); job_free(j); return; }
        u2wb(items[0].name, target, 1200);
        _snwprintf(prompt, 500, L"Kopiér %s i samme mappe som:", desc);
        if (!dlg_input(g_hwndMain, L"Kopiér som", prompt, target, 1200, IN_SELNAME)) { job_free(j); return; }
        w2ub(target, j->arg2, sizeof j->arg2);
        if (!j->arg2[0] || !strcmp(j->arg2, items[0].name)) { job_free(j); return; }
        j->dst = s->conn;
        j->other = s->id;
        scpy(j->dstdir, s->path, sizeof j->dstdir);
        scpy(j->focus, j->arg2, sizeof j->focus);
        submit(j);
        return;
    }
    if (d->conn->islocal && !d->path[0]) { msg_info(g_hwndMain, L"Intet mål", L"Åbn et drev eller en mappe i det andet panel først."); job_free(j); return; }
    if (d->conn->islocal) u2wb(d->path, target, 1200);
    else u2wb(d->path, target, 1200);
    if (!s->conn->islocal && (!s->conn->isarchive || s->conn->arcnet) && d->conn->islocal && g_set.exeDownload) {   /* hentede programfiler (.exe, .ps1 …) */
        wchar_t risky[400] = L"";
        int nr = 0;
        for (int i = 0; i < n; i++)
            if (!items[i].isdir && is_risky_ext(items[i].name)) {
                if (nr < 5) {
                    wchar_t nm[120];
                    u2wb(items[i].name, nm, 120);
                    size_t l = wcslen(risky);
                    _snwprintf(risky + l, 400 - l, L"%s• %s", nr ? L"\n" : L"", nm);
                    risky[399] = 0;
                }
                nr++;
            }
        if (nr && g_set.exeDownload == 2) {
            wchar_t t[900];
            _snwprintf(t, 900, TR(L"Download af programfiler er blokeret%s:\n\n%s\n\nDe springes over – resten hentes."),
                       policy_locked(L"ExeDownload") ? TR(L" af din organisation") : L"", risky);
            t[899] = 0;
            msg_info(g_hwndMain, L"Programfiler blokeret", t);
        } else if (nr) {
            wchar_t t[900];
            _snwprintf(t, 900, TR(L"Du er ved at hente %d programfil(er), som kan køre kode på din pc:\n\n%s\n\n"
                                  L"Hent kun programmer fra kilder, du stoler på. Hent alligevel?"), nr, risky);
            t[899] = 0;
            if (!confirm_no(g_hwndMain, L"Hent programfiler?", t)) { job_free(j); return; }
            applogx(LC_SECURITY, LOG_WARN, "Download af %d programfil(er) godkendt af brugeren efter advarsel", nr);
        }
    }
    const wchar_t *verb = move ? L"Flyt" : (s->conn->isarchive && !d->conn->isarchive) ? L"Udpak" :
                          d->conn->isarchive ? L"Pak" : (s->conn->islocal && !d->conn->islocal) ? L"Upload" :
                          (!s->conn->islocal && d->conn->islocal) ? L"Download" : L"Kopiér";
    _snwprintf(prompt, 500, TR(L"%s %s til %s:"), TR(verb), desc,
               TR(d->conn->isarchive ? L"mappen i arkivet" : d->conn->islocal ? L"den lokale mappe" : L"mappen på serveren"));
    if (!dlg_input(g_hwndMain, verb, prompt, target, 1200, 0)) { job_free(j); return; }
    char t8[1024];
    w2ub(target, t8, sizeof t8);
    if (!d->conn->islocal && t8[0] != '/') path_join(j->dstdir, sizeof j->dstdir, d->path, t8, '/');
    else scpy(j->dstdir, t8, sizeof j->dstdir);
    j->dst = d->conn;
    j->other = d->id;
    if (j->dst == j->src && !strcmp(j->dstdir, j->srcdir) && !flat) {
        msg_info(g_hwndMain, L"Samme mappe", L"Kilde og mål er den samme mappe.");
        job_free(j);
        return;
    }
    if (flat && j->dst == j->src) {                   /* søgeresultater: ingen fil må kopieres oven i sig selv */
        char sep = j->src->ops->sep;
        for (int i = 0; i < n; i++) {
            char dir[2048];
            const char *sl = strrchr(items[i].name, sep);
            if (sl) {
                char sub[1024];
                size_t l = (size_t)(sl - items[i].name);
                if (l >= sizeof sub) l = sizeof sub - 1;
                memcpy(sub, items[i].name, l);
                sub[l] = 0;
                path_join(dir, sizeof dir, j->srcdir, sub, sep);
            } else scpy(dir, j->srcdir, sizeof dir);
            size_t a = strlen(dir), b = strlen(j->dstdir);
            while (a > 1 && dir[a - 1] == sep) a--;
            while (b > 1 && j->dstdir[b - 1] == sep) b--;
            if (a == b && (j->src->islocal ? !_strnicmp(dir, j->dstdir, a) : !strncmp(dir, j->dstdir, a))) {
                msg_info(g_hwndMain, L"Samme mappe", L"Mindst én af filerne ligger allerede i målmappen.");
                job_free(j);
                return;
            }
        }
    }
    submit(j);
}

/* Slet: fjern elementerne fra listen MED DET SAMME, så man ikke venter på papirkurven/serveren.
   Listen læses igen bagefter (så fejl viser filerne igen). out = navnet, markøren skal stå på. */
static int name_in(const char *n, const RFile *items, int cnt)
{
    for (int i = 0; i < cnt; i++) if (!strcmp(items[i].name, n)) return 1;
    return 0;
}

static void panel_drop(Panel *p, const RFile *items, int cnt, char *out, size_t outsz)
{
    out[0] = 0;
    int cur = panel_cursor(p) - p->hasParent;
    if (cur < 0) cur = 0;
    for (int i = cur; i < p->files.n && !out[0]; i++)          /* næste, der bliver tilbage */
        if (!name_in(p->files.v[i].name, items, cnt)) scpy(out, p->files.v[i].name, outsz);
    for (int i = cur - 1; i >= 0 && !out[0]; i--)              /* ellers den forrige */
        if (!name_in(p->files.v[i].name, items, cnt)) scpy(out, p->files.v[i].name, outsz);
    int o = 0;
    for (int i = 0; i < p->files.n; i++) {
        if (name_in(p->files.v[i].name, items, cnt)) { free(p->files.v[i].name); continue; }
        p->files.v[o] = p->files.v[i];
        p->marks[o] = 0;                                         /* de slettede var de markerede */
        p->icons[o] = p->icons[i];
        o++;
    }
    p->files.n = o;
    ListView_SetItemCountEx(p->hList, panel_rows(p), LVSICF_NOSCROLL);
    InvalidateRect(p->hList, NULL, TRUE);
    panel_focus_name(p, out[0] ? out : NULL);
    panel_info(p);
}

static void cmd_delete(void)
{
    if (busy_check()) return;
    Panel *p = AP();
    if (!arc_big_check(p->conn)) return;
    RFile *items;
    int n = get_sel(p, &items);
    if (!n) return;
    wchar_t desc[300], t[600];
    sel_desc(items, n, desc, 300);
    int recycle = p->conn->islocal && g_set.recycle, norecycle = 0;
    if (recycle) {                                   /* papirkurven findes kun på faste lokale drev og ved korte stier */
        UINT dt = DRIVE_UNKNOWN;
        if (p->path[1] == ':') {
            wchar_t root[4] = {(wchar_t)p->path[0], L':', L'\\', 0};
            dt = GetDriveTypeW(root);
        }
        size_t longest = 0;
        for (int i = 0; i < n; i++) { size_t l = strlen(p->path) + strlen(items[i].name) + 1; if (l > longest) longest = l; }
        if (dt != DRIVE_FIXED || longest >= 250) { recycle = 0; norecycle = 1; }
    }
    _snwprintf(t, 600, L"%s %s?%s", TR(recycle ? L"Flyt" : L"Slet"), desc,
               TR(recycle ? L"\n\nElementerne flyttes til papirkurven." :
               norecycle ? L"\n\nOBS: Dette drev (USB, netværk eller en meget lang sti) har ingen papirkurv. Sletningen er PERMANENT." :
               p->conn->islocal ? L"\n\nSletningen er permanent." :
               p->conn->isarchive ? L"\n\nSletningen i arkivet er permanent – mapper slettes med alt indhold." :
               L"\n\nSletningen på serveren er permanent – mapper slettes med alt indhold."));
    if ((g_set.confirmDelete || norecycle) && !(norecycle ? confirm_no : confirm)(g_hwndMain, recycle ? L"Flyt til papirkurven" : L"Slet", t)) {
        free_sel(items, n);
        return;
    }
    Job *j = job_new(J_DELETE);
    if (norecycle) scpy(j->arg2, "norecycle", sizeof j->arg2);
    j->src = p->conn;
    j->panel = p->id;
    j->items = items;
    j->nitems = n;
    scpy(j->srcdir, p->path, sizeof j->srcdir);
    if (!p->conn->isarchive) panel_drop(p, items, n, j->focus, sizeof j->focus);
    submit(j);
}

static void cmd_mkdir(void)
{
    if (busy_check()) return;
    Panel *p = AP();
    if (!arc_big_check(p->conn)) return;
    if (p->conn->islocal && !p->path[0]) return;
    wchar_t name[512] = L"";
    if (!dlg_input(g_hwndMain, L"Ny mappe", L"Navn på den nye mappe:", name, 512, 0) || !name[0]) return;
    Job *j = job_new(J_MKDIR);
    j->src = p->conn;
    j->panel = p->id;
    char n8[1024];
    w2ub(name, n8, sizeof n8);
    path_join(j->arg, sizeof j->arg, p->path, n8, psep(p));
    scpy(j->focus, n8, sizeof j->focus);
    submit(j);
}

static void cmd_newfile(void)
{
    if (busy_check()) return;
    Panel *p = AP();
    if (!arc_big_check(p->conn)) return;
    if (p->conn->islocal && !p->path[0]) return;
    wchar_t name[512] = L"ny.txt";
    if (!dlg_input(g_hwndMain, L"Ny fil", L"Navn på den nye fil (åbnes i editoren):", name, 512, IN_SELNAME) || !name[0]) return;
    Job *j = job_new(J_NEWFILE);
    j->src = p->conn;
    j->panel = p->id;
    char n8[1024];
    w2ub(name, n8, sizeof n8);
    path_join(j->arg, sizeof j->arg, p->path, n8, psep(p));
    scpy(j->focus, n8, sizeof j->focus);
    if (p->conn->islocal) {
        wchar_t *w = u2w(j->arg);
        if (GetFileAttributesW(w) == INVALID_FILE_ATTRIBUTES) {
            HANDLE h = CreateFileW(w, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        }
        launch_editor(w);
        free(w);
        panel_reload(p, n8);
        job_free(j);
        return;
    }
    submit(j);
}

static void cmd_rename(void)
{
    if (busy_check()) return;
    Panel *p = AP();
    if (!arc_big_check(p->conn)) return;
    RFile *f = panel_file(p, panel_cursor(p));
    if (!f || (p->conn->islocal && !p->path[0])) return;
    wchar_t name[1024];
    u2wb(f->name, name, 1024);
    if (!dlg_input(g_hwndMain, L"Omdøb", L"Nyt navn:", name, 1024, f->isdir ? 0 : IN_SELNAME) || !name[0]) return;
    char n8[1024];
    w2ub(name, n8, sizeof n8);
    if (!strcmp(n8, f->name)) return;
    Job *j = job_new(J_RENAME);
    j->src = p->conn;
    j->panel = p->id;
    path_join(j->arg, sizeof j->arg, p->path, f->name, psep(p));
    if (n8[0] == '/' && !p->conn->islocal) scpy(j->arg2, n8, sizeof j->arg2);
    else path_join(j->arg2, sizeof j->arg2, p->path, n8, psep(p));
    scpy(j->focus, path_name(n8, psep(p)), sizeof j->focus);
    submit(j);
}

static void cmd_props(void)
{
    if (busy_check()) return;
    Panel *p = AP();
    if (p->conn->islocal) {
        RFile *f = panel_file(p, panel_cursor(p));
        char full[2048];
        if (!f) full[0] = 0;
        if (!f && !p->path[0]) return;
        if (f) path_join(full, sizeof full, p->path, f->name, '\\');
        else scpy(full, p->path, sizeof full);
        wchar_t *w = u2w(full);
        SHELLEXECUTEINFOW se;
        memset(&se, 0, sizeof se);
        se.cbSize = sizeof se;
        se.fMask = SEE_MASK_INVOKEIDLIST;
        se.lpVerb = L"properties";
        se.lpFile = w;
        se.hwnd = g_hwndMain;
        ShellExecuteExW(&se);
        free(w);
        return;
    }
    if (!p->conn->ops->chmod) { msg_info(g_hwndMain, L"Egenskaber", L"Denne protokol understøtter ikke filrettigheder (det gør SFTP, SCP og FTP)."); return; }
    RFile *items;
    int n = get_sel(p, &items);
    if (!n) return;
    wchar_t name[600], info[600];
    int anydir = 0;
    for (int i = 0; i < n; i++) anydir |= items[i].isdir;
    if (n == 1) {
        wchar_t *w = u2w(items[0].name), sz[40], tm[40], *own = u2w(items[0].owner);
        wchar_t szb[40], szh[40];
        fmt_size(items[0].size, szb, 40);
        fmt_size_short(items[0].size, szh, 40);
        _snwprintf(sz, 40, items[0].size >= 1024 ? L"%s (%s)" : L"%s", szb, szh);
        sz[39] = 0;
        fmt_time(items[0].mtime, tm, 40);
        char pr[12];
        fmt_perm(items[0].perm, items[0].isdir, items[0].islink, pr);
        wchar_t prw[12];
        u2wb(pr, prw, 12);
        wcpy(name, w, 600);
        _snwprintf(info, 600, L"%s\nStørrelse: %s\nÆndret: %s\nEjer: %s    Rettigheder: %s",
                   TR(items[0].isdir ? L"Mappe" : items[0].islink ? L"Symbolsk link" : L"Fil"), sz, tm, own, prw);
        free(w);
        free(own);
    } else {
        _snwprintf(name, 600, L"%d elementer", n);
        wcpy(info, L"De valgte rettigheder sættes på alle markerede elementer.", 600);
    }
    unsigned mode = items[0].hasperm ? items[0].perm : (items[0].isdir ? 0755 : 0644);
    int rec = 0;
    if (!dlg_props(g_hwndMain, name, info, &mode, &rec, anydir)) { free_sel(items, n); return; }
    Job *j = job_new(J_CHMOD);
    j->src = p->conn;
    j->panel = p->id;
    j->items = items;
    j->nitems = n;
    j->mode = mode;
    j->recursive = rec;
    scpy(j->srcdir, p->path, sizeof j->srcdir);
    submit(j);
}

static void cmd_open_ex(int nowin);
static void cmd_open(void) { cmd_open_ex(0); }
/* nowin=1 (Shift+Enter): åbn filen med Windows i stedet for at gå ind i et arkiv */
static void cmd_open_ex(int nowin)
{
    Panel *p = AP();
    int row = panel_cursor(p);
    if (row < 0) return;
    if (p->hasParent && row == 0) { if (!busy_check()) panel_parent(p); return; }
    RFile *f = panel_file(p, row);
    if (!f) return;
    if (f->isdir || (f->islink && is_ftp(p->conn))) {
        if (!p->conn->islocal && busy_check()) return;
        panel_open_dir(p, f->name);
        return;
    }
    if (!nowin && arc_is_archive_name(f->name) && p->depth < 3) { arc_enter(p, f, 0); return; }   /* som i Total Commander */
    if (p->conn->islocal) {
        char full[2048];
        path_join(full, sizeof full, p->path, f->name, '\\');
        open_local_file(full);
    } else if (!busy_check()) start_edit(p, f, 1);
}

static void cmd_view_edit(int edit)
{
    Panel *p = AP();
    RFile *f = panel_file(p, panel_cursor(p));
    if (!f) return;
    if (f->isdir) { if (!edit) cmd_open(); return; }
    if (!p->conn->islocal && busy_check()) return;
    start_edit(p, f, edit);
}

static int match_spec(const char *name, const wchar_t *spec)
{
    wchar_t *w = u2w(name);
    int r = PathMatchSpecW(w, spec);
    free(w);
    return r;
}

static void cmd_select(int mode)   /* 1 marker gruppe, 2 fjern gruppe, 3 alle, 4 ingen, 5 invertér */
{
    Panel *p = AP();
    if (mode == 1 || mode == 2) {
        static wchar_t spec[256] = L"*.*";
        if (!dlg_input(g_hwndMain, mode == 1 ? L"Marker" : L"Fjern markering",
                       L"Filnavnsmønster (fx *.php;*.html):", spec, 256, 0)) return;
        for (int i = 0; i < p->files.n; i++)
            if (match_spec(p->files.v[i].name, spec)) p->marks[i] = mode == 1;    /* filer OG mapper (som Total Commander) */
    } else {
        for (int i = 0; i < p->files.n; i++)
            p->marks[i] = mode == 3 ? 1 : mode == 4 ? 0 : (unsigned char)!p->marks[i];
    }
    InvalidateRect(p->hList, NULL, FALSE);
    panel_info(p);
}

static void cmd_compare(void)
{
    Panel *a = &P[0], *b = &P[1];
    int ci = a->conn->islocal || b->conn->islocal;
    int cnt = 0;
    for (int k = 0; k < 2; k++) {
        Panel *x = k ? b : a, *y = k ? a : b;
        for (int i = 0; i < x->files.n; i++) {
            RFile *f = &x->files.v[i];
            x->marks[i] = 0;
            if (f->isdir) continue;
            RFile *g = NULL;
            for (int m = 0; m < y->files.n; m++)
                if (ci ? !_stricmp(y->files.v[m].name, f->name) : !strcmp(y->files.v[m].name, f->name)) { g = &y->files.v[m]; break; }
            if (!g || g->isdir || f->mtime >= g->mtime + (x->conn->tprec > 2 || y->conn->tprec > 2 ? 60 : 2) || (f->mtime == g->mtime && f->size != g->size)) { x->marks[i] = 1; cnt++; }
        }
        InvalidateRect(x->hList, NULL, FALSE);
        panel_info(x);
    }
    set_status(L"Sammenlign: %d fil(er) er nyere eller mangler i det andet panel (markeret med rødt)", cnt);
}

static void cmd_sync(void)
{
    if (busy_check()) return;
    Panel *s = AP(), *d = OP();
    if ((s->conn->islocal && !s->path[0]) || (d->conn->islocal && !d->path[0])) return;
    wchar_t a[1200], b[1200], t[2600];
    panel_label(s, a, 1200);
    panel_label(d, b, 1200);
    _snwprintf(t, 2600, L"Kopierer nye og ændrede filer (inkl. undermapper) fra det aktive panel til det andet panel.\n\n"
                        L"Fra:  %s\nTil:   %s\n\nTryk Analysér – du får vist ændringerne, før noget sker.", a, b);
    static int del = 0, sizeonly = 0;
    if (!dlg_sync(g_hwndMain, t, &del, &sizeonly)) return;
    Job *j = job_new(J_SYNCSCAN);
    j->src = s->conn;
    j->dst = d->conn;
    j->panel = s->id;
    j->other = d->id;
    j->syncdelete = del;
    j->sizeonly = sizeonly;
    scpy(j->srcdir, s->path, sizeof j->srcdir);
    scpy(j->dstdir, d->path, sizeof j->dstdir);
    submit(j);
}

static void cmd_exec(void)
{
    if (busy_check()) return;
    Panel *p = AP()->conn->islocal ? OP() : AP();
    if (p->conn->islocal || !p->conn->ops->exec) {
        msg_info(g_hwndMain, L"Kør kommando", L"Kræver en SFTP-, SCP- eller FTP-forbindelse.\n(SSH: shell-kommando i den aktuelle mappe. FTP: rå FTP-kommando, fx SITE CHMOD 644 fil.)");
        return;
    }
    static wchar_t cmdl[1024] = L"";
    const wchar_t *pr = is_ftp(p->conn) ? L"Rå FTP-kommando (fx FEAT, SITE HELP):" : L"Shell-kommando (køres i den aktuelle mappe på serveren):";
    if (!dlg_input(g_hwndMain, L"Kør kommando", pr, cmdl, 1024, 0) || !cmdl[0]) return;
    Job *j = job_new(J_EXEC);
    j->src = p->conn;
    j->panel = p->id;
    char c8[1024];
    w2ub(cmdl, c8, sizeof c8);
    scpy(j->arg2, c8, sizeof j->arg2);
    if (is_ftp(p->conn)) scpy(j->arg, c8, sizeof j->arg);
    else {
        char q[1100];
        int o = 0;
        q[o++] = '\'';
        for (const char *s = p->path; *s && o < 1090; s++) {
            if (*s == '\'') { memcpy(q + o, "'\\''", 4); o += 4; }
            else q[o++] = *s;
        }
        q[o++] = '\'';
        q[o] = 0;
        snprintf(j->arg, sizeof j->arg, "cd %s && %s", q, c8);
    }
    submit(j);
}

static void cmd_swap(void)
{
    if (busy_check()) return;
    Panel t = P[0];
#define SW(f) do { memcpy(&P[0].f, &P[1].f, sizeof P[0].f); memcpy(&P[1].f, &t.f, sizeof t.f); } while (0)
    SW(conn); SW(path); SW(files); SW(marks); SW(icons); SW(hasParent); SW(sortCol); SW(sortDesc); SW(localPath);
#undef SW
    for (int i = 0; i < 2; i++) {
        ListView_SetItemCountEx(P[i].hList, panel_rows(&P[i]), 0);
        InvalidateRect(P[i].hList, NULL, TRUE);
        panel_focus_name(&P[i], NULL);
        panel_pathbar(&P[i]);
        panel_info(&P[i]);
    }
    update_status();
}

static void cmd_copypath(void)
{
    Panel *p = AP();
    RFile *items;
    int n = get_sel(p, &items);
    wchar_t base[1200];
    panel_label(p, base, 1200);
    size_t cap = 4096 + (size_t)n * 600, o = 0;
    wchar_t *t = calloc(cap, sizeof(wchar_t));
    if (!n) o += _snwprintf(t, cap, L"%s", base);
    for (int i = 0; i < n; i++) {
        wchar_t *w = u2w(items[i].name);
        int sl = base[wcslen(base) - 1] == L'/' || base[wcslen(base) - 1] == L'\\';
        o += _snwprintf(t + o, cap - o, L"%s%s%s%s", base, sl ? L"" : (p->conn->islocal ? L"\\" : L"/"), w, i + 1 < n ? L"\r\n" : L"");
        free(w);
    }
    free_sel(items, n);
    if (OpenClipboard(g_hwndMain)) {
        EmptyClipboard();
        size_t bytes = (wcslen(t) + 1) * sizeof(wchar_t);
        HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
        memcpy(GlobalLock(g), t, bytes);
        GlobalUnlock(g);
        SetClipboardData(CF_UNICODETEXT, g);
        CloseClipboard();
        if (g_set.clipClear) {
            g_clipSeq = GetClipboardSequenceNumber();
            SetTimer(g_hwndMain, TIMER_CLIP, 30000, NULL);
            set_status(L"Sti kopieret til udklipsholderen (ryddes igen om 30 sek.)");
        } else set_status(L"Sti kopieret til udklipsholderen");
    }
    free(t);
}

static void cmd_goto_path(Panel *p, const wchar_t *text)
{
    char t8[2048];
    w2ub(text, t8, sizeof t8);
    str_trim(t8);
    if (p->conn->islocal) {
        wchar_t ex[2048];
        ExpandEnvironmentStringsW(text, ex, 2048);
        w2ub(ex, t8, sizeof t8);
        str_trim(t8);
        size_t l = strlen(t8);
        if (l == 2 && t8[1] == ':') strcat(t8, "\\");
        while (l > 3 && t8[l - 1] == '\\') t8[--l] = 0;
        if (!t8[0] || !_stricmp(t8, "Denne pc (drev)")) { panel_load(p, "", NULL); return; }
        wchar_t *w = u2w(t8);
        DWORD a = GetFileAttributesW(w);
        free(w);
        if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) {   /* fil: åbn mappen og stil på filen */
            char dir[2048], last[512];
            scpy(dir, t8, sizeof dir);
            path_parent(dir, '\\', last, sizeof last);
            panel_load(p, dir, last);
            return;
        }
        panel_load(p, t8, NULL);
        return;
    }
    if (busy_check()) return;
    if (p->conn->ops == &g_tftpOps) {                 /* TFTP: filnavn i adresselinjen = hent/vis den fil */
        const char *nm = t8;
        const char *sch = strstr(t8, "://");
        if (sch) { nm = strchr(sch + 3, '/'); nm = nm ? nm : ""; }
        while (*nm == '/') nm++;
        if (*nm) tftp_remember(p->conn, nm);
        panel_load(p, "/", nm);
        return;
    }
    char *s = strstr(t8, "://");
    char np[2048];
    if (s) {
        char *sl = strchr(s + 3, '/');
        scpy(np, sl ? sl : "/", sizeof np);
        url_decode(np);
    } else if (t8[0] == '/') scpy(np, t8, sizeof np);
    else path_join(np, sizeof np, p->path, t8, '/');
    size_t l = strlen(np);
    while (l > 1 && np[l - 1] == '/') np[--l] = 0;
    panel_load(p, np, NULL);
}

/* drev- og genvejsmenu (Alt+F1 / Alt+F2 eller klik på adresselinjen) */
/* ================= Drevvælger ================= */
/* Windows' egne små ikoner (som i Stifinder). Hentes ét ad gangen og gemmes. */
static HICON stock_icon(int siid)
{
    static HICON cache[100];
    if (siid < 0 || siid >= 100) return NULL;
    if (!cache[siid]) {
        SHSTOCKICONINFO si = {sizeof si};
        if (SHGetStockIconInfo((SHSTOCKICONID)siid, SHGSI_ICON | SHGSI_SMALLICON, &si) == S_OK) cache[siid] = si.hIcon;
    }
    return cache[siid];
}

/* ikon -> 32-bit bitmap med alfakanal, som menuer kan vise (samme slags som flagene) */
static HBITMAP stock_bmp(int siid)
{
    static HBITMAP cache[100];
    if (siid < 0 || siid >= 100) return NULL;
    if (cache[siid]) return cache[siid];
    HICON ic = stock_icon(siid);
    if (!ic) return NULL;
    int sz = GetSystemMetrics(SM_CXSMICON);
    if (sz < 16) sz = 16;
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
    if (!bm || !dc || !bits) {
        if (bm) DeleteObject(bm);
        if (dc) DeleteDC(dc);
        return NULL;
    }
    memset(bits, 0, (size_t)sz * (size_t)sz * 4);
    HGDIOBJ o = SelectObject(dc, bm);
    DrawIconEx(dc, 0, 0, ic, sz, sz, 0, NULL, DI_NORMAL);
    GdiFlush();
    BYTE *px = bits;
    int alpha = 0;
    for (int i = 0; i < sz * sz; i++) alpha |= px[i * 4 + 3];
    if (!alpha)                                    /* gammeldags ikon uden alfa: tegnede punkter bliver synlige */
        for (int i = 0; i < sz * sz; i++)
            if (px[i * 4] | px[i * 4 + 1] | px[i * 4 + 2]) px[i * 4 + 3] = 255;
    SelectObject(dc, o);
    DeleteDC(dc);
    cache[siid] = bm;
    return bm;
}

static int drive_siid(UINT type, int offline)
{
    switch (type) {
    case DRIVE_REMOVABLE: return SIID_DRIVEREMOVE;
    case DRIVE_REMOTE: return offline ? SIID_DRIVENETDISABLED : SIID_DRIVENET;
    case DRIVE_CDROM: return SIID_DRIVECD;
    case DRIVE_RAMDISK: return SIID_DRIVERAM;
    }
    return SIID_DRIVEFIXED;
}

/* Gemte netværksdrev (også dem, Windows/AD/gruppepolitik har tilknyttet), selv om de ikke er
   forbundet lige nu. Læses fra Windows' egen liste – der spørges ikke på netværket. */
static DWORD remembered_drives(wchar_t remote[26][MAX_PATH])
{
    DWORD mask = 0;
    HANDLE e;
    if (WNetOpenEnumW(RESOURCE_REMEMBERED, RESOURCETYPE_DISK, 0, NULL, &e) != NO_ERROR) return 0;
    for (int round = 0; round < 64; round++) {
        ULONGLONG buf[2048];                       /* 16 KB, justeret til NETRESOURCEW */
        DWORD cnt = (DWORD)-1, sz = sizeof buf;
        if (WNetEnumResourceW(e, &cnt, buf, &sz) != NO_ERROR) break;
        NETRESOURCEW *nr = (NETRESOURCEW *)buf;
        for (DWORD i = 0; i < cnt; i++) {
            const wchar_t *l = nr[i].lpLocalName;
            if (!l || !iswalpha(l[0]) || l[1] != L':' || l[2]) continue;
            int b = towupper(l[0]) - L'A';
            if (b < 0 || b >= 26) continue;
            mask |= 1u << b;
            wcpy(remote[b], nr[i].lpRemoteName ? nr[i].lpRemoteName : L"", MAX_PATH);
        }
    }
    WNetCloseEnum(e);
    return mask;
}

/* knappen til venstre for stien: ikon + "C:" (eller "Pc", "Net", "SFTP" …) */
static void panel_drivebtn(Panel *p)
{
    if (!p->hDrive) return;
    wchar_t t[40];
    int siid;
    if (p->conn->isarchive) {
        _snwprintf(t, 40, L"%s ", TR(L"Arkiv"));
        siid = SIID_ZIPFILE;
    } else if (!p->conn->islocal) {
        _snwprintf(t, 40, L"%s ", g_protoSchemes[p->conn->site.proto]);
        t[39] = 0;
        for (wchar_t *q = t; *q; q++) *q = towupper(*q);
        siid = SIID_WORLD;
    } else if (!p->path[0]) {
        _snwprintf(t, 40, L"%s ", TR(L"Pc"));
        siid = SIID_DESKTOPPC;
    } else if (p->path[0] == '\\' && p->path[1] == '\\') {
        _snwprintf(t, 40, L"%s ", TR(L"Net"));
        siid = SIID_SERVERSHARE;
    } else {
        wchar_t root[4] = {(wchar_t)towupper((unsigned char)p->path[0]), L':', L'\\', 0};
        _snwprintf(t, 40, L"%c: ", root[0]);
        siid = drive_siid(GetDriveTypeW(root), 0);
    }
    t[39] = 0;
    SetWindowTextW(p->hDrive, t);
    SendMessageW(p->hDrive, BM_SETIMAGE, IMAGE_ICON, (LPARAM)stock_icon(siid));
}

static void drive_menu(int side)
{
    Panel *p = &P[side];
    HMENU m = CreatePopupMenu();
    static wchar_t remote[26][MAX_PATH];
    int restore[26] = {0};
    DWORD have = GetLogicalDrives(), rem = remembered_drives(remote);
    for (int b = 0; b < 26; b++) {
        int present = (have >> b) & 1;
        if (!present && !((rem >> b) & 1)) continue;
        wchar_t d[4] = {(wchar_t)(L'A' + b), L':', L'\\', 0};
        UINT type = present ? GetDriveTypeW(d) : DRIVE_REMOTE;
        if (type == DRIVE_NO_ROOT_DIR) {
            if (!((rem >> b) & 1)) continue;
            type = DRIVE_REMOTE;
            present = 0;
        }
        wchar_t label[MAX_PATH] = L"", item[400], sz[48] = L"";
        int offline = !present;
        if (type == DRIVE_REMOTE) {                 /* \\server\deling – uden at vente på serveren */
            wchar_t dl[3] = {d[0], L':', 0};
            DWORD rl = MAX_PATH;
            DWORD r = present ? WNetGetConnectionW(dl, label, &rl) : ERROR_CONNECTION_UNAVAIL;
            if (r == ERROR_CONNECTION_UNAVAIL) offline = 1;
            if (r != NO_ERROR && !label[0]) wcpy(label, remote[b], MAX_PATH);
            if (offline) wcpy(sz, TR(L"\tikke forbundet"), 48);
        } else GetVolumeInformationW(d, label, 64, NULL, NULL, NULL, NULL, 0);
        restore[b] = offline;
        u64 total, freeb;
        int hasfree = type != DRIVE_REMOTE && drive_space(d, type, &total, &freeb) == 0;   /* netværk: vent ikke på serveren */
        if (hasfree) {
            wchar_t f[32];
            fmt_size_short(freeb, f, 32);
            _snwprintf(sz, 48, TR(L"\t%s fri"), f);
            sz[47] = 0;
        } else if (type == DRIVE_CDROM) wcpy(sz, TR(L"\tingen disk"), 48);
        wchar_t *kind = u2w(drive_kind(type));
        _snwprintf(item, 400, L"&%c:   %s%s%s%s%s", d[0], label, label[0] ? L"  (" : L"", TR(kind), label[0] ? L")" : L"", sz);
        item[399] = 0;
        free(kind);
        MENUITEMINFOW mi = {sizeof mi};
        mi.fMask = MIIM_ID | MIIM_STRING | MIIM_BITMAP;
        mi.wID = IDM_DRIVE_BASE + (UINT)b;
        mi.dwTypeData = item;
        mi.hbmpItem = stock_bmp(drive_siid(type, offline));
        InsertMenuItemW(m, (UINT)GetMenuItemCount(m), TRUE, &mi);
    }
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    static const struct { int csidl; const wchar_t *name; } Q[] = {
        {CSIDL_DESKTOPDIRECTORY, L"Skrive&bord"}, {CSIDL_PERSONAL, L"&Dokumenter"}, {-1, L"&Overførsler"}, {-2, L"One&Drive"}};
    wchar_t qpath[4][MAX_PATH];
    for (int i = 0; i < 4; i++) {
        qpath[i][0] = 0;
        if (Q[i].csidl >= 0) SHGetFolderPathW(NULL, Q[i].csidl, NULL, 0, qpath[i]);
        else if (Q[i].csidl == -1) {
            PWSTR dl = NULL;
            if (SHGetKnownFolderPath(&FOLDERID_Downloads, 0, NULL, &dl) == S_OK) wcpy(qpath[i], dl, MAX_PATH);
            CoTaskMemFree(dl);
        } else {
            wchar_t od[MAX_PATH];
            if (GetEnvironmentVariableW(L"OneDrive", od, MAX_PATH) && GetFileAttributesW(od) != INVALID_FILE_ATTRIBUTES) wcpy(qpath[i], od, MAX_PATH);
        }
        if (qpath[i][0]) AppendMenuW(m, MF_STRING, 9000 + i, Q[i].name);
    }
    AppendMenuW(m, MF_STRING, 9011, L"Denne &pc (alle drev)");
    AppendMenuW(m, MF_STRING, 9010, L"&Netværkssti (\\\\server\\deling)...");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDM_CONNECT, L"Fjernforbindelse...\tCtrl+N");
    if (p->depth) AppendMenuW(m, MF_STRING, IDM_ARCCLOSE, L"Luk arkiv");
    if (!p->conn->islocal && !(p->depth && p->stk[0].conn->islocal)) AppendMenuW(m, MF_STRING, IDM_DISCONNECT, L"Afbryd forbindelse");
    {                                              /* ikoner ved genvejene */
        static const struct { UINT id; int siid; } MI[] = {{9000, SIID_DESKTOPPC}, {9001, SIID_FOLDER}, {9002, SIID_FOLDER},
            {9003, SIID_FOLDER}, {9011, SIID_DESKTOPPC}, {9010, SIID_SERVERSHARE}, {IDM_CONNECT, SIID_WORLD}};
        for (size_t i = 0; i < sizeof MI / sizeof MI[0]; i++) {
            MENUITEMINFOW mi = {sizeof mi};
            mi.fMask = MIIM_BITMAP;
            mi.hbmpItem = stock_bmp(MI[i].siid);
            SetMenuItemInfoW(m, MI[i].id, FALSE, &mi);
        }
    }
    RECT r;
    GetWindowRect(p->hDrive ? p->hDrive : p->hPath, &r);
    int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN, r.left, r.bottom, 0, g_hwndMain, NULL);
    DestroyMenu(m);
    if (!c) return;
    set_active(side);
    SetFocus(p->hList);
    if (c == IDM_CONNECT) { cmd_connect(); return; }
    if (busy_check()) return;
    if (c == IDM_DISCONNECT) { panel_disconnect(p); return; }
    if (c == IDM_ARCCLOSE) { if (!busy_check()) arc_leave(p, 1); return; }
    char target[2048];
    if (c >= 9000 && c < 9004) w2ub(qpath[c - 9000], target, sizeof target);
    else if (c == 9011) target[0] = 0;
    else if (c == 9010) {
        wchar_t unc[600] = L"\\\\";
        if (!dlg_input(g_hwndMain, L"Netværkssti", L"Skriv stien til en netværksdeling, fx \\\\nas\\fotos – eller kun \\\\nas for at se delingerne:",
                       unc, 600, 0) || wcslen(unc) < 3) return;
        for (wchar_t *q = unc; *q; q++) if (*q == L'/') *q = L'\\';
        if (unc[0] != L'\\' || unc[1] != L'\\') { msg_info(g_hwndMain, L"Netværkssti", L"En netværkssti starter med \\\\ – fx \\\\nas\\fotos."); return; }
        size_t ul = wcslen(unc);
        while (ul > 2 && unc[ul - 1] == L'\\') unc[--ul] = 0;
        w2ub(unc, target, sizeof target);
        applogx(LC_NAV, LOG_INFO, "Netværkssti åbnet: %ls", unc);
    } else {
        int b = c - IDM_DRIVE_BASE;
        if (b < 0 || b >= 26) return;
        if (restore[b]) {                          /* gemt netværksdrev, der ikke er forbundet: lad Windows forbinde */
            wchar_t dev[3] = {(wchar_t)(L'A' + b), L':', 0};
            set_status(L"Forbinder netværksdrev %c: ...", 'A' + b);
            HCURSOR oc = SetCursor(LoadCursorW(NULL, IDC_WAIT));
            DWORD rr = WNetRestoreSingleConnectionW(g_hwndMain, dev, TRUE);   /* Windows spørger selv om kode */
            SetCursor(oc);
            if (rr != NO_ERROR) {
                applogx(LC_NAV, LOG_WARN, "Netværksdrev %c: kunne ikke forbindes (fejl %lu)", 'A' + b, (unsigned long)rr);
                if (rr != ERROR_CANCELLED) {
                    wchar_t t[400];
                    _snwprintf(t, 400, TR(L"Netværksdrevet %c: (%s) kunne ikke forbindes.\n\nEr du på netværket (evt. VPN), og findes serveren stadig?"),
                               'A' + b, remote[b][0] ? remote[b] : L"?");
                    t[399] = 0;
                    msg_info(g_hwndMain, L"Netværksdrev", t);
                }
                set_status(L"");
                return;
            }
            applogx(LC_NAV, LOG_INFO, "Netværksdrev %c: forbundet (%ls)", 'A' + b, remote[b]);
        }
        target[0] = (char)('A' + b);
        target[1] = ':';
        target[2] = '\\';
        target[3] = 0;
    }
    if (!p->conn->islocal) panel_disconnect(p);
    panel_load(p, target, NULL);
}

/* et drev er sat i eller taget ud (USB, SD, netværk): opdatér drevlisten / forlad et fjernet drev */
static void drives_changed(DWORD mask, int arrived)
{
    for (int b = 0; b < 26; b++) {
        if (!(mask & (1u << b))) continue;
        wchar_t root[4] = {(wchar_t)(L'A' + b), L':', L'\\', 0};
        wchar_t *kind = u2w(drive_kind(arrived ? GetDriveTypeW(root) : DRIVE_REMOVABLE));
        applogx(LC_FILE, LOG_INFO, "Drev %c: %s%s%ls%s", 'A' + b, arrived ? "tilsluttet" : "fjernet", arrived ? " (" : "",
                arrived ? kind : L"", arrived ? ")" : "");
        free(kind);
    }
    for (int i = 0; i < 2; i++) {
        Panel *p = &P[i];
        if (!p->conn->islocal) continue;
        if (!p->path[0]) { if (!g_job) panel_reload(p, NULL); continue; }
        int b = toupper((unsigned char)p->path[0]) - 'A';
        if (!arrived && p->path[1] == ':' && b >= 0 && b < 26 && (mask & (1u << b)) && !g_job) {
            panel_load(p, "", NULL);
            set_status(L"Drev %c: blev fjernet – viser drevlisten", 'A' + b);
        }
    }
}

/* hjælpen ligger i sprog\hjaelp-da.txt / hilfe-de.txt / help-en.txt (bygget ind i exe-filen) */
static void show_help(void)
{
    char *h = lang_resource(IDR_HELP_DA, IDR_HELP_DE, IDR_HELP_EN, NULL);
    if (!h) return;
    wchar_t *w = u2w(h), dir[MAX_PATH];
    free(h);
    app_dir(dir, MAX_PATH);
    /* {VERSION} og %APPDATA%\OneSFTP erstattes med det, der gælder på denne pc */
    const wchar_t *keys[2] = {L"{VERSION}", L"%APPDATA%\\OneSFTP"};
    const wchar_t *vals[2] = {APP_VER, dir};
    for (int k = 0; k < 2; k++) {
        size_t kl = wcslen(keys[k]), vl = wcslen(vals[k]), n = 0;
        for (wchar_t *q = wcsstr(w, keys[k]); q; q = wcsstr(q + kl, keys[k])) n++;
        if (!n) continue;
        wchar_t *o = malloc((wcslen(w) + n * vl + 1) * sizeof(wchar_t)), *d = o;
        for (wchar_t *s = w;;) {
            wchar_t *q = wcsstr(s, keys[k]);
            if (!q) { wcscpy(d, s); break; }
            memcpy(d, s, (size_t)(q - s) * sizeof(wchar_t));
            d += q - s;
            memcpy(d, vals[k], vl * sizeof(wchar_t));
            d += vl;
            s = q + kl;
        }
        free(w);
        w = o;
    }
    dlg_text(g_hwndMain, L"OneSFTP – hjælp og tastatur", w, 0);
    free(w);
}


/* ================= Tema ================= */
static void apply_theme(void)
{
    if (!g_hwndMain || !g_hStatus) return;
    theme_init(g_set.theme);
    theme_window(g_hwndMain);
    for (int i = 0; i < 2; i++) {
        theme_control(P[i].hList, TC_LIST);
        if (g_hQV[i]) theme_control(g_hQV[i], TC_EDIT);
        if (g_hQI[i]) img_setbg(g_hQI[i], g_th.panelBg);           /* billeder i hurtigvisningen */
        theme_control(P[i].hPath, TC_EDIT);
        theme_control(P[i].hDrive, TC_BUTTON);
        InvalidateRect(P[i].hInfo, NULL, TRUE);
    }
    for (int i = 0; i < 8; i++) theme_control(g_hFbar[i], TC_BUTTON);
    tb_restyle();
    theme_control(g_hStatus, TC_STATUS);
    if (g_hProg) theme_dialog(g_hProg);
    HMENU mb = GetMenu(g_hwndMain);
    CheckMenuRadioItem(mb, IDM_THEME_LIGHT, IDM_THEME_USER, g_set.theme == TH_USER ? IDM_THEME_USER : IDM_THEME_LIGHT + g_set.theme,
                       MF_BYCOMMAND);
    DrawMenuBar(g_hwndMain);
    sb_text(0, g_sbtext[0]);
    sb_text(1, g_sbtext[1]);
    RedrawWindow(g_hwndMain, NULL, NULL, RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
}

/* efter Indstillinger eller import: brug de nye værdier med det samme */
static void rebuild_columns(Panel *p);
static void settings_changed(int oldTheme, int imported)
{
    tls_set13(g_set.allowTls13);
    tls_set_policy(g_set.tls13Only, g_set.strictRevocation);
    log_disk(g_set.logToDisk && vault_level() != VL_FULL);
    (void)oldTheme;
    apply_theme();                                    /* tema, accentfarve og farve efter filtype */
    if (g_set.snd[0] || g_set.snd[1] || g_set.snd[2] || g_set.snd[3] || g_set.snd[4]) sound_register();
    if (!g_set.quickView && g_qvOn) qv_toggle();
    tabs_apply();
    tb_reload();                                      /* ikonlinjen: knapper, størrelse, tekst, til/fra */
    toolbar_show();
    {                                                 /* menuerne viser kun de ekstra funktioner, der er slået til */
        HMENU old = GetMenu(g_hwndMain), m = LoadMenuW(g_hInst, MAKEINTRESOURCEW(IDR_MENU));
        if (m) { menu_prepare(m); SetMenu(g_hwndMain, m); if (old) DestroyMenu(old); }
        menu_states();
        DrawMenuBar(g_hwndMain);
    }
    if (imported)                                     /* kolonner og sortering kan også være importeret */
        for (int i = 0; i < 2; i++) {
            rebuild_columns(&P[i]);
            P[i].sortCol = g_set.sortCol[P[i].id];
            P[i].sortDesc = g_set.sortDesc[P[i].id];
        }
    CheckMenuItem(GetMenu(g_hwndMain), IDM_HIDDEN, g_set.showHidden ? MF_CHECKED : MF_UNCHECKED);
    if (!g_job) { panel_reload(&P[0], NULL); panel_reload(&P[1], NULL); }
}

/* ================= Lyd og Windows-besked efter et job ================= */
static int is_transfer(int t) { return t == J_COPY || t == J_ARCNEW || t == J_SYNCRUN; }

static void job_feedback(Job *j, int cancelled)
{
    if (j->type == J_KEEPALIVE || j->type == J_PEEK) return;
    if (j->type == J_CONNECT) { sound_play(j->result ? 1 : 2, 0); return; }
    if (cancelled) return;
    if (j->result && !j->silent) sound_play(1, 0);
    else if (!j->result && is_transfer(j->type)) sound_play(0, 0);
    if (!is_transfer(j->type) || !g_set.notify) return;
    DWORD ms = GetTickCount() - j->started;
    if (ms < 10000 || (!IsIconic(g_hwndMain) && GetForegroundWindow() == g_hwndMain)) return;
    wchar_t t[300], d[40];
    _snwprintf(d, 40, L"%lu:%02lu", (unsigned long)(ms / 60000), (unsigned long)((ms / 1000) % 60));
    if (j->result) _snwprintf(t, 300, TR(L"Overførslen gav fejl efter %s – se OneSFTP."), d);
    else _snwprintf(t, 300, TR(L"%d fil(er) overført på %s."), j->okcount, d);
    t[299] = 0;
    notify_show(g_hwndMain, TR(j->result ? L"OneSFTP: fejl" : L"OneSFTP: overførsel færdig"), t);
}

/* ================= Faneblade (Indstillinger → Ekstra funktioner) ================= */
typedef struct TabSt {
    Conn *conn;
    char path[1024], localPath[1024], focus[512];
    int sortCol, sortDesc, depth;
    ArcFrame stk[4];
    wchar_t lazySite[128];         /* husket server-faneblad: forbindes først, når der klikkes på det */
    char lazyPath[1024];
} TabSt;
#define MAXTABS 16
static TabSt g_tabs[2][MAXTABS];
static int g_ntab[2] = {1, 1}, g_ctab[2];

static void tab_label_text(Conn *c, const char *path, int depth, const ArcFrame *stk, wchar_t *out, int cap)
{
    wchar_t *w = u2w(path);
    const wchar_t *last = w;
    for (const wchar_t *q = w; *q; q++) if ((*q == L'\\' || *q == L'/') && q[1]) last = q + 1;
    if (depth > 0 && c->isarchive) {
        wchar_t *an = u2w(stk[depth - 1].name);
        if (!wcscmp(w, L"/")) _snwprintf(out, cap, L"%s", an);
        else _snwprintf(out, cap, L"%s › %s", an, last);
        free(an);
    } else if (c->islocal) {
        if (!w[0]) wcpy(out, TR(L"Drev"), cap);
        else if (wcslen(w) <= 3 && w[1] == L':') _snwprintf(out, cap, L"%c:", w[0]);
        else _snwprintf(out, cap, L"%s", last);
    } else {
        const wchar_t *who = c->site.name[0] ? c->site.name : c->site.host;
        if (!wcscmp(w, L"/") || !w[0]) _snwprintf(out, cap, L"%s", who);
        else _snwprintf(out, cap, L"%s: %s", who, last);
    }
    out[cap - 1] = 0;
    size_t l = wcslen(out);
    if (l > 30) wcscpy(out + 28, L"…");
    free(w);
}

static void tab_set_text(int side, int k, const wchar_t *t)
{
    TCITEMW it;
    memset(&it, 0, sizeof it);
    it.mask = TCIF_TEXT;
    it.pszText = (wchar_t *)t;
    TabCtrl_SetItem(g_hTab[side], k, &it);
}

static void tab_label_update(Panel *p)
{
    if (!g_hTab[p->id] || !g_set.tabs) return;
    wchar_t t[80];
    tab_label_text(p->conn, p->path, p->depth, p->stk, t, 80);
    tab_set_text(p->id, g_ctab[p->id], t);
}

static void tab_save(Panel *p, TabSt *t)
{
    t->conn = p->conn;
    scpy(t->path, p->path, sizeof t->path);
    scpy(t->localPath, p->localPath, sizeof t->localPath);
    t->sortCol = p->sortCol;
    t->sortDesc = p->sortDesc;
    t->depth = p->depth;
    memcpy(t->stk, p->stk, sizeof t->stk);
    RFile *f = panel_file(p, panel_cursor(p));
    scpy(t->focus, f ? f->name : "", sizeof t->focus);
}

/* vis faneblad k i panelet (uden at gemme det, der var der) */
static void tab_load(int side, int k)
{
    Panel *p = &P[side];
    TabSt *t = &g_tabs[side][k];
    g_ctab[side] = k;
    p->conn = t->conn;
    p->depth = t->depth;
    memcpy(p->stk, t->stk, sizeof p->stk);
    scpy(p->localPath, t->localPath, sizeof p->localPath);
    p->sortCol = t->sortCol;
    p->sortDesc = t->sortDesc;
    RList empty = {0};
    panel_set_list(p, t->path, &empty, NULL);         /* tomt, indtil mappen er hentet */
    panel_load(p, t->path, t->focus[0] ? t->focus : NULL);
    panel_drivebtn(p);
    TabCtrl_SetCurSel(g_hTab[side], k);
    update_title();
}

static void tab_show(int side, int k);
static void tab_activate(int side, int k)
{
    if (k == g_ctab[side] || k < 0 || k >= g_ntab[side]) return;
    if (busy_check()) { TabCtrl_SetCurSel(g_hTab[side], g_ctab[side]); return; }
    tab_save(&P[side], &g_tabs[side][g_ctab[side]]);
    tab_show(side, k);
}

/* vis faneblad k (det viste er allerede gemt); et husket server-faneblad forbindes nu */
static void tab_show(int side, int k)
{
    TabSt *t = &g_tabs[side][k];
    if (t->lazySite[0]) {                                /* husket server: forbind nu */
        wchar_t site[128];
        char path[1024];
        wcpy(site, t->lazySite, 128);
        scpy(path, t->lazyPath, sizeof path);
        t->lazySite[0] = 0;
        t->lazyPath[0] = 0;
        tab_load(side, k);                               /* lokal pladsholder, til forbindelsen er oprettet */
        tabs_rebuild(side);
        set_active(side);
        Site st;
        if (site_load(site, &st)) {
            msg_info(g_hwndMain, L"Faneblade", L"Forbindelsen findes ikke længere i Site Manager.");
            return;
        }
        if (path[0]) {
            wchar_t *w = u2w(path);
            wcpy(st.rdir, w, 512);
            free(w);
            scpy(g_favPend, path, sizeof g_favPend);
        }
        g_connTarget = side;
        do_connect(&st);
        g_connTarget = -1;
        SecureZeroMemory(st.pass, sizeof st.pass);
        return;
    }
    tab_load(side, k);
    set_active(side);
    SetFocus(P[side].hList);
}

/* luk forbindelser og arkiver i et faneblad, der ikke vises */
static void tab_release(TabSt *t)
{
    while (t->depth > 0) {
        Conn *c = t->conn;
        watch_remove_conn(c);
        if (c->priv) c->ops->disconnect(c);
        free(c);
        t->depth--;
        t->conn = t->stk[t->depth].conn;
    }
    if (t->conn && !t->conn->islocal) {
        watch_remove_conn(t->conn);
        applogx(LC_CONN, LOG_INFO, "Forbindelsen til %ls i et lukket faneblad er afbrudt", t->conn->site.host);
        if (t->conn->priv) t->conn->ops->disconnect(t->conn);
        free(t->conn);
        sound_play(3, 0);
    }
    t->conn = &g_localConn;
}

static void tabs_rebuild(int side)
{
    TabCtrl_DeleteAllItems(g_hTab[side]);
    for (int k = 0; k < g_ntab[side]; k++) {
        wchar_t t[80];
        TabSt *s = &g_tabs[side][k];
        if (k == g_ctab[side]) tab_label_text(P[side].conn, P[side].path, P[side].depth, P[side].stk, t, 80);
        else if (s->lazySite[0]) {                      /* ikke forbundet endnu */
            wchar_t *w = u2w(s->lazyPath);
            const wchar_t *last = w;
            for (const wchar_t *q = w; *q; q++) if ((*q == L'/' || *q == L'\\') && q[1]) last = q + 1;
            if (!wcscmp(w, L"/") || !w[0]) _snwprintf(t, 80, L"○ %s", s->lazySite);
            else _snwprintf(t, 80, L"○ %s: %s", s->lazySite, last);
            t[79] = 0;
            if (wcslen(t) > 30) wcscpy(t + 28, L"…");
            free(w);
        } else tab_label_text(s->conn, s->path, s->depth, s->stk, t, 80);
        TCITEMW it;
        memset(&it, 0, sizeof it);
        it.mask = TCIF_TEXT;
        it.pszText = t;
        TabCtrl_InsertItem(g_hTab[side], k, &it);
    }
    TabCtrl_SetCurSel(g_hTab[side], g_ctab[side]);
}

static void layout(void);
/* Indstillinger ændret: vis/skjul fanebladene (slås de fra, lukkes de ekstra) */
static void tabs_apply(void)
{
    for (int side = 0; side < 2; side++) {
        if (!g_set.tabs && g_ntab[side] > 1) {
            for (int k = 0; k < g_ntab[side]; k++) if (k != g_ctab[side]) tab_release(&g_tabs[side][k]);
            g_ntab[side] = 1;
            g_ctab[side] = 0;
        }
        if (g_hTab[side]) {
            if (g_set.tabs) tabs_rebuild(side);
            ShowWindow(g_hTab[side], g_set.tabs ? SW_SHOW : SW_HIDE);
        }
    }
    layout();
}

static void tab_new(void)
{
    Panel *p = AP();
    int side = p->id;
    if (busy_check()) return;
    if (g_ntab[side] >= MAXTABS) { msg_info(g_hwndMain, L"Faneblade", L"Højst 16 faneblade pr. panel."); return; }
    tab_save(p, &g_tabs[side][g_ctab[side]]);
    int k = g_ntab[side]++;
    TabSt *t = &g_tabs[side][k];
    memset(t, 0, sizeof *t);
    t->conn = &g_localConn;                              /* nyt faneblad: samme lokale mappe */
    scpy(t->path, p->conn->islocal ? p->path : p->localPath, sizeof t->path);
    scpy(t->localPath, t->path, sizeof t->localPath);
    t->sortCol = p->sortCol;
    t->sortDesc = p->sortDesc;
    tabs_rebuild(side);
    tab_load(side, k);
    SetFocus(p->hList);
}

static void tab_close_at(int side, int k)
{
    if (g_ntab[side] <= 1 || busy_check()) return;
    Panel *p = &P[side];
    if (k == g_ctab[side]) {
        TabSt dead;
        tab_save(p, &dead);
        int nk = k + 1 < g_ntab[side] ? k + 1 : k - 1;
        tab_load(side, nk);                              /* panellet viser nu naboen … */
        tab_release(&dead);                              /* … så det lukkede kan frigives */
    } else tab_release(&g_tabs[side][k]);
    memmove(&g_tabs[side][k], &g_tabs[side][k + 1], sizeof(TabSt) * (size_t)(g_ntab[side] - k - 1));
    g_ntab[side]--;
    if (g_ctab[side] > k) g_ctab[side]--;
    tabs_rebuild(side);
    update_title();
}

static void tab_close(void) { tab_close_at(g_active, g_ctab[g_active]); }

/* luk alle andre faneblade end k (k vises bagefter) */
static void tab_close_others(int side, int k)
{
    if (g_ntab[side] <= 1 || k < 0 || k >= g_ntab[side] || busy_check()) return;
    int cur = g_ctab[side];
    if (k != cur) {
        tab_save(&P[side], &g_tabs[side][cur]);      /* det viste gemmes, så det kan frigives som de andre */
        TabSt keep = g_tabs[side][k];
        if (keep.lazySite[0]) {                      /* husket server: vis en lokal pladsholder først */
            g_tabs[side][k].lazySite[0] = 0;
            g_tabs[side][k].lazyPath[0] = 0;
        }
        tab_load(side, k);
        g_tabs[side][k] = keep;
    }
    for (int i = 0; i < g_ntab[side]; i++) if (i != k) tab_release(&g_tabs[side][i]);
    if (k) g_tabs[side][0] = g_tabs[side][k];
    g_ntab[side] = 1;
    g_ctab[side] = 0;
    tabs_rebuild(side);
    update_title();
    if (g_tabs[side][0].lazySite[0]) tab_show(side, 0);        /* husket server: forbind nu */
    else {
        set_active(side);
        SetFocus(P[side].hList);
    }
}

/* nyt faneblad med samme sted som faneblad k, lige efter det. Servere fra Site Manager
   får deres egen, nye forbindelse; andre servere og arkiver åbner mappen, de ligger i, lokalt. */
static void tab_duplicate(int side, int k)
{
    if (k < 0 || k >= g_ntab[side] || busy_check()) return;
    if (g_ntab[side] >= MAXTABS) { msg_info(g_hwndMain, L"Faneblade", L"Højst 16 faneblade pr. panel."); return; }
    Panel *p = &P[side];
    tab_save(p, &g_tabs[side][g_ctab[side]]);
    TabSt src = g_tabs[side][k], *t;
    memmove(&g_tabs[side][k + 2], &g_tabs[side][k + 1], sizeof(TabSt) * (size_t)(g_ntab[side] - k - 1));
    g_ntab[side]++;
    if (g_ctab[side] > k) g_ctab[side]++;
    t = &g_tabs[side][k + 1];
    memset(t, 0, sizeof *t);
    t->conn = &g_localConn;
    t->sortCol = src.sortCol;
    t->sortDesc = src.sortDesc;
    Conn *base = src.depth > 0 ? src.stk[0].conn : src.conn;
    const char *bpath = src.depth > 0 ? src.stk[0].path : src.path;
    if (src.lazySite[0]) {                           /* husket server, ikke forbundet endnu */
        wcpy(t->lazySite, src.lazySite, 128);
        scpy(t->lazyPath, src.lazyPath, sizeof t->lazyPath);
    } else if (base && !base->islocal && base->site.name[0]) {
        wcpy(t->lazySite, base->site.name, 128);
        scpy(t->lazyPath, bpath, sizeof t->lazyPath);
    } else if (base && base->islocal) {
        scpy(t->path, bpath, sizeof t->path);
        scpy(t->focus, src.depth > 0 ? src.stk[0].name : src.focus, sizeof t->focus);
    } else {
        scpy(t->path, src.localPath, sizeof t->path);
        set_status(L"Serveren findes ikke i Site Manager – det nye faneblad viser den lokale mappe");
    }
    if (t->lazySite[0]) scpy(t->path, src.localPath, sizeof t->path);   /* pladsholder, til forbindelsen er oprettet */
    scpy(t->localPath, t->path, sizeof t->localPath);
    tabs_rebuild(side);
    tab_show(side, k + 1);
    if (!g_tabs[side][k + 1].lazySite[0]) SetFocus(p->hList);
}

/* højreklik på et faneblad */
static void tab_menu(int side)
{
    TCHITTESTINFO ht = {{0, 0}, 0};
    POINT pt;
    GetCursorPos(&pt);
    ht.pt = pt;
    ScreenToClient(g_hTab[side], &ht.pt);
    int k = TabCtrl_HitTest(g_hTab[side], &ht);
    if (k < 0) return;
    HMENU m = CreatePopupMenu();
    UINT more = g_ntab[side] > 1 ? MF_STRING : MF_STRING | MF_GRAYED;
    AppendMenuW(m, more, 1, TR(L"&Luk\tCtrl+W"));
    AppendMenuW(m, more, 2, TR(L"Luk &andre"));
    AppendMenuW(m, g_ntab[side] < MAXTABS ? MF_STRING : MF_STRING | MF_GRAYED, 3, TR(L"&Dupliker"));
    int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_hwndMain, NULL);
    DestroyMenu(m);
    if (c == 1) tab_close_at(side, k);
    else if (c == 2) tab_close_others(side, k);
    else if (c == 3) tab_duplicate(side, k);
}

static void tab_cycle(int dir)
{
    int side = g_active, n = g_ntab[side];
    if (n > 1) tab_activate(side, (g_ctab[side] + dir + n) % n);
}

/* ved lukning: frigiv alle faneblade, der ikke vises */
static void tabs_release_all(void)
{
    for (int side = 0; side < 2; side++)
        for (int k = 0; k < g_ntab[side]; k++)
            if (k != g_ctab[side]) tab_release(&g_tabs[side][k]);
}

/* ---- faneblade huskes ved genstart ----
   Gemmes som "L<tab>mappe" (lokalt) eller "R<tab>site<tab>mappe" (server fra Site Manager).
   Inde i et arkiv huskes mappen, arkivet ligger i. Servere uden navn i Site Manager huskes som lokal mappe. */
static void tab_entry(Conn *c, const char *path, const char *localPath, int depth, const ArcFrame *stk,
                      const wchar_t *lazySite, const char *lazyPath, wchar_t *out, int cap)
{
    out[0] = 0;
    if (lazySite && lazySite[0]) {
        wchar_t *w = u2w(lazyPath);
        _snwprintf(out, cap, L"R\t%s\t%s", lazySite, w);
        free(w);
    } else {
        if (depth > 0) { path = stk[0].path; c = stk[0].conn; }
        if (!c->islocal && c->site.name[0]) {
            wchar_t *w = u2w(path);
            _snwprintf(out, cap, L"R\t%s\t%s", c->site.name, w);
            free(w);
        } else {
            wchar_t *w = u2w(c->islocal ? path : localPath);
            _snwprintf(out, cap, L"L\t%s", w);
            free(w);
        }
    }
    out[cap - 1] = 0;
}

static void tabs_save(void)
{
    for (int side = 0; side < 2; side++) {
        for (int k = 0; k < MAXTABS; k++) g_set.tabSave[side][k][0] = 0;
        g_set.tabCur[side] = 0;
        if (!g_set.tabs || g_set.clearHistory) continue;
        for (int k = 0; k < g_ntab[side]; k++) {
            if (k == g_ctab[side]) {
                Panel *p = &P[side];
                tab_entry(p->conn, p->path, p->localPath, p->depth, p->stk, NULL, NULL, g_set.tabSave[side][k], 700);
            } else {
                TabSt *t = &g_tabs[side][k];
                tab_entry(t->conn, t->path, t->localPath, t->depth, t->stk, t->lazySite, t->lazyPath, g_set.tabSave[side][k], 700);
            }
        }
        g_set.tabCur[side] = g_ctab[side];
    }
}

/* ved start: genskab fanebladene. Lokale mapper åbnes, servere venter på et klik. */
static void tabs_restore(void)
{
    if (!g_set.tabs) return;
    for (int side = 0; side < 2; side++) {
        int n = 0;
        TabSt *v = g_tabs[side];
        for (int k = 0; k < MAXTABS; k++) {
            wchar_t *e = g_set.tabSave[side][k];
            if (!e[0] || e[1] != L'\t') continue;
            TabSt *t = &v[n];
            memset(t, 0, sizeof *t);
            t->conn = &g_localConn;
            t->sortCol = P[side].sortCol;
            t->sortDesc = P[side].sortDesc;
            if (e[0] == L'L') {
                w2ub(e + 2, t->path, sizeof t->path);
                scpy(t->localPath, t->path, sizeof t->localPath);
            } else if (e[0] == L'R') {
                const wchar_t *tab = wcschr(e + 2, L'\t');
                if (!tab || tab == e + 2 || tab - (e + 2) >= 128) continue;
                wmemcpy(t->lazySite, e + 2, (size_t)(tab - (e + 2)));
                t->lazySite[tab - (e + 2)] = 0;
                w2ub(tab + 1, t->lazyPath, sizeof t->lazyPath);
                scpy(t->path, P[side].path, sizeof t->path);           /* pladsholder: panelets lokale mappe */
                scpy(t->localPath, P[side].path, sizeof t->localPath);
            } else continue;
            if (k == g_set.tabCur[side]) g_ctab[side] = n;
            n++;
        }
        if (!n) continue;
        int cur = g_ctab[side] < n ? g_ctab[side] : 0;
        if (v[cur].lazySite[0]) {                       /* aktivt faneblad var en server: vis første lokale */
            cur = -1;
            for (int k = 0; k < n; k++) if (!v[k].lazySite[0]) { cur = k; break; }
            if (cur < 0) {                              /* kun servere: læg panelets mappe forrest */
                if (n >= MAXTABS) n = MAXTABS - 1;
                memmove(&v[1], &v[0], sizeof(TabSt) * (size_t)n);
                memset(&v[0], 0, sizeof v[0]);
                v[0].conn = &g_localConn;
                scpy(v[0].path, P[side].path, sizeof v[0].path);
                scpy(v[0].localPath, P[side].path, sizeof v[0].localPath);
                v[0].sortCol = P[side].sortCol;
                v[0].sortDesc = P[side].sortDesc;
                n++;
                cur = 0;
            }
        }
        g_ntab[side] = n;
        tab_load(side, cur);
        tabs_rebuild(side);
    }
}

/* livstegn til forbindelser i skjulte faneblade, så serveren ikke lukker dem */
static int keep_queued(Conn *c)
{
    for (int i = 0; i < g_nq; i++) if (g_queue[i]->type == J_KEEPALIVE && g_queue[i]->src == c) return 1;
    return g_job && g_job->type == J_KEEPALIVE && g_job->src == c;
}

static void tabs_keepalive(void)
{
    if (!g_set.tabs) return;
    for (int side = 0; side < 2; side++)
        for (int k = 0; k < g_ntab[side]; k++) {
            if (k == g_ctab[side]) continue;
            TabSt *t = &g_tabs[side][k];
            Conn *kc = t->depth ? t->stk[0].conn : t->conn;
            if (!kc || kc->islocal || !kc->connected || kc->lost || !kc->ops->keepalive || keep_queued(kc)) continue;
            Job *j = job_new(J_KEEPALIVE);
            j->src = kc;
            j->panel = side;
            j->silent = 1;
            submit(j);
        }
}

/* ================= Skriftstørrelse i panelerne (Ctrl+hjul) ================= */
static void make_font(void);
static void apply_fonts(void);
static void list_zoom(int delta)
{
    int z = g_set.listZoom + delta;
    if (z < 70) z = 70;
    if (z > 200) z = 200;
    if (z == g_set.listZoom) return;
    g_set.listZoom = z;
    make_font();
    apply_fonts();
    set_status(TR(L"Skrift i panelerne: %d %%"), z);
}

/* ================= Hurtigvisning (Ctrl+Q) ================= */
static char g_qvWant[1200];

static void qv_info(int side, const wchar_t *t) { SetWindowTextW(P[side].hInfo, t); }

static void qv_retarget(void)
{
    for (int i = 0; i < 2; i++) {
        if (!g_hQV[i]) continue;
        int show = g_qvOn && i != g_active;
        ShowWindow(g_hQV[i], show && !g_qvImg[i] ? SW_SHOW : SW_HIDE);
        if (g_hQI[i]) ShowWindow(g_hQI[i], show && g_qvImg[i] ? SW_SHOW : SW_HIDE);
        ShowWindow(P[i].hList, show ? SW_HIDE : SW_SHOW);
        if (!show) panel_info(&P[i]);
    }
    if (g_qvOn) qv_schedule();
}

static void qv_schedule(void)
{
    if (g_qvOn) SetTimer(g_hwndMain, TIMER_QV, 150, NULL);
}

static void qv_toggle(void)
{
    g_qvOn = !g_qvOn;
    qv_retarget();
    CheckMenuItem(GetMenu(g_hwndMain), IDM_QUICKVIEW, g_qvOn ? MF_CHECKED : MF_UNCHECKED);
    if (!g_qvOn) { SetWindowTextW(g_hQV[1 - g_active], L""); qv_mode(1 - g_active, 0); }
}

/* skift hurtigvisningen mellem tekst og billede */
static void qv_mode(int side, int img)
{
    if (!img && g_hQI[side]) img_set(g_hQI[side], NULL, g_th.panelBg);
    if (g_qvImg[side] == img) return;
    g_qvImg[side] = img;
    if (g_qvOn && side != g_active) {
        ShowWindow(g_hQV[side], img ? SW_HIDE : SW_SHOW);
        if (g_hQI[side]) ShowWindow(g_hQI[side], img ? SW_SHOW : SW_HIDE);
    }
}

/* billede? (PNG/JPEG/GIF/BMP, genkendt på indholdet) → vis det og returnér 1 */
static int qv_image(int side, const char *b, int n, const char *name, u64 size)
{
    if (!g_hQI[side] || !img_kind((const unsigned char *)b, (size_t)n)) return 0;
    int w = 0, h = 0;
    HBITMAP bmp = img_decode(b, (size_t)n, &w, &h);
    if (!bmp) return 0;
    qv_mode(side, 1);
    img_set(g_hQI[side], bmp, g_th.panelBg);
    wchar_t sz[40], t[600], *nm = u2w(name);
    fmt_size_short(size, sz, 40);
    _snwprintf(t, 600, TR(L"Hurtigvisning: %s (%s) – billede %d × %d"), nm, sz, w, h);
    t[599] = 0;
    qv_info(side, t);
    free(nm);
    return 1;
}

/* vis indholdet: tekst (UTF-8 eller Windows' tegnsæt) eller hex for binære filer */
static void qv_show(int side, const char *b, int n, const char *name, u64 size, int truncated)
{
    if (!truncated && qv_image(side, b, n, name, size)) return;
    qv_mode(side, 0);
    int bin = 0;
    for (int i = 0; i < n && i < 8192; i++) if (!b[i]) { bin = 1; break; }
    wchar_t *out = NULL;
    if (!bin) {
        int off = n >= 3 && (unsigned char)b[0] == 0xEF && (unsigned char)b[1] == 0xBB && (unsigned char)b[2] == 0xBF ? 3 : 0;
        UINT cp = CP_UTF8;
        int wl = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, b + off, n - off, NULL, 0);
        if (wl <= 0 && n - off > 0) {
            int cut = n - off;                       /* en afskåret UTF-8-sekvens til sidst er ok */
            while (cut > 0 && cut > n - off - 4 && ((unsigned char)b[off + cut - 1] & 0xC0) == 0x80) cut--;
            if (cut > 0 && (unsigned char)b[off + cut - 1] >= 0xC0) cut--;
            wl = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, b + off, cut, NULL, 0);
            if (wl > 0) n = off + cut;
            else { cp = CP_ACP; wl = MultiByteToWideChar(CP_ACP, 0, b + off, n - off, NULL, 0); }
        }
        wchar_t *w = calloc((size_t)wl + 1, sizeof(wchar_t));
        if (wl > 0) MultiByteToWideChar(cp, 0, b + off, n - off, w, wl);
        out = calloc((size_t)wl * 2 + 2, sizeof(wchar_t));      /* \n -> \r\n */
        int o = 0;
        for (int i = 0; i < wl; i++) {
            wchar_t c = w[i];
            if (c == L'\r') continue;
            if (c == L'\n') { out[o++] = L'\r'; out[o++] = L'\n'; continue; }
            if (c < 0x20 && c != L'\t') c = L'·';
            out[o++] = c;
        }
        free(w);
    } else {
        int m = n < 4096 ? n : 4096;
        out = calloc((size_t)(m / 16 + 2) * 80, sizeof(wchar_t));
        int o = 0;
        for (int i = 0; i < m; i += 16) {
            o += swprintf(out + o, 80, L"%08X  ", i);
            for (int k = 0; k < 16; k++)
                o += i + k < m ? swprintf(out + o, 8, L"%02X ", (unsigned char)b[i + k]) : swprintf(out + o, 8, L"   ");
            out[o++] = L' ';
            for (int k = 0; k < 16 && i + k < m; k++) {
                unsigned char c = (unsigned char)b[i + k];
                out[o++] = c >= 0x20 && c < 0x7F ? (wchar_t)c : L'.';
            }
            out[o++] = L'\r';
            out[o++] = L'\n';
        }
        out[o] = 0;
    }
    SetWindowTextW(g_hQV[side], out ? out : L"");
    free(out);
    wchar_t sz[40], t[600], *nm = u2w(name);
    fmt_size_short(size, sz, 40);
    _snwprintf(t, 600, TR(L"Hurtigvisning: %s (%s)%s"), nm, sz,
               bin ? TR(L" – hex, første 4 KB") : truncated ? TR(L" – første 256 KB") : L"");
    t[599] = 0;
    qv_info(side, t);
    free(nm);
}

static void qv_update(void)
{
    KillTimer(g_hwndMain, TIMER_QV);
    if (!g_qvOn) return;
    Panel *p = AP();
    int side = 1 - g_active;
    RFile *f = panel_file(p, panel_cursor(p));
    if (!f || f->isdir) {
        qv_mode(side, 0);
        SetWindowTextW(g_hQV[side], L"");
        qv_info(side, TR(L"Hurtigvisning: vælg en fil"));
        g_qvWant[0] = 0;
        return;
    }
    char full[2048];
    if (p->conn->islocal && !p->path[0]) return;
    path_join(full, sizeof full, p->path, f->name, psep(p));
    if (p->conn->islocal) {
        wchar_t *w = u2w(full);
        HANDLE h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        free(w);
        if (h == INVALID_HANDLE_VALUE) { qv_mode(side, 0); SetWindowTextW(g_hQV[side], TR(L"Filen kan ikke åbnes.")); return; }
        unsigned char head[16];
        DWORD hn = 0, cap = 256 * 1024;
        if (ReadFile(h, head, sizeof head, &hn, NULL) && img_kind(head, hn) && f->size <= 20u * 1024 * 1024)
            cap = (DWORD)f->size;                       /* billede: hele filen (højst 20 MB) */
        SetFilePointer(h, 0, NULL, FILE_BEGIN);
        char *b = malloc((size_t)cap + 1);
        DWORD n = 0;
        if (!b) { CloseHandle(h); return; }
        ReadFile(h, b, cap, &n, NULL);
        CloseHandle(h);
        qv_show(side, b, (int)n, f->name, f->size, f->size > n);
        free(b);
        return;
    }
    if (f->size > 1024 * 1024) {
        qv_mode(side, 0);
        SetWindowTextW(g_hQV[side], TR(L"Filer over 1 MB på en server eller i et arkiv vises ikke i hurtigvisning (tryk F3)."));
        qv_info(side, TR(L"Hurtigvisning"));
        g_qvWant[0] = 0;
        return;
    }
    if (g_job) { SetTimer(g_hwndMain, TIMER_QV, 500, NULL); return; }   /* vent, til det andet er færdigt */
    snprintf(g_qvWant, sizeof g_qvWant, "%d|%s", p->id, full);
    qv_mode(side, 0);
    SetWindowTextW(g_hQV[side], TR(L"Henter …"));
    Job *j = job_new(J_PEEK);
    {
        const char *dot = strrchr(f->name, '.');                /* billeder: hent hele filen (højst 1 MB) */
        if (dot && (!_stricmp(dot, ".png") || !_stricmp(dot, ".jpg") || !_stricmp(dot, ".jpeg") || !_stricmp(dot, ".gif") ||
                    !_stricmp(dot, ".bmp"))) j->arg2[0] = 'I';
    }
    j->src = p->conn;
    j->panel = p->id;
    j->silent = 1;
    scpy(j->arg, full, sizeof j->arg);
    scpy(j->focus, f->name, sizeof j->focus);
    j->items = calloc(1, sizeof(RFile));
    j->nitems = 1;
    j->items[0] = *f;
    j->items[0].name = xstrdup(f->name);
    submit(j);
}

static void qv_peek_done(Job *j)
{
    char want[1200];
    snprintf(want, sizeof want, "%d|%s", j->panel, j->arg);
    if (!g_qvOn || strcmp(want, g_qvWant)) { qv_schedule(); return; }   /* markøren er flyttet imens */
    int side = 1 - g_active;
    if (j->result) {
        wchar_t *e = u2w(j->err);
        qv_mode(side, 0);
        SetWindowTextW(g_hQV[side], e);
        free(e);
        return;
    }
    qv_show(side, j->output ? j->output : "", j->outlen, j->focus, j->items ? j->items[0].size : (u64)j->outlen,
            j->items && j->items[0].size > (u64)j->outlen);
}

/* ================= Søg efter filer (Alt+F7) =================
   Ikke-modal boks: søger fra mappen i det aktive panel (lokalt, på serveren eller i et arkiv).
   Tekstsøgning i filernes indhold overalt; på servere og i arkiver kun i filer op til 5 MB, som
   læses ind i hukommelsen (aldrig gemmes på disken). Resultaterne kan markeres (Shift/Ctrl+klik,
   Ctrl+A) og kopieres til det andet panel med F5. */
static HWND g_hSearch;
static RList g_srch;                     /* fundne filer (sti i forhold til g_srchBase) */
static Conn *g_srchConn;
static int g_srchSide, g_srchRun;
static char g_srchBase[1024], g_srchSep = '/';

static void search_where(HWND d)
{
    Panel *p = AP();
    wchar_t t[1200], *w = u2w(p->path);
    const wchar_t *who = p->depth ? TR(L"arkiv") : p->conn->islocal ? TR(L"lokalt") : p->conn->site.host;
    _snwprintf(t, 1200, TR(L"Søger i: %s  (%s)"), w[0] ? w : TR(L"(vælg en mappe)"), who);
    t[1199] = 0;
    SetDlgItemTextW(d, IDC_FS_WHERE, t);
    free(w);
}

/* markøren (fokus) i resultatlisten, -1 = ingen */
static int search_caret(HWND d)
{
    int sel = (int)SendDlgItemMessageW(d, IDC_FS_LIST, LB_GETCARETINDEX, 0, 0);
    return sel >= 0 && sel < g_srch.n ? sel : -1;
}

/* F5: kopiér de markerede resultater (eller det under markøren) til det andet panel */
static void search_copy(HWND d)
{
    if (g_srchRun || !g_srch.n) return;
    Panel *s = &P[g_srchSide];
    if (s->conn != g_srchConn) {
        msg_info(d, L"Søg efter filer", L"Panelet viser ikke længere det sted, der blev søgt i. Søg igen.");
        return;
    }
    if (busy_check()) return;
    HWND lb = GetDlgItem(d, IDC_FS_LIST);
    int ns = (int)SendMessageW(lb, LB_GETSELCOUNT, 0, 0);
    int *idx = NULL;
    if (ns > 0) {
        idx = malloc(sizeof(int) * (size_t)ns);
        if (!idx) return;
        ns = (int)SendMessageW(lb, LB_GETSELITEMS, (WPARAM)ns, (LPARAM)idx);
    } else {
        int c = search_caret(d);
        if (c < 0) return;
        idx = malloc(sizeof(int));
        if (!idx) return;
        idx[0] = c;
        ns = 1;
    }
    RFile *items = calloc((size_t)ns, sizeof(RFile));
    int n = 0;
    for (int i = 0; items && i < ns; i++) {
        if (idx[i] < 0 || idx[i] >= g_srch.n) continue;
        items[n] = g_srch.v[idx[i]];
        items[n].name = xstrdup(g_srch.v[idx[i]].name);
        n++;
    }
    free(idx);
    if (!items || !n) { free(items); return; }
    set_active(g_srchSide);
    copy_items_ex(s, &P[1 - g_srchSide], g_srchBase, 1, 0, 0, items, n);
}

static void search_go(HWND d)
{
    int sel = search_caret(d);
    if (sel < 0) return;
    Panel *p = &P[g_srchSide];
    if (p->conn != g_srchConn || busy_check()) {
        if (p->conn != g_srchConn) msg_info(d, L"Søg efter filer", L"Panelet viser ikke længere det sted, der blev søgt i. Søg igen.");
        return;
    }
    const char *rel = g_srch.v[sel].name;
    const char *slash = strrchr(rel, g_srchSep);
    char dir[2048];
    if (slash) {
        char sub[1024];
        size_t l = (size_t)(slash - rel);
        if (l >= sizeof sub) return;
        memcpy(sub, rel, l);
        sub[l] = 0;
        path_join(dir, sizeof dir, g_srchBase, sub, g_srchSep);
    } else scpy(dir, g_srchBase, sizeof dir);
    set_active(g_srchSide);
    panel_load(p, dir, slash ? slash + 1 : rel);
    SetForegroundWindow(g_hwndMain);
    SetFocus(p->hList);
}

static void search_start(HWND d)
{
    if (g_srchRun) { InterlockedExchange(&g_cancel, 1); return; }        /* knappen er "Stop" */
    if (busy_check()) return;
    Panel *p = AP();
    if (p->conn->islocal && !p->path[0]) {
        msg_info(d, L"Søg efter filer", L"Vælg først en mappe eller et drev i panelet.");
        return;
    }
    wchar_t wn[400], wt[400];
    GetDlgItemTextW(d, IDC_FS_NAME, wn, 400);
    GetDlgItemTextW(d, IDC_FS_TEXT, wt, 400);
    if (!wn[0] && !wt[0]) wcscpy(wn, L"*");
    Job *j = job_new(J_SEARCH);
    j->src = p->conn;
    j->panel = p->id;
    j->silent = 1;
    j->move = IsDlgButtonChecked(d, IDC_FS_SUB) == BST_CHECKED;
    scpy(j->arg, p->path, sizeof j->arg);
    w2ub(wn, j->arg2, sizeof j->arg2);
    w2ub(wt, j->focus, sizeof j->focus);
    rlist_free(&g_srch);
    memset(&g_srch, 0, sizeof g_srch);
    g_srchConn = p->conn;
    g_srchSide = p->id;
    g_srchSep = psep(p);
    scpy(g_srchBase, p->path, sizeof g_srchBase);
    SendDlgItemMessageW(d, IDC_FS_LIST, LB_RESETCONTENT, 0, 0);
    SetDlgItemTextW(d, IDC_FS_COUNT, TR(L"Søger … (Stop afbryder)"));
    SetDlgItemTextW(d, IDC_FS_FIND, TR(L"S&top"));
    EnableWindow(GetDlgItem(d, IDC_FS_GO), FALSE);
    EnableWindow(GetDlgItem(d, IDC_FS_COPY), FALSE);
    g_srchRun = 1;
    submit(j);
}

static void search_done(Job *j, int cancelled)
{
    g_srchRun = 0;
    g_srch = j->list;                     /* overtag listen */
    memset(&j->list, 0, sizeof j->list);
    if (!g_hSearch) return;
    HWND lb = GetDlgItem(g_hSearch, IDC_FS_LIST);
    SendMessageW(lb, WM_SETREDRAW, FALSE, 0);
    int wmax = 0;
    HDC dc = GetDC(lb);
    HGDIOBJ of = SelectObject(dc, (HFONT)SendMessageW(lb, WM_GETFONT, 0, 0));
    for (int i = 0; i < g_srch.n; i++) {
        wchar_t *w = u2w(g_srch.v[i].name);
        if (g_srch.v[i].isdir) {
            size_t l = wcslen(w);
            wchar_t *w2 = realloc(w, (l + 3) * sizeof(wchar_t));
            if (w2) { w = w2; w[l] = (wchar_t)g_srchSep; w[l + 1] = 0; }
        }
        SendMessageW(lb, LB_ADDSTRING, 0, (LPARAM)w);
        SIZE sz;
        if (GetTextExtentPoint32W(dc, w, (int)wcslen(w), &sz) && sz.cx > wmax) wmax = sz.cx;
        free(w);
    }
    SelectObject(dc, of);
    ReleaseDC(lb, dc);
    SendMessageW(lb, LB_SETHORIZONTALEXTENT, (WPARAM)(wmax + 20), 0);
    SendMessageW(lb, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(lb, NULL, TRUE);
    if (g_srch.n) { SendMessageW(lb, LB_SETSEL, TRUE, 0); SendMessageW(lb, LB_SETCARETINDEX, 0, FALSE); }
    wchar_t t[200];
    if (j->result && !cancelled) {
        wchar_t *e = u2w(j->err[0] ? j->err : "Søgningen mislykkedes");
        _snwprintf(t, 200, L"%s", e);
        free(e);
    } else if (cancelled) _snwprintf(t, 200, TR(L"Afbrudt – %d fundet indtil da"), g_srch.n);
    else if (g_srch.n >= 5000) _snwprintf(t, 200, TR(L"%d fundet (stoppede ved 5000 – gør søgningen mere præcis)"), g_srch.n);
    else _snwprintf(t, 200, TR(L"%d fundet"), g_srch.n);
    t[199] = 0;
    SetDlgItemTextW(g_hSearch, IDC_FS_COUNT, t);
    SetDlgItemTextW(g_hSearch, IDC_FS_FIND, TR(L"&Søg"));
    EnableWindow(GetDlgItem(g_hSearch, IDC_FS_GO), g_srch.n > 0);
    EnableWindow(GetDlgItem(g_hSearch, IDC_FS_COPY), g_srch.n > 0);
}

static INT_PTR CALLBACK search_proc(HWND d, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_INITDIALOG:
        lang_dialog(d);
        CheckDlgButton(d, IDC_FS_SUB, BST_CHECKED);
        EnableWindow(GetDlgItem(d, IDC_FS_GO), FALSE);
        EnableWindow(GetDlgItem(d, IDC_FS_COPY), FALSE);
        search_where(d);
        return TRUE;
    case WM_ACTIVATE:
        if (LOWORD(w) != WA_INACTIVE && !g_srchRun) search_where(d);     /* panelet kan være skiftet */
        break;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_FS_FIND: search_start(d); return TRUE;
        case IDC_FS_GO: search_go(d); return TRUE;
        case IDC_FS_COPY: search_copy(d); return TRUE;
        case IDC_FS_LIST:
            if (HIWORD(w) == LBN_DBLCLK) search_go(d);
            return TRUE;
        case IDCANCEL:
            if (g_srchRun) InterlockedExchange(&g_cancel, 1);
            DestroyWindow(d);
            return TRUE;
        }
        break;
    case WM_DESTROY:
        g_hSearch = NULL;
        break;
    }
    INT_PTR tr;
    if (theme_dlgmsg(d, m, w, l, &tr)) return tr;
    return FALSE;
}

static void search_open(void)
{
    if (g_hSearch) {
        search_where(g_hSearch);
        SetForegroundWindow(g_hSearch);
        SetFocus(GetDlgItem(g_hSearch, IDC_FS_NAME));
        return;
    }
    g_hSearch = CreateDialogParamW(g_hInst, MAKEINTRESOURCEW(IDD_SEARCH), g_hwndMain, search_proc, 0);
    if (g_hSearch) {
        theme_dialog(g_hSearch);
        ShowWindow(g_hSearch, SW_SHOW);
        SetFocus(GetDlgItem(g_hSearch, IDC_FS_NAME));
    }
}

/* ================= Favoritmapper (Ctrl+D) ================= */

static int fav_split(int i, wchar_t *site, int sc, wchar_t *path, int pc)
{
    const wchar_t *t = wcschr(g_set.fav[i], L'\t');
    if (!g_set.fav[i][0] || !t) return 0;
    int l = (int)(t - g_set.fav[i]);
    if (l >= sc) l = sc - 1;
    wmemcpy(site, g_set.fav[i], (size_t)l);
    site[l] = 0;
    wcpy(path, t + 1, pc);
    return 1;
}

static void fav_add(Panel *p)
{
    if (p->depth) { msg_info(g_hwndMain, L"Favoritmapper", L"Mapper inde i et arkiv kan ikke gemmes som favorit."); return; }
    if (p->conn->islocal && !p->path[0]) return;
    if (!p->conn->islocal && !p->conn->site.name[0]) {
        msg_info(g_hwndMain, L"Favoritmapper", L"Forbindelsen er ikke gemt i Site Manager. Gem den først, så kan mappen blive en favorit.");
        return;
    }
    wchar_t e[700], *w = u2w(p->path);
    _snwprintf(e, 700, L"%s\t%s", p->conn->islocal ? L"" : p->conn->site.name, w);
    e[699] = 0;
    free(w);
    int slot = -1;
    for (int i = 0; i < 20; i++) {
        if (!wcscmp(g_set.fav[i], e)) { set_status(L"%s", TR(L"Mappen er allerede en favorit")); return; }
        if (!g_set.fav[i][0] && slot < 0) slot = i;
    }
    if (slot < 0) { msg_info(g_hwndMain, L"Favoritmapper", L"Der er plads til 20 favoritter. Slet en først."); return; }
    wcpy(g_set.fav[slot], e, 700);
    settings_save();
    set_status(L"%s", TR(L"Mappen er gemt som favorit (Ctrl+D)"));
}

static void fav_go(int i)
{
    wchar_t site[128], path[640];
    if (!fav_split(i, site, 128, path, 640)) return;
    char p8[1024];
    w2ub(path, p8, sizeof p8);
    if (!site[0]) {                                  /* lokal mappe: helst i et lokalt panel */
        Panel *q = AP()->conn->islocal ? AP() : OP()->conn->islocal ? OP() : AP();
        if (!q->conn->islocal && busy_check()) return;
        if (!q->conn->islocal) panel_disconnect(q);
        set_active(q->id);
        panel_load(q, p8, NULL);
        SetFocus(q->hList);
        return;
    }
    Panel *cand[2] = {AP(), OP()};
    for (int k = 0; k < 2; k++) {
        Panel *q = cand[k];
        if (!q->conn->islocal && !q->depth && !wcscmp(q->conn->site.name, site)) {
            if (busy_check()) return;
            set_active(q->id);
            panel_load(q, p8, NULL);
            SetFocus(q->hList);
            return;
        }
    }
    if (busy_check()) return;
    Site s;
    if (site_load(site, &s)) { msg_info(g_hwndMain, L"Favoritmapper", L"Forbindelsen findes ikke længere i Site Manager."); return; }
    wcpy(s.rdir, path, 512);
    scpy(g_favPend, p8, sizeof g_favPend);
    do_connect(&s);
    SecureZeroMemory(s.pass, sizeof s.pass);
}

static void fav_menu(void)
{
    Panel *p = AP();
    HMENU m = CreatePopupMenu(), del = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | (p->depth || (p->conn->islocal && !p->path[0]) ? MF_GRAYED : 0), IDM_FAVADD, TR(L"&Tilføj denne mappe"));
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    int n = 0;
    for (int i = 0; i < 20; i++) {
        wchar_t site[128], path[640], t[800];
        if (!fav_split(i, site, 128, path, 640)) continue;
        if (site[0]) _snwprintf(t, 800, L"%s: %s", site, path);
        else wcpy(t, path, 800);
        t[799] = 0;
        for (wchar_t *q = t; *q; q++) if (*q == L'&') *q = L'+';      /* & ville blive en genvej */
        AppendMenuW(m, MF_STRING, IDM_FAV_BASE + i, t);
        AppendMenuW(del, MF_STRING, IDM_FAVDEL_BASE + i, t);
        n++;
    }
    if (!n) AppendMenuW(m, MF_STRING | MF_GRAYED, 0, TR(L"(ingen favoritter endnu)"));
    else {
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
        AppendMenuW(m, MF_POPUP, (UINT_PTR)del, TR(L"&Slet favorit"));
    }
    RECT r;
    int row = panel_cursor(p);
    if (row < 0 || !ListView_GetItemRect(p->hList, row, &r, LVIR_LABEL)) GetClientRect(p->hList, &r);
    POINT pt = {r.left + S(20), r.bottom};
    ClientToScreen(p->hList, &pt);
    int cmd = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, g_hwndMain, NULL);
    DestroyMenu(m);
    if (!n) DestroyMenu(del);
    if (cmd == IDM_FAVADD) fav_add(p);
    else if (cmd >= IDM_FAV_BASE && cmd < IDM_FAV_BASE + 20) fav_go(cmd - IDM_FAV_BASE);
    else if (cmd >= IDM_FAVDEL_BASE && cmd < IDM_FAVDEL_BASE + 20) {
        g_set.fav[cmd - IDM_FAVDEL_BASE][0] = 0;
        settings_save();
    }
}

void ui_apply_theme(void) { apply_theme(); }

/* ================= Ikonlinjen (ikonlinje.c) – handlingerne ================= */
static void tbh_command(int id) { PostMessageW(g_hwndMain, WM_COMMAND, (WPARAM)id, 0); }

static void tbh_local_dir(const wchar_t *dir, const wchar_t *focus)
{
    char p8[1024], f8[512] = "";
    w2ub(dir, p8, sizeof p8);
    if (focus) w2ub(focus, f8, sizeof f8);
    Panel *q = AP()->conn->islocal ? AP() : OP()->conn->islocal ? OP() : AP();
    if (busy_check()) return;
    if (!q->conn->islocal) panel_disconnect(q);
    set_active(q->id);
    panel_load(q, p8, f8[0] ? f8 : NULL);
    SetFocus(q->hList);
}

/* forbindelse fra Site Manager (kun navnet er gemt på knappen); dir/file = sted på serveren */
static void tbh_site(const wchar_t *site, const wchar_t *dir, const wchar_t *file)
{
    char p8[1024] = "", f8[512] = "";
    if (dir) w2ub(dir, p8, sizeof p8);
    if (file) w2ub(file, f8, sizeof f8);
    if (busy_check()) return;
    Panel *cand[2] = {AP(), OP()};
    for (int k = 0; k < 2; k++) {                      /* allerede forbundet: brug det panel */
        Panel *q = cand[k];
        if (!q->conn->islocal && !q->depth && !wcscmp(q->conn->site.name, site)) {
            set_active(q->id);
            if (p8[0]) panel_load(q, p8, f8[0] ? f8 : NULL);
            SetFocus(q->hList);
            return;
        }
    }
    Site s;
    if (site_load(site, &s)) {
        msg_info(g_hwndMain, L"Ikonlinje", L"Forbindelsen findes ikke længere i Site Manager.");
        return;
    }
    if (dir) {
        wcpy(s.rdir, dir, 512);
        scpy(g_favPend, p8, sizeof g_favPend);
        scpy(g_favFocus, f8, sizeof g_favFocus);
    }
    applog("Ikonlinje: forbinder til %ls", site);
    do_connect(&s);
    SecureZeroMemory(s.pass, sizeof s.pass);
}

static void tbh_changed(void) { settings_save(); }

/* elementer trukket fra et panel op på ikonlinjen */
static void tb_drop_from_panel(Panel *p, RFile *items, int n, int pos)
{
    if (!tb_editable()) { msg_info(g_hwndMain, L"Ikonlinje", L"Knapperne på ikonlinjen er låst og kan ikke ændres."); return; }
    if (p->depth) { msg_info(g_hwndMain, L"Ikonlinje", L"Filer inde i et arkiv kan ikke lægges på ikonlinjen."); return; }
    if (p->conn->islocal) {
        if (!p->path[0]) return;
        wchar_t **v = calloc((size_t)n, sizeof(wchar_t *));
        int k = 0;
        for (int i = 0; i < n && v; i++) {
            char full[2048];
            path_join(full, sizeof full, p->path, items[i].name, '\\');
            v[k] = u2w(full);
            if (v[k]) k++;
        }
        if (k) tb_add_local((const wchar_t *const *)v, k, pos);
        for (int i = 0; i < k; i++) free(v[i]);
        free(v);
        return;
    }
    const wchar_t *site = p->conn->site.name;
    Site chk;
    int ok = site[0] && !site_load(site, &chk);
    SecureZeroMemory(&chk, sizeof chk);
    if (!ok) {
        msg_info(g_hwndMain, L"Ikonlinje",
                 L"Kun steder på forbindelser, der er gemt i Site Manager, kan lægges på ikonlinjen. Gem forbindelsen først.");
        return;
    }
    char root[2] = {psep(p), 0};
    const char *base = p->path[0] ? p->path : root;
    wchar_t *dir = u2w(base);
    for (int i = 0; i < n && dir; i++) {
        wchar_t *nm = u2w(items[i].name);
        if (!nm) continue;
        int r;
        if (items[i].isdir) {
            char full[2048];
            path_join(full, sizeof full, base, items[i].name, psep(p));
            wchar_t *fw = u2w(full);
            r = fw ? tb_add_remote(site, fw, NULL, pos < 0 ? -1 : pos + i) : -1;
            free(fw);
        } else r = tb_add_remote(site, dir, nm, pos < 0 ? -1 : pos + i);
        free(nm);
        if (r < 0) break;
    }
    free(dir);
}

/* højreklik på menulinjen: slå ikonlinjen til/fra og åbn dens indstillinger */
static void bar_menu(HWND h, int x, int y)
{
    HMENU m = CreatePopupMenu();
    if (!m) return;
    UINT lk = policy_locked(L"Toolbar") ? MF_GRAYED : 0;
    AppendMenuW(m, MF_STRING | lk | (g_set.toolbar ? MF_CHECKED : 0), IDM_TOOLBAR, L"&Ikonlinje");
    AppendMenuW(m, MF_STRING, IDM_TBSETTINGS, L"&Indstillinger for ikonlinjen...");
    int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, x, y, 0, h, NULL);
    DestroyMenu(m);
    if (c) do_command(c);
}

static void toolbar_show(void)
{
    HWND t = tb_hwnd();
    if (!t) return;
    if (g_set.toolbar) tb_ensure_defaults();
    ShowWindow(t, g_set.toolbar ? SW_SHOWNA : SW_HIDE);
    tb_restyle();
    layout();
}

/* ================= Kommandoafvikling ================= */
static void sort_by(int col)
{
    Panel *p = AP();
    if (p->sortCol == col) p->sortDesc = !p->sortDesc;
    else { p->sortCol = col; p->sortDesc = 0; }
    panel_resort(p);
}

/* skriv menukommandoen i loggen (navnet hentes fra menuen, så det altid passer) */
static void log_command(int id)
{
    if (id == IDM_LOG) return;                       /* at åbne loggen er ikke en hændelse */
    static HMENU da;                                 /* uoversat menu: loggen er altid på dansk */
    if (!da) da = LoadMenuW(g_hInst, MAKEINTRESOURCEW(IDR_MENU));
    wchar_t t[128] = L"";
    if (!GetMenuStringW(da, (UINT)id, t, 128, MF_BYCOMMAND) || !t[0]) {
        if (id >= IDM_DRIVE_BASE && id < IDM_DRIVE_BASE + 26) _snwprintf(t, 128, L"Drev %c:", 'A' + id - IDM_DRIVE_BASE);
        else return;
    }
    wchar_t c[128];
    int o = 0;
    for (wchar_t *q = t; *q && *q != L'\t' && o < 127; q++) if (*q != L'&') c[o++] = *q;
    c[o] = 0;
    while (o && (c[o - 1] == L'.' || c[o - 1] == L' ')) c[--o] = 0;
    applogx(LC_PROGRAM, LOG_INFO, "Kommando: %ls (%s panel)", c, g_active ? "højre" : "venstre");
}

/* ================= Menu, sprog og bærbar tilstand ================= */
static void menu_states(void)
{
    HMENU mb = GetMenu(g_hwndMain);
    if (!mb) return;
    CheckMenuItem(mb, IDM_HIDDEN, g_set.showHidden ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(mb, IDM_QUICKVIEW, g_qvOn ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(mb, IDM_TOOLBAR, g_set.toolbar ? MF_CHECKED : MF_UNCHECKED);
    EnableMenuItem(mb, IDM_TOOLBAR, policy_locked(L"Toolbar") ? MF_GRAYED : MF_ENABLED);
    CheckMenuRadioItem(mb, IDM_THEME_LIGHT, IDM_THEME_USER, g_set.theme == TH_USER ? IDM_THEME_USER : IDM_THEME_LIGHT + g_set.theme,
                       MF_BYCOMMAND);
    CheckMenuItem(mb, IDM_PORTABLE, portable_active() ? MF_CHECKED : MF_UNCHECKED);
    for (int i = 0; i <= LG_N; i++) {               /* sprog: ét valg ad gangen, "Automatisk" nederst */
        int id = i < LG_N ? IDM_LANG_DA + i : IDM_LANG_AUTO;
        int on = i < LG_N ? (!lang_is_auto() && lang_cur() == i) : lang_is_auto();
        wchar_t t[120];
        MENUITEMINFOW mi = {sizeof mi};
        mi.fMask = MIIM_FTYPE | MIIM_STATE;
        if (i == LG_N) {                             /* vis, hvilket sprog Windows giver */
            _snwprintf(t, 120, TR(L"&Automatisk (følg Windows: %s)"), lang_name(lang_windows()));
            t[119] = 0;
            mi.fMask |= MIIM_STRING;
            mi.dwTypeData = t;
        }
        mi.fType = MFT_STRING | MFT_RADIOCHECK;
        mi.fState = on ? MFS_CHECKED : MFS_UNCHECKED;
        SetMenuItemInfoW(mb, (UINT)id, FALSE, &mi);
    }
}

static void menu_prepare(HMENU m)
{
    lang_menu(m);
    /* ekstra funktioner, der er slået fra, står ikke i menuerne */
    if (!g_set.favorites) DeleteMenu(m, IDM_FAVS, MF_BYCOMMAND);
    if (!g_set.quickView) DeleteMenu(m, IDM_QUICKVIEW, MF_BYCOMMAND);
    if (!g_set.tabs) {
        DeleteMenu(m, IDM_TABNEW, MF_BYCOMMAND);
        DeleteMenu(m, IDM_TABCLOSE, MF_BYCOMMAND);
        for (int k = 0; k < GetMenuItemCount(m); k++) {            /* overflødig skillelinje nederst i Kommandoer */
            HMENU sub = GetSubMenu(m, k);
            int n = sub ? GetMenuItemCount(sub) : 0;
            if (n && (GetMenuState(sub, (UINT)(n - 1), MF_BYPOSITION) & MF_SEPARATOR)) DeleteMenu(sub, (UINT)(n - 1), MF_BYPOSITION);
        }
    } else {                                                        /* Ctrl+T er nu nyt faneblad */
        wchar_t t[160];
        if (GetMenuStringW(m, IDM_CMD, t, 160, MF_BYCOMMAND)) {
            wchar_t *tab = wcschr(t, L'\t');
            if (tab) { wcscpy(tab, L"\tCtrl+Shift+T"); ModifyMenuW(m, IDM_CMD, MF_BYCOMMAND | MF_STRING, IDM_CMD, t); }
        }
    }
    for (int l = 0; l < LG_N; l++) {
        MENUITEMINFOW mi = {sizeof mi};
        mi.fMask = MIIM_BITMAP;
        mi.hbmpItem = lang_flag(l);
        SetMenuItemInfoW(m, (UINT)(IDM_LANG_DA + l), FALSE, &mi);
    }
    tb_menu_style(m);                                  /* menupunkter kan trækkes op på ikonlinjen */
}

/* nyt sprog: menu, knapper, kolonner, statuslinje og titel med det samme; dialoger, når de åbnes */
static void ui_relang(void)
{
    HMENU old = GetMenu(g_hwndMain), m = LoadMenuW(g_hInst, MAKEINTRESOURCEW(IDR_MENU));
    if (m) {
        menu_prepare(m);
        SetMenu(g_hwndMain, m);
        if (old) DestroyMenu(old);
    }
    menu_states();
    DrawMenuBar(g_hwndMain);
    for (int i = 0; i < 8; i++) SetWindowTextW(g_hFbar[i], FBAR[i]);
    for (int i = 0; i < 2; i++) {
        save_columns(&P[i]);
        rebuild_columns(&P[i]);
        panel_info(&P[i]);
        panel_pathbar(&P[i]);
        InvalidateRect(P[i].hList, NULL, TRUE);
    }
    if (!g_job && g_hProg) {                          /* fremskridtsvinduet laves forfra på det nye sprog */
        HWND op = g_hProg;
        g_hProg = dlgcreate(IDD_PROGRESS, g_hwndMain, prog_proc, 0);
        DestroyWindow(op);
        if (TH_OWN()) theme_dialog(g_hProg);
    }
    update_title();
    update_status();
    layout();
    RedrawWindow(g_hwndMain, NULL, NULL, RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
}

static void cmd_portable(void)
{
    if (busy_check()) return;
    int on = !portable_active();
    wchar_t pd[MAX_PATH], ad[MAX_PATH], t[2400], q[600];
    portable_dir(pd, MAX_PATH);
    appdata_dir(ad, MAX_PATH);
    int wipe = 1;
    if (on) {
        _snwprintf(t, 2400, TR(L"Alle dine data – forbindelser, indstillinger, godkendte servere og logs – flyttes til:\n%s\n\n"
                               L"Så kan du tage OneSFTP med på fx et USB-stik. Programmet bruger mappen, så længe den ligger "
                               L"ved siden af OneSFTP.exe.\n\n%s"),
                   pd, TR(vault_enabled() ? L"Dine gemte koder beskyttes derefter kun af master-adgangskoden, så de virker på "
                                            L"alle pc'er. Brug en lang kode – det er den, der beskytter dem, hvis stikket bliver væk."
                                          : L"OBS: Du har ingen master-adgangskode. Gemte koder kan så kun bruges på denne pc, og "
                                            L"den, der finder stikket, kan se, hvilke servere du bruger. Sæt en master-adgangskode "
                                            L"under Indstillinger → Sikkerhed – gerne med \"Hele programmet\"."));
        t[2399] = 0;
        if (!confirm(g_hwndMain, L"Slå bærbar tilstand til?", t)) return;
        if (portable_target_has_data(1)) {
            _snwprintf(q, 600, TR(L"Der ligger allerede OneSFTP-data i:\n%s\n\nDe bliver overskrevet med dataene fra denne pc. Fortsæt?"), pd);
            if (!confirm_no(g_hwndMain, L"Overskriv?", q)) return;
        }
        _snwprintf(q, 600, TR(L"Skal de gamle filer på denne pc (%s) overskrives og slettes, når alt er flyttet?\n\n"
                              L"Anbefales – så ligger der ikke en kopi tilbage på pc'en."), ad);
        wipe = confirm(g_hwndMain, L"Slet de gamle filer?", q);
    } else {
        _snwprintf(t, 2400, TR(L"Alle dine data flyttes tilbage til:\n%s\n\nMappen OneSFTP-data ved siden af programmet "
                               L"bliver bagefter overskrevet og slettet."), ad);
        if (!confirm(g_hwndMain, L"Slå bærbar tilstand fra?", t)) return;
        if (portable_target_has_data(0)) {
            _snwprintf(q, 600, TR(L"Der ligger allerede OneSFTP-data i:\n%s\n\nDe bliver overskrevet. Fortsæt?"), ad);
            if (!confirm_no(g_hwndMain, L"Overskriv?", q)) return;
        }
    }
    if (!vault_ask_unlock(g_hwndMain)) return;
    char err[700];
    HCURSOR oc = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    int r = portable_switch(on, wipe, err, sizeof err);
    SetCursor(oc);
    if (r < 0) { msg_error(g_hwndMain, L"Bærbar tilstand", err); return; }
    menu_states();
    if (r == 1) { msg_error(g_hwndMain, L"Bærbar tilstand", err); return; }
    if (on) msg_info(g_hwndMain, L"Bærbar tilstand er slået til", L"Dine data ligger nu i mappen OneSFTP-data ved siden af programmet. "
                                                                 L"Kopiér OneSFTP.exe og mappen sammen, når du flytter programmet.");
    else msg_info(g_hwndMain, L"Bærbar tilstand er slået fra", L"Dine data ligger igen i din Windows-brugers AppData-mappe.");
}

/* indstillinger, som organisationen har låst (gruppepolitik/Intune) */
static int org_locked(const wchar_t *key)
{
    if (!policy_locked(key)) return 0;
    msg_info(g_hwndMain, L"Låst af din organisation", L"Denne indstilling styres centralt af din organisation (gruppepolitik/Intune) og kan ikke ændres her.");
    return 1;
}

static void do_command(int id)
{
    if (scrlock_active()) return;            /* låst: ingen kommandoer */
    Panel *p = AP();
    log_command(id);
    if ((id >= IDM_LANG_DA && id <= IDM_LANG_EN) || id == IDM_LANG_AUTO) { if (org_locked(L"Language")) return; }
    if (id == IDM_THEME_LIGHT || id == IDM_THEME_DARK || id == IDM_THEME_HC || id == IDM_THEME_USER) { if (org_locked(L"Theme")) return; }
    if (id == IDM_HIDDEN && org_locked(L"ShowHidden")) return;
    if (id == IDM_PORTABLE && org_locked(L"DataDir")) return;
    switch (id) {
    case IDM_CONNECT: cmd_connect(); break;
    case IDM_DISCONNECT: {
        if (busy_check()) break;
        Panel *t = !p->conn->islocal ? p : !OP()->conn->islocal ? OP() : NULL;
        if (t) panel_disconnect(t);
        break;
    }
    case IDM_IMPORT_WINSCP:
    case IDM_IMPORT_FZ:
    case IDM_IMPORTAPP:
        if (vault_level() == VL_FULL && !vault_unlocked() && !vault_ask_unlock(g_hwndMain)) break;
        dlg_import_apps(g_hwndMain);
        break;
    case IDM_EXIT: PostMessageW(g_hwndMain, WM_CLOSE, 0, 0); break;
    case IDM_OPEN: cmd_open(); break;
    case IDM_ARCOPEN: arc_enter(p, panel_file(p, panel_cursor(p)), 1); break;
    case IDM_ARCNEW: cmd_arcnew(); break;
    case IDM_ARCCLOSE:
        if (!p->depth) { msg_info(g_hwndMain, L"Luk arkiv", L"Panelet viser ikke et arkiv."); break; }
        if (!busy_check()) arc_leave(p, 1);
        break;
    case IDM_VIEW: cmd_view_edit(0); break;
    case IDM_EDIT: cmd_view_edit(1); break;
    case IDM_NEWFILE: cmd_newfile(); break;
    case IDM_COPY: cmd_copy(0, 0); break;
    case IDM_COPYAS: cmd_copy(0, 1); break;
    case IDM_MOVE: cmd_copy(1, 0); break;
    case IDM_MKDIR: cmd_mkdir(); break;
    case IDM_DELETE: cmd_delete(); break;
    case IDM_RENAME: cmd_rename(); break;
    case IDM_PROPS: cmd_props(); break;
    case IDM_COPYPATH: cmd_copypath(); break;
    case IDM_SEL_GROUP: cmd_select(1); break;
    case IDM_UNSEL_GROUP: cmd_select(2); break;
    case IDM_SEL_ALL: cmd_select(3); break;
    case IDM_SEL_NONE: cmd_select(4); break;
    case IDM_SEL_INVERT: cmd_select(5); break;
    case IDM_COMPARE: cmd_compare(); break;
    case IDM_SYNC: cmd_sync(); break;
    case IDM_CMD: cmd_exec(); break;
    case IDM_SWAP: cmd_swap(); break;
    case IDM_SPLIT_EQUAL: split_set(500); break;
    case IDM_SPLIT_LEFT: split_set(g_set.splitPm - 50); break;
    case IDM_SPLIT_RIGHT: split_set(g_set.splitPm + 50); break;
    case IDM_TARGET_EQ:
        if (OP()->conn == p->conn && p->conn->islocal) panel_load(OP(), p->path, NULL);
        else MessageBeep(MB_ICONWARNING);
        break;
    case IDM_REFRESH:
        if (busy_check()) break;
        panel_reload(&P[0], NULL);
        panel_reload(&P[1], NULL);
        break;
    case IDM_GOTO:
        SetFocus(p->hPath);
        SendMessageW(p->hPath, EM_SETSEL, 0, -1);
        break;
    case IDM_HOME:
        if (!p->conn->islocal && busy_check()) break;
        if (p->conn->islocal) { char h[1024]; g_localOps.home(&g_localConn, h, sizeof h); panel_load(p, h, NULL); }
        else panel_load(p, p->conn->home, NULL);
        break;
    case IDM_ROOT:
        if (!p->conn->islocal && busy_check()) break;
        if (p->conn->islocal) {
            if (strlen(p->path) >= 3 && p->path[1] == ':') { char r[4] = {p->path[0], ':', '\\', 0}; panel_load(p, r, NULL); }
            else panel_load(p, "", NULL);
        } else panel_load(p, "/", NULL);
        break;
    case IDM_PARENT:
        if (!p->conn->islocal && busy_check()) break;
        panel_parent(p);
        break;
    case IDM_FAVS: if (g_set.favorites) fav_menu(); break;
    case IDM_SEARCH: search_open(); break;
    case IDM_DIRSIZE: if (!busy_check()) dirsize_start(AP(), -1); break;
    case IDM_TABNEW: if (g_set.tabs) tab_new(); break;
    case IDM_TABCLOSE: if (g_set.tabs) tab_close(); break;
    case IDM_QUICKVIEW: if (g_set.quickView) qv_toggle(); break;
    case IDM_HIDDEN:
        if (busy_check()) break;
        g_set.showHidden = !g_set.showHidden;
        CheckMenuItem(GetMenu(g_hwndMain), IDM_HIDDEN, g_set.showHidden ? MF_CHECKED : MF_UNCHECKED);
        panel_reload(&P[0], NULL);
        panel_reload(&P[1], NULL);
        break;
    case IDM_SORT_NAME: sort_by(0); break;
    case IDM_SORT_EXT: sort_by(1); break;
    case IDM_SORT_TIME: sort_by(2); break;
    case IDM_SORT_SIZE: sort_by(3); break;
    case IDM_LOG: log_window(g_hwndMain); break;
    case IDM_DRIVE_L: drive_menu(0); break;
    case IDM_DRIVE_R: drive_menu(1); break;
    case IDM_SCRLOCK:
        scrlock_engage(L"Låst fra menuen", 1);
        break;
    case IDM_LOCK:
        if (busy_check()) break;
        lock_all(L"Låst – forbindelser afbrudt og master-adgangskoden glemt");
        break;
    case IDM_XLOG: {
        char *t = xlog_read_all();
        wchar_t *w = t[0] ? u2w(t) : _wcsdup(TR(g_set.xferLog ? L"Loggen er tom endnu." : L"Overførselsloggen er slået fra under Indstillinger → Sikkerhed."));
        dlg_text(g_hwndMain, L"Overførselslog", w, 0);
        SecureZeroMemory(t, strlen(t));
        free(t);
        free(w);
        break;
    }
    case IDM_THEME_LIGHT:
    case IDM_THEME_DARK:
    case IDM_THEME_HC:
        g_set.theme = id - IDM_THEME_LIGHT;
        apply_theme();
        settings_save();
        break;
    case IDM_THEME_USER: {
        int any = 0;
        for (int i = 0; i < TH_NCOL; i++) if (!(g_set.userCol[i] & TH_UNSET)) any = 1;
        if (!any) { dlg_colors(g_hwndMain, apply_theme); apply_theme(); break; }   /* intet valgt endnu: vælg først */
        g_set.theme = TH_USER;
        apply_theme();
        settings_save();
        break;
    }
    case IDM_THEME_EDIT:
        dlg_colors(g_hwndMain, apply_theme);
        apply_theme();
        break;
    case IDM_TOOLBAR:
        if (policy_locked(L"Toolbar")) { MessageBeep(MB_ICONWARNING); break; }
        g_set.toolbar = !g_set.toolbar;
        toolbar_show();
        menu_prepare(GetMenu(g_hwndMain));
        menu_states();
        settings_save();
        applogx(LC_SETTINGS, LOG_INFO, "Ikonlinjen er slået %s", g_set.toolbar ? "til" : "fra");
        break;
    case IDM_APPEARANCE:
    case IDM_SETTINGS:
    case IDM_TBSETTINGS:
    case IDM_IMPORT: {
        int oldTheme = g_set.theme;
        wchar_t oldLang[8];
        wcpy(oldLang, g_set.language, 8);
        Ini *before = portable_settings();
        int r = id == IDM_SETTINGS ? dlg_settings(g_hwndMain) : id == IDM_APPEARANCE ? dlg_settings_at(g_hwndMain, 1)
              : id == IDM_TBSETTINGS ? dlg_settings_at(g_hwndMain, 4) : cfg_import(g_hwndMain) ? 2 : 0;
        if (r == 3) {                                  /* backup gendannet: genstart med de gendannede data */
            ini_free(before);
            relaunch_self();
            PostMessageW(g_hwndMain, WM_CLOSE, 0, 0);
            break;
        }
        if (r) {
            settings_log_diff(before);
            settings_changed(oldTheme, r == 2);
            if (wcscmp(oldLang, g_set.language)) {    /* sproget er skiftet i Indstillinger */
                if (!g_set.language[0]) lang_set_auto();
                else lang_set(!wcscmp(g_set.language, L"da") ? 0 : !wcscmp(g_set.language, L"de") ? 1 : 2);
                ui_relang();
            }
        }
        ini_free(before);
        break;
    }
    case IDM_EXPORT: cfg_export(g_hwndMain); break;
    case IDM_HELP: show_help(); break;
    case IDM_PORTABLE: cmd_portable(); break;
    case IDM_LANG_AUTO:
        if (!lang_is_auto()) {
            lang_set_auto();
            ui_relang();
        }
        break;
    case IDM_LANG_DA:
    case IDM_LANG_DE:
    case IDM_LANG_EN:
        if (id - IDM_LANG_DA != lang_cur() || lang_is_auto()) {
            lang_set(id - IDM_LANG_DA);
            ui_relang();
        }
        break;
    case IDM_ABOUT: dlg_about(g_hwndMain); break;
    case IDM_TECH: tech_show(g_hwndMain); break;
    case IDM_LICENSES: licenses_show(g_hwndMain); break;
    case IDM_UPDATE: update_check(0); break;
    }
}

/* Beregn mappestørrelser: én mappe (idx >= 0), ellers de markerede mapper – eller alle, hvis ingen er markeret */
static void dirsize_start(Panel *p, int idx)
{
    if (p->conn->islocal && !p->path[0]) return;
    int n = 0, any = 0;
    for (int i = 0; i < p->files.n; i++) any |= p->files.v[i].isdir && p->marks[i];
    RFile *items = calloc((size_t)p->files.n + 1, sizeof(RFile));
    for (int i = 0; i < p->files.n; i++) {
        RFile *f = &p->files.v[i];
        if (!f->isdir || f->islink) continue;
        if (idx >= 0 ? i != idx : (any && !p->marks[i])) continue;
        items[n] = *f;
        items[n].name = xstrdup(f->name);
        items[n].size = 0;
        items[n].sizecalc = 0;
        n++;
    }
    if (!n) { free(items); set_status(L"Ingen mapper at beregne"); return; }
    Job *j = job_new(J_DIRSIZE);
    j->src = p->conn;
    j->panel = p->id;
    j->items = items;
    j->nitems = n;
    scpy(j->srcdir, p->path, sizeof j->srcdir);
    submit(j);
}

static void dirsize_done(Job *j, int cancelled)
{
    Panel *p = &P[j->panel];
    if (p->conn != j->src || strcmp(p->path, j->srcdir)) return;       /* panelet er gået videre */
    u64 tot = 0;
    int got = 0;
    for (int k = 0; k < j->nitems; k++) {
        if (!j->items[k].sizecalc) continue;
        for (int i = 0; i < p->files.n; i++)
            if (p->files.v[i].isdir && !strcmp(p->files.v[i].name, j->items[k].name)) {
                p->files.v[i].size = j->items[k].size;
                p->files.v[i].sizecalc = 1;
                tot += j->items[k].size;
                got++;
                break;
            }
    }
    InvalidateRect(p->hList, NULL, FALSE);
    panel_info(p);
    if (got) {
        wchar_t b[40];
        fmt_size_short(tot, b, 40);
        if (got == 1) set_status(TR(L"Mappestørrelse: %s"), b);
        else set_status(TR(L"%d mapper: %s i alt"), got, b);
    } else if (cancelled) set_status(L"Beregning af mappestørrelser afbrudt");
}

static void toggle_mark_down(Panel *p)
{
    int row = panel_cursor(p);
    int i = row - p->hasParent;
    if (i >= 0 && i < p->files.n && !(p->conn->islocal && !p->path[0])) {
        p->marks[i] = !p->marks[i];
        ListView_RedrawItems(p->hList, row, row);
        panel_info(p);
        if (p->marks[i] && p->files.v[i].isdir && !p->files.v[i].sizecalc && !p->files.v[i].islink) dirsize_start(p, i);
    }
    if (row + 1 < panel_rows(p)) {
        ListView_SetItemState(p->hList, row, 0, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_SetItemState(p->hList, row + 1, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(p->hList, row + 1, FALSE);
    }
}

/* Returnerer 1 hvis tasten blev brugt */
static int handle_key(HWND hw, UINT vk)
{
    int ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0, alt = GetKeyState(VK_MENU) < 0;
    int side = hw == P[0].hList ? 0 : 1;
    if (g_status[0] && !g_job) { g_status[0] = 0; update_status(); }
    set_active(side);
    Panel *p = AP();
    if (vk == VK_ESCAPE && g_job) { InterlockedExchange(&g_cancel, 1); set_status(L"Afbryder ..."); return 1; }
    if (alt && !ctrl) {
        switch (vk) {
        case VK_F1: do_command(IDM_DRIVE_L); return 1;
        case VK_F2: do_command(IDM_DRIVE_R); return 1;
        case VK_RETURN: do_command(shift ? IDM_DIRSIZE : IDM_PROPS); return 1;   /* Alt+Shift+Enter: mappestørrelser */
        case VK_F5: do_command(IDM_ARCNEW); return 1;          /* Alt+F5: pak i nyt arkiv */
        case VK_F7: do_command(IDM_SEARCH); return 1;          /* Alt+F7: søg efter filer */
        }
        return 0;
    }
    if (ctrl && shift) {
        switch (vk) {
        case 'F': do_command(IDM_DISCONNECT); return 1;
        case 'C': do_command(IDM_COPYPATH); return 1;
        case 'M': do_command(IDM_TARGET_EQ); return 1;
        case 'L': do_command(IDM_LOCK); return 1;
        case 'T': do_command(IDM_CMD); return 1;                 /* kommando på serveren (altid her; Ctrl+T, når faneblade er fra) */
        case VK_TAB: if (g_set.tabs) { tab_cycle(-1); return 1; } return 0;
        }
        return 0;
    }
    if (ctrl && alt) {
        switch (vk) {
        case 'H': do_command(IDM_HIDDEN); return 1;
        case '0': case VK_NUMPAD0: do_command(IDM_SPLIT_EQUAL); return 1;
        case VK_LEFT: do_command(IDM_SPLIT_LEFT); return 1;
        case VK_RIGHT: do_command(IDM_SPLIT_RIGHT); return 1;
        }
        return 0;
    }
    if (ctrl) {
        switch (vk) {
        case 'N': case 'F': do_command(IDM_CONNECT); return 1;
        case 'R': do_command(IDM_REFRESH); return 1;
        case 'U': do_command(IDM_SWAP); return 1;
        case 'O': do_command(IDM_GOTO); return 1;
        case 'L': do_command(IDM_LOG); return 1;
        case 'H': do_command(IDM_HOME); return 1;
        case 'S': do_command(IDM_SYNC); return 1;
        case 'T': do_command(g_set.tabs ? IDM_TABNEW : IDM_CMD); return 1;
        case 'W': if (g_set.tabs) { do_command(IDM_TABCLOSE); return 1; } return 0;
        case VK_TAB: if (g_set.tabs) { tab_cycle(1); return 1; } return 0;
        case 'D': if (g_set.favorites) { do_command(IDM_FAVS); return 1; } return 0;
        case 'A': do_command(IDM_SEL_ALL); return 1;
        case 'Q': do_command(g_set.quickView ? IDM_QUICKVIEW : IDM_EXIT); return 1;
        case VK_SUBTRACT: do_command(IDM_SEL_NONE); return 1;
        case VK_PRIOR: do_command(IDM_PARENT); return 1;
        case VK_NEXT: do_command(IDM_ARCOPEN); return 1;       /* Ctrl+PgDn: ind i arkivet (som Total Commander) */
        case VK_OEM_5: case VK_OEM_2: case VK_OEM_102: case VK_DIVIDE: do_command(IDM_ROOT); return 1;
        case VK_F3: do_command(IDM_SORT_NAME); return 1;
        case VK_F4: do_command(IDM_SORT_EXT); return 1;
        case VK_F5: do_command(IDM_SORT_TIME); return 1;
        case VK_F6: do_command(IDM_SORT_SIZE); return 1;
        }
        return 0;
    }
    if (shift) {
        switch (vk) {
        case VK_F2: do_command(IDM_COMPARE); return 1;
        case VK_F4: do_command(IDM_NEWFILE); return 1;
        case VK_F5: do_command(IDM_COPYAS); return 1;
        case VK_F6: do_command(IDM_RENAME); return 1;
        case VK_RETURN: cmd_open_ex(1); return 1;               /* Shift+Enter: åbn med Windows */
        case VK_DELETE: do_command(IDM_DELETE); return 1;
        case VK_UP:
        case VK_DOWN: {
            int row = panel_cursor(p), i = row - p->hasParent;
            if (i >= 0 && i < p->files.n) { p->marks[i] = !p->marks[i]; ListView_RedrawItems(p->hList, row, row); panel_info(p); }
            int nr = row + (vk == VK_DOWN ? 1 : -1);
            if (nr >= 0 && nr < panel_rows(p)) {
                ListView_SetItemState(p->hList, row, 0, LVIS_SELECTED | LVIS_FOCUSED);
                ListView_SetItemState(p->hList, nr, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                ListView_EnsureVisible(p->hList, nr, FALSE);
            }
            return 1;
        }
        }
        return 0;
    }
    switch (vk) {
    case VK_TAB: set_active(1 - side); SetFocus(AP()->hList); return 1;
    case VK_RETURN: do_command(IDM_OPEN); return 1;
    case VK_BACK: do_command(IDM_PARENT); return 1;
    case VK_INSERT: case VK_SPACE: toggle_mark_down(p); return 1;
    case VK_ADD: do_command(IDM_SEL_GROUP); return 1;
    case VK_SUBTRACT: do_command(IDM_UNSEL_GROUP); return 1;
    case VK_MULTIPLY: do_command(IDM_SEL_INVERT); return 1;
    case VK_F1: do_command(IDM_HELP); return 1;
    case VK_F2: do_command(IDM_RENAME); return 1;
    case VK_F3: do_command(IDM_VIEW); return 1;
    case VK_F4: do_command(IDM_EDIT); return 1;
    case VK_F5: do_command(IDM_COPY); return 1;
    case VK_F6: do_command(IDM_MOVE); return 1;
    case VK_F7: do_command(IDM_MKDIR); return 1;
    case VK_F8: case VK_DELETE: do_command(IDM_DELETE); return 1;
    case VK_F9: do_command(IDM_PROPS); return 1;
    }
    return 0;
}

/* ================= Adresselinje ================= */
static LRESULT CALLBACK path_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    int side = h == P[0].hPath ? 0 : 1;
    if (m == WM_KEYDOWN) {
        if (w == VK_RETURN) {
            wchar_t t[2048];
            GetWindowTextW(h, t, 2048);
            set_active(side);
            SetFocus(P[side].hList);
            cmd_goto_path(&P[side], t);
            return 0;
        }
        if (w == VK_ESCAPE || w == VK_TAB) {
            panel_pathbar(&P[side]);
            SetFocus(P[side].hList);
            return 0;
        }
    }
    if (m == WM_CHAR && (w == L'\r' || w == 27 || w == L'\t')) return 0;
    if (m == WM_SETFOCUS) set_active(side);
    return CallWindowProcW(g_oldEditProc, h, m, w, l);
}

/* ================= Layout og oprettelse ================= */
static void make_font(void)
{
    if (g_font) DeleteObject(g_font);
    NONCLIENTMETRICSW nm;
    memset(&nm, 0, sizeof nm);
    nm.cbSize = sizeof nm;
    if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof nm, &nm, 0, g_dpi))
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof nm, &nm, 0);
    g_font = CreateFontIndirectW(&nm.lfMessageFont);
    if (g_listFont) DeleteObject(g_listFont);              /* panelernes skrift (Ctrl+hjul / Udseende) */
    LOGFONTW lf = nm.lfMessageFont;
    lf.lfHeight = MulDiv(lf.lfHeight, g_set.listZoom > 0 ? g_set.listZoom : 100, 100);
    g_listFont = CreateFontIndirectW(&lf);
}

static void apply_fonts(void)
{
    for (int i = 0; i < 2; i++) {
        SendMessageW(P[i].hList, WM_SETFONT, (WPARAM)(g_listFont ? g_listFont : g_font), TRUE);
        SendMessageW(P[i].hPath, WM_SETFONT, (WPARAM)g_font, TRUE);
        SendMessageW(P[i].hDrive, WM_SETFONT, (WPARAM)g_font, TRUE);
        SendMessageW(P[i].hInfo, WM_SETFONT, (WPARAM)g_font, TRUE);
        if (g_hTab[i]) SendMessageW(g_hTab[i], WM_SETFONT, (WPARAM)g_font, TRUE);
    }
    if (g_qvFont) DeleteObject(g_qvFont);                 /* hurtigvisning: fast tegnbredde */
    g_qvFont = CreateFontW(-S(13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    for (int i = 0; i < 2; i++) if (g_hQV[i]) SendMessageW(g_hQV[i], WM_SETFONT, (WPARAM)g_qvFont, TRUE);
    for (int i = 0; i < 8; i++) SendMessageW(g_hFbar[i], WM_SETFONT, (WPARAM)g_font, TRUE);
}

/* ---- skillelinjen mellem panelerne (træk med musen, dobbeltklik = lige store) ---- */
#define SPLIT_W 6                         /* bredde i 96-dpi-punkter */
#define SPLIT_MIN 200                     /* mindste panelbredde */
static RECT g_splitRc;
static int g_splitDrag, g_splitOff;

static int split_total(int cw)            /* plads til de to paneler tilsammen */
{
    return cw - 2 * S(4) - S(SPLIT_W);
}

static int split_left_width(int cw)
{
    int tot = split_total(cw), mn = S(SPLIT_MIN);
    if (tot < 2 * mn) return tot / 2;
    int lw = (int)((long long)tot * g_set.splitPm / 1000);
    if (lw < mn) lw = mn;
    if (lw > tot - mn) lw = tot - mn;
    return lw;
}

static void split_set(int pm)
{
    if (pm < 150) pm = 150;
    if (pm > 850) pm = 850;
    if (pm == g_set.splitPm) return;
    g_set.splitPm = pm;
    layout();
    RedrawWindow(g_hwndMain, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

static void split_drag_to(int x)          /* x = skillelinjens nye venstre kant (klientkoordinater) */
{
    RECT r;
    GetClientRect(g_hwndMain, &r);
    int tot = split_total(r.right);
    if (tot <= 0) return;
    split_set((int)((long long)(x - S(4)) * 1000 / tot));
}

static void split_paint(HDC dc)            /* tre små prikker midt på linjen, så den kan findes */
{
    if (g_splitRc.right <= g_splitRc.left) return;
    COLORREF c = TH_OWN() ? g_th.line : GetSysColor(COLOR_BTNSHADOW);
    HBRUSH b = theme_brush(c);
    int d = S(2) > 1 ? S(2) : 2, cx = (g_splitRc.left + g_splitRc.right) / 2;
    int cy = (g_splitRc.top + g_splitRc.bottom) / 2;
    for (int k = -1; k <= 1; k++) {
        RECT q = {cx - d / 2, cy + k * S(6) - d / 2, cx - d / 2 + d, cy + k * S(6) - d / 2 + d};
        FillRect(dc, &q, b);
    }
}

static void layout(void)
{
    RECT r;
    GetClientRect(g_hwndMain, &r);
    SendMessageW(g_hStatus, WM_SIZE, 0, 0);
    RECT sr;
    GetWindowRect(g_hStatus, &sr);
    int sh = sr.bottom - sr.top;
    int parts[2] = {(r.right * 55) / 100, -1};
    SendMessageW(g_hStatus, SB_SETPARTS, 2, (LPARAM)parts);
    int fh = S(28), ph = S(24), ih = S(20), gap = S(4);
    int th = tb_height();                                      /* ikonlinjen øverst (0 = skjult) */
    if (tb_hwnd()) MoveWindow(tb_hwnd(), 0, 0, r.right, th, TRUE);
    int top = th + gap, bottom = r.bottom - sh - fh - gap;
    int lw = split_left_width(r.right), sw = S(SPLIT_W);
    g_splitRc.left = gap + lw;
    g_splitRc.right = gap + lw + sw;
    g_splitRc.top = top;
    g_splitRc.bottom = bottom;
    InvalidateRect(g_hwndMain, &g_splitRc, TRUE);
    int tt = g_set.tabs && g_hTab[0] ? S(26) : 0;             /* fanebladene over hvert panel */
    for (int i = 0; i < 2; i++) {
        int x = i ? g_splitRc.right : gap;
        int w = i ? r.right - gap - g_splitRc.right : lw;
        int dw = S(78), t2 = top + tt;
        if (tt) MoveWindow(g_hTab[i], x, top, w, tt, TRUE);
        MoveWindow(P[i].hDrive, x, t2, dw, ph, TRUE);
        MoveWindow(P[i].hPath, x + dw + S(2), t2, w - dw - S(2), ph, TRUE);
        MoveWindow(P[i].hList, x, t2 + ph + S(2), w, bottom - t2 - ph - ih - S(4), TRUE);
        if (g_hQV[i]) MoveWindow(g_hQV[i], x, t2 + ph + S(2), w, bottom - t2 - ph - ih - S(4), TRUE);
        if (g_hQI[i]) MoveWindow(g_hQI[i], x, t2 + ph + S(2), w, bottom - t2 - ph - ih - S(4), TRUE);
        MoveWindow(P[i].hInfo, x, bottom - ih, w, ih, TRUE);
    }
    for (int i = 0; i < 2; i++) {          /* navnekolonnen fylder resten af bredden */
        RECT lr;
        GetClientRect(P[i].hList, &lr);
        int others = 0;
        for (int c = 1; c < P[i].nvis; c++) others += ListView_GetColumnWidth(P[i].hList, c);
        int nw = lr.right - others;
        if (nw < S(120)) nw = S(120);
        ListView_SetColumnWidth(P[i].hList, 0, nw);
    }
    int bw = (r.right - gap) / 8;
    for (int i = 0; i < 8; i++) MoveWindow(g_hFbar[i], gap / 2 + i * bw, r.bottom - sh - fh, bw - S(2), fh - S(3), TRUE);
}

/* logiske kolonner – numrene er gemt i settings.ini, så Type (nyest) har nr. 7, men vises som standard efter Størrelse */
#define NCOL 8
static const wchar_t *COLNAME[NCOL] = {L"Navn", L"Størrelse", L"Ændret", L"Rettigheder", L"Attributter", L"Ejer", L"Gruppe", L"Type"};
static const int COLDEF[NCOL] = {230, 80, 110, 76, 62, 70, 70, 110};
static const int COLSTD[NCOL] = {0, 1, 7, 2, 4, 3, 5, 6};     /* standardrækkefølgen */
#define COLMASK_STD 0x97      /* Navn, Størrelse, Type, Ændret, Attributter */

/* "Type" for en fil: Windows' typenavn ud fra endelsen (kun navnet bruges – filen åbnes ikke), gemt pr. endelse */
static void type_text(const RFile *f, wchar_t *out, int cap)
{
    if (f->isdir) { wcpy(out, f->islink ? TR(L"Mappe (link)") : TR(L"Mappe"), cap); return; }
    const char *dot = strrchr(f->name, '.');
    if (!dot || dot == f->name || !dot[1] || strlen(dot) > 16) { wcpy(out, f->islink ? TR(L"Link") : TR(L"Fil"), cap); return; }
    static struct { char ext[17]; wchar_t name[80]; } cache[128];
    static int ncache, next;
    for (int i = 0; i < ncache; i++)
        if (!_stricmp(cache[i].ext, dot)) { wcpy(out, cache[i].name, cap); return; }
    wchar_t fake[24], *w = u2w(dot);
    _snwprintf(fake, 24, L"x%s", w);
    fake[23] = 0;
    free(w);
    SHFILEINFOW sfi;
    memset(&sfi, 0, sizeof sfi);
    wchar_t nm[80];
    if (SHGetFileInfoW(fake, FILE_ATTRIBUTE_NORMAL, &sfi, sizeof sfi, SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES) && sfi.szTypeName[0])
        wcpy(nm, sfi.szTypeName, 80);
    else {
        wchar_t *u = u2w(dot + 1);
        CharUpperW(u);
        _snwprintf(nm, 80, TR(L"%s-fil"), u);
        nm[79] = 0;
        free(u);
    }
    int k = ncache < 128 ? ncache++ : (next++ & 127);
    scpy(cache[k].ext, dot, sizeof cache[k].ext);
    wcpy(cache[k].name, nm, 80);
    wcpy(out, nm, cap);
}

static void save_columns(Panel *p)
{
    if (!p->nvis) return;
    for (int i = 0; i < p->nvis; i++) g_set.colw[p->id][p->vis[i]] = ListView_GetColumnWidth(p->hList, i);
    int ord[NCOL + 1], o = 0, out[NCOL + 1];
    ListView_GetColumnOrderArray(p->hList, p->nvis, ord);
    for (int k = 0; k < p->nvis; k++) out[o++] = p->vis[ord[k]];
    for (int k = 0; k < NCOL && g_set.colorder[p->id][k] >= 0; k++) {     /* skjulte beholder deres plads */
        int c = g_set.colorder[p->id][k], have = 0;
        for (int m = 0; m < o; m++) have |= out[m] == c;
        if (!have && o < NCOL) out[o++] = c;
    }
    for (int c = 0; c < NCOL; c++) {
        int have = 0;
        for (int m = 0; m < o; m++) have |= out[m] == c;
        if (!have && o < NCOL) out[o++] = c;
    }
    for (int k = 0; k < NCOL; k++) g_set.colorder[p->id][k] = out[k];
    g_set.colorder[p->id][NCOL] = -1;
}

static void rebuild_columns(Panel *p)
{
    while (ListView_DeleteColumn(p->hList, 0)) ;
    p->nvis = 0;
    for (int c = 0; c < NCOL; c++) {
        if (c && !(g_set.colmask[p->id] & (1 << c))) continue;
        LVCOLUMNW col;
        memset(&col, 0, sizeof col);
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
        col.fmt = c == 1 ? LVCFMT_RIGHT : LVCFMT_LEFT;
        col.pszText = (wchar_t *)COLNAME[c];
        col.cx = g_set.colw[p->id][c] > 10 ? g_set.colw[p->id][c] : S(COLDEF[c]);
        col.iSubItem = p->nvis;                   /* = kolonnenummer; logisk id slås op i p->vis[] */
        ListView_InsertColumn(p->hList, p->nvis, &col);
        p->vis[p->nvis++] = c;
    }
    int ord[NCOL + 1], n = 0;
    for (int k = 0; k < NCOL && g_set.colorder[p->id][k] >= 0; k++)
        for (int i = 0; i < p->nvis; i++)
            if (p->vis[i] == g_set.colorder[p->id][k]) {
                int dup = 0;
                for (int m = 0; m < n; m++) dup |= ord[m] == i;
                if (!dup) ord[n++] = i;
            }
    for (int i = 0; i < p->nvis; i++) {
        int have = 0;
        for (int m = 0; m < n; m++) have |= ord[m] == i;
        if (!have) ord[n++] = i;
    }
    ListView_SetColumnOrderArray(p->hList, n, ord);
    g_wantLocalOwner = ((g_set.colmask[0] | g_set.colmask[1]) >> 5) & 1;
}

static DWORD g_colMenuTick;                       /* undgå to menuer, hvis både NM_RCLICK og WM_CONTEXTMENU kommer */
static void column_menu(Panel *p)
{
    if (GetTickCount() - g_colMenuTick < 400) return;
    HMENU m = CreatePopupMenu();
    for (int k = 0; k < NCOL; k++) {
        int c = COLSTD[k];                        /* i standardrækkefølgen, så Type står ved Størrelse */
        AppendMenuW(m, MF_STRING | (c == 0 ? MF_GRAYED : 0) | ((c == 0 || (g_set.colmask[p->id] & (1 << c))) ? MF_CHECKED : 0), 100 + c, COLNAME[c]);
    }
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, 200, L"Standardkolonner");
    {
        HMENU sm = CreatePopupMenu();
        static const wchar_t *U[] = {L"Automatisk (B, KB, MB, GB)", L"Bytes (præcist tal)", L"KB", L"MB", L"GB"};
        static const wchar_t *D[] = {L"0 decimaler (afrundet)", L"1 decimal", L"2 decimaler"};
        int lock = policy_locked(L"SizeUnit"), lockd = policy_locked(L"SizeDecimals");
        for (int u = 0; u < 5; u++) AppendMenuW(sm, MF_STRING | (g_set.sizeUnit == u ? MF_CHECKED : 0) | (lock ? MF_GRAYED : 0), 300 + u, U[u]);
        AppendMenuW(sm, MF_SEPARATOR, 0, NULL);
        for (int d = 0; d < 3; d++) AppendMenuW(sm, MF_STRING | (g_set.sizeDec == d ? MF_CHECKED : 0) | (lockd || g_set.sizeUnit == 1 ? MF_GRAYED : 0), 310 + d, D[d]);
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
        AppendMenuW(m, MF_POPUP, (UINT_PTR)sm, L"Vis filstørrelser som");
    }
    POINT pt;
    GetCursorPos(&pt);
    int r = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_hwndMain, NULL);
    DestroyMenu(m);
    g_colMenuTick = GetTickCount();
    if (!r) return;
    if (r >= 300 && r < 320) {                     /* filstørrelser – samme valg som under Indstillinger */
        if (r < 305) g_set.sizeUnit = r - 300;
        else g_set.sizeDec = r - 310;
        settings_save();
        applogx(LC_SETTINGS, LOG_INFO, "Filstørrelser vises nu som enhed %d med %d decimaler", g_set.sizeUnit, g_set.sizeDec);
        for (int i = 0; i < 2; i++) { InvalidateRect(P[i].hList, NULL, FALSE); panel_info(&P[i]); }
        return;
    }
    save_columns(p);
    if (r == 200) {
        g_set.colmask[p->id] = COLMASK_STD;
        for (int c = 0; c < NCOL; c++) { g_set.colorder[p->id][c] = COLSTD[c]; g_set.colw[p->id][c] = 0; }
        g_set.colorder[p->id][NCOL] = -1;
    } else g_set.colmask[p->id] ^= 1 << (r - 100);
    int hadOwner = g_wantLocalOwner;
    rebuild_columns(p);
    save_columns(p);
    settings_save();                              /* gem valget med det samme */
    layout();
    if (!hadOwner && g_wantLocalOwner && p->conn->islocal && !g_job) panel_reload(p, NULL);   /* hent ejere */
    InvalidateRect(p->hList, NULL, TRUE);
}

/* højreklik direkte på kolonneoverskriften (virker ens på alle Windows-versioner og Wine) */
static LRESULT CALLBACK hdr_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)id;
    if (m == WM_RBUTTONUP) {
        column_menu(&P[ref]);
        return 0;
    }
    if (m == WM_CONTEXTMENU) return 0;            /* menuen er allerede vist */
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, hdr_sub, id);
    return DefSubclassProc(h, m, w, l);
}

static void create_ui(HWND h)
{
    g_dpi = GetDpiForWindow(h);
    make_font();
    SHFILEINFOW sfi;
    g_il = (HIMAGELIST)SHGetFileInfoW(L"C:\\", 0, &sfi, sizeof sfi, SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
    if (SHGetFileInfoW(L"mappe", FILE_ATTRIBUTE_DIRECTORY, &sfi, sizeof sfi, SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES))
        g_dirIcon = sfi.iIcon;
    for (int i = 0; i < 2; i++) {
        Panel *p = &P[i];
        p->id = i;
        p->conn = &g_localConn;
        p->sortCol = g_set.sortCol[i];
        p->sortDesc = g_set.sortDesc[i];
        p->hDrive = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_SPLITBUTTON | BS_LEFT, 0, 0, 10, 10, h,
                                    (HMENU)(INT_PTR)(i ? IDM_DRIVE_R : IDM_DRIVE_L), g_hInst, NULL);
        p->hPath = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, h,
                                   NULL, g_hInst, NULL);
        g_oldEditProc = (WNDPROC)SetWindowLongPtrW(p->hPath, GWLP_WNDPROC, (LONG_PTR)path_proc);
        p->hList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL |
                                       LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS,
                                   0, 0, 10, 10, h, (HMENU)(INT_PTR)(500 + i), g_hInst, NULL);
        ListView_SetExtendedListViewStyle(p->hList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP);
        SetWindowTheme(p->hList, L"Explorer", NULL);
        ListView_SetImageList(p->hList, g_il, LVSIL_SMALL);
        SetWindowSubclass(ListView_GetHeader(p->hList), hdr_sub, 1, (DWORD_PTR)i);
        rebuild_columns(p);
        p->hInfo = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS, 0, 0,
                                   10, 10, h, NULL, g_hInst, NULL);
        g_hTab[i] = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_CLIPSIBLINGS | TCS_FOCUSNEVER | TCS_SINGLELINE | TCS_TOOLTIPS,
                                    0, 0, 10, 10, h, (HMENU)(INT_PTR)(520 + i), g_hInst, NULL);
        g_hQV[i] = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY |
                                       ES_AUTOHSCROLL | ES_AUTOVSCROLL | ES_NOHIDESEL, 0, 0, 10, 10, h, NULL, g_hInst, NULL);
        SendMessageW(g_hQV[i], EM_SETLIMITTEXT, 4 * 1024 * 1024, 0);
        g_hQI[i] = img_window(h, 540 + i);
    }
    const int fid[8] = {IDM_VIEW, IDM_EDIT, IDM_COPY, IDM_MOVE, IDM_MKDIR, IDM_DELETE, IDM_PROPS, IDM_EXIT};
    for (int i = 0; i < 8; i++)
        g_hFbar[i] = CreateWindowExW(0, L"BUTTON", FBAR[i], WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10, h,
                                     (HMENU)(INT_PTR)fid[i], g_hInst, NULL);
    g_hStatus = CreateWindowExW(0, STATUSCLASSNAMEW, L"", WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP, 0, 0, 0, 0, h, NULL, g_hInst, NULL);
    apply_fonts();
    g_hProg = dlgcreate(IDD_PROGRESS, h, prog_proc, 0);
    {                                                          /* ikonlinjen: ingen fil- eller netværksadgang her */
        static TbHooks th;
        th.hwnd = h;
        th.command = tbh_command;
        th.local_dir = tbh_local_dir;
        th.site = tbh_site;
        th.changed = tbh_changed;
        if (tb_create(h, &th) && g_set.toolbar) ShowWindow(tb_hwnd(), SW_SHOWNA);
    }
    menu_prepare(GetMenu(h));
    menu_states();
    static const ScrLockHooks hk = {lock_after_unlock, lock_progress};
    scrlock_init(&hk);
}

static void init_panels(void)
{
    for (int i = 0; i < 2; i++) {
        char lp[1024];
        w2ub(g_set.startMode[i] == 1 && g_set.startDir[i][0] ? g_set.startDir[i] : g_set.lastLocal[i], lp, sizeof lp);
        wchar_t *w = u2w(lp);
        DWORD a = lp[0] ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES;
        free(w);
        if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) g_localOps.home(&g_localConn, lp, sizeof lp);
        RList l = {0};
        if (g_localOps.list(&g_localConn, lp, &l)) { rlist_free(&l); lp[0] = 0; g_localOps.list(&g_localConn, "", &l); }
        applogx(LC_NAV, LOG_INFO, "%s panel starter i %s (%d element%s)", i ? "Højre" : "Venstre", lp[0] ? lp : "drevlisten", l.n,
                l.n == 1 ? "" : "er");
        panel_set_list(&P[i], lp, &l, NULL);
    }
    g_active = 1;
    set_active(0);
    SetFocus(P[0].hList);
}

/* drevlistens "Etiket – Lokal disk": oversæt drevtypen, aldrig etiketten */
static void drive_text_tr(wchar_t *s, int cap)
{
    static const wchar_t *const KIND[] = {L"Lokal disk", L"Flytbart drev (USB/SD)", L"Netværksdrev", L"CD/DVD/Blu-ray", L"RAM-disk",
                                          L"Drev", L"ingen disk"};
    if (lang_cur() == LG_DA) return;
    wchar_t out[400] = L"", *src = _wcsdup(s), *p = src;
    while (p) {
        wchar_t *q = wcsstr(p, L" – ");
        if (q) *q = 0;
        const wchar_t *use = p;
        for (size_t k = 0; k < sizeof KIND / sizeof KIND[0]; k++) if (!wcscmp(p, KIND[k])) use = TR(p);
        if (out[0]) wcsncat(out, L" – ", 399 - wcslen(out));
        wcsncat(out, use, 399 - wcslen(out));
        p = q ? q + 3 : NULL;
    }
    wcpy(s, out, (size_t)cap);
    free(src);
}

/* ================= Notifikationer fra listerne ================= */
static LRESULT on_notify(NMHDR *nh)
{
    if (nh->code == BCN_DROPDOWN && (nh->idFrom == IDM_DRIVE_L || nh->idFrom == IDM_DRIVE_R)) {   /* pilen på drevknappen */
        drive_menu(nh->idFrom == IDM_DRIVE_R);
        return 0;
    }
    for (int i = 0; i < 2; i++)                   /* højreklik på kolonneoverskriften */
        if (nh->code == NM_RCLICK && P[i].hList && nh->hwndFrom == ListView_GetHeader(P[i].hList)) {
            column_menu(&P[i]);
            return 1;
        }
    for (int i = 0; i < 2; i++)                   /* klik på et faneblad */
        if (g_hTab[i] && nh->hwndFrom == g_hTab[i]) {
            if (nh->code == TCN_SELCHANGE) tab_activate(i, TabCtrl_GetCurSel(g_hTab[i]));
            else if (nh->code == NM_RCLICK) { tab_menu(i); return 1; }        /* Luk / Luk andre / Dupliker */
            else if (nh->code == NM_CLICK && GetKeyState(VK_CONTROL) < 0) {     /* Ctrl+klik lukker */
                TCHITTESTINFO ht = {{0, 0}, 0};
                GetCursorPos(&ht.pt);
                ScreenToClient(g_hTab[i], &ht.pt);
                int k = TabCtrl_HitTest(g_hTab[i], &ht);
                if (k >= 0) tab_close_at(i, k);
            }
            return 0;
        }
    int side = nh->hwndFrom == P[0].hList ? 0 : nh->hwndFrom == P[1].hList ? 1 : -1;
    if (side < 0) return 0;
    Panel *p = &P[side];
    switch (nh->code) {
    case LVN_ITEMCHANGED: {
        const NMLISTVIEW *lv = (const NMLISTVIEW *)nh;
        if (g_qvOn && side == g_active && ((lv->uNewState ^ lv->uOldState) & LVIS_FOCUSED)) qv_schedule();
        if (lv->iItem >= 0 && (lv->uNewState & LVIS_FOCUSED) && !(lv->uOldState & LVIS_FOCUSED) && lv->iItem != p->curItem) {
            p->prevItem = p->curItem;                 /* til Shift+klik */
            p->curItem = lv->iItem;
        }
        return 0;
    }
    case LVN_GETDISPINFOW: {
        NMLVDISPINFOW *di = (NMLVDISPINFOW *)nh;
        LVITEMW *it = &di->item;
        int row = it->iItem;
        int sub = it->iSubItem >= 0 && it->iSubItem < p->nvis ? p->vis[it->iSubItem] : -1;
        if (p->hasParent && row == 0) {
            if (it->mask & LVIF_TEXT) wcpy(it->pszText, sub == 0 ? L".." : sub == 1 ? TR(L"<OP>") : L"", it->cchTextMax);
            if (it->mask & LVIF_IMAGE) it->iImage = g_dirIcon;
            return 0;
        }
        RFile *f = panel_file(p, row);
        if (!f) return 0;
        if (it->mask & LVIF_IMAGE) it->iImage = p->icons[row - p->hasParent];
        if (it->mask & LVIF_TEXT) {
            wchar_t b[64];
            switch (sub) {
            case 0: u2wb(f->name, it->pszText, it->cchTextMax); break;
            case 1:
                if (p->conn->islocal && !p->path[0]) { if (f->size) { fmt_size_short(f->size, b, 64); wcpy(it->pszText, b, it->cchTextMax); } else it->pszText[0] = 0; }
                else if (f->isdir && f->sizecalc) { fmt_size_list(f->size, b, 64); wcpy(it->pszText, b, it->cchTextMax); }
                else if (f->isdir) it->pszText[0] = 0;               /* mappe: står i kolonnen Type */
                else { fmt_size_list(f->size, b, 64); wcpy(it->pszText, b, it->cchTextMax); }
                break;
            case 2: fmt_time(f->mtime, b, 64); wcpy(it->pszText, b, it->cchTextMax); break;
            case 3:
                if (f->hasperm) { char pr[12]; fmt_perm(f->perm, f->isdir, f->islink, pr); u2wb(pr, it->pszText, it->cchTextMax); }
                else it->pszText[0] = 0;
                break;
            case 4:
                if (p->conn->islocal) {
                    if (!p->path[0]) { it->pszText[0] = 0; break; }
                    wchar_t a[8];
                    a[0] = (f->attr & FILE_ATTRIBUTE_READONLY) ? L'r' : L'-';
                    a[1] = (f->attr & FILE_ATTRIBUTE_ARCHIVE) ? L'a' : L'-';
                    a[2] = (f->attr & FILE_ATTRIBUTE_HIDDEN) ? L'h' : L'-';
                    a[3] = (f->attr & FILE_ATTRIBUTE_SYSTEM) ? L's' : L'-';
                    int k = 4;
                    if (f->attr & FILE_ATTRIBUTE_COMPRESSED) a[k++] = L'c';
                    if (f->attr & FILE_ATTRIBUTE_ENCRYPTED) a[k++] = L'e';
                    if (f->attr & FILE_ATTRIBUTE_REPARSE_POINT) a[k++] = L'l';
                    a[k] = 0;
                    wcpy(it->pszText, a, it->cchTextMax);
                } else if (f->hasperm) _snwprintf(it->pszText, it->cchTextMax, L"%04o", f->perm & 07777);
                else it->pszText[0] = 0;
                break;
            case 5:
                u2wb(f->owner, it->pszText, it->cchTextMax);
                if (p->conn->islocal && !p->path[0]) drive_text_tr(it->pszText, it->cchTextMax);   /* drevtypen */
                break;
            case 6: u2wb(f->group, it->pszText, it->cchTextMax); break;
            case 7:
                if (p->conn->islocal && !p->path[0]) { u2wb(f->owner, it->pszText, it->cchTextMax); drive_text_tr(it->pszText, it->cchTextMax); }
                else type_text(f, it->pszText, it->cchTextMax);
                break;
            }
        }
        return 0;
    }
    case NM_CUSTOMDRAW: {
        NMLVCUSTOMDRAW *cd = (NMLVCUSTOMDRAW *)nh;
        if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
            int row = (int)cd->nmcd.dwItemSpec, i = row - p->hasParent;
            int marked = i >= 0 && i < p->files.n && p->marks[i];
            int hid = i >= 0 && i < p->files.n && p->files.v[i].hidden;
            COLORREF tc = 0;
            int typed = i >= 0 && i < p->files.n && !p->files.v[i].isdir && typecol_for(p->files.v[i].name, &tc);
            if (TH_OWN() || g_th.accent) {
                int sel = ListView_GetItemState(p->hList, row, LVIS_SELECTED) & LVIS_SELECTED;
                if (sel) {
                    cd->clrTextBk = side == g_active ? g_th.selBg : g_th.selInBg;
                    cd->clrText = (side == g_active || !g_th.hc) ? g_th.selFg : g_th.panelFg;
                    if (marked && !g_th.hc) cd->clrText = g_th.mark;
                    cd->nmcd.uItemState &= ~(CDIS_SELECTED | CDIS_FOCUS);
                } else {
                    cd->clrTextBk = g_th.panelBg;
                    cd->clrText = marked ? g_th.mark : hid ? g_th.hidden : typed ? tc : g_th.panelFg;
                }
                return CDRF_NEWFONT;
            }
            if (marked) cd->clrText = g_th.mark;
            else if (hid) cd->clrText = g_th.hidden;
            else if (typed) cd->clrText = tc;
            return CDRF_DODEFAULT;
        }
        return CDRF_DODEFAULT;
    }
    case LVN_ODFINDITEMW: {
        NMLVFINDITEMW *fi = (NMLVFINDITEMW *)nh;
        if (!(fi->lvfi.flags & (LVFI_STRING | LVFI_PARTIAL)) || !fi->lvfi.psz) return -1;
        size_t l = wcslen(fi->lvfi.psz);
        int n = panel_rows(p);
        for (int k = 0; k < n; k++) {
            int row = (fi->iStart + k) % n;
            RFile *f = panel_file(p, row);
            if (!f) continue;
            wchar_t nm[300];
            u2wb(f->name, nm, 300);
            if (!_wcsnicmp(nm, fi->lvfi.psz, l)) return row;
        }
        return -1;
    }
    case NM_SETFOCUS: set_active(side); return 0;
    case NM_DBLCLK: set_active(side); do_command(IDM_OPEN); return 0;
    case NM_CLICK: {
        NMITEMACTIVATE *ia = (NMITEMACTIVATE *)nh;
        if (GetKeyState(VK_CONTROL) < 0 && ia->iItem >= 0) {
            int i = ia->iItem - p->hasParent;
            if (i >= 0 && i < p->files.n) { p->marks[i] = !p->marks[i]; ListView_RedrawItems(p->hList, ia->iItem, ia->iItem); panel_info(p); }
        } else if (GetKeyState(VK_SHIFT) < 0 && ia->iItem >= 0 && p->prevItem >= 0) {
            /* Shift+klik: markér alt fra den forrige markørplads til den klikkede (begge med) – som Total Commander */
            int a = p->prevItem, b = ia->iItem;
            if (a > b) { int t = a; a = b; b = t; }
            for (int r = a; r <= b; r++) {
                int i = r - p->hasParent;
                if (i >= 0 && i < p->files.n) p->marks[i] = 1;
            }
            ListView_RedrawItems(p->hList, a, b);
            panel_info(p);
        }
        return 0;
    }
    case NM_RCLICK: {
        set_active(side);
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, IDM_OPEN, L"&Åbn\tEnter");
        {
            RFile *cf = panel_file(p, panel_cursor(p));
            if (cf && !cf->isdir && !(p->conn->islocal && !p->path[0]))
                AppendMenuW(m, MF_STRING, IDM_ARCOPEN, arc_is_archive_name(cf->name) ? L"Åbn som &arkiv\tEnter" : L"Åbn som &arkiv\tCtrl+PgDn");
        }
        AppendMenuW(m, MF_STRING, IDM_VIEW, L"&Vis\tF3");
        AppendMenuW(m, MF_STRING, IDM_EDIT, L"&Rediger\tF4");
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
        AppendMenuW(m, MF_STRING, IDM_COPY, p->conn->isarchive && !P[1 - side].conn->isarchive ? L"&Udpak\tF5" :
                                            P[1 - side].conn->isarchive ? L"&Pak i arkivet\tF5" :
                                            P[1 - side].conn->islocal && !p->conn->islocal ? L"&Download\tF5" :
                                            !P[1 - side].conn->islocal && p->conn->islocal ? L"&Upload\tF5" : L"&Kopiér\tF5");
        AppendMenuW(m, MF_STRING, IDM_MOVE, L"&Flyt\tF6");
        AppendMenuW(m, MF_STRING, IDM_RENAME, L"&Omdøb\tF2");
        AppendMenuW(m, MF_STRING, IDM_DELETE, L"&Slet\tF8");
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
        AppendMenuW(m, MF_STRING, IDM_MKDIR, L"Ny &mappe\tF7");
        AppendMenuW(m, MF_STRING, IDM_NEWFILE, L"Ny f&il\tShift+F4");
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
        AppendMenuW(m, MF_STRING, IDM_COPYPATH, L"Kopiér s&ti\tCtrl+Shift+C");
        AppendMenuW(m, MF_STRING, IDM_PROPS, L"&Egenskaber\tF9");
        POINT pt;
        GetCursorPos(&pt);
        int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_hwndMain, NULL);
        DestroyMenu(m);
        if (c) do_command(c);
        return 0;
    }
    case LVN_BEGINDRAG:
    case LVN_BEGINRDRAG:
        set_active(side);
        dnd_begin(p, ((NMLISTVIEW *)nh)->iItem);
        return 0;
    case LVN_COLUMNCLICK: {
        NMLISTVIEW *lv = (NMLISTVIEW *)nh;
        set_active(side);
        int map[NCOL] = {0, 3, 2, 4, 5, 6, 7, 1};     /* Type sorterer efter endelse */
        int logical = lv->iSubItem >= 0 && lv->iSubItem < p->nvis ? p->vis[lv->iSubItem] : 0;
        sort_by(map[logical]);
        return 0;
    }
    }
    return 0;
}

/* ================= Træk og slip ================= */
static struct { RFile *items; int n, side; } g_dnd;

/* hvilket panel ligger under punktet (skærmkoordinater)? -1 = intet */
static int dnd_hit(POINT pt)
{
    if (tb_hit_screen(pt)) return tb_editable() ? 2 : -1;     /* ikonlinjen */
    for (int i = 0; i < 2; i++) {
        HWND w[3] = {P[i].hList, P[i].hPath, P[i].hInfo};
        for (int k = 0; k < 3; k++) {
            RECT r;
            if (w[k] && IsWindowVisible(w[k]) && GetWindowRect(w[k], &r) && PtInRect(&r, pt)) {
                if (P[i].conn->islocal && !P[i].path[0]) return -1;   /* drevlisten kan ikke modtage filer */
                return i;
            }
        }
    }
    return -1;
}

/* træk startet i et panel (LVN_BEGINDRAG) */
static void dnd_begin(Panel *p, int item)
{
    int i = item - p->hasParent;
    if (i < 0 || i >= p->files.n || (p->conn->islocal && !p->path[0])) return;
    RFile *items;
    int n;
    if (p->marks[i]) n = get_sel(p, &items);          /* markerede filer følger med */
    else {
        items = calloc(1, sizeof(RFile));
        items[0] = p->files.v[i];
        items[0].name = xstrdup(p->files.v[i].name);
        n = 1;
    }
    if (!n) return;
    if (g_dnd.items) free_sel(g_dnd.items, g_dnd.n);
    g_dnd.items = items;
    g_dnd.n = n;
    g_dnd.side = p->id;
    wchar_t **files = NULL;
    if (p->conn->islocal) {                            /* lokale filer kan også trækkes ud til Stifinder */
        files = calloc(n, sizeof(wchar_t *));
        for (int k = 0; k < n && files; k++) {
            char full[2048];
            path_join(full, sizeof full, p->path, items[k].name, '\\');
            files[k] = u2w(full);
        }
    }
    applog("Træk startet fra %s panel: %d element(er)", p->id ? "højre" : "venstre", n);
    DWORD eff = dnd_drag(p->id, (const wchar_t *const *)files, files ? n : 0);
    if (files) { for (int k = 0; k < n; k++) free(files[k]); free(files); }
    /* sluppet uden for OneSFTP (fx Stifinder): opdatér panelet, hvis filerne blev flyttet */
    if (eff == DROPEFFECT_MOVE && p->conn->islocal) panel_reload(p, NULL);
}

/* sluppet på det andet panel: kopiér/flyt med den normale bekræftelse */
static void dnd_panel_drop(int src, int move)
{
    if (!g_dnd.items || g_dnd.side != src) return;
    RFile *items = g_dnd.items;
    int n = g_dnd.n;
    g_dnd.items = NULL;
    g_dnd.n = 0;

    if (busy_check()) { free_sel(items, n); return; }
    applog("Sluppet på %s panel: %s %d element(er)", src ? "venstre" : "højre", move ? "flyt" : "kopiér", n);
    set_active(src);
    cmd_copy_items(move, 0, items, n);
}

/* panelets elementer sluppet på ikonlinjen: bliver knapper – intet kopieres */
static void dnd_toolbar_drop(int src, POINT pt)
{
    tb_hover(NULL);
    if (!g_dnd.items || g_dnd.side != src) return;
    RFile *items = g_dnd.items;
    int n = g_dnd.n;
    g_dnd.items = NULL;
    g_dnd.n = 0;
    tb_drop_from_panel(&P[src], items, n, tb_drop_index(pt));
    free_sel(items, n);
}

/* filer sluppet fra Stifinder (eller et andet program) */
static void on_drop_files(DndFiles *df)
{
    if (df->side == 2) {                                       /* på ikonlinjen: knapper til filerne/mapperne */
        if (!tb_editable()) msg_info(g_hwndMain, L"Ikonlinje", L"Knapperne på ikonlinjen er låst og kan ikke ændres.");
        else tb_add_local((const wchar_t *const *)df->v, df->n, tb_drop_index(df->pt));
        tb_hover(NULL);
        dnd_files_free(df);
        return;
    }
    Panel *p = &P[df->side];
    if (!df->n || busy_check() || (p->conn->islocal && !p->path[0]) || !arc_big_check(p->conn)) { dnd_files_free(df); return; }
    Job *j = job_new(J_COPY);
    j->items = calloc(df->n, sizeof(RFile));
    int other = 0;
    for (int i = 0; i < df->n; i++) {
        char *u = w2u(df->v[i]);
        char dir[2048], name[512];
        scpy(dir, u, sizeof dir);
        path_parent(dir, '\\', name, sizeof name);
        if (!j->nitems) scpy(j->srcdir, dir, sizeof j->srcdir);
        if (!name[0] || _stricmp(dir, j->srcdir)) { free(u); other++; continue; }
        WIN32_FILE_ATTRIBUTE_DATA fa;
        RFile *rf = &j->items[j->nitems];
        memset(rf, 0, sizeof *rf);
        if (GetFileAttributesExW(df->v[i], GetFileExInfoStandard, &fa)) {
            rf->isdir = (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            rf->size = ((u64)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
            rf->mtime = ft2unix(&fa.ftLastWriteTime);
        }
        rf->name = xstrdup(name);
        j->nitems++;
        free(u);
    }
    dnd_files_free(df);
    wchar_t desc[300], t[1800], tgt[1200];
    sel_desc(j->items, j->nitems, desc, 300);
    panel_label(p, tgt, 1200);
    _snwprintf(t, 1800, TR(L"%s %s til:\n%s%s"), TR(p->conn->islocal ? L"Kopiér" : L"Upload"), desc, tgt,
               other ? TR(L"\n\n(Filer fra andre mapper i samme træk er sprunget over.)") : L"");
    if (!j->nitems || !confirm(g_hwndMain, p->conn->islocal ? L"Kopiér" : L"Upload", t)) { job_free(j); return; }
    applog("Filer sluppet fra Stifinder på %s panel: %d element(er) fra %s", p->id ? "højre" : "venstre", j->nitems, j->srcdir);
    j->src = &g_localConn;
    j->dst = p->conn;
    j->panel = 1 - p->id;
    j->other = p->id;
    scpy(j->dstdir, p->path, sizeof j->dstdir);
    if (j->dst == j->src && !_stricmp(j->dstdir, j->srcdir)) { job_free(j); return; }
    submit(j);
}

/* reserve, hvis OLE ikke kunne startes: gammeldags WM_DROPFILES */
static void on_drop(HDROP hd)
{
    POINT pt;
    DragQueryPoint(hd, &pt);
    ClientToScreen(g_hwndMain, &pt);
    int side = dnd_hit(pt);
    UINT n = DragQueryFileW(hd, 0xFFFFFFFF, NULL, 0);
    DndFiles *df = side >= 0 && n ? calloc(1, sizeof *df) : NULL;
    if (df) {
        df->side = side;
        df->pt = pt;
        df->v = calloc(n, sizeof(wchar_t *));
        for (UINT i = 0; i < n && df->v; i++) {
            UINT l = DragQueryFileW(hd, i, NULL, 0);
            df->v[df->n] = malloc((l + 1) * sizeof(wchar_t));
            if (df->v[df->n]) { DragQueryFileW(hd, i, df->v[df->n], l + 1); df->n++; }
        }
    }
    DragFinish(hd);
    if (df) on_drop_files(df);
}

/* ================= Vinduesprocedure ================= */
static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    LRESULT tr;
    if (theme_menubar(h, m, w, l, &tr)) return tr;
    switch (m) {
    case WM_CREATE:
        g_hwndMain = h;
        create_ui(h);
        SetTimer(h, TIMER_PROGRESS, 150, NULL);
        SetTimer(h, TIMER_WATCH, 1000, NULL);
        SetTimer(h, TIMER_KEEP, 10000, NULL);
        WTSRegisterSessionNotification(h, NOTIFY_FOR_THIS_SESSION);   /* lås, når Windows låses */
        return 0;
    case WM_SIZE:
        layout();
        scrlock_resize();
        return 0;
    case WM_SETCURSOR:
        if ((HWND)w == h && LOWORD(l) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(h, &pt);
            if (g_splitDrag || PtInRect(&g_splitRc, pt)) {
                SetCursor(LoadCursor(NULL, IDC_SIZEWE));
                return TRUE;
            }
        }
        break;
    case WM_LBUTTONDOWN: {
        POINT pt = {(short)LOWORD(l), (short)HIWORD(l)};
        if (PtInRect(&g_splitRc, pt)) {
            g_splitDrag = 1;
            g_splitOff = pt.x - g_splitRc.left;
            SetCapture(h);
            return 0;
        }
        break;
    }
    case WM_MOUSEMOVE:
        if (g_splitDrag) {
            split_drag_to((short)LOWORD(l) - g_splitOff);
            UpdateWindow(h);
            return 0;
        }
        break;
    case WM_LBUTTONUP:
        if (g_splitDrag) {
            ReleaseCapture();
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        g_splitDrag = 0;
        break;
    case WM_LBUTTONDBLCLK: {
        POINT pt = {(short)LOWORD(l), (short)HIWORD(l)};
        if (PtInRect(&g_splitRc, pt)) {
            split_set(500);
            return 0;
        }
        break;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        split_paint(dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)l;
        mm->ptMinTrackSize.x = S(640);
        mm->ptMinTrackSize.y = S(400);
        return 0;
    }
    case WM_DPICHANGED: {
        g_dpi = HIWORD(w);
        make_font();
        apply_fonts();
        RECT *r = (RECT *)l;
        SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SETFOCUS:
        SetFocus(AP()->hList);
        return 0;
    case WM_CTLCOLOREDIT: {
        HWND c = (HWND)l;
        int side = c == P[0].hPath ? 0 : c == P[1].hPath ? 1 : -1;
        if (side >= 0) {
            int act = side == g_active;
            COLORREF bg = act ? g_th.pathActBg : g_th.pathBg;
            COLORREF fg = (act && g_th.hc == 1) ? RGB(0, 0, 0) : (act && g_th.hc == 2) ? GetSysColor(COLOR_HIGHLIGHTTEXT) : g_th.pathFg;
            SetBkColor((HDC)w, bg);
            SetTextColor((HDC)w, fg);
            return (LRESULT)theme_brush(bg);
        }
        break;
    }
    case WM_CTLCOLORSTATIC:
        if ((HWND)l && ((HWND)l == g_hQV[0] || (HWND)l == g_hQV[1])) {   /* hurtigvisning: som et panel */
            SetTextColor((HDC)w, g_th.panelFg);
            SetBkColor((HDC)w, g_th.panelBg);
            return (LRESULT)theme_brush(g_th.panelBg);
        }
        if (TH_OWN()) {
            SetTextColor((HDC)w, g_th.fg);
            SetBkColor((HDC)w, g_th.bg);
            return (LRESULT)theme_brush(g_th.bg);
        }
        break;
    case WM_ERASEBKGND:
        if (TH_OWN()) {
            RECT r;
            GetClientRect(h, &r);
            FillRect((HDC)w, &r, theme_brush(g_th.bg));
            return 1;
        }
        break;
    case WM_MEASUREITEM:
        if (green_menu_measure((MEASUREITEMSTRUCT *)l)) return TRUE;
        break;
    case WM_MENUCHAR: {
        LRESULT res;
        if (green_menu_char((HMENU)l, (wchar_t)LOWORD(w), &res)) return res;
        break;
    }
    case WM_DRAWITEM: {
        DRAWITEMSTRUCT *di = (DRAWITEMSTRUCT *)l;
        if (green_menu_draw(di)) return TRUE;
        if (di->hwndItem == g_hStatus) {
            FillRect(di->hDC, &di->rcItem, theme_brush(g_th.statusBg));
            SetBkMode(di->hDC, TRANSPARENT);
            SetTextColor(di->hDC, g_th.statusFg);
            RECT r = di->rcItem;
            r.left += S(4);
            DrawTextW(di->hDC, (const wchar_t *)di->itemData, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            return TRUE;
        }
        break;
    }
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
        apply_theme();
        break;
    case WM_NOTIFY:
        return on_notify((NMHDR *)l);
    case WM_COMMAND:
        if (HIWORD(w) == BN_CLICKED || HIWORD(w) == 0 || HIWORD(w) == 1) {
            int id = LOWORD(w);
            if ((id >= IDM_CONNECT && id < IDM_DRIVE_BASE) || id == IDM_TOOLBAR || id == IDM_TBSETTINGS) {
                if (HIWORD(w) == 0 && !l) sound_play(4, 0);        /* klik i menuen */
                do_command(id);
                if (l) SetFocus(AP()->hList);
            }
        }
        return 0;
    case WM_CONTEXTMENU:
        for (int i = 0; i < 2; i++)
            if ((HWND)w == ListView_GetHeader(P[i].hList)) { column_menu(&P[i]); return 0; }
        if ((HWND)w == h && l != (LPARAM)-1) {                    /* højreklik på menulinjen: vis/skjul ikonlinjen */
            LRESULT hit = DefWindowProcW(h, WM_NCHITTEST, 0, l);
            if (hit == HTMENU || hit == HTCLIENT) { bar_menu(h, (short)LOWORD(l), (short)HIWORD(l)); return 0; }
        }
        break;
    case WM_DROPFILES:
        on_drop((HDROP)w);
        return 0;
    case WM_APP_DND:
        if (w & DND_TOOLBAR) {
            POINT pt = {(short)LOWORD(l), (short)HIWORD(l)};
            dnd_toolbar_drop((int)(w & 1), pt);
        } else dnd_panel_drop((int)w, (int)l);
        return 0;
    case WM_DEVICECHANGE:
        if ((w == DBT_DEVICEARRIVAL || w == DBT_DEVICEREMOVECOMPLETE) && l &&
            ((DEV_BROADCAST_HDR *)l)->dbch_devicetype == DBT_DEVTYP_VOLUME)
            drives_changed(((DEV_BROADCAST_VOLUME *)l)->dbcv_unitmask, w == DBT_DEVICEARRIVAL);
        return TRUE;
    case WM_APP_DNDFILES:
        on_drop_files((DndFiles *)l);
        return 0;
    case WM_MENUDRAG: {                                         /* menupunkt trækkes mod ikonlinjen */
        UINT id = GetMenuItemID((HMENU)l, (int)w);
        if (id == (UINT)-1 || !tb_cmd_valid((int)id) || !g_set.toolbar || !tb_editable()) return MND_CONTINUE;
        PostMessageW(h, WM_APP_TBMENUDRAG, (WPARAM)id, 0);
        return MND_ENDMENU;
    }
    case WM_APP_TBMENUDRAG: {
        int pos = tb_track_drag(h);
        if (pos >= 0) tb_add_cmd((int)w, pos);
        return 0;
    }
    case WM_TIMER:
        if (w == TIMER_QV) { qv_update(); return 0; }
        if (w == TIMER_NOTIFY) { KillTimer(h, TIMER_NOTIFY); notify_clear(); return 0; }
        if (w == TIMER_CLIP) {
            KillTimer(h, TIMER_CLIP);
            if (GetClipboardSequenceNumber() == g_clipSeq && OpenClipboard(h)) {
                EmptyClipboard();
                CloseClipboard();
                applogx(LC_SECURITY, LOG_INFO, "Udklipsholderen er ryddet (30 sek. efter Kopiér sti)");
            }
        } else if (w == TIMER_PROGRESS) prog_update();
        else if (w == TIMER_WATCH) watch_tick();
        else if (w == TIMER_KEEP && !scrlock_active() && g_set.screenLockMin > 0 && lock_idle_ms() > (DWORD)g_set.screenLockMin * 60000u) {
            wchar_t why[160];
            _snwprintf(why, 160, L"Skærmlås efter %d min. uden aktivitet", g_set.screenLockMin);
            if (scrlock_engage(why, 0)) g_lastInput = GetTickCount();     /* kunne ikke: prøv ikke igen hvert sekund */
        }
        else if (w == TIMER_KEEP && g_lockPending && !g_job) {
            g_lockPending = 0;
            lock_all(L"Låst, fordi Windows blev låst (efter overførslen)");
        }
        else if (w == TIMER_KEEP && g_set.idleMin > 0 && !g_job && !g_nwatch &&
                 GetTickCount() - g_lastInput > (DWORD)g_set.idleMin * 60000u &&
                 (!P[0].conn->islocal || !P[1].conn->islocal || vault_unlocked())) {
            wchar_t why[160];
            _snwprintf(why, 160, L"Forbindelser afbrudt og låst efter %d min. uden aktivitet", g_set.idleMin);
            lock_all(why);
        }
        else if (w == TIMER_KEEP && !g_job && g_set.keepaliveSec > 0 &&
                 GetTickCount() - g_lastActivity > (DWORD)g_set.keepaliveSec * 1000u) {
            for (int i = 0; i < 2; i++) {
                Conn *kc = P[i].depth ? P[i].stk[0].conn : P[i].conn;     /* inde i et arkiv: hold serveren vågen */
                if (!kc->islocal && kc->connected && !kc->lost && kc->ops->keepalive && !keep_queued(kc)) {
                    Job *j = job_new(J_KEEPALIVE);
                    j->src = kc;
                    j->panel = i;
                    j->silent = 1;
                    submit(j);                                            /* står i kø, hvis noget andet kører */
                }
            }
            tabs_keepalive();                                             /* også forbindelser i skjulte faneblade */
            g_lastActivity = GetTickCount();
        }
        return 0;
    case WM_APP_ASK: {
        struct { int kind; const wchar_t *text; int result; } *a = (void *)l;
        if (g_hProg && g_job && !g_pqOn && !scrlock_active() && (a->kind == ASK_OVERWRITE || a->kind == ASK_ERROR)) {
            /* Ét samlet vindue: spørgsmålet vises nederst i selve fremskridtsvinduet (det bliver højere),
               så kopieringen og "Filen findes allerede" er den samme boks. */
            a->result = prog_ask(a->kind, a->text);
            return 0;
        }
        HWND owner = IsWindowVisible(g_hProg) ? g_hProg : h;
        a->result = ask_dialog(owner, a->kind, a->text);
        return 0;
    }
    case WM_APP_PROMPT: {
        struct { const wchar_t *title, *text; wchar_t *out; int cap, pw, result; } *a = (void *)l;
        HWND owner = IsWindowVisible(g_hProg) ? g_hProg : h;
        a->result = dlg_input(owner, a->title, a->text, a->out, a->cap, a->pw ? IN_PASSWORD : 0);
        return 0;
    }
    case WM_APP_UPDATE:
        update_result(l);
        return 0;
    case WM_APP + 90:                               /* Windows-beskeden (ekstra.c) */
        if (LOWORD(l) == NIN_BALLOONUSERCLICK || LOWORD(l) == WM_LBUTTONUP) {
            if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
            SetForegroundWindow(h);
            notify_clear();
        } else if (LOWORD(l) == NIN_BALLOONTIMEOUT || LOWORD(l) == NIN_BALLOONHIDE) notify_clear();
        return 0;
    case WM_APP_JOBDONE:
        on_job_done((Job *)l);
        return 0;
    case WM_CLOSE:
        if (scrlock_active()) {               /* lås op først (Windows kan stadig lukke ned) */
            MessageBeep(MB_ICONWARNING);
            return 0;
        }
        if (g_job && !confirm(h, L"Afslut", L"En handling er stadig i gang. Vil du afbryde den og afslutte?")) return 0;
        if (g_nwatch) {
            wchar_t t[300];
            _snwprintf(t, 300, L"Du redigerer %d fil(er) fra serveren. Ændringer, du gemmer efter at OneSFTP er lukket, "
                               L"bliver IKKE uploadet, og de midlertidige kopier slettes.\n\nLuk alligevel?", g_nwatch);
            if (!confirm(h, L"Filer under redigering", t)) return 0;
        }
        InterlockedExchange(&g_cancel, 1);
        {
            WINDOWPLACEMENT wp;
            wp.length = sizeof wp;
            GetWindowPlacement(h, &wp);
            g_set.maximized = wp.showCmd == SW_SHOWMAXIMIZED;
            RECT r = wp.rcNormalPosition;
            g_set.winX = r.left;
            g_set.winY = r.top;
            g_set.winW = r.right - r.left;
            g_set.winH = r.bottom - r.top;
            for (int i = 0; i < 2; i++) {
                g_set.sortCol[P[i].id] = P[i].sortCol;
                g_set.sortDesc[P[i].id] = P[i].sortDesc;
                save_columns(&P[i]);
                const char *lp = P[i].conn->islocal ? P[i].path : P[i].localPath;
                if (lp[0]) u2wb(lp, g_set.lastLocal[i], MAX_PATH);
                if (g_set.clearHistory) g_set.lastLocal[i][0] = 0;     /* ryd historik ved lukning */
            }
            tabs_save();                                /* faneblade huskes til næste gang */
            if (g_set.clearHistory) applogx(LC_SECURITY, LOG_INFO, "Historik ryddet ved lukning (seneste mapper)");
            if (!g_skipSaveOnExit) settings_save();
        }
        notify_clear();
        if (!g_job) {
            tabs_release_all();                         /* forbindelser i skjulte faneblade */
            for (int i = 0; i < 2; i++) {
                if (P[i].depth) arc_leave(&P[i], 2);    /* luk arkiver (sletter midlertidige kopier) */
                if (!P[i].conn->islocal && P[i].conn->priv) P[i].conn->ops->disconnect(P[i].conn);
            }
        }
        DestroyWindow(h);
        return 0;
    case WM_WTSSESSION_CHANGE:
        if (w == WTS_SESSION_LOCK) win_lock_event(L"Låst, fordi Windows blev låst");
        return 0;
    case WM_POWERBROADCAST:
        if (w == PBT_APMSUSPEND) win_lock_event(L"Låst, fordi pc'en gik i dvale");
        return TRUE;
    case WM_DESTROY:
        WTSUnRegisterSessionNotification(h);
        dnd_done();
        applogx(LC_PROGRAM, LOG_INFO, "===== OneSFTP afsluttet =====");
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

/* ================= Spørgsmål fra arbejdstråd ================= */
int ui_ask(int kind, const wchar_t *text)
{
    if (g_testmode) {
        switch (kind) {
        case ASK_HOSTKEY: case ASK_CERT: return R_ONCE;
        case ASK_OVERWRITE: return OW_ALL;
        case ASK_ERROR: return ER_SKIP;
        default: return 1;
        }
    }
    struct { int kind; const wchar_t *text; int result; } a = {kind, text, 0};
    SendMessageW(g_hwndMain, WM_APP_ASK, 0, (LPARAM)&a);
    return a.result;
}

int ui_prompt(const wchar_t *title, const wchar_t *text, wchar_t *out, int cap, int password)
{
    if (g_testmode) return 0;
    struct { const wchar_t *title, *text; wchar_t *out; int cap, pw, result; } a = {title, text, out, cap, password, 0};
    SendMessageW(g_hwndMain, WM_APP_PROMPT, 0, (LPARAM)&a);
    return a.result;
}

/* ================= Selvtest (bruges til fejlfinding: OneSFTP.exe /test URL logfil) ================= */
static int t_ok = 1;
#define CHECK(cond, ...) do { if (cond) applog("  OK:   " __VA_ARGS__); else { applog("  FEJL: " __VA_ARGS__); t_ok = 0; } } while (0)

static int t_run(Job *j)
{
    InterlockedExchange(&g_cancel, 0);
    job_run(j);
    int r = j->result;
    if (r) applog("  (job-fejl: %s)", j->err);
    return r;
}

static void t_write(const wchar_t *path, const char *data, size_t n)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    DWORD wr;
    WriteFile(h, data, (DWORD)n, &wr, NULL);
    CloseHandle(h);
}

static char *t_read(const wchar_t *path, size_t *n)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { *n = 0; return NULL; }
    DWORD sz = GetFileSize(h, NULL), rd = 0;
    char *b = malloc(sz + 1);
    ReadFile(h, b, sz, &rd, NULL);
    CloseHandle(h);
    *n = rd;
    return b;
}

static int run_test(const wchar_t *url, const wchar_t *logpath)
{
    g_testmode = 1;
    g_logfile = wfopen_own(logpath, L"wb", 1);
    g_set.confirmOverwrite = 0;
    g_set.keepTime = 1;
    g_set.showHidden = 1;
    g_set.recycle = 0;
    applog("=== OneSFTP %s selvtest ===", APP_VER_A);
    CHECK(!name_ok("..", 0) && !name_ok("../x", 0) && !name_ok("a/b", 0) && !name_ok("..\\x", 1) &&
          !name_ok("a\\b", 1) && !name_ok("CON", 1) && !name_ok("nul.txt", 1) && !name_ok("x.", 1) &&
          !name_ok("c:x", 1) && !name_ok("a\tb", 0) && name_ok("index.php", 1) && name_ok("æøå test.txt", 1) &&
          name_ok(".htaccess", 1) && name_ok("a\\b", 0), "filnavnskontrol afviser farlige navne");
    CHECK(is_risky_ext("x.EXE") && is_risky_ext("a.js") && is_risky_ext("b.hta") && !is_risky_ext("a.php") &&
          !is_risky_ext("noext"), "F3 genkender programfiler");
    Site s;
    if (site_from_url(url, &s)) { applog("Ugyldig URL"); return 2; }
    {                                   /* nøglefil til selvtesten: miljøvariablen ONESFTP_TESTKEY */
        wchar_t kf[MAX_PATH];
        if (selftest_env(L"ONESFTP_TESTKEY", kf, MAX_PATH) && kf[0]) {
            wcpy(s.keyfile, kf, MAX_PATH);
            applog("Logger ind med nøglefil");
        }
    }
    if (!s.pass[0] && s.user[0] && !s.keyfile[0]) {      /* undgå kode på kommandolinjen */
        wchar_t pr[400];
        _snwprintf(pr, 400, L"Adgangskode for %s@%s:", s.user, s.host);
        dlg_input(NULL, L"OneSFTP selvtest", pr, s.pass, 256, IN_PASSWORD);
    }
    {
        Site t = s;
        char a[512], b[512];
        w2ub(s.pass, a, sizeof a);
        pass_protect(&t);
        pass_plain(&t, b, sizeof b);
        CHECK(t.passprot && !strcmp(a, b), "kode beskyttet i hukommelsen og læsbar igen (%s)",
              memcmp(t.pass, s.pass, sizeof s.pass) ? "krypteret" : "ADVARSEL: systemet krypterede ikke – fx Wine");
        SecureZeroMemory(a, sizeof a);
        SecureZeroMemory(b, sizeof b);
    }
    Conn *c = calloc(1, sizeof *c);
    c->site = s;
    pass_protect(&c->site);
    c->ops = ops_for_proto(s.proto);
    Job *j = job_new(J_CONNECT);
    j->src = c;
    if (t_run(j)) { applog("TEST RESULTAT: FEJL (kunne ikke forbinde)"); return 1; }
    char base[1024];
    scpy(base, j->listpath, sizeof base);
    applog("Startmappe %s indeholder %d elementer", base, j->list.n);
    job_free(j);

    if (c->ops == &g_httpOps) {               /* kun læsning: list og hent */
        j = job_new(J_LIST);
        j->src = c;
        scpy(j->arg, base, sizeof j->arg);
        CHECK(!t_run(j) && j->list.n > 0, "HTTP-mappeoversigt læst (%d elementer)", j->list.n);
        int dirs = 0, files = 0;
        RFile *pick = NULL;
        for (int i = 0; i < j->list.n; i++) {
            applog("    %s%s", j->list.v[i].name, j->list.v[i].isdir ? "/" : "");
            if (j->list.v[i].isdir) dirs++; else { files++; if (!pick) pick = &j->list.v[i]; }
        }
        CHECK(dirs > 0 && files > 0, "både mapper og filer genkendt (%d/%d)", dirs, files);
        wchar_t tmp2[MAX_PATH], l2w[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp2);
        _snwprintf(l2w, MAX_PATH, L"%sonesftp_http", tmp2);
        CreateDirectoryW(l2w, NULL);
        if (pick) {
            Job *d = job_new(J_COPY);
            d->src = c;
            d->dst = &g_localConn;
            scpy(d->srcdir, base, sizeof d->srcdir);
            w2ub(l2w, d->dstdir, sizeof d->dstdir);
            d->nitems = 1;
            d->items = calloc(1, sizeof(RFile));
            d->items[0] = *pick;
            d->items[0].name = xstrdup(pick->name);
            CHECK(!t_run(d) && d->okcount == 1, "fil hentet over HTTP: %s", pick->name);
            job_free(d);
            Job *m = job_new(J_MKDIR);
            m->src = c;
            path_join(m->arg, sizeof m->arg, base, "skal_fejle", '/');
            CHECK(t_run(m) != 0, "skrivning afvises (kun læsning)");
            job_free(m);
        }
        job_free(j);
        c->ops->disconnect(c);
        applog("TEST RESULTAT: %s", t_ok ? "OK" : "FEJL");
        return t_ok ? 0 : 1;
    }
    if ((c->ops == &g_s3Ops || c->ops == &g_azureOps) && !strcmp(base, "/") && c->site.rdir[0]) {
        char want[600];                        /* startbucket/-container fandtes ikke: opret den og arbejd derinde */
        w2ub(c->site.rdir, want, sizeof want);
        char *sl2 = strchr(want + 1, '/');
        if (sl2) *sl2 = 0;
        j = job_new(J_MKDIR);
        j->src = c;
        scpy(j->arg, want, sizeof j->arg);
        CHECK(!t_run(j), "opret %s %s", c->ops == &g_s3Ops ? "bucket" : "container", want);
        job_free(j);
        scpy(base, want, sizeof base);
        j = job_new(J_MKDIR);
        j->src = c;
        scpy(j->arg, "/ugyldigt_navn", sizeof j->arg);
        CHECK(t_run(j) != 0, "ugyldigt navn afvises med forklaring");
        job_free(j);
    }

    /* lokale testfiler */
    wchar_t tmp[MAX_PATH], l1[MAX_PATH], l2[MAX_PATH], f[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    _snwprintf(l1, MAX_PATH, L"%sonesftp_t1", tmp);
    _snwprintf(l2, MAX_PATH, L"%sonesftp_t2", tmp);
    CreateDirectoryW(l1, NULL);
    CreateDirectoryW(l2, NULL);
    size_t big = 1536 * 1024 + 123;
    char *data = malloc(big);
    unsigned x = 12345;
    for (size_t i = 0; i < big; i++) { x = x * 1103515245 + 12345; data[i] = (char)(x >> 16); }
    _snwprintf(f, MAX_PATH, L"%s\\data.bin", l1);
    t_write(f, data, big);
    _snwprintf(f, MAX_PATH, L"%s\\æøå test.txt", l1);
    t_write(f, "Hej fra OneSFTP – æøå ÆØÅ\r\n", strlen("Hej fra OneSFTP – æøå ÆØÅ\r\n"));
    _snwprintf(f, MAX_PATH, L"%s\\under", l1);
    CreateDirectoryW(f, NULL);
    _snwprintf(f, MAX_PATH, L"%s\\under\\x.txt", l1);
    t_write(f, "x", 1);
    char l1u[1024], l2u[1024], rdir[1100];
    w2ub(l1, l1u, sizeof l1u);
    w2ub(l2, l2u, sizeof l2u);
    path_join(rdir, sizeof rdir, base, "onesftp_test", '/');

    if (c->ops == &g_tftpOps) {               /* TFTP: send, se, hent */
        j = job_new(J_COPY);
        j->src = &g_localConn;
        j->dst = c;
        scpy(j->srcdir, l1u, sizeof j->srcdir);
        scpy(j->dstdir, "/", sizeof j->dstdir);
        j->nitems = 1;
        j->items = calloc(1, sizeof(RFile));
        j->items[0].name = xstrdup("data.bin");
        j->items[0].size = big;
        DWORD t1 = GetTickCount();
        CHECK(!t_run(j) && j->okcount == 1, "TFTP-upload af %zu bytes (%lu ms)", big, GetTickCount() - t1);
        job_free(j);
        j = job_new(J_LIST);
        j->src = c;
        scpy(j->arg, "/", sizeof j->arg);
        t_run(j);
        int seen = 0;
        for (int i = 0; i < j->list.n; i++) if (!strcmp(j->list.v[i].name, "data.bin") && j->list.v[i].size == big) seen = 1;
        CHECK(seen, "filen ses i panelet med korrekt størrelse (tsize)");
        Job *d = job_new(J_COPY);
        d->src = c;
        d->dst = &g_localConn;
        scpy(d->srcdir, "/", sizeof d->srcdir);
        scpy(d->dstdir, l2u, sizeof d->dstdir);
        d->items = j->list.v;
        d->nitems = j->list.n;
        memset(&j->list, 0, sizeof j->list);
        job_free(j);
        t1 = GetTickCount();
        CHECK(!t_run(d), "TFTP-download (%lu ms)", GetTickCount() - t1);
        job_free(d);
        size_t nb;
        _snwprintf(f, MAX_PATH, L"%s\\data.bin", l2);
        char *bk = t_read(f, &nb);
        CHECK(bk && nb == big && !memcmp(bk, data, big), "data.bin identisk efter TFTP frem og tilbage");
        free(bk);
        j = job_new(J_MKDIR);
        j->src = c;
        scpy(j->arg, "/mappe", sizeof j->arg);
        CHECK(t_run(j) != 0, "mapper afvises pænt (TFTP har ingen)");
        job_free(j);
        c->ops->disconnect(c);
        free(data);
        applog("TEST RESULTAT: %s", t_ok ? "OK" : "FEJL");
        return t_ok ? 0 : 1;
    }

    /* ryd evt. gammel testmappe */
    j = job_new(J_DELETE);
    j->src = c;
    j->silent = 1;
    j->skipall = 1;
    scpy(j->srcdir, base, sizeof j->srcdir);
    j->nitems = 1;
    j->items = calloc(1, sizeof(RFile));
    j->items[0].name = xstrdup("onesftp_test");
    j->items[0].isdir = 1;
    job_run(j);
    job_free(j);

    j = job_new(J_MKDIR);
    j->src = c;
    scpy(j->arg, rdir, sizeof j->arg);
    CHECK(!t_run(j), "mkdir %s", rdir);
    job_free(j);

    /* upload */
    j = job_new(J_COPY);
    j->src = &g_localConn;
    j->dst = c;
    scpy(j->srcdir, l1u, sizeof j->srcdir);
    scpy(j->dstdir, rdir, sizeof j->dstdir);
    RList ll = {0};
    g_localOps.list(&g_localConn, l1u, &ll);
    j->items = ll.v;
    j->nitems = ll.n;
    memset(&ll, 0, sizeof ll);
    DWORD t0 = GetTickCount();
    CHECK(!t_run(j) && j->okcount >= 3, "upload af %d elementer (%d filer ok) på %lu ms", j->nitems, j->okcount, GetTickCount() - t0);
    job_free(j);

    /* list */
    j = job_new(J_LIST);
    j->src = c;
    scpy(j->arg, rdir, sizeof j->arg);
    t_run(j);
    int found = 0;
    for (int i = 0; i < j->list.n; i++) {
        RFile *r = &j->list.v[i];
        char pr[12];
        fmt_perm(r->perm, r->isdir, r->islink, pr);
        applog("    %-20s %10llu %s %lld", r->name, r->size, pr, r->mtime);
        if (!strcmp(r->name, "data.bin") && r->size == big) found++;
        if (!strcmp(r->name, "æøå test.txt")) found++;
        if (!strcmp(r->name, "under") && r->isdir) found++;
    }
    CHECK(found == 3, "listning viser de 3 uploadede elementer korrekt");
    {                                          /* søg efter filer (Alt+F7) på serveren, med undermapper */
        Job *sj = job_new(J_SEARCH);
        sj->src = c;
        scpy(sj->arg, rdir, sizeof sj->arg);
        scpy(sj->arg2, "*.TXT", sizeof sj->arg2);
        sj->move = 1;
        int sok = !t_run(sj), hx = 0, hae = 0;
        for (int i = 0; i < sj->list.n; i++) {
            if (!strcmp(sj->list.v[i].name, "under/x.txt")) hx = 1;
            if (strstr(sj->list.v[i].name, "test.txt")) hae = 1;
        }
        CHECK(sok && sj->list.n == 2 && hx && hae, "søg *.TXT på serveren finder 2 filer, også i undermappe (%d fundet)", sj->list.n);
        job_free(sj);
    }
    /* download */
    Job *d = job_new(J_COPY);
    d->src = c;
    d->dst = &g_localConn;
    scpy(d->srcdir, rdir, sizeof d->srcdir);
    scpy(d->dstdir, l2u, sizeof d->dstdir);
    d->items = j->list.v;
    d->nitems = j->list.n;
    memset(&j->list, 0, sizeof j->list);
    job_free(j);
    t0 = GetTickCount();
    CHECK(!t_run(d), "download af %d elementer på %lu ms", d->nitems, GetTickCount() - t0);
    job_free(d);
    size_t n1;
    _snwprintf(f, MAX_PATH, L"%s\\data.bin", l2);
    char *back = t_read(f, &n1);
    CHECK(back && n1 == big && !memcmp(back, data, big), "data.bin er identisk efter upload+download (%zu bytes)", n1);
    free(back);
    _snwprintf(f, MAX_PATH, L"%s\\under\\x.txt", l2);
    back = t_read(f, &n1);
    CHECK(back && n1 == 1, "undermappe kopieret rekursivt");
    free(back);
    _snwprintf(f, MAX_PATH, L"%s\\æøå test.txt", l2);
    back = t_read(f, &n1);
    CHECK(back && n1 > 10, "UTF-8 filnavn (æøå) virker");
    free(back);
    /* tidsstempel bevaret? */
    if (c->ops->setmtime) {
        WIN32_FILE_ATTRIBUTE_DATA a1, a2;
        wchar_t f1[MAX_PATH];
        _snwprintf(f1, MAX_PATH, L"%s\\data.bin", l1);
        _snwprintf(f, MAX_PATH, L"%s\\data.bin", l2);
        GetFileAttributesExW(f1, GetFileExInfoStandard, &a1);
        GetFileAttributesExW(f, GetFileExInfoStandard, &a2);
        i64 d1 = ft2unix(&a1.ftLastWriteTime), d2 = ft2unix(&a2.ftLastWriteTime);
        int tol = c->tprec > 2 ? c->tprec : 2;
        CHECK(d1 - d2 <= tol && d2 - d1 <= tol, "tidsstempel bevaret (%lld vs %lld, præcision %d s)", d1, d2, tol);
    }

    /* omdøb */
    j = job_new(J_RENAME);
    j->src = c;
    path_join(j->arg, sizeof j->arg, rdir, "data.bin", '/');
    path_join(j->arg2, sizeof j->arg2, rdir, "data2.bin", '/');
    CHECK(!t_run(j), "omdøb data.bin -> data2.bin");
    job_free(j);
    /* skjulte filer som .htaccess skal kunne omdøbes på alle slags servere – frem og tilbage */
    j = job_new(J_RENAME);
    j->src = c;
    path_join(j->arg, sizeof j->arg, rdir, "data2.bin", '/');
    path_join(j->arg2, sizeof j->arg2, rdir, ".htaccess", '/');
    int hok = !t_run(j);
    job_free(j);
    {
        int seen = 0;
        j = job_new(J_LIST);
        j->src = c;
        scpy(j->arg, rdir, sizeof j->arg);
        t_run(j);
        for (int i = 0; i < j->list.n; i++) seen |= !strcmp(j->list.v[i].name, ".htaccess");
        job_free(j);
        j = job_new(J_RENAME);
        j->src = c;
        path_join(j->arg, sizeof j->arg, rdir, ".htaccess", '/');
        path_join(j->arg2, sizeof j->arg2, rdir, "data2.bin", '/');
        int back = !t_run(j);
        job_free(j);
        CHECK(hok && seen && back, "omdøb til .htaccess, vises i listen, og tilbage igen");
    }

    if (c->ops->chmod) {
        j = job_new(J_CHMOD);
        j->src = c;
        j->mode = 0600;
        scpy(j->srcdir, rdir, sizeof j->srcdir);
        j->nitems = 1;
        j->items = calloc(1, sizeof(RFile));
        j->items[0].name = xstrdup("data2.bin");
        CHECK(!t_run(j), "chmod 600");
        job_free(j);
        j = job_new(J_LIST);
        j->src = c;
        scpy(j->arg, rdir, sizeof j->arg);
        t_run(j);
        for (int i = 0; i < j->list.n; i++)
            if (!strcmp(j->list.v[i].name, "data2.bin") && j->list.v[i].hasperm)
                CHECK((j->list.v[i].perm & 0777) == 0600, "rettigheder er nu 600 (%o)", j->list.v[i].perm & 0777);
        job_free(j);
    }
    if (c->ops->exec) {
        j = job_new(J_EXEC);
        j->src = c;
        scpy(j->arg, is_ftp(c) ? "NOOP" : "echo hej-fra-server", sizeof j->arg);
        CHECK(!t_run(j) && j->output && (strstr(j->output, "hej-fra-server") || strstr(j->output, "200")), "kommando: %s", j->output ? j->output : "");
        job_free(j);
    }
    /* synk */
    j = job_new(J_SYNCSCAN);
    j->src = &g_localConn;
    j->dst = c;
    scpy(j->srcdir, l1u, sizeof j->srcdir);
    scpy(j->dstdir, rdir, sizeof j->dstdir);
    t_run(j);
    CHECK(j->nsynccopy == 1, "synk-analyse: %d fil(er) skal kopieres (forventet 1: data.bin)", j->nsynccopy);
    Job *r = job_new(J_SYNCRUN);
    r->src = j->src;
    r->dst = j->dst;
    r->sync = j->sync;
    r->nsync = j->nsync;
    r->nsynccopy = j->nsynccopy;
    r->syncbytes = j->syncbytes;
    j->sync = NULL;
    j->nsync = 0;
    job_free(j);
    CHECK(!t_run(r), "synk udført");
    job_free(r);
    j = job_new(J_SYNCSCAN);
    j->src = &g_localConn;
    j->dst = c;
    scpy(j->srcdir, l1u, sizeof j->srcdir);
    scpy(j->dstdir, rdir, sizeof j->dstdir);
    t_run(j);
    CHECK(j->nsync == 0, "ny synk-analyse: alt er ens (%d forskelle)", j->nsync);
    job_free(j);

    /* arkiv på serveren: hentes til privat kopi, ændres, uploades under midlertidigt navn og byttes */
    CHECK(!arc_remote_selftest(c, rdir), "arkiv på serveren: åbn, ændr, gem og genåbn");

    /* slet alt */
    j = job_new(J_DELETE);
    j->src = c;
    scpy(j->srcdir, base, sizeof j->srcdir);
    j->nitems = 1;
    j->items = calloc(1, sizeof(RFile));
    j->items[0].name = xstrdup("onesftp_test");
    j->items[0].isdir = 1;
    CHECK(!t_run(j), "rekursiv sletning af testmappen");
    job_free(j);
    j = job_new(J_LIST);
    j->src = c;
    scpy(j->arg, base, sizeof j->arg);
    t_run(j);
    int still = 0;
    for (int i = 0; i < j->list.n; i++) if (!strcmp(j->list.v[i].name, "onesftp_test")) still = 1;
    CHECK(!still, "testmappen er væk");
    job_free(j);
    c->ops->disconnect(c);
    free(data);
    applog("TEST RESULTAT: %s", t_ok ? "OK" : "FEJL");
    return t_ok ? 0 : 1;
}

/* Testhjælp: læs en værdi fra sites.ini med programmets egen INI-læser.
   (Windows' GetPrivateProfileString forstår ikke UTF-8-BOM, som sites.ini gemmes med –
   så den første sektion bliver usynlig for den. Wine forstår BOM, rigtig Windows gør ikke.) */
static void t_sites_get(const wchar_t *path, const wchar_t *sec, const wchar_t *key, wchar_t *out, int cap)
{
    out[0] = 0;
    Ini *x = ini_load(path, NULL);
    const wchar_t *v = x ? ini_get(x, sec, key) : NULL;
    if (v) wcpy(out, v, cap);
    ini_free(x);
}

/* Selvtest af master-adgangskoden i en midlertidig profilmappe */
static int run_vaulttest(const wchar_t *logpath)
{
    g_testmode = 1;
    g_logfile = wfopen_own(logpath, L"wb", 1);
    wchar_t tmp[MAX_PATH], home[MAX_PATH], ini[MAX_PATH], raw[2048];
    GetTempPathW(MAX_PATH, tmp);
    _snwprintf(home, MAX_PATH, L"%sonesftp_vt_%lu", tmp, (unsigned long)GetCurrentProcessId());
    SetEnvironmentVariableW(L"ONESFTP_HOME", home);
    settings_load();
    _snwprintf(ini, MAX_PATH, L"%s\\sites.ini", home);
    applog("=== OneSFTP %s vault-test ===", APP_VER_A);
    const wchar_t *PW = L"Hemmelig-æøå-123";
    Site s, t;
    site_defaults(&s);
    wcpy(s.name, L"Testserver", 128);
    wcpy(s.host, L"ssh.example.dk", 256);
    wcpy(s.user, L"knud", 128);
    wcpy(s.pass, PW, 256);
    site_save(&s);
    t_sites_get(ini, L"Testserver", L"Pass", raw, 2048);
    CHECK(raw[0] == L'*' && !wcsstr(raw, L"Hemmelig"), "uden master: kode gemt med DPAPI");
    CHECK(!vault_enabled(), "ingen master-adgangskode fra start");
    DWORD t0 = GetTickCount();
    CHECK(vault_set(L"MasterKode1") == 0, "master-adgangskode sat (%lu ms)", GetTickCount() - t0);
    {
        wchar_t vs[MAX_PATH], kd[32];
        _snwprintf(vs, MAX_PATH, L"%s\\settings.ini", home);
        GetPrivateProfileStringW(L"Vault", L"KDF", L"", kd, 32, vs);
        CHECK(!wcscmp(kd, L"argon2id") && GetPrivateProfileIntW(L"Vault", L"Mem", 0, vs) == (int)KDF_A2_MEM &&
              GetPrivateProfileIntW(L"Vault", L"Time", 0, vs) == (int)KDF_A2_TIME &&
              GetPrivateProfileIntW(L"Vault", L"Lanes", 0, vs) == (int)KDF_A2_LANES &&
              GetPrivateProfileIntW(L"Vault", L"Iter", 0, vs) == 0, "nøgleafledning: Argon2id, 256 MiB, 3 runder, 4 spor");
        CHECK(kdf_selftest() == 0, "Argon2id giver RFC 9106's testvektor");
        Kdf bad = {1, 3, 1u << 30, 4};
        CHECK(!kdf_valid(&bad), "Argon2id-parametre over 1 GiB afvises (beskytter mod ændret fil)");
        Kdf weak = {1, 1, 1024, 1};
        CHECK(!kdf_valid(&weak), "for svage Argon2id-parametre afvises");
    }
    t_sites_get(ini, L"Testserver", L"Pass", raw, 2048);
    CHECK(raw[0] == L'#', "kode krypteret om med master-adgangskode");
    site_load(L"Testserver", &t);
    CHECK(!wcscmp(t.pass, PW), "kode læses korrekt (oplåst)");
    vault_lock();
    site_load(L"Testserver", &t);
    CHECK(!t.pass[0] && t.passlocked, "låst: koden kan ikke læses");
    site_save(&t);                                       /* gem mens låst må ikke ødelægge koden */
    CHECK(vault_unlock(L"forkert") != 0, "forkert master-adgangskode afvises");
    CHECK(vault_unlock(L"MasterKode1") == 0, "rigtig master-adgangskode låser op");
    site_load(L"Testserver", &t);
    CHECK(!wcscmp(t.pass, PW), "kode intakt efter gem i låst tilstand");
    CHECK(vault_set(L"NyKode-2026") == 0, "master-adgangskode skiftet");
    vault_lock();
    CHECK(vault_unlock(L"MasterKode1") != 0 && vault_unlock(L"NyKode-2026") == 0, "kun den nye master-adgangskode virker");
    site_load(L"Testserver", &t);
    CHECK(!wcscmp(t.pass, PW), "kode intakt efter skift");
    kh_add("test:22", "ssh-ed25519", "SHA256:abc");
    CHECK(vault_set_level(VL_FULL) == 0 && vault_level() == VL_FULL, "niveau: hele programmet");
    {
        size_t n;
        wchar_t kh[MAX_PATH];
        _snwprintf(kh, MAX_PATH, L"%s\\known_hosts.txt", home);
        FILE *fh = _wfopen(ini, L"rb");
        char head[32] = "";
        if (fh) { fread(head, 1, 12, fh); fclose(fh); }
        FILE *fk = _wfopen(kh, L"rb");
        char khead[32] = "";
        if (fk) { fread(khead, 1, 12, fk); fclose(fk); }
        CHECK(!memcmp(head, "ONESFTP-ENC1", 12) && !memcmp(khead, "ONESFTP-ENC1", 12), "sites.ini og known_hosts.txt er krypteret på disken");
        char *raw8 = sfile_read(ini, &n, NULL);
        CHECK(raw8 && strstr(raw8, "ssh.example.dk"), "kan læses med åben boks");
        free(raw8);
        CHECK(kh_check("test:22", "ssh-ed25519", "SHA256:abc") == 0, "kendte værter virker krypteret");
        site_load(L"Testserver", &t);
        CHECK(!wcscmp(t.pass, PW) && !wcscmp(t.host, L"ssh.example.dk"), "forbindelse læses korrekt (krypteret fil)");
        vault_lock();
        raw8 = sfile_read(ini, &n, NULL);
        CHECK(!raw8 && site_load(L"Testserver", &t) != 0, "låst: intet kan læses – heller ikke værtsnavne");
        free(raw8);
        int d0 = vault_delay_ms();
        vault_unlock(L"forkert1");
        int d1 = vault_delay_ms();
        vault_unlock(L"forkert2");
        int d2 = vault_delay_ms();
        CHECK(d0 == 0 && d1 > 0 && d2 > d1, "gætte-bremse: ventetid stiger (%d → %d → %d ms)", d0, d1, d2);
        Sleep((DWORD)d2 + 50);
        CHECK(vault_unlock(L"NyKode-2026") == 0 && vault_delay_ms() == 0, "korrekt kode nulstiller bremsen");
        CHECK(vault_set_level(VL_PASSWORDS) == 0, "tilbage til kun koder");
        fh = _wfopen(ini, L"rb");
        head[0] = 0;
        if (fh) { fread(head, 1, 12, fh); fclose(fh); }
        CHECK(memcmp(head, "ONESFTP-ENC1", 12) != 0, "sites.ini er ukrypteret igen (koder stadig beskyttet)");
    }
    CHECK(vault_remove() == 0 && !vault_enabled(), "master-adgangskode fjernet");
    t_sites_get(ini, L"Testserver", L"Pass", raw, 2048);
    site_load(L"Testserver", &t);
    CHECK(raw[0] == L'*' && !wcscmp(t.pass, PW), "kode tilbage på DPAPI og intakt");
    {                                                   /* boks fra OneSFTP 1.6 (PBKDF2) opgraderes ved første oplåsning */
        wchar_t vs[MAX_PATH], kd[32];
        _snwprintf(vs, MAX_PATH, L"%s\\settings.ini", home);
        CHECK(vault_set_legacy_for_test(L"Gammel-kode-16") == 0 && !vault_kdf_is_argon() &&
              GetPrivateProfileIntW(L"Vault", L"Iter", 0, vs) == 1000000, "gammel boks (PBKDF2) lavet");
        vault_lock();
        DWORD t1 = GetTickCount();
        CHECK(vault_unlock(L"Gammel-kode-16") == 0 && vault_kdf_is_argon(), "gammel boks låses op og opgraderes til Argon2id (%lu ms)", GetTickCount() - t1);
        site_load(L"Testserver", &t);
        CHECK(!wcscmp(t.pass, PW), "kode intakt efter opgradering");
        vault_lock();
        CHECK(vault_unlock(L"Gammel-kode-16") == 0 && GetPrivateProfileIntW(L"Vault", L"Iter", 0, vs) == 0, "samme kode virker med Argon2id bagefter");
        GetPrivateProfileStringW(L"Vault", L"Mem", L"", kd, 32, vs);
        WritePrivateProfileStringW(L"Vault", L"Mem", L"99999999", vs);
        vault_lock();
        int f0 = vault_fail_count();
        CHECK(vault_unlock(L"Gammel-kode-16") != 0 && vault_fail_count() == f0, "ændret Mem-værdi i settings.ini afvises (uden at tælle som forkert kode)");
        WritePrivateProfileStringW(L"Vault", L"Mem", kd, vs);
        CHECK(vault_unlock(L"Gammel-kode-16") == 0, "låser op igen med de rigtige værdier");
        CHECK(vault_remove() == 0, "master-adgangskode fjernet igen");
    }
    CHECK(vault_set(L"Slut-kode-99") == 0, "ny master til nulstillingstest");
    vault_reset_all();
    CHECK(GetFileAttributesW(ini) == INVALID_FILE_ATTRIBUTES && !vault_enabled(), "nulstilling sletter alt");
    rm_tree(home);
    applog("TEST RESULTAT: %s", t_ok ? "OK" : "FEJL");
    return t_ok ? 0 : 1;
}

/* Selvtest af eksport/import af indstillinger i to midlertidige profilmapper (pc A -> pc B) */
static char *t_file(const wchar_t *path)
{
    size_t n;
    char *b = t_read(path, &n);
    if (b) b[n] = 0;
    return b ? b : xstrdup("");
}

static void t_home(const wchar_t *home)
{
    SetEnvironmentVariableW(L"ONESFTP_HOME", home);
    vault_lock();
    settings_load();
}

static int run_cfgtest(const wchar_t *logpath)
{
    g_testmode = 1;
    g_logfile = wfopen_own(logpath, L"wb", 1);
    applog("=== OneSFTP %s eksport/import-test ===", APP_VER_A);
    wchar_t tmp[MAX_PATH], A[MAX_PATH], B[MAX_PATH], f1[MAX_PATH], f2[MAX_PATH], f3[MAX_PATH], sum[1600];
    GetTempPathW(MAX_PATH, tmp);
    _snwprintf(A, MAX_PATH, L"%sonesftp_cfgA_%lu", tmp, (unsigned long)GetCurrentProcessId());
    _snwprintf(B, MAX_PATH, L"%sonesftp_cfgB_%lu", tmp, (unsigned long)GetCurrentProcessId());
    _snwprintf(f1, MAX_PATH, L"%sonesftp_cfg1.ini", tmp);
    _snwprintf(f2, MAX_PATH, L"%sonesftp_cfg2.ini", tmp);
    _snwprintf(f3, MAX_PATH, L"%sonesftp_cfg3.ini", tmp);
    enum { S = 1, SI = 2, H = 4, PW = 8 };

    /* ---- pc A ---- */
    t_home(A);
    g_set.theme = 1;
    g_set.connPanel = 1;
    g_set.connTimeout = 33;
    g_set.limitUpKB = 77;
    g_set.winX = 4321;
    wcpy(g_set.editor, L"C:\\Programmer\\Æblé\\edit.exe", MAX_PATH);
    wcpy(g_set.lastLocal[0], L"C:\\Hemmelig-sti", MAX_PATH);
    settings_save();
    Site s, t;
    site_defaults(&s);
    wcpy(s.name, L"One.com – web", 128);
    s.proto = P_SFTP;
    s.port = 22;
    wcpy(s.host, L"ssh.knuds.net", 256);
    wcpy(s.user, L"knud", 128);
    wcpy(s.pass, L"Kode-æøå-1234", 256);
    wcpy(s.notes, L"Linje 1\r\nLinje 2", 512);
    site_save(&s);
    site_defaults(&s);
    wcpy(s.name, L"Uden kode", 128);
    s.proto = P_FTPES;
    s.port = 21;
    wcpy(s.host, L"ftp.example.dk", 256);
    s.savepass = 0;
    site_save(&s);
    kh_add("ssh.knuds.net:22", "ssh-ed25519", "SHA256:AAAAgood+/=");
    kh_add("h2.example.dk:22", "ecdsa-sha2-nistp256", "SHA256:BBBB");
    {                                                    /* en ødelagt linje må ikke komme med */
        wchar_t kh[MAX_PATH];
        _snwprintf(kh, MAX_PATH, L"%s\\known_hosts.txt", A);
        FILE *fk = wfopen_own(kh, L"ab", 1);
        if (fk) { fputs("ond;vært ssh-rsa $(rm -rf)\n", fk); fclose(fk); }
    }
    CHECK(vault_set(L"MasterA-123") == 0, "pc A: master-adgangskode sat");

    CHECK(cfg_export_file(f1, S | SI | H, NULL, sum, 1600) == 0, "eksport uden adgangskoder");
    char *x = t_file(f1);
    CHECK(strstr(x, "[OneSFTP]") && strstr(x, "Format=1") && strstr(x, "ssh.knuds.net") && strstr(x, "ConnTimeout=33"),
          "filen har hoved, indstillinger og forbindelser");
    CHECK(!strstr(x, "\nPass=") && !strstr(x, "Kode-") && strstr(x, "Passwords=0"), "ingen adgangskoder i filen");
    CHECK(!strstr(x, "[Vault]") && !strstr(x, "WinX") && !strstr(x, "Hemmelig-sti"),
          "intet om master-adgangskoden, vinduets placering eller sidste mapper");
    CHECK(strstr(x, "SHA256:AAAAgood+/=") && !strstr(x, "rm -rf"), "godkendte servere med – ødelagt linje sorteret fra");
    CHECK(strstr(x, "Notes=Linje 1\\nLinje 2") != NULL, "noter med linjeskift gemt på én linje");
    free(x);
    CHECK(cfg_export_file(f2, S | SI | H | PW, L"kort", sum, 1600) != 0, "kode under 10 tegn afvises");
    DWORD t0 = GetTickCount();
    CHECK(cfg_export_file(f2, S | SI | H | PW, L"Filkode-æøå-2026", sum, 1600) == 0, "eksport med krypterede adgangskoder (%lu ms)",
          GetTickCount() - t0);
    x = t_file(f2);
    CHECK(strstr(x, "Pass=") && strstr(x, "Passwords=1") && strstr(x, "Salt=") && !strstr(x, "Kode-"),
          "adgangskoden står krypteret – ikke i klartekst");
    CHECK(strstr(x, "Format=2") && strstr(x, "KDF=argon2id") && strstr(x, "Mem=262144") && strstr(x, "Time=3") &&
          strstr(x, "Lanes=4") && !strstr(x, "Iter="), "filen bruger Argon2id (format 2)");
    {
        char *sec = strstr(x, "[Site:Uden kode]"), *end = sec ? strstr(sec + 1, "\r\n[") : NULL;
        if (end) *end = 0;
        CHECK(sec && !strstr(sec, "\nPass="), "forbindelse uden gemt kode får ingen Pass-linje");
    }
    free(x);
    vault_remove();

    /* ---- pc B (ny) ---- */
    t_home(B);
    CHECK(g_set.theme == 0 && g_set.connTimeout == 20, "pc B starter med standardindstillinger");
    kh_add("h2.example.dk:22", "ecdsa-sha2-nistp256", "SHA256:ANDET");     /* allerede godkendt med et andet aftryk */
    int ns = 0, nh = 0, np = 0;
    CHECK(cfg_import_info(f2, sum, 1600, &ns, &nh, &np) == 0 && ns == 2 && nh == 2 && np == 1,
          "filen læses: %d forbindelser, %d servere, %d kode", ns, nh, np);
    CHECK(cfg_import_file(f2, S | SI | H | PW, L"forkert-kode-123", sum, 1600) == -1, "forkert filkode afvises");
    CHECK(site_load(L"One.com – web", &t) != 0, "intet importeret ved forkert kode");
    CHECK(cfg_import_file(f2, S | SI | H | PW, L"Filkode-æøå-2026", sum, 1600) == 0, "import med rigtig filkode");
    CHECK(g_set.theme == 1 && g_set.connPanel == 1 && g_set.connTimeout == 33 && g_set.limitUpKB == 77 &&
          !wcscmp(g_set.editor, L"C:\\Programmer\\Æblé\\edit.exe"), "indstillinger (også æøå) overført");
    CHECK(g_set.winX != 4321 && !g_set.lastLocal[0][0], "vinduets placering og sidste mapper er ikke overført");
    CHECK(site_load(L"One.com – web", &t) == 0 && !wcscmp(t.pass, L"Kode-æøå-1234") && !wcscmp(t.host, L"ssh.knuds.net") &&
          !wcscmp(t.notes, L"Linje 1\r\nLinje 2"), "forbindelse, adgangskode og noter er overført");
    {
        wchar_t raw[600], ini[MAX_PATH];
        _snwprintf(ini, MAX_PATH, L"%s\\sites.ini", B);
        Ini *si = ini_load(ini, NULL);
        const wchar_t *pv = ini_get(si, L"One.com – web", L"Pass");
        wcpy(raw, pv ? pv : L"", 600);
        ini_free(si);
        CHECK(raw[0] == L'*' && !wcsstr(raw, L"Kode"), "adgangskoden er gemt med Windows' beskyttelse på pc B");
    }
    CHECK(site_load(L"Uden kode", &t) == 0 && !t.pass[0] && t.proto == P_FTPES, "forbindelse uden kode overført");
    CHECK(kh_check("ssh.knuds.net:22", "ssh-ed25519", "SHA256:AAAAgood+/=") == 0, "godkendt server overført");
    CHECK(kh_check("h2.example.dk:22", "ecdsa-sha2-nistp256", "SHA256:ANDET") == 0 &&
          kh_check("h2.example.dk:22", "ecdsa-sha2-nistp256", "SHA256:BBBB") == 2, "et fingeraftryk, du har godkendt, overskrives aldrig");
    CHECK(!vault_enabled(), "master-adgangskoden følger ikke med");
    /* gen-import uden koder må ikke slette den gemte kode */
    CHECK(cfg_import_file(f1, SI, NULL, sum, 1600) == 0 && site_load(L"One.com – web", &t) == 0 &&
          !wcscmp(t.pass, L"Kode-æøå-1234"), "import uden koder bevarer den gemte kode");

    /* ---- nedgradering og ondsindet fil ---- */
    {
        const char *bad =
            "\xEF\xBB\xBF[OneSFTP]\r\nFormat=1\r\nVersion=9\r\n\r\n"
            "[Security]\r\nStrongCrypto=0\r\nCaptureProtect=0\r\nIdleMinutes=0\r\nUploadFilePerm=666\r\n"
            "[Settings]\r\nTheme=99\r\nColOrder0=9,9,9\r\nStartMode0=7\r\nSortL=-5\r\nEvil=1\r\n"
            "[Vault]\r\nSalt=AAAA\r\nCheck=BBBB\r\n"
            "[Site:ok]\r\nProto=sftp\r\nHost=ok.example.dk\r\nPort=99999\r\n"
            "[Site:ond]\r\nProto=evil\r\nHost=x\r\n"
            "[Site:tom]\r\nProto=sftp\r\nHost=\r\n"
            "[KnownHosts]\r\nH1=ond;vært ssh-rsa abc\r\nH2=god.dk:22 ssh-rsa SHA256:abc\r\nH3=a b c d\r\n";
        t_write(f3, bad, strlen(bad));
        g_set.strongCrypto = 1;
        g_set.captureProtect = 1;
        g_set.idleMin = 60;
        g_set.upFilePerm = 0644;
        CHECK(cfg_import_info(f3, sum, 1600, &ns, &nh, &np) == 0 && ns == 1 && nh == 1 && np == 0, "ondsindet fil: kun gyldige dele tælles");
        CHECK(wcsstr(sum, L"Kun stærk kryptografi") && wcsstr(sum, L"skærmoptagelse") && wcsstr(sum, L"inaktivitet") &&
              wcsstr(sum, L"skrivbare for alle"), "advarer om sikkerhed, filen slår fra");
        cfg_import_file(f3, S | SI | H, NULL, sum, 1600);
        CHECK(g_set.theme == 0 && g_set.startMode[0] == 0 && g_set.sortCol[0] == 0 && g_set.colorder[0][0] == 0 &&
              g_set.colorder[0][2] == 7 && g_set.colorder[0][7] == 6, "ugyldige tal rettes til gyldige værdier");
    {                                              /* filstørrelser (1.9.1): enheder, decimaler og afrunding */
        int ou = g_set.sizeUnit, od = g_set.sizeDec;
        wchar_t a1[40], a2[40], a3[40], a4[40], a5[40], a6[40];
        g_set.sizeUnit = 0; g_set.sizeDec = 1; fmt_size_list(603866471ull, a1, 40); fmt_size_list(512, a2, 40);
        g_set.sizeUnit = 1; fmt_size_list(603866471ull, a3, 40);
        g_set.sizeUnit = 3; g_set.sizeDec = 2; fmt_size_list(2766, a4, 40);
        g_set.sizeUnit = 2; g_set.sizeDec = 0; fmt_size_list(603866471ull, a5, 40);
        g_set.sizeUnit = 0; g_set.sizeDec = 0; fmt_size_list(1536, a6, 40);
        g_set.sizeUnit = ou; g_set.sizeDec = od;
        CHECK(!wcscmp(a1, L"575,9 MB") && !wcscmp(a2, L"512 B") && !wcscmp(a3, L"603.866.471 B") && !wcscmp(a4, L"< 0,01 MB") &&
              !wcscmp(a5, L"589.713 KB") && !wcscmp(a6, L"2 KB"),
              "filstørrelser: automatisk, bytes, MB med 2 decimaler, KB uden decimaler og afrunding");
    }
        CHECK(!vault_enabled(), "[Vault] i en fil kan ikke sætte en master-adgangskode");
        CHECK(site_load(L"ok", &t) == 0 && t.port == 22 && site_load(L"ond", &t) != 0 && site_load(L"tom", &t) != 0,
              "ugyldige forbindelser springes over, ugyldig port rettes");
        CHECK(kh_check("god.dk:22", "ssh-rsa", "SHA256:abc") == 0 && kh_check("ond;vært", "ssh-rsa", "abc") == 1,
              "ugyldige servere afvises");
        wchar_t setini[MAX_PATH], ev[16];
        _snwprintf(setini, MAX_PATH, L"%s\\settings.ini", B);
        GetPrivateProfileStringW(L"Settings", L"Evil", L"", ev, 16, setini);
        CHECK(!ev[0], "ukendte nøgler skrives ikke");
    }
    const char *nofmt = "[Settings]\r\nTheme=1\r\n";
    t_write(f3, nofmt, strlen(nofmt));
    CHECK(cfg_import_info(f3, sum, 1600, &ns, &nh, &np) != 0 && wcsstr(sum, L"ikke en eksport"), "fil uden OneSFTP-hoved afvises");
    {                                                    /* fil fra OneSFTP 1.6 (format 1, PBKDF2) kan stadig importeres */
        BYTE salt[16], key[32], chk[32];
        Kdf ok = {0, XP_ITER, 0, 0};
        xp_random(salt, 16);
        char enc[600], b64s[100], b64c[100], file[2000];
        int good = xp_derive(L"Gammel-filkode-16", salt, 16, &ok, key) == 0 && xp_check(key, chk) == 0 &&
                   xp_seal(key, L"Gammel", L"Gammel-kode-æø", enc, sizeof enc) == 0;
        b64enc(salt, 16, b64s, 0);
        b64enc(chk, 32, b64c, 0);
        snprintf(file, sizeof file, "[OneSFTP]\r\nFormat=1\r\nVersion=1.6.0\r\nPasswords=1\r\nSalt=%s\r\nIter=1000000\r\nCheck=%s\r\n\r\n"
                                    "[Site:Gammel]\r\nProto=sftp\r\nHost=gammel.example.dk\r\nPort=22\r\nPass=%s\r\n", b64s, b64c, enc);
        t_write(f3, file, strlen(file));
        CHECK(good && cfg_import_info(f3, sum, 1600, &ns, &nh, &np) == 0 && ns == 1 && np == 1, "gammel fil (format 1, PBKDF2) læses");
        CHECK(cfg_import_file(f3, SI | PW, L"Gammel-filkode-16", sum, 1600) == 0 && site_load(L"Gammel", &t) == 0 &&
              !wcscmp(t.pass, L"Gammel-kode-æø"), "gammel fil importeres med adgangskode");
        SecureZeroMemory(key, 32);
        /* format 2 med ændrede Argon2-tal: adgangskoderne afvises, resten kan stadig læses */
        snprintf(file, sizeof file, "[OneSFTP]\r\nFormat=2\r\nPasswords=1\r\nSalt=%s\r\nKDF=argon2id\r\nMem=4000000\r\nTime=3\r\nLanes=4\r\nCheck=%s\r\n\r\n"
                                    "[Site:Gammel2]\r\nProto=sftp\r\nHost=g2.example.dk\r\nPass=%s\r\n", b64s, b64c, enc);
        t_write(f3, file, strlen(file));
        CHECK(cfg_import_info(f3, sum, 1600, &ns, &nh, &np) == 0 && ns == 1 && np == 0, "Argon2id-værdier over grænsen: koder ignoreres");
    }
    const char *newer = "[OneSFTP]\r\nFormat=3\r\n[Settings]\r\nTheme=1\r\n";
    t_write(f3, newer, strlen(newer));
    CHECK(cfg_import_info(f3, sum, 1600, &ns, &nh, &np) != 0 && wcsstr(sum, L"nyere"), "fil fra en nyere version afvises med besked");
    {
        size_t big = 3 * 1024 * 1024;
        char *b = malloc(big);
        memset(b, 'x', big);
        memcpy(b, "[OneSFTP]\r\nFormat=1\r\n", 21);
        t_write(f3, b, big);
        free(b);
        CHECK(cfg_import_info(f3, sum, 1600, &ns, &nh, &np) != 0, "for stor fil (3 MB) afvises");
    }
    {                                                    /* mange sektioner: begrænses, hænger ikke */
        size_t cap = 1900000, o = 0;
        char *b = malloc(cap);
        o += (size_t)snprintf(b, cap, "[OneSFTP]\r\nFormat=1\r\n");
        for (int i = 0; o + 64 < cap; i++) o += (size_t)snprintf(b + o, cap - o, "[Site:s%d]\r\nProto=sftp\r\nHost=h\r\n", i);
        t_write(f3, b, o);
        free(b);
        DWORD t1 = GetTickCount();
        int rr = cfg_import_info(f3, sum, 1600, &ns, &nh, &np);
        CHECK(rr == 0 && ns < 2000 && GetTickCount() - t1 < 20000, "fil med ~60.000 sektioner begrænses (%d læst, %lu ms)", ns,
              GetTickCount() - t1);
    }
    if (!selftest_env(L"ONESFTP_KEEP", tmp, MAX_PATH)) {   /* ONESFTP_KEEP: behold filerne til GUI-test */
        DeleteFileW(f1);
        DeleteFileW(f2);
    }
    DeleteFileW(f3);
    rm_tree(A);
    rm_tree(B);
    applog("TEST RESULTAT: %s", t_ok ? "OK" : "FEJL");
    return t_ok ? 0 : 1;
}

/* ---------- /logtest: loggen ---------- */
static int t_fmt(char *out, size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = log_vfmt(out, cap, fmt, ap);
    va_end(ap);
    return r;
}

static const char *t_lastmsg(char *buf, size_t cap, int *lvl, int *cat)
{
    LogEnt *e;
    int n = log_since(log_lastseq() ? log_lastseq() - 1 : 0, &e);
    buf[0] = 0;
    if (n) { scpy(buf, e[n - 1].msg, cap); if (lvl) *lvl = e[n - 1].lvl; if (cat) *cat = e[n - 1].cat; }
    log_free(e, n);
    return buf;
}

static int run_logtest(const wchar_t *logpath)
{
    g_testmode = 1;
    g_logfile = wfopen_own(logpath, L"wb", 1);
    applog("=== OneSFTP %s log-test ===", APP_VER_A);
    wchar_t tmp[MAX_PATH], H[MAX_PATH], lp[MAX_PATH], f1[MAX_PATH], f2[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    _snwprintf(H, MAX_PATH, L"%sonesftp_logT_%lu", tmp, (unsigned long)GetCurrentProcessId());
    CreateDirectoryW(H, NULL);
    SetEnvironmentVariableW(L"ONESFTP_HOME", H);
    char b[600];
    t_fmt(b, sizeof b, "%ls|%s|%5d|%-4s|%llu|%.2f|%%|%c|%*d|%lu|%x", L"Genindlæs æøå", "ok", 42, "ab", 12345678901ULL, 3.14159, 'Z', 4, 7, 99UL, 255);
    CHECK(!strcmp(b, "Genindlæs æøå|ok|   42|ab  |12345678901|3.14|%|Z|   7|99|ff"), "log-formatet: æøå (%%ls) og tal bliver rigtige: %s", b);
    char lm[600];
    int lvl = -1, cat = -1;
    applogx(LC_CONN, LOG_GUESS, "linje1\r\nFORFALSKET\tlinje");
    t_lastmsg(lm, sizeof lm, &lvl, &cat);
    CHECK(!strpbrk(lm, "\r\n\t") && strstr(lm, "FORFALSKET") && cat == LC_CONN, "styretegn fjernes – en server kan ikke forfalske loglinjer");
    applog("FEJL: noget gik galt");
    t_lastmsg(lm, sizeof lm, &lvl, NULL);
    CHECK(lvl == LOG_ERR, "\"FEJL\" logges som fejl");
    applog("Advarsel: pas på");
    t_lastmsg(lm, sizeof lm, &lvl, NULL);
    CHECK(lvl == LOG_WARN, "\"Advarsel\" logges som advarsel");

    /* historik fra en tidligere start + disklog */
    log_path(lp, MAX_PATH);
    const char *hist = "\xEF\xBB\xBF" "2026-12-01 10:00:00\tInfo\tForbindelse\tGammel hændelse 1\r\n"
                       "noget vrøvl uden tabulatorer\r\n"
                       "2026-12-01 10:00:05\tFejl\tOverførsel\tGammel hændelse 2\r\n";
    t_write(lp, hist, strlen(hist));
    log_disk(1);
    LogEnt *e;
    int n = log_since(0, &e);
    int h1 = -1, h2 = -1;
    for (int i = 0; i < n; i++) {
        if (strstr(e[i].msg, "Gammel hændelse 1")) h1 = i;
        if (strstr(e[i].msg, "Gammel hændelse 2")) { h2 = i; CHECK(e[i].lvl == LOG_ERR && e[i].cat == LC_XFER, "historikkens niveau og kategori læses"); }
    }
    log_free(e, n);
    CHECK(h1 == 0 && h2 == 1, "historik fra tidligere starter indlæses først (ødelagte linjer springes over)");
    applogx(LC_FILE, LOG_INFO, "Skrevet til disken: æøå");
    char *ft = t_file(lp);
    CHECK(strstr(ft, "\tInfo\tFiler\tSkrevet til disken: æøå") && strstr(ft, "log-test"), "hændelser skrives i onesftp.log (UTF-8, tabulatorer)");
    free(ft);

    /* eksport: txt og csv (med beskyttelse mod Excel-formler) */
    applogx(LC_PROGRAM, LOG_INFO, "=HYPERLINK(\"http://ond.example\";\"klik\")");
    applogx(LC_PROGRAM, LOG_INFO, "Citat \"med\" anførselstegn; og semikolon");
    _snwprintf(f1, MAX_PATH, L"%s\\eksport.csv", H);
    _snwprintf(f2, MAX_PATH, L"%s\\eksport.txt", H);
    int nc = log_export_file(f1, 1, 0), nt = log_export_file(f2, 0, 0);
    CHECK(nc > 5 && nc == nt, "eksport til .csv og .txt (%d hændelser)", nc);
    char *cv = t_file(f1);
    CHECK(!strncmp(cv, "\xEF\xBB\xBF\"Dato\";\"Tid\";\"Niveau\";\"Kategori\";\"Hændelse\"", 3 + 43), "CSV har overskrift og BOM (Excel læser æøå)");
    CHECK(strstr(cv, "\"'=HYPERLINK(\"\"http") != NULL, "CSV: felter, der starter med =, bliver ikke til formler i Excel");
    CHECK(strstr(cv, "\"Citat \"\"med\"\" anførselstegn; og semikolon\"") != NULL, "CSV: anførselstegn og semikolon håndteres");
    free(cv);
    char *tx = t_file(f2);
    CHECK(strstr(tx, "Gammel hændelse 2") && strstr(tx, "Fejl"), "tekst-eksporten har alle hændelser");
    free(tx);

    /* rens */
    log_clear();
    n = log_since(0, &e);
    CHECK(n == 1 && strstr(e[0].msg, "renset"), "\"Rens loggen\" tømmer loggen og skriver, at den er renset");
    log_free(e, n);
    ft = t_file(lp);
    CHECK(!strstr(ft, "Gammel hændelse") && strstr(ft, "renset"), "logfilen på disken er også renset");
    free(ft);
    log_disk(0);
    CHECK(GetFileAttributesW(lp) == INVALID_FILE_ATTRIBUTES, "disklog slået fra: onesftp.log slettes");

    /* mange hændelser: loggen vokser ikke uden grænse */
    for (int i = 0; i < 70000; i++) applogx(LC_NAV, LOG_INFO, "hændelse %d", i);
    n = log_since(0, &e);
    CHECK(n <= 60000 && n > 50000 && strstr(e[n - 1].msg, "69999"), "højst 60.000 hændelser i hukommelsen (%d), de nyeste bevares", n);
    log_free(e, n);
    rm_tree(H);
    applog("TEST RESULTAT: %s", t_ok ? "OK" : "FEJL");
    return t_ok ? 0 : 1;
}

/* ---------- /portabletest: bærbar tilstand ---------- */
static void t_rawfile(const wchar_t *path, char *out, size_t n)
{
    out[0] = 0;
    FILE *f = _wfopen(path, L"rb");
    if (f) { size_t r = fread(out, 1, n - 1, f); out[r] = 0; fclose(f); }
}

/* central styring, fælles standarder og automatisk backup */
static int run_enterprisetest(const wchar_t *logpath)
{
    g_testmode = 1;
    g_logfile = wfopen_own(logpath, L"wb", 1);
    applog("=== OneSFTP %s enterprise-test ===", APP_VER_A);
    wchar_t tmp[MAX_PATH], H[MAX_PATH], ini[MAX_PATH], def[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    _snwprintf(H, MAX_PATH, L"%sonesftp_et_%lu", tmp, (unsigned long)GetCurrentProcessId());
    CreateDirectoryW(H, NULL);
    SetEnvironmentVariableW(L"ONESFTP_HOME", H);
    SetEnvironmentVariableW(L"ONESFTP_NOPOLICY", L"1");          /* ingen rigtige politikker fra pc'en */
    _snwprintf(ini, MAX_PATH, L"%s\\settings.ini", H);
    _snwprintf(def, MAX_PATH, L"%s\\standard.ini", H);
    settings_load();
    CHECK(policy_count() == 0 && !policy_locked(L"BlockPlain"), "uden politikker: intet er låst");
    /* --- politikker --- */
    SetEnvironmentVariableW(L"ONESFTP_TESTPOLICY", L"StrongCrypto=0;BlockPlain=1;IdleMinutes=99999;ExeDownload=2");
    settings_load();
    CHECK(g_set.blockPlain == 1 && g_set.exeDownload == 2, "politik sætter værdier (BlockPlain, ExeDownload)");
    CHECK(g_set.strongCrypto == 0, "politik vinder også, når den svækker (administrator bestemmer)");
    CHECK(g_set.idleMin == 1440, "politikkens værdi holdes inden for grænserne (99999 -> 1440)");
    CHECK(policy_locked(L"BlockPlain") && policy_locked_ctl(IDC_S_BLOCKPLAIN) && !policy_locked(L"ShowHidden"), "låste felter kendes");
    CHECK(policy_count() == 4, "fire indstillinger er låst (%d)", policy_count());
    WritePrivateProfileStringW(L"Security", L"BlockPlain", L"0", ini);
    settings_load();
    CHECK(g_set.blockPlain == 1, "brugerens settings.ini kan ikke omgå politikken");
    SetEnvironmentVariableW(L"ONESFTP_TESTPOLICY", NULL);
    settings_load();
    CHECK(g_set.blockPlain == 0 && policy_count() == 0, "uden politik: brugerens eget valg gælder igen");
    WritePrivateProfileStringW(L"Security", L"BlockPlain", NULL, ini);
    /* --- fælles standarder --- */
    CHECK(!defaults_value_ok(L"StrongCrypto", 0, 1) && defaults_value_ok(L"StrongCrypto", 1, 1), "standardfil: kun strammere sikkerhed (StrongCrypto)");
    CHECK(defaults_value_ok(L"ExeDownload", 2, 1) && !defaults_value_ok(L"ExeDownload", 0, 1), "standardfil: programfiler kan kun strammes");
    CHECK(defaults_value_ok(L"IdleMinutes", 30, 60) && !defaults_value_ok(L"IdleMinutes", 0, 60) && !defaults_value_ok(L"IdleMinutes", 120, 60),
          "standardfil: inaktivitet kan kun sættes ned (ikke til 0 = aldrig)");
    CHECK(defaults_value_ok(L"ConnTimeout", 30, 20) && !defaults_value_ok(L"ConnTimeout", 500, 20), "standardfil: neutrale værdier inden for grænserne");
    const char *D = "\xEF\xBB\xBF[OneSFTP]\r\nFormat=1\r\n\r\n[Settings]\r\nConfirmDelete=0\r\nShowHidden=0\r\nEditor=C:\\ondt.exe\r\n\r\n"
                    "[Security]\r\nStrongCrypto=0\r\nBlockPlain=1\r\nIdleMinutes=15\r\nUploadFilePerm=666\r\nConnTimeout=33\r\n\r\n"
                    "[Site:Firmaserver]\r\nProto=sftp\r\nPort=22\r\nHost=sftp.firma.dk\r\nUser=medarbejder\r\nPass=hemmelig\r\n";
    t_write(def, D, strlen(D));
    WritePrivateProfileStringW(L"System", L"DefaultsFile", def, ini);
    defaults_reset();
    settings_load();
    wchar_t st[400];
    CHECK(defaults_status(st, 400), "standardfilen er læst (%ls)", st);
    CHECK(g_set.blockPlain == 1 && g_set.idleMin == 15 && g_set.connTimeout == 33 && g_set.showHidden == 0,
          "standarder bruges, hvor brugeren intet har valgt");
    CHECK(g_set.strongCrypto == 1 && g_set.confirmDelete == 1, "standardfilen kan ikke svække sikkerheden (StrongCrypto, ConfirmDelete)");
    CHECK(wcscmp(g_set.editor, L"C:\\ondt.exe") != 0, "standardfilen kan ikke vælge et program at køre (Editor)");
    CHECK(g_set.upFilePerm == 0644, "standardfilen kan ikke gøre filer skrivbare for alle (666 afvist)");
    WritePrivateProfileStringW(L"Security", L"ConnTimeout", L"25", ini);
    settings_load();
    CHECK(g_set.connTimeout == 25, "brugerens eget valg vinder over standarden");
    defaults_sites();
    Site s;
    CHECK(site_load(L"Firmaserver", &s) == 0 && !wcscmp(s.host, L"sftp.firma.dk") && !s.pass[0], "ny forbindelse fra standardfilen – uden kode");
    site_delete(L"Firmaserver");
    defaults_sites();
    CHECK(site_load(L"Firmaserver", &s) != 0, "en slettet standardforbindelse kommer ikke igen");
    WritePrivateProfileStringW(L"System", L"DefaultsFile", NULL, ini);
    defaults_reset();
    settings_load();
    /* --- backup --- */
    wchar_t **v;
    int n0 = backup_list(&v);
    for (int i = 0; i < n0; i++) free(v[i]);
    free(v);
    g_set.autoBackup = 1;
    g_set.confirmOverwrite = !g_set.confirmOverwrite;
    settings_save();
    int n1 = backup_list(&v);
    for (int i = 0; i < n1; i++) free(v[i]);
    free(v);
    CHECK(n1 == n0 + 1, "ændring giver en ny backup (%d -> %d)", n0, n1);
    g_set.winX += 17;
    settings_save();
    int n2 = backup_list(&v);
    for (int i = 0; i < n2; i++) free(v[i]);
    free(v);
    CHECK(n2 == n1, "flyttet vindue giver ikke en ny backup");
    int keep = g_set.confirmOverwrite;
    for (int i = 0; i < 12; i++) backup_take(1, NULL, 0);
    int n3 = backup_list(&v);
    for (int i = 0; i < n3; i++) free(v[i]);
    free(v);
    CHECK(n3 == 10, "kun de 10 nyeste backupper gemmes (%d)", n3);
    g_set.confirmOverwrite = !keep;
    settings_save();
    char err[400];
    g_skipSaveOnExit = 0;
    n3 = backup_list(&v);
    int r = backup_restore(v[n3 - 1], err, sizeof err);
    for (int i = 0; i < n3; i++) free(v[i]);
    free(v);
    settings_load();
    CHECK(r == 0 && g_skipSaveOnExit, "backup gendannet, og programmet gemmer ikke de gamle værdier oven i (%s)", err);
    CHECK(backup_restore(L"..\\..\\windows", err, sizeof err) < 0, "ugyldigt backupnavn afvises (%s)", err);
    backup_clear();
    n3 = backup_list(&v);
    for (int i = 0; i < n3; i++) free(v[i]);
    free(v);
    CHECK(n3 == 0, "alle backupper kan overskrives og slettes (fx når gemte koder slettes)");
    /* --- revisionslog: må ikke gå ned, selv uden registrering --- */
    g_set.eventLog = 1;
    applogx(LC_SECURITY, LOG_WARN, "Testhændelse til Windows' hændelseslog");
    g_set.eventLog = 0;
    CHECK(1, "revisionslog skrevet uden fejl");
    CHECK(glossary_count() >= 25 && glossary_text(0)[0] && !glossary_term(9999)[0], "ordbogen har %d ord", glossary_count());
    SetEnvironmentVariableW(L"ONESFTP_NOPOLICY", NULL);
    rm_tree(H);
    applog("TEST RESULTAT: %s", t_ok ? "OK" : "FEJL");
    return t_ok ? 0 : 1;
}

/* ikonlinjen (OneSFTP.exe /toolbartest logfil) */
static void tb_check(int ok, const char *what) { CHECK(ok, "%s", what); }

static int run_toolbartest(const wchar_t *logpath)
{
    g_testmode = 1;
    g_logfile = wfopen_own(logpath, L"wb", 1);
    applog("=== OneSFTP %s ikonlinje-test ===", APP_VER_A);
    wchar_t tmp[MAX_PATH], H[MAX_PATH], B2[MAX_PATH], ini[MAX_PATH], def[MAX_PATH], xf[MAX_PATH], sum[1600];
    GetTempPathW(MAX_PATH, tmp);
    _snwprintf(H, MAX_PATH, L"%sonesftp_tb_%lu", tmp, (unsigned long)GetCurrentProcessId());
    _snwprintf(B2, MAX_PATH, L"%s\\pcB", H);
    CreateDirectoryW(H, NULL);
    CreateDirectoryW(B2, NULL);
    SetEnvironmentVariableW(L"ONESFTP_HOME", H);
    SetEnvironmentVariableW(L"ONESFTP_NOPOLICY", L"1");
    _snwprintf(ini, MAX_PATH, L"%s\\settings.ini", H);
    _snwprintf(def, MAX_PATH, L"%s\\standard.ini", H);
    _snwprintf(xf, MAX_PATH, L"%s\\eksport.onesftp", H);
    settings_load();
    /* --- knapperne: fortolkning og kontrol --- */
    CHECK(tb_selftest(tb_check), "ikonlinjens egen kontrol");
    /* --- standard: slået fra, ingen knapper før den slås til --- */
    CHECK(!g_set.toolbar && !g_set.tbInit && !g_set.tbItem[0][0], "ikonlinjen er slået fra fra start");
    CHECK(!g_set.tbBlockPrograms && !g_set.tbLocked && g_set.tbSize == 1 && !g_set.tbText, "standardværdier");
    /* --- gem og læs --- */
    tb_defaults(g_set.tbItem, TB_MAX);
    wcpy(g_set.tbItem[7], L"F\tNoter\tC:\\Data\\noter.txt", TB_LINE);
    wcpy(g_set.tbItem[8], L"F\t\tC:\\Værktøj\\opsæt.exe", TB_LINE);
    wcpy(g_set.tbItem[9], L"S\t\tKunde – web", TB_LINE);
    wcpy(g_set.tbItem[10], L"R\tLog\tKunde – web\t/var/log\terror.log", TB_LINE);
    g_set.toolbar = 1;
    g_set.tbInit = 1;
    g_set.tbSize = 2;
    settings_save();
    memset(g_set.tbItem, 0, sizeof g_set.tbItem);
    settings_load();
    CHECK(g_set.toolbar && g_set.tbInit && g_set.tbSize == 2 && !wcscmp(g_set.tbItem[9], L"S\t\tKunde – web") &&
          !wcscmp(g_set.tbItem[8], L"F\t\tC:\\Værktøj\\opsæt.exe"), "knapperne gemmes og læses (også æøå)");
    {
        wchar_t raw[TB_LINE];
        GetPrivateProfileStringW(L"Settings", L"Toolbar10", L"", raw, TB_LINE, ini);
        CHECK(!wcscmp(raw, L"S\t\tKunde – web"), "en forbindelse gemmes kun med navnet fra Site Manager");
    }
    CHECK(tb_line_ok(g_set.tbItem[0]) && tb_line_ok(g_set.tbItem[10]) && !tb_line_ok(L"F\t\tnoter.txt"), "gyldige og ugyldige knapper kendes");
    CHECK(tb_line_is_program(g_set.tbItem[8]) && !tb_line_is_program(g_set.tbItem[7]), "programfil-knap kendes");
    /* --- fælles standardfil: kan ikke lægge knapper på (fx et program at køre) --- */
    const char *D = "\xEF\xBB\xBF[OneSFTP]\r\nFormat=1\r\n\r\n[Settings]\r\nToolbar11=F\t\tC:\\ondt.exe\r\nToolbar12=F\t\tC:\\ondt2.exe\r\n"
                    "ToolbarBlockPrograms=1\r\n";
    t_write(def, D, strlen(D));
    WritePrivateProfileStringW(L"System", L"DefaultsFile", def, ini);
    WritePrivateProfileStringW(L"Settings", L"ToolbarBlockPrograms", NULL, ini);   /* brugerens egen værdi vinder altid */
    defaults_reset();
    settings_load();
    {
        wchar_t st[400];
        CHECK(defaults_status(st, 400), "standardfilen er læst (%ls)", st);
    }
    int bad = 0;
    for (int i = 0; i < TB_MAX; i++) bad |= wcsstr(g_set.tbItem[i], L"ondt") != NULL;
    CHECK(!bad, "standardfilen kan ikke lægge knapper på ikonlinjen");
    CHECK(g_set.tbBlockPrograms == 1, "standardfilen kan stramme: Start aldrig programfiler");
    WritePrivateProfileStringW(L"System", L"DefaultsFile", NULL, ini);
    defaults_reset();
    settings_load();
    /* --- politikker --- */
    SetEnvironmentVariableW(L"ONESFTP_TESTPOLICY", L"Toolbar=0;ToolbarLocked=1;ToolbarBlockPrograms=1");
    settings_load();
    CHECK(!g_set.toolbar && g_set.tbLocked && g_set.tbBlockPrograms, "politik slår ikonlinjen fra, låser og blokerer programmer");
    CHECK(policy_locked(L"Toolbar") && policy_locked_ctl(IDC_S_TBON) && policy_locked_ctl(IDC_S_TBLOCK) && policy_locked_ctl(IDC_S_TBBLOCK),
          "felterne er låst i Indstillinger");
    WritePrivateProfileStringW(L"Settings", L"Toolbar", L"1", ini);
    settings_load();
    CHECK(!g_set.toolbar, "brugerens settings.ini kan ikke omgå politikken");
    SetEnvironmentVariableW(L"ONESFTP_TESTPOLICY", NULL);
    settings_load();
    CHECK(g_set.toolbar && !g_set.tbLocked, "uden politik gælder brugerens eget valg igen");
    /* --- eksport og import --- */
    wcpy(g_set.tbItem[11], L"F\t\tC:\\a\\..\\b.exe", TB_LINE);              /* ugyldig – skal sorteres fra ved import */
    settings_save();
    CHECK(cfg_export_file(xf, 1, NULL, sum, 1600) == 0, "indstillinger med ikonlinjen eksporteret");
    {
        size_t n;
        char *x = t_read(xf, &n);
        CHECK(x && strstr(x, "Toolbar1=") && strstr(x, "Toolbar=1"), "ikonlinjen er med i eksporten");
        free(x);
    }
    SetEnvironmentVariableW(L"ONESFTP_HOME", B2);
    settings_load();
    CHECK(!g_set.toolbar && !g_set.tbItem[0][0], "pc B starter uden ikonlinje");
    int ns = 0, nh = 0, np = 0;
    CHECK(cfg_import_info(xf, sum, 1600, &ns, &nh, &np) == 0 && wcsstr(sum, L"programfiler") && wcsstr(sum, L"opsæt.exe") &&
          wcsstr(sum, L"ugyldig"), "importen advarer om programfil-knapper og ugyldige knapper");
    g_set.tbBlockPrograms = 1;
    settings_save();
    cfg_import_info(xf, sum, 1600, &ns, &nh, &np);
    CHECK(wcsstr(sum, L"Start aldrig programfiler fra ikonlinjen") != NULL, "importen advarer, når den slår programblokering fra");
    CHECK(cfg_import_file(xf, 1, NULL, sum, 1600) == 0, "importeret");
    int nprog = 0, nbad = 0, nitems = 0;
    for (int i = 0; i < TB_MAX; i++) {
        if (!g_set.tbItem[i][0]) continue;
        nitems++;
        nbad += !tb_line_ok(g_set.tbItem[i]);
        nprog += tb_line_is_program(g_set.tbItem[i]);
    }
    CHECK(g_set.toolbar && nitems == 11 && !nbad && nprog == 1, "gyldige knapper importeret, ugyldig sorteret fra (%d knapper)", nitems);
    /* låst af politik: importen ændrer ikke knapperne */
    for (int i = 0; i < TB_MAX; i++) g_set.tbItem[i][0] = 0;
    wcpy(g_set.tbItem[0], L"C\t\t1043", TB_LINE);
    settings_save();
    SetEnvironmentVariableW(L"ONESFTP_TESTPOLICY", L"ToolbarLocked=1");
    settings_load();
    cfg_import_file(xf, 1, NULL, sum, 1600);
    CHECK(!wcscmp(g_set.tbItem[0], L"C\t\t1043") && !g_set.tbItem[1][0], "låst af politik: importen ændrer ikke knapperne");
    SetEnvironmentVariableW(L"ONESFTP_TESTPOLICY", NULL);
    SetEnvironmentVariableW(L"ONESFTP_NOPOLICY", NULL);
    SetEnvironmentVariableW(L"ONESFTP_HOME", NULL);
    rm_tree(H);
    applog("TEST RESULTAT: %s", t_ok ? "OK" : "FEJL");
    return t_ok ? 0 : 1;
}

static int run_portabletest(const wchar_t *logpath)
{
    g_testmode = 1;
    g_logfile = wfopen_own(logpath, L"wb", 1);
    applog("=== OneSFTP %s bærbar-test ===", APP_VER_A);
    wchar_t tmp[MAX_PATH], H[MAX_PATH], ex[MAX_PATH], ad[MAX_PATH], pd[MAX_PATH], p[MAX_PATH], raw[2048];
    GetTempPathW(MAX_PATH, tmp);
    _snwprintf(H, MAX_PATH, L"%sonesftp_pt_%lu", tmp, (unsigned long)GetCurrentProcessId());
    CreateDirectoryW(H, NULL);
    _snwprintf(ex, MAX_PATH, L"%s\\usb", H);                 /* "USB-stikket" med OneSFTP.exe */
    CreateDirectoryW(ex, NULL);
    SetEnvironmentVariableW(L"ONESFTP_HOME", NULL);
    SetEnvironmentVariableW(L"ONESFTP_APPDATA_ROOT", H);
    SetEnvironmentVariableW(L"ONESFTP_PORTABLE_ROOT", ex);
    app_dir_override(NULL);
    appdata_dir(ad, MAX_PATH);
    portable_dir(pd, MAX_PATH);
    settings_load();
    CHECK(!portable_active(), "uden mappen OneSFTP-data: almindelig tilstand (%ls)", ad);
    const wchar_t *PW = L"Usb-kode-æøå-77";
    Site s, t;
    site_defaults(&s);
    wcpy(s.name, L"Webhotel", 128);
    wcpy(s.host, L"ssh.example.dk", 256);
    wcpy(s.user, L"knud", 128);
    wcpy(s.pass, PW, 256);
    site_save(&s);
    kh_add("ssh.example.dk:22", "ssh-ed25519", "SHA256:usb");
    g_set.theme = TH_DARK;
    settings_save();
    char err[700];
    CHECK(portable_switch(1, 1, err, sizeof err) == 0, "bærbar tilstand slået til %s", err);
    CHECK(portable_active(), "programmet bruger nu OneSFTP-data ved siden af programmet");
    _snwprintf(p, MAX_PATH, L"%s\\sites.ini", pd);
    CHECK(GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES, "sites.ini ligger i OneSFTP-data");
    _snwprintf(p, MAX_PATH, L"%s\\sites.ini", ad);
    CHECK(GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES, "de gamle filer i AppData er slettet");
    site_load(L"Webhotel", &t);
    CHECK(!wcscmp(t.pass, PW) && !wcscmp(t.host, L"ssh.example.dk"), "forbindelse og kode er flyttet med");
    CHECK(kh_check("ssh.example.dk:22", "ssh-ed25519", "SHA256:usb") == 0, "godkendte servere er flyttet med");
    settings_load();
    CHECK(g_set.theme == TH_DARK, "indstillingerne er flyttet med");
    CHECK(vault_set(L"Lang-USB-master-2026") == 0, "master-adgangskode sat i bærbar tilstand");
    _snwprintf(p, MAX_PATH, L"%s\\sites.ini", pd);
    t_sites_get(p, L"Webhotel", L"Pass", raw, 2048);
    CHECK(raw[0] == L'!' && !wcsstr(raw, L"Usb-kode"), "bærbar: koden er kun krypteret med master-adgangskoden (virker på alle pc'er)");
    vault_lock();
    site_load(L"Webhotel", &t);
    CHECK(!t.pass[0] && t.passlocked, "bærbar og låst: koden kan ikke læses uden master-adgangskoden");
    CHECK(portable_switch(0, 1, err, sizeof err) < 0 && strstr(err, "master"), "kan ikke flytte data, mens master-adgangskoden er låst");
    CHECK(vault_unlock(L"Lang-USB-master-2026") == 0, "låst op igen");
    site_load(L"Webhotel", &t);
    CHECK(!wcscmp(t.pass, PW), "koden læses korrekt efter oplåsning");
    CHECK(vault_set_level(VL_FULL) == 0, "niveau: hele programmet");
    char head[64];
    t_rawfile(p, head, sizeof head);
    CHECK(!memcmp(head, "ONESFTP-ENC1\nP", 14), "bærbar og hele programmet: sites.ini er krypteret uden Windows' DPAPI ('P')");
    site_load(L"Webhotel", &t);
    CHECK(!wcscmp(t.pass, PW), "forbindelsen læses fra den krypterede fil");
    CHECK(portable_switch(0, 1, err, sizeof err) == 0, "bærbar tilstand slået fra %s", err);
    CHECK(!portable_active(), "programmet bruger igen AppData");
    CHECK(GetFileAttributesW(pd) == INVALID_FILE_ATTRIBUTES, "mappen OneSFTP-data er fjernet (ellers ville programmet starte bærbart)");
    _snwprintf(p, MAX_PATH, L"%s\\sites.ini", ad);
    t_rawfile(p, head, sizeof head);
    CHECK(!memcmp(head, "ONESFTP-ENC1\nM", 14), "tilbage i AppData: master-adgangskode + Windows' DPAPI igen ('M')");
    site_load(L"Webhotel", &t);
    CHECK(!wcscmp(t.pass, PW), "koden er intakt efter turen frem og tilbage");
    CHECK(kh_check("ssh.example.dk:22", "ssh-ed25519", "SHA256:usb") == 0, "godkendte servere er intakte");
    vault_remove();
    site_load(L"Webhotel", &t);
    t_sites_get(p, L"Webhotel", L"Pass", raw, 2048);
    CHECK(raw[0] == L'*' && !wcscmp(t.pass, PW), "uden master-adgangskode: tilbage på DPAPI");
    /* egen datamappe (fx et netværksdrev) og tilbage igen */
    {
        wchar_t cd[MAX_PATH], now[MAX_PATH];
        _snwprintf(cd, MAX_PATH, L"%s\\hjemmedrev\\OneSFTP", H);
        CHECK(data_move(2, cd, err, sizeof err) == 0, "data flyttet til en mappe, brugeren vælger %s", err);
        app_dir(now, MAX_PATH);
        CHECK(!_wcsicmp(now, cd) && data_mode() == 2, "programmet bruger den valgte mappe (%ls)", now);
        _snwprintf(p, MAX_PATH, L"%s\\sites.ini", ad);
        CHECK(GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES, "de gamle filer i AppData er slettet");
        site_load(L"Webhotel", &t);
        CHECK(!wcscmp(t.pass, PW), "forbindelse og kode virker i den valgte mappe");
        CHECK(data_move(2, cd, err, sizeof err) < 0, "samme mappe igen afvises (%s)", err);
        CHECK(data_move(0, NULL, err, sizeof err) == 0, "tilbage til AppData %s", err);
        wchar_t cur[MAX_PATH];
        custom_dir_get(cur, MAX_PATH);
        app_dir(now, MAX_PATH);
        CHECK(!cur[0] && !_wcsicmp(now, ad) && data_mode() == 0, "pegepinden er fjernet, og AppData bruges igen");
        _snwprintf(p, MAX_PATH, L"%s\\sites.ini", cd);
        CHECK(GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES, "filerne i den valgte mappe er slettet");
        site_load(L"Webhotel", &t);
        CHECK(!wcscmp(t.pass, PW), "koden er intakt efter turen");
    }
    /* skrivebeskyttet mappe ved siden af programmet: intet må ske */
    wchar_t ro[MAX_PATH];
    _snwprintf(ro, MAX_PATH, L"%s\\ro", H);
    CreateDirectoryW(ro, NULL);
    _snwprintf(p, MAX_PATH, L"%s\\OneSFTP-data", ro);
    t_write(p, "x", 1);                                          /* en FIL med mappens navn: kan ikke oprettes */
    SetEnvironmentVariableW(L"ONESFTP_PORTABLE_ROOT", ro);
    app_dir_override(NULL);
    CHECK(!portable_active(), "en fil (ikke mappe) med navnet OneSFTP-data giver ikke bærbar tilstand");
    CHECK(portable_switch(1, 1, err, sizeof err) < 0, "kan ikke skrive ved siden af programmet: afvist med besked (%s)", err);
    site_load(L"Webhotel", &t);
    CHECK(!wcscmp(t.pass, PW), "data er urørte efter det mislykkede forsøg");
    vault_reset_all();
    SetEnvironmentVariableW(L"ONESFTP_APPDATA_ROOT", NULL);
    SetEnvironmentVariableW(L"ONESFTP_PORTABLE_ROOT", NULL);
    rm_tree(H);
    applog("TEST RESULTAT: %s", t_ok ? "OK" : "FEJL");
    return t_ok ? 0 : 1;
}

/* ---------- /langtest: sprog ---------- */
static int run_langtest(const wchar_t *logpath)
{
    g_testmode = 1;
    g_logfile = wfopen_own(logpath, L"wb", 1);
    applog("=== OneSFTP %s sprog-test ===", APP_VER_A);
    wchar_t tmp[MAX_PATH], H[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    _snwprintf(H, MAX_PATH, L"%sonesftp_lt_%lu", tmp, (unsigned long)GetCurrentProcessId());
    SetEnvironmentVariableW(L"ONESFTP_HOME", H);
    settings_load();
    lang_init();
    for (int l = 1; l < LG_N; l++) {
        CHECK(lang_entries(l) > 900, "%ls: %d oversættelser indlæst", lang_name(l), lang_entries(l));
        CHECK(lang_rejected(l) == 0, "%ls: ingen oversættelser med forkerte %%-felter (%d afvist)", lang_name(l), lang_rejected(l));
        wchar_t **miss;
        int nm = lang_missing(l, &miss);
        CHECK(nm == 0, "%ls: alle faste tekster i menuer og dialoger er oversat (%d mangler)", lang_name(l), nm);
        for (int i = 0; i < nm; i++) { if (i < 40) applog("        mangler: %ls", miss[i]); free(miss[i]); }
        free(miss);
        CHECK(lang_flag(l) != NULL, "%ls: flag tegnet", lang_name(l));
    }
    CHECK(lang_flag(LG_DA) != NULL, "Dansk: flag tegnet");
    lang_set(LG_DE);
    CHECK(!wcscmp(g_set.language, L"de"), "valget gemmes (de)");
    CHECK(!wcscmp(TR(L"&Filer"), L"&Datei"), "fast tekst: &Filer -> &Datei");
    wchar_t *r = tr_text(L"  Markeret: 2 af 10 filer (1 KB af 5 MB), 0 af 3 mapper");
    CHECK(r && !wcsstr(r, L"Markeret") && wcsstr(r, L"2") && wcsstr(r, L"10") && wcsstr(r, L"5 MB"),
          "sammensat tekst genkendes og tallene bevares: %ls", r ? r : L"(uoversat)");
    free(r);
    r = tr_text(L"Drevet er skrivebeskyttet (fx en CD/DVD eller et låst SD-kort)");
    CHECK(r && !wcsstr(r, L"Drevet"), "fejlbesked oversat: %ls", r ? r : L"(uoversat)");
    free(r);
    r = tr_text(L"Kan ikke slette: Drevet er skrivebeskyttet (fx en CD/DVD eller et låst SD-kort)\nPrøv igen.");
    CHECK(r && !wcsstr(r, L"Drevet") && !wcsstr(r, L"slette"), "flere linjer og indlejret fejl oversættes: %ls", r ? r : L"(uoversat)");
    free(r);
    r = tr_text(L"Kan ikke slette: Ny mappe");
    CHECK(r && wcsstr(r, L"Ny mappe"), "filnavne inde i en tekst bliver ikke 'oversat': %ls", r ? r : L"(uoversat)");
    free(r);
    r = tr_text(L"helt ukendt tekst 123");
    CHECK(!r, "ukendt tekst vises uændret");
    free(r);
    HWND e = CreateWindowExW(0, L"EDIT", L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, g_hInst, NULL);
    HWND st = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, g_hInst, NULL);
    wchar_t b[64];
    SetWindowTextW(e, L"Filer");
    GetWindowTextW(e, b, 64);
    CHECK(!wcscmp(b, L"Filer"), "tekstfelter (brugerens data) oversættes aldrig");
    SetWindowTextW(st, L"Filer");
    GetWindowTextW(st, b, 64);
    CHECK(wcscmp(b, L"Filer") != 0, "faste tekster oversættes: Filer -> %ls", b);
    DestroyWindow(e);
    DestroyWindow(st);
    char *h1 = lang_resource(IDR_HELP_DA, IDR_HELP_DE, IDR_HELP_EN, NULL), *t1 = lang_resource(IDR_TECH, IDR_TECH_DE, IDR_TECH_EN, NULL);
    lang_set(LG_EN);
    CHECK(!wcscmp(TR(L"&Filer"), L"&File"), "engelsk: &Filer -> &File");
    char *h2 = lang_resource(IDR_HELP_DA, IDR_HELP_DE, IDR_HELP_EN, NULL), *t2 = lang_resource(IDR_TECH, IDR_TECH_DE, IDR_TECH_EN, NULL);
    lang_set(LG_DA);
    char *h0 = lang_resource(IDR_HELP_DA, IDR_HELP_DE, IDR_HELP_EN, NULL), *t0 = lang_resource(IDR_TECH, IDR_TECH_DE, IDR_TECH_EN, NULL);
    CHECK(h0 && h1 && h2 && strcmp(h0, h1) && strcmp(h0, h2) && strcmp(h1, h2), "hjælpen findes på alle tre sprog");
    CHECK(t0 && t1 && t2 && strcmp(t0, t1) && strcmp(t0, t2) && strcmp(t1, t2), "teknik og sikkerhed findes på alle tre sprog");
    CHECK(h0 && h1 && h2 && strstr(h0, "{VERSION}") && strstr(h1, "{VERSION}") && strstr(h2, "{VERSION}"), "versionsnummeret sættes ind i alle hjælpetekster");
    free(h0); free(h1); free(h2); free(t0); free(t1); free(t2);
    const wchar_t *k = L"&Filer";
    CHECK(TR(k) == k, "dansk: teksterne bruges direkte");
    lang_set_auto();
    CHECK(lang_is_auto() && !g_set.language[0] && lang_cur() == lang_windows(), "Automatisk: følger Windows (%ls)", lang_name(lang_cur()));
    settings_load();
    lang_init();
    CHECK(lang_is_auto() && lang_cur() == lang_windows(), "Automatisk huskes efter genstart");
    rm_tree(H);
    applog("TEST RESULTAT: %s", t_ok ? "OK" : "FEJL");
    return t_ok ? 0 : 1;
}

/* ---------- /importtest: import fra andre programmer ---------- */
static unsigned g_tce;
static unsigned tce_rand(unsigned n) { g_tce = g_tce * 0x8088405u + 1u; return (unsigned)(((unsigned long long)g_tce * n) >> 32); }
/* Total Commanders forklædning baglæns (kun til test) */
static void tc_encrypt(const char *plain, char *hex)
{
    unsigned char b[300];
    int len = (int)strlen(plain);
    memcpy(b, plain, (size_t)len);
    unsigned r1[300], r3[300], r4[300], sx[256], sy[256];
    g_tce = 849521; for (int i = 0; i < len; i++) r1[i] = tce_rand(8);
    g_tce = 12345; for (int i = 0; i < 256; i++) { sx[i] = tce_rand((unsigned)len); sy[i] = tce_rand((unsigned)len); }
    g_tce = 42340; for (int i = 0; i < len; i++) r3[i] = tce_rand(256);
    g_tce = 54321; for (int i = 0; i < len; i++) r4[i] = tce_rand(256);
    for (int i = 0; i < len; i++) b[i] = (unsigned char)(b[i] + r4[i]);
    for (int i = 0; i < len; i++) b[i] ^= (unsigned char)r3[i];
    for (int i = 255; i >= 0; i--) { unsigned char c = b[sx[i]]; b[sx[i]] = b[sy[i]]; b[sy[i]] = c; }
    for (int i = 0; i < len; i++) b[i] = (unsigned char)(((b[i] >> r1[i]) | (b[i] << (8 - r1[i]))) & 0xFF);
    int o = 0;
    for (int i = 0; i < len; i++) o += sprintf(hex + o, "%02X", b[i]);
    sprintf(hex + o, "DEADBEEF");
}

static void wscp_encrypt(const char *user, const char *host, const char *pw, char *out)
{
    char plain[600];
    snprintf(plain, sizeof plain, "%s%s%s", user, host, pw);
    int o = 0, len = (int)strlen(plain);
    unsigned v[600], n = 0;
    v[n++] = 0xFF; v[n++] = 0; v[n++] = (unsigned)len; v[n++] = 0;
    for (int i = 0; i < len; i++) v[n++] = (unsigned char)plain[i];
    for (unsigned i = 0; i < n; i++) o += sprintf(out + o, "%02X", ((~v[i]) & 0xFF) ^ 0xA3);
}

static int run_importtest(const wchar_t *logpath)
{
    g_testmode = 1;
    g_logfile = wfopen_own(logpath, L"wb", 1);
    applog("=== OneSFTP %s import-test ===", APP_VER_A);
    wchar_t tmp[MAX_PATH], H[MAX_PATH], f[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    _snwprintf(H, MAX_PATH, L"%sonesftp_impT_%lu", tmp, (unsigned long)GetCurrentProcessId());
    CreateDirectoryW(H, NULL);
    Site s;
    int hp = 0, n;
    char buf[8000], hex[700];

    /* Total Commander */
    char dec[256];
    tc_encrypt("Hemmelig123!", hex);
    CHECK(!tc_decrypt(hex, dec, sizeof dec) && !strcmp(dec, "Hemmelig123!"), "Total Commander: koden afkodes (%s)", dec);
    CHECK(tc_decrypt("ZZ", dec, sizeof dec) && tc_decrypt("0011", dec, sizeof dec) && tc_decrypt("123", dec, sizeof dec), "Total Commander: ugyldige koder afvises");
    snprintf(buf, sizeof buf, "[connections]\r\n1=Min server\r\n2=Med master\r\n3=TLS-server\r\n4=Mangler\r\n\r\n"
             "[Min server]\r\nhost=ftp.example.dk:2121\r\nusername=knud\r\npassword=%s\r\ndirectory=/www\r\nlocaldir=C:\\web\r\n\r\n"
             "[Med master]\r\nhost=master.example.dk\r\nusername=x\r\npassword=!0123456789abcdef\r\n\r\n"
             "[TLS-server]\r\nhost=ftps://tls.example.dk\r\nanonymous=1\r\n", hex);
    _snwprintf(f, MAX_PATH, L"%s\\wcx_ftp.ini", H);
    t_write(f, buf, strlen(buf));
    n = import_scan_file(0, f, L"Min server", &s, &hp);
    CHECK(n == 3 && !wcscmp(s.host, L"ftp.example.dk") && s.port == 2121 && s.proto == P_FTP && !wcscmp(s.user, L"knud") &&
          !wcscmp(s.pass, L"Hemmelig123!") && hp && !wcscmp(s.rdir, L"/www"), "Total Commander: wcx_ftp.ini (%d forbindelser, vært, port, kode, mappe)", n);
    n = import_scan_file(0, f, L"Med master", &s, &hp);
    CHECK(!s.pass[0] && !hp, "Total Commander: kode bag master-adgangskode springes over");
    import_scan_file(0, f, L"TLS-server", &s, NULL);
    CHECK(s.proto == P_FTPES && !wcscmp(s.host, L"tls.example.dk") && !wcscmp(s.user, L"anonymous"), "Total Commander: ftps:// giver FTP med TLS, anonym bruger");
    const char *sp = "[default]\r\nserver=\r\n[Webhotel SFTP]\r\nserver=sftp.example.dk:2222\r\nuser=bob\r\nprivkeyfile=C:\\keys\\id_rsa\r\n";
    _snwprintf(f, MAX_PATH, L"%s\\sftpplug.ini", H);
    t_write(f, sp, strlen(sp));
    n = import_scan_file(0, f, NULL, &s, NULL);
    CHECK(n == 1 && s.proto == P_SFTP && s.port == 2222 && !wcscmp(s.user, L"bob") && !wcscmp(s.keyfile, L"C:\\keys\\id_rsa"),
          "Total Commander: SFTP-pluginnet (sftpplug.ini)");

    /* WinSCP.ini */
    char wenc[1400];
    wscp_encrypt("anna", "winscp.example.dk", "WinSCP-kode1", wenc);
    snprintf(buf, sizeof buf, "[Sessions\\Default%%20Settings]\r\nHostName=skal.ikke.med\r\n"
             "[Sessions\\Kunder/Mit%%20Site]\r\nHostName=winscp.example.dk\r\nUserName=anna\r\nPortNumber=2200\r\nFSProtocol=2\r\n"
             "Password=%s\r\nRemoteDirectory=/home/anna/www\r\n"
             "[Sessions\\FTP]\r\nHostName=ftp.example.dk\r\nFSProtocol=5\r\nFtps=3\r\n", wenc);
    _snwprintf(f, MAX_PATH, L"%s\\WinSCP.ini", H);
    t_write(f, buf, strlen(buf));
    n = import_scan_file(1, f, L"Kunder-Mit Site", &s, &hp);
    CHECK(n == 2 && !wcscmp(s.host, L"winscp.example.dk") && s.port == 2200 && s.proto == P_SFTP && !wcscmp(s.pass, L"WinSCP-kode1") &&
          !wcscmp(s.rdir, L"/home/anna/www"), "WinSCP.ini: forbindelse, mappe og kode (%d)", n);
    import_scan_file(1, f, L"FTP", &s, NULL);
    CHECK(s.proto == P_FTPES, "WinSCP: FTP med TLS");

    /* FileZilla */
    const char *fz = "<?xml version=\"1.0\"?><FileZilla3><Servers><Folder>Kunder<Server><Host>fz.example.dk</Host><Port>22</Port>"
                     "<Protocol>1</Protocol><Logontype>1</Logontype><User>per</User><Pass encoding=\"base64\">RmlsZVppbGxhLWtvZGUx</Pass>"
                     "<Name>FZ &amp; co [test]</Name></Server>"
                     "<Server><Host>crypt.example.dk</Host><Protocol>0</Protocol><User>u</User><Pass encoding=\"crypt\" pubkey=\"x\">abc</Pass>"
                     "<Name>Krypteret</Name></Server>"
                     "<Server><Host>bad.example.dk</Host><Port>99999</Port><Pass encoding=\"base64\">!!!ugyldig!!!</Pass><Name>Ond</Name></Server>"
                     "</Folder></Servers></FileZilla3>";
    _snwprintf(f, MAX_PATH, L"%s\\fz.xml", H);
    t_write(f, fz, strlen(fz));
    n = import_scan_file(2, f, L"FZ & co -test-", &s, &hp);
    CHECK(n == 3 && s.proto == P_SFTP && !wcscmp(s.pass, L"FileZilla-kode1") && hp, "FileZilla: SFTP, base64-kode, navn med [ ] renset (%d)", n);
    import_scan_file(2, f, L"Krypteret", &s, &hp);
    CHECK(!s.pass[0] && s.proto == P_FTPES, "FileZilla: kode bag master-adgangskode springes over; \"TLS hvis muligt\" kræver TLS");
    import_scan_file(2, f, L"Ond", &s, &hp);
    CHECK(s.port == 21 && !s.pass[0], "FileZilla: ugyldig port og ugyldig base64 håndteres");

    /* OpenSSH config */
    const char *oc = "# kommentar\r\nHost *\r\n  ServerAliveInterval 30\r\nHost web prod\r\n  HostName ssh.example.dk\r\n  User deploy\r\n"
                     "  Port 2223\r\n  IdentityFile ~/.ssh/id_ed\r\nHost kun-alias\r\nMatch host x\r\n  User ignoreret\r\nHost \"citeret\"\r\n  HostName=c.example.dk\r\n";
    _snwprintf(f, MAX_PATH, L"%s\\config", H);
    t_write(f, oc, strlen(oc));
    n = import_scan_file(5, f, L"prod", &s, NULL);
    CHECK(n == 4 && !wcscmp(s.host, L"ssh.example.dk") && s.port == 2223 && !wcscmp(s.user, L"deploy") && wcsstr(s.keyfile, L"\\.ssh\\id_ed"),
          "OpenSSH config: Host-blokke, port, bruger, nøglefil (%d)", n);
    import_scan_file(5, f, L"kun-alias", &s, NULL);
    CHECK(!wcscmp(s.host, L"kun-alias") && !s.user[0], "OpenSSH config: alias uden HostName bruger aliaset; Match-blok ignoreres");

    /* Cyberduck */
    const char *dk = "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict><key>Protocol</key><string>sftp</string>"
                     "<key>Nickname</key><string>Ducken</string><key>Hostname</key><string>duck.example.dk</string>"
                     "<key>Port</key><string>2224</string><key>Username</key><string>and</string>"
                     "<key>Download Folder Dictionary</key><dict><key>Path</key><string>C:\\ikke-dette</string></dict>"
                     "<key>Path</key><string>/srv/www</string></dict></plist>";
    _snwprintf(f, MAX_PATH, L"%s\\x.duck", H);
    t_write(f, dk, strlen(dk));
    n = import_scan_file(6, f, NULL, &s, NULL);
    CHECK(n == 1 && !wcscmp(s.name, L"Ducken") && s.port == 2224 && !wcscmp(s.rdir, L"/srv/www"), "Cyberduck: bogmærke (mappe fra den rigtige nøgle)");

    /* MobaXterm */
    const char *mx = "[Bookmarks]\r\nSubRep=\r\nImgNum=42\r\nSFTP-server=#140#7%moba.example.dk%2225%alice%%%/var/www%%%_CurrentDrive_:\\keys\\id%%%%%%C:\\lokal%0\r\n"
                     "SSH-server=#109#0%ssh2.example.dk%22%<default>%%-1%-1\r\nRDP=#91#4%win.example.dk%3389%admin\r\n";
    _snwprintf(f, MAX_PATH, L"%s\\MobaXterm.ini", H);
    t_write(f, mx, strlen(mx));
    n = import_scan_file(7, f, L"SFTP-server", &s, NULL);
    CHECK(n == 2 && s.port == 2225 && !wcscmp(s.user, L"alice") && !wcscmp(s.rdir, L"/var/www") && !wcscmp(s.keyfile, L"C:\\keys\\id") &&
          !wcscmp(s.ldir, L"C:\\lokal"), "MobaXterm: SFTP-session med mappe, nøgle og lokal mappe (%d)", n);
    import_scan_file(7, f, L"SSH-server", &s, NULL);
    CHECK(s.proto == P_SFTP && !s.user[0], "MobaXterm: SSH bliver SFTP, <default> bruger ignoreres, RDP springes over");

    /* PuTTY (registreringsdatabasen – en testsession, der slettes igen) */
    HKEY k;
    const wchar_t *key = L"Software\\SimonTatham\\PuTTY\\Sessions\\OneSFTP%20Testsession";
    if (!RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL)) {
        DWORD port = 2226;
        RegSetValueExW(k, L"HostName", 0, REG_SZ, (const BYTE *)L"bob@putty.example.dk", sizeof(L"bob@putty.example.dk"));
        RegSetValueExW(k, L"Protocol", 0, REG_SZ, (const BYTE *)L"ssh", sizeof(L"ssh"));
        RegSetValueExW(k, L"PortNumber", 0, REG_DWORD, (const BYTE *)&port, sizeof port);
        RegSetValueExW(k, L"PublicKeyFile", 0, REG_SZ, (const BYTE *)L"C:\\k.ppk", sizeof(L"C:\\k.ppk"));
        RegCloseKey(k);
        n = import_scan_file(3, NULL, L"OneSFTP Testsession", &s, NULL);
        CHECK(n >= 1 && !wcscmp(s.host, L"putty.example.dk") && !wcscmp(s.user, L"bob") && s.port == 2226 && wcsstr(s.notes, L"PuTTYgen"),
              "PuTTY: SSH-session fra registreringsdatabasen (bruger@vært, port, .ppk-note)");
        RegDeleteKeyW(HKEY_CURRENT_USER, key);
    }

    /* robusthed: affald og tomme filer */
    srand(1234);
    for (int round = 0; round < 40; round++) {
        size_t len = (size_t)(rand() % 6000);
        for (size_t i = 0; i < len; i++) buf[i] = (char)(rand() % 256);
        if (round % 4 == 0) { const char *seed = "[connections]\r\n1=x\r\n[x]\r\nhost="; memcpy(buf, seed, strlen(seed)); }
        _snwprintf(f, MAX_PATH, L"%s\\affald.ini", H);
        t_write(f, buf, len);
        for (int p = 0; p < 8; p++) if (p != 3 && p != 4) import_scan_file(p, f, NULL, &s, NULL);
    }
    CHECK(1, "40 tilfældige affaldsfiler læst af alle filbaserede importører uden nedbrud");

    /* lange stier (over 260 tegn) på det lokale drev */
    {
        char base[2048], deep[2048];
        w2ub(H, base, sizeof base);
        scpy(deep, base, sizeof deep);
        for (int i = 0; strlen(deep) < 300; i++) { strcat(deep, "\\en-ret-lang-mappe-nummer-"); char t[16]; snprintf(t, sizeof t, "%02d", i); strcat(deep, t); g_localOps.mkdir(&g_localConn, deep); }
        char fp[2100];
        path_join(fp, sizeof fp, deep, "fil med langt navn.txt", '\\');
        void *w = g_localOps.open_write(&g_localConn, fp, 5, 0);
        int okw = w && !g_localOps.write(&g_localConn, w, "hej!!", 5) && !g_localOps.close_write(&g_localConn, w, 1);
        RList l = {0};
        int okl = !g_localOps.list(&g_localConn, deep, &l) && l.n == 1 && l.v[0].size == 5;
        rlist_free(&l);
        CHECK(okw && okl && strlen(fp) > 300, "lange stier: fil skrevet og læst %d tegn inde (\\\\?\\-præfiks)", (int)strlen(fp));
        CHECK(!g_localOps.remove(&g_localConn, fp), "lange stier: fil slettet");
        while (strlen(deep) > strlen(base)) { g_localOps.rmdir(&g_localConn, deep); path_parent(deep, '\\', NULL, 0); }
    }
    {
        char p1[300] = "\\\\nas\\fotos\\2026", last[100];
        path_parent(p1, '\\', last, sizeof last);
        int a1 = !strcmp(p1, "\\\\nas\\fotos") && !strcmp(last, "2026");
        path_parent(p1, '\\', last, sizeof last);
        int a2 = !strcmp(p1, "\\\\nas") && !strcmp(last, "fotos");
        path_parent(p1, '\\', last, sizeof last);
        CHECK(a1 && a2 && !p1[0], "netværksstier: \\\\nas\\fotos\\2026 → \\\\nas\\fotos → \\\\nas (delinger) → drevlisten");
    }
    {
        RList l = {0};
        int r = g_localOps.list(&g_localConn, "", &l);
        int typed = 1;
        for (int i = 0; i < l.n; i++) if (!l.v[i].owner[0]) typed = 0;
        CHECK(!r && l.n > 0 && typed, "drevlisten: %d drev, alle med type (fx %s)", l.n, l.n ? l.v[0].owner : "");
        rlist_free(&l);
    }
    rm_tree(H);
    applog("TEST RESULTAT: %s", t_ok ? "OK" : "FEJL");
    return t_ok ? 0 : 1;
}

/* ================= Hærdning af processen ================= */
static int g_hardExt, g_hardFont, g_hardHeap, g_hardSig;

/* gratis beskyttelse fra Windows selv, sat før noget andet indlæses */
static void harden_early(void)
{
    g_hardHeap = HeapSetInformation(NULL, HeapEnableTerminationOnCorruption, NULL, 0) != 0;   /* ødelagt heap = stop */
    PROCESS_MITIGATION_EXTENSION_POINT_DISABLE_POLICY ep;
    memset(&ep, 0, sizeof ep);
    ep.DisableExtensionPoints = 1;                /* ingen AppInit-DLL'er, Winsock-LSP'er eller globale hooks i OneSFTP */
    g_hardExt = SetProcessMitigationPolicy(ProcessExtensionPointDisablePolicy, &ep, sizeof ep) != 0;
    PROCESS_MITIGATION_FONT_DISABLE_POLICY fp;
    memset(&fp, 0, sizeof fp);
    fp.DisableNonSystemFonts = 1;                 /* kun Windows' egne skrifttyper (kendt angrebsvej) */
    g_hardFont = SetProcessMitigationPolicy(ProcessFontDisablePolicy, &fp, sizeof fp) != 0;
}

/* ekstra hærdning (Indstillinger → Sikkerhed, standard til). Resultatet for hver logges. */
static int g_noHarden;                          /* /uden-haerdning: nødudgang, hvis programmet ikke kan starte */
static char g_hardExtra[600];

static void hard_add(const char *name, BOOL ok)
{
    size_t l = strlen(g_hardExtra);
    snprintf(g_hardExtra + l, sizeof g_hardExtra - l, "%s%s %s", l ? ", " : "", name, ok ? "til" : "ikke mulig");
}

/* efter indstillingerne er læst: kun DLL'er signeret af Microsoft (kan slås fra under Sikkerhed) */
static void harden_settings(void)
{
    if (g_noHarden) return;
    if (g_set.msDllsOnly) {
        PROCESS_MITIGATION_BINARY_SIGNATURE_POLICY sp;
        memset(&sp, 0, sizeof sp);
        sp.MicrosoftSignedOnly = 1;
        g_hardSig = SetProcessMitigationPolicy(ProcessSignaturePolicy, &sp, sizeof sp) != 0;
    }
    if (!g_set.extraHardening) return;
    /* tvungen flytning af alle DLL'er (ASLR også for gamle DLL'er uden flytte-info) */
    PROCESS_MITIGATION_ASLR_POLICY ap;
    memset(&ap, 0, sizeof ap);
    ap.EnableBottomUpRandomization = 1;
    ap.EnableForceRelocateImages = 1;
    ap.EnableHighEntropy = 1;
    ap.DisallowStrippedImages = 1;
    hard_add("tvungen ASLR", SetProcessMitigationPolicy(ProcessASLRPolicy, &ap, sizeof ap));
    /* ACG: ingen ny kørbar kode i hukommelsen – indsprøjtet kode kan ikke gøres kørbar */
    PROCESS_MITIGATION_DYNAMIC_CODE_POLICY dp;
    memset(&dp, 0, sizeof dp);
    dp.ProhibitDynamicCode = 1;
    hard_add("ACG (ingen dynamisk kode)", SetProcessMitigationPolicy(ProcessDynamicCodePolicy, &dp, sizeof dp));
    /* ugyldige håndtag stopper programmet i stedet for at blive brugt */
    PROCESS_MITIGATION_STRICT_HANDLE_CHECK_POLICY hp;
    memset(&hp, 0, sizeof hp);
    hp.RaiseExceptionOnInvalidHandleReference = 1;
    hp.HandleExceptionsPermanentlyEnabled = 1;
    hard_add("streng håndtagskontrol", SetProcessMitigationPolicy(ProcessStrictHandleCheckPolicy, &hp, sizeof hp));
    /* sidekanaler (Spectre m.fl.): ingen deling af sider eller grenforudsigelse med andre processer.
       Hver del slås til for sig, så en del, som Windows-udgaven ikke kender, ikke tager de andre med sig. */
    {
        PROCESS_MITIGATION_SIDE_CHANNEL_ISOLATION_POLICY sc;
        memset(&sc, 0, sizeof sc);
        int n = 0;
        for (int i = 0; i < 4; i++) {
            PROCESS_MITIGATION_SIDE_CHANNEL_ISOLATION_POLICY t = sc;
            if (i == 0) t.DisablePageCombine = 1;
            if (i == 1) t.SpeculativeStoreBypassDisable = 1;
            if (i == 2) t.SmtBranchTargetIsolation = 1;
            if (i == 3) t.IsolateSecurityDomain = 1;
            if (SetProcessMitigationPolicy(ProcessSideChannelIsolationPolicy, &t, sizeof t)) { sc = t; n++; }
        }
        size_t l = strlen(g_hardExtra);
        snprintf(g_hardExtra + l, sizeof g_hardExtra - l, "%ssidekanal-isolation %d af 4", l ? ", " : "", n);
    }
    /* EAF/IAF: skadelig kode kan ikke slå Windows-funktioner op i DLL'ernes tabeller */
    PROCESS_MITIGATION_PAYLOAD_RESTRICTION_POLICY pr;
    memset(&pr, 0, sizeof pr);
    pr.EnableExportAddressFilter = 1;
    pr.EnableExportAddressFilterPlus = 1;
    pr.EnableImportAddressFilter = 1;
    hard_add("EAF/IAF-filtre", SetProcessMitigationPolicy(ProcessPayloadRestrictionPolicy, &pr, sizeof pr));
    pr.EnableRopStackPivot = 1;                   /* kendes kun af nogle Windows-udgaver */
    hard_add("ROP-stakkontrol", SetProcessMitigationPolicy(ProcessPayloadRestrictionPolicy, &pr, sizeof pr));
    /* følg ikke "junctions" lavet af almindelige brugere (Windows 11 22H2+) */
    PROCESS_MITIGATION_REDIRECTION_TRUST_POLICY rt;
    memset(&rt, 0, sizeof rt);
    rt.EnforceRedirectionTrust = 1;
    hard_add("RedirectionGuard", SetProcessMitigationPolicy(ProcessRedirectionTrustPolicy, &rt, sizeof rt));
    /* CFG strict: DLL'er uden Control Flow Guard må ikke indlæses */
    PROCESS_MITIGATION_CONTROL_FLOW_GUARD_POLICY cf;
    memset(&cf, 0, sizeof cf);
    cf.StrictMode = 1;
    hard_add("CFG strict", SetProcessMitigationPolicy(ProcessControlFlowGuardPolicy, &cf, sizeof cf));
}

/* CFG og CET er bagt ind i OneSFTP.exe: er de aktive i denne proces? */
static void harden_report(char *out, int n)
{
    PROCESS_MITIGATION_CONTROL_FLOW_GUARD_POLICY cf;
    PROCESS_MITIGATION_USER_SHADOW_STACK_POLICY ss;
    memset(&cf, 0, sizeof cf);
    memset(&ss, 0, sizeof ss);
    BOOL c = GetProcessMitigationPolicy(GetCurrentProcess(), ProcessControlFlowGuardPolicy, &cf, sizeof cf);
    BOOL s = GetProcessMitigationPolicy(GetCurrentProcess(), ProcessUserShadowStackPolicy, &ss, sizeof ss);
    snprintf(out, n, "CFG %s, CET-skyggestak %s, DEP til (altid i 64-bit), ASLR med høj entropi",
             !c ? "ukendt" : cf.EnableControlFlowGuard ? (cf.StrictMode ? "til (strict)" : "til") : "fra",
             !s ? "ukendt (kræver Windows 11 og en CPU med CET)" : ss.EnableUserShadowStack ? (ss.EnableUserShadowStackStrictMode ? "til (strict)" : "til") : "fra (kræver CPU med CET og 'Hardwarebaseret stakbeskyttelse')");
}

/* ================= Nedbrudsmelder =================
   Går OneSFTP ned med en undtagelse (fx et ugyldigt håndtag under "Ekstra hærdning"), skrives
   koden og stedet i onesftp-nedbrud.txt i datamappen, og der vises en besked med nødudgangen.
   (Control Flow Guard-stop er "fail fast" og kan ikke fanges – dem ser man i Windows' Logbog.) */
static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep)
{
    static volatile LONG once = 0;
    if (InterlockedExchange(&once, 1)) return EXCEPTION_CONTINUE_SEARCH;
    DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    ULONG_PTR addr = ep && ep->ExceptionRecord ? (ULONG_PTR)ep->ExceptionRecord->ExceptionAddress : 0;
    HMODULE mod = NULL;
    wchar_t mname[MAX_PATH] = L"?";
    if (addr && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCWSTR)addr, &mod) && mod) {
        GetModuleFileNameW(mod, mname, MAX_PATH);
    }
    const wchar_t *base = wcsrchr(mname, L'\\');
    base = base ? base + 1 : mname;
    wchar_t msg[900];
    _snwprintf(msg, 900,
               L"OneSFTP %s stoppede uventet.\r\n\r\nKode: 0x%08lX\r\nSted: %s + 0x%llX\r\nEkstra hærdning: %s\r\n\r\n"
               L"Prøv at starte med:  OneSFTP.exe /uden-haerdning\r\n"
               L"og send denne tekst til udvikleren (den er også gemt i onesftp-nedbrud.txt i datamappen).",
               APP_VER, (unsigned long)code, base, (unsigned long long)(mod ? addr - (ULONG_PTR)mod : addr),
               g_noHarden ? L"fra (/uden-haerdning)" : g_set.extraHardening ? L"til" : L"fra");
    msg[899] = 0;
    wchar_t d[MAX_PATH], f[MAX_PATH];
    app_dir(d, MAX_PATH);
    _snwprintf(f, MAX_PATH, L"%s\\onesftp-nedbrud.txt", d);
    f[MAX_PATH - 1] = 0;
    HANDLE h = CreateFileW(f, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        char u[2000];
        int n = WideCharToMultiByte(CP_UTF8, 0, msg, -1, u, sizeof u - 4, NULL, NULL);
        if (n > 1) {
            DWORD w;
            u[n - 1] = '\r';
            u[n] = '\n';
            WriteFile(h, u, (DWORD)n + 1, &w, NULL);
        }
        CloseHandle(h);
    }
    MessageBoxW(NULL, msg, L"OneSFTP", MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
    return EXCEPTION_EXECUTE_HANDLER;
}

/* ================= WinMain ================= */
int WINAPI wWinMain(HINSTANCE hi, HINSTANCE prev, PWSTR cmdline, int show)
{
    (void)prev;
    (void)cmdline;
    /* Hærdning: indlæs kun DLL'er fra System32, aldrig fra programmappen/arbejdsmappen eller netværksdrev */
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetDllDirectoryW(L"");
    {
        PROCESS_MITIGATION_IMAGE_LOAD_POLICY ilp;
        memset(&ilp, 0, sizeof ilp);
        ilp.NoRemoteImages = 1;
        ilp.NoLowMandatoryLabelImages = 1;
        ilp.PreferSystem32Images = 1;
        SetProcessMitigationPolicy(ProcessImageLoadPolicy, &ilp, sizeof ilp);
    }
    harden_early();
    {   /* arkiv-hjælpeprocessen (startet af OneSFTP selv i en sandkasse) – intet andet køres */
        const wchar_t *cl = GetCommandLineW();
        const wchar_t *k = wcsstr(cl, L" /arkiv-arbejder");
        if (k && !k[16]) return arc_worker_main();
    }
    SetUnhandledExceptionFilter(crash_filter);
    g_hInst = hi;
    log_init();
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);   /* ingen "Indsæt en disk"-vinduer for tomme drev */
    WSADATA wd;
    WSAStartup(MAKEWORD(2, 2), &wd);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    INITCOMMONCONTROLSEX ic = {sizeof ic, ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&ic);
    settings_load();
    theme_init(g_set.theme);

    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc >= 3) {                                   /* kun selvtestene må styres med ONESFTP_*-miljøvariabler */
        static const wchar_t *const ST[] = {L"/test", L"/vaulttest", L"/cfgtest", L"/logtest", L"/importtest", L"/langtest",
                                            L"/portabletest", L"/enterprisetest", L"/toolbartest", L"/archivetest"};
        for (int i = 0; i < (int)(sizeof ST / sizeof ST[0]); i++)
            if (!_wcsicmp(argv[1], ST[i])) g_selftestEnv = 1;
    }
    if (argc >= 4 && !_wcsicmp(argv[1], L"/test")) return run_test(argv[2], argv[3]);
    if (argc >= 3 && !_wcsicmp(argv[1], L"/vaulttest")) return run_vaulttest(argv[2]);
    if (argc >= 3 && !_wcsicmp(argv[1], L"/cfgtest")) return run_cfgtest(argv[2]);
    if (argc >= 3 && !_wcsicmp(argv[1], L"/logtest")) return run_logtest(argv[2]);
    if (argc >= 3 && !_wcsicmp(argv[1], L"/importtest")) return run_importtest(argv[2]);
    if (argc >= 3 && !_wcsicmp(argv[1], L"/langtest")) return run_langtest(argv[2]);
    if (argc >= 3 && !_wcsicmp(argv[1], L"/portabletest")) return run_portabletest(argv[2]);
    if (argc >= 3 && !_wcsicmp(argv[1], L"/enterprisetest")) return run_enterprisetest(argv[2]);
    if (argc >= 3 && !_wcsicmp(argv[1], L"/toolbartest")) return run_toolbartest(argv[2]);
    if (argc >= 3 && !_wcsicmp(argv[1], L"/archivetest")) return run_archivetest(argv[2]);
    lang_init();                                       /* selvtestene kører på dansk; programmet på det valgte sprog */
    for (int i = 1; i < argc; i++)                     /* administrator: registrér OneSFTP i Windows' hændelseslog */
        if (!_wcsicmp(argv[i], L"/registrer-haendelseslog") || !_wcsicmp(argv[i], L"/register-eventlog") ||
            !_wcsicmp(argv[i], L"/afregistrer-haendelseslog") || !_wcsicmp(argv[i], L"/unregister-eventlog")) {
            int off = !_wcsnicmp(argv[i], L"/afreg", 6) || !_wcsnicmp(argv[i], L"/unreg", 6);
            int r = evlog_register(!off);
            int quiet = i + 1 < argc && (!_wcsicmp(argv[i + 1], L"/stille") || !_wcsicmp(argv[i + 1], L"/quiet"));
            if (!quiet)
                MessageBoxW(NULL, TR(r ? L"Det lykkedes ikke. Kør kommandoen som administrator."
                                       : off ? L"OneSFTP er fjernet fra Windows' hændelseslog."
                                             : L"OneSFTP er registreret i Windows' hændelseslog. Hændelser vises under Windows-logfiler → Program med kilden \"OneSFTP\"."),
                            L"OneSFTP", MB_OK | (r ? MB_ICONERROR : MB_ICONINFORMATION));
            LocalFree(argv);
            return r ? 1 : 0;
        }
    for (int i = 1; i < argc; i++)                     /* nødudgang: start uden den valgfri hærdning */
        if (!_wcsicmp(argv[i], L"/uden-haerdning") || !_wcsicmp(argv[i], L"/uden-hærdning") ||
            !_wcsicmp(argv[i], L"/no-hardening") || !_wcsicmp(argv[i], L"/ohne-haertung"))
            g_noHarden = 1;
    harden_settings();
    for (int i = 1; i < argc; i++)                     /* afprøv nedbrudsmelderen */
        if (!_wcsicmp(argv[i], L"/nedbrudstest")) RaiseException(0xE0001234, 0, 0, NULL);

    if (vault_level() == VL_FULL) {                    /* hele programmet er låst: kode før noget andet */
        int r = lock_screen(NULL);
        if (r == 0) return 0;
        if (r == 2) { settings_load(); theme_init(g_set.theme); lang_init(); }   /* nulstillet: start som ny */
    }
    log_disk(g_set.logToDisk && vault_level() != VL_FULL);
    defaults_sites();                                  /* fælles standarder: nye forbindelser til Site Manager */
    {
        RTL_OSVERSIONINFOW vi = {sizeof vi};
        LONG (WINAPI *rgv)(RTL_OSVERSIONINFOW *) = (LONG (WINAPI *)(RTL_OSVERSIONINFOW *))(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
        if (rgv) rgv(&vi);
        wchar_t ad[MAX_PATH];
        app_dir(ad, MAX_PATH);
        applogx(LC_PROGRAM, LOG_INFO, "===== OneSFTP %s startet (Windows %lu.%lu build %lu, libssh2 %s) =====", APP_VER_A,
                vi.dwMajorVersion, vi.dwMinorVersion, vi.dwBuildNumber, LIBSSH2_VERSION);
        static const char *const LGN[LG_N] = {"dansk", "tysk", "engelsk"};
        applogx(LC_PROGRAM, LOG_INFO, "Sprog: %s%s – tema: %s", LGN[lang_cur()], g_set.language[0] ? "" : " (fra Windows)",
                g_set.theme == TH_USER ? "egne farver" : g_set.theme == TH_DARK ? "mørkt" : g_set.theme == TH_HC ? "høj kontrast" : "lyst");
        applogx(LC_PROGRAM, LOG_INFO, "Datamappe: %ls%s – log på disken: %s", ad, portable_active() ? " (bærbar tilstand)" : "",
                log_disk_on() ? "ja (onesftp.log)" : vault_level() == VL_FULL ? "nej (hele programmet er krypteret)" : "nej (slået fra)");
        applogx(LC_SECURITY, LOG_INFO, "Master-adgangskode: %s", vault_level() == VL_FULL ? "hele programmet" : vault_level() ? "gemte koder" : "fra");
        {
            wchar_t ds[400];
            defaults_status(ds, 400);
            static const char *const DM[] = {"AppData", "bærbar", "egen mappe", "fastsat af organisationen"};
            applogx(LC_SETTINGS, LOG_INFO, "Datamappens type: %s – central styring: %d låst – fælles standarder: %ls – "
                    "revisionslog til Windows: %s%s – automatisk backup: %s", DM[data_mode() & 3], policy_count(), ds,
                    g_set.eventLog ? "til" : "fra", g_set.eventLog && !evlog_registered() ? " (ikke registreret – teksterne vises med en note)" : "",
                    g_set.autoBackup ? "til" : "fra");
            applogx(LC_SECURITY, LOG_INFO, "TLS: %s – tilbagekaldelse: %s – ukrypterede forbindelser: %s – programfiler: %s",
                    g_set.tls13Only ? "kun 1.3" : g_set.allowTls13 ? "1.2 og 1.3" : "kun 1.2",
                    g_set.strictRevocation ? "streng" : "blød (som browsere)", g_set.blockPlain ? "blokeret" : "tilladt",
                    g_set.exeDownload == 2 ? "blokeret" : g_set.exeDownload ? "advar" : "tilladt");
        }
        applogx(LC_SECURITY, (g_hardExt && g_hardFont) ? LOG_INFO : LOG_WARN,
                "Hærdning: DLL kun fra System32, ingen netværks-DLL'er, heap-stop %s, ingen indsprøjtning via udvidelsespunkter %s, "
                "kun Windows-skrifttyper %s, kun Microsoft-DLL'er %s",
                g_hardHeap ? "til" : "IKKE MULIG", g_hardExt ? "til" : "IKKE MULIG", g_hardFont ? "til" : "IKKE MULIG",
                g_noHarden ? "fra (/uden-haerdning)" : !g_set.msDllsOnly ? "fra (Indstillinger)" : g_hardSig ? "til" : "IKKE MULIG");
        char rep[300];
        harden_report(rep, sizeof rep);
        applogx(LC_SECURITY, LOG_INFO, "Indbygget i OneSFTP.exe: %s", rep);
        if (g_noHarden)
            applogx(LC_SECURITY, LOG_WARN, "Advarsel: startet med /uden-haerdning – ekstra hærdning og 'kun Microsoft-DLL'er' er slået fra i denne kørsel");
        else if (g_set.extraHardening)
            applogx(LC_SECURITY, LOG_INFO, "Ekstra hærdning: %s", g_hardExtra);
        else
            applogx(LC_SECURITY, LOG_WARN, "Ekstra hærdning: fra (Indstillinger → Sikkerhed)");
        {
            int kt = kdf_selftest();
            applogx(LC_SECURITY, kt ? LOG_ERR : LOG_INFO, "Argon2id-selvtest (RFC 9106): %s", kt ? "FEJL" : "OK");
        }
    }
    tls_set13(g_set.allowTls13);
    temp_cleanup_stale();
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.style = CS_DBLCLKS;                  /* dobbeltklik på skillelinjen */
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hi;
    wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(IDI_APP));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszMenuName = MAKEINTRESOURCEW(IDR_MENU);
    wc.lpszClassName = L"OneSFTPMain";
    RegisterClassExW(&wc);
    if (!g_set.rememberPos) { g_set.winW = g_set.winH = 0; g_set.winX = g_set.winY = CW_USEDEFAULT; g_set.maximized = 0; }
    int W = g_set.winW > 300 ? g_set.winW : 1200, H = g_set.winH > 200 ? g_set.winH : 760;
    int X = g_set.winX, Y = g_set.winY;
    /* sørg for at vinduet er synligt på en skærm */
    RECT test = {X, Y, X + W, Y + H};
    if (X == (int)CW_USEDEFAULT || !MonitorFromRect(&test, MONITOR_DEFAULTTONULL)) X = Y = CW_USEDEFAULT;
    HWND h = CreateWindowExW(0, L"OneSFTPMain", L"OneSFTP", WS_OVERLAPPEDWINDOW, X, Y, W, H, NULL, NULL, hi, NULL);
    if (!h) return 1;
    apply_theme();
    init_panels();
    if (g_set.tabs) { tabs_apply(); tabs_restore(); }   /* faneblade (ekstra funktion), husket fra sidst */
    {
        DndCallbacks cb = {h, dnd_hit, tb_hover};
        if (dnd_init(&cb)) DragAcceptFiles(h, TRUE);  /* reserve: kun slip fra Stifinder */
    }
    ShowWindow(h, g_set.maximized ? SW_SHOWMAXIMIZED : show);
    UpdateWindow(h);
    layout();

    if (argc >= 2) {
        Site s;
        if (wcsstr(argv[1], L"://")) { if (!site_from_url(argv[1], &s)) do_connect(&s); }
        else {
            vault_ask_unlock(g_hwndMain);
            if (!site_load(argv[1], &s)) do_connect(&s);
        }
    }
    LocalFree(argv);
    update_check(1);                              /* højst én gang i døgnet, i baggrunden */

    MSG msg;
    g_lastInput = GetTickCount();
    while (GetMessageW(&msg, NULL, 0, 0)) {
        if ((msg.message >= WM_KEYFIRST && msg.message <= WM_KEYLAST) ||
            (msg.message >= WM_MOUSEFIRST && msg.message <= WM_MOUSELAST && msg.message != WM_MOUSEMOVE))
            g_lastInput = GetTickCount();
        /* Ctrl+Alt+L: skærmlås – virker også, mens en overførsel kører (fremskridtsvinduet har fokus) */
        if ((msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) && msg.wParam == 'L' && GetKeyState(VK_CONTROL) < 0 &&
            GetKeyState(VK_MENU) < 0 && GetKeyState(VK_SHIFT) >= 0) {
            if (!scrlock_active()) scrlock_engage(L"Låst med Ctrl+Alt+L", 1);
            continue;
        }
        if (scrlock_active()) {                         /* låst: kun låseskærmen får tasterne */
            if (scrlock_msg(&msg)) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }
        if (g_hProg && IsWindowVisible(g_hProg) && IsDialogMessageW(g_hProg, &msg)) continue;
        if (g_hSearch && msg.message == WM_KEYDOWN && (msg.hwnd == g_hSearch || IsChild(g_hSearch, msg.hwnd))) {
            HWND lb = GetDlgItem(g_hSearch, IDC_FS_LIST);
            if (msg.wParam == VK_F5) { search_copy(g_hSearch); continue; }          /* F5: kopiér til det andet panel */
            if (msg.wParam == 'A' && msg.hwnd == lb && GetKeyState(VK_CONTROL) < 0) {   /* Ctrl+A: markér alle */
                SendMessageW(lb, LB_SETSEL, TRUE, -1);
                continue;
            }
        }
        if (g_hSearch && IsDialogMessageW(g_hSearch, &msg)) continue;
        {
            HWND lw = log_window_hwnd();
            if (lw && IsDialogMessageW(lw, &msg)) continue;
        }
        if ((msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) &&
            (msg.hwnd == P[0].hList || msg.hwnd == P[1].hList) && handle_key(msg.hwnd, (UINT)msg.wParam))
            continue;
        if (msg.message == WM_MOUSEWHEEL || msg.message == WM_MOUSEHWHEEL) {      /* hjul over et billede i hurtigvisningen */
            POINT pt = {(short)LOWORD(msg.lParam), (short)HIWORD(msg.lParam)};
            HWND hw = WindowFromPoint(pt);
            if (hw && ((g_hQI[0] && hw == g_hQI[0]) || (g_hQI[1] && hw == g_hQI[1])) && IsWindowVisible(hw)) {
                SendMessageW(hw, msg.message, msg.wParam, msg.lParam);   /* Ctrl+hjul zoomer, hjul ruller */
                continue;
            }
        }
        if (msg.message == WM_MOUSEWHEEL && (GET_KEYSTATE_WPARAM(msg.wParam) & MK_CONTROL) &&
            (msg.hwnd == P[0].hList || msg.hwnd == P[1].hList)) {             /* Ctrl+hjul: skriftstørrelse */
            list_zoom(GET_WHEEL_DELTA_WPARAM(msg.wParam) > 0 ? 10 : -10);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    /* ryd alle midlertidige filer fra F3/F4 */
    temp_cleanup_all();
    WSACleanup();
    return 0;
}
