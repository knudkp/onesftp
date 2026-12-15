/*
 * OneSFTP - ikonlinje.c : ikonlinjen under menuen (Vis → Ikonlinje, Indstillinger → Ikonlinje)
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Brugeren lægger selv knapper på linjen ved at trække filer, mapper (lokale og på servere),
 * forbindelser fra Site Manager og menupunkter op på den. Knapperne gemmes i settings.ini som
 * "Toolbar1".."Toolbar40" = "K<tab>navn<tab>a<tab>b<tab>c":
 *     C  kommando      a = menupunktets id (skal findes i programmets egen menu)
 *     F  lokal fil     a = fuld sti
 *     D  lokal mappe   a = fuld sti
 *     S  forbindelse   a = navnet i Site Manager
 *     R  sted på en server: a = navnet i Site Manager, b = mappe, c = fil (eller tom)
 * Sikkerhed:
 *  - Der gemmes ALDRIG adgangskoder, værter eller brugernavne – kun forbindelsens navn i Site Manager.
 *  - Alt, der læses (settings.ini, import), behandles som fremmed data: tb_parse kontrollerer hvert felt
 *    (ingen styre- eller retningstegn, kun fulde lokale stier, ingen enheds- eller \\?\-stier, ingen
 *    alternative datastrømme, ingen ".."). tb_parse fuzz-testes (fuzz/fz19.c).
 *  - Ikonerne er Windows' symboltegn – linjen læser aldrig filerne, pakker aldrig ikoner ud af
 *    programfiler og rører aldrig netværket, når programmet starter. Alt sker først ved et klik.
 *  - Programfiler (exe, bat, cmd, ps1, vbs, js, msi, lnk … og alt, Windows selv kalder farligt)
 *    bekræftes med fuld sti HVER gang, og "Nej" er standardsvaret. Politikken ToolbarBlockPrograms
 *    (eller brugerens eget valg) forhindrer dem helt.
 *  - Politikken Toolbar slår linjen til/fra og låser valget; ToolbarLocked låser knapperne.
 */
#define LOG_CAT LC_PROGRAM
#include "ui.h"
#include "resource.h"
#include <shlwapi.h>
#include <shlobj.h>

/* ================= Data: fortolkning og kontrol (ingen Windows-kald – fuzz-testes) ================= */
#define TB_LABEL 64
#define TB_PATH  520
#define TB_FNAME 256

typedef struct TbItem {
    wchar_t kind;                  /* C F D S R */
    wchar_t label[TB_LABEL];       /* tom = standardnavn */
    wchar_t a[TB_PATH], b[TB_PATH], c[TB_FNAME];
} TbItem;

/* tegn, der aldrig må stå i en knap: styretegn og usynlige retnings-/formateringstegn, som kunne få
   et navn eller en sti til at se anderledes ud, end den er (fx "fil\x202Etxt.exe") */
static int tb_badch(wchar_t ch)
{
    unsigned c = (unsigned)ch;
    return c < 0x20 || c == 0x7F || (c >= 0x80 && c < 0xA0) || (c >= 0x200B && c <= 0x200F) ||
           (c >= 0x2028 && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F) || c == 0xFEFF || (c >= 0xFFF9 && c <= 0xFFFB);
}

static int tb_clean(const wchar_t *s)
{
    for (; *s; s++) if (tb_badch(*s)) return 0;
    return 1;
}

/* fuld lokal sti: "X:\..." eller "\\server\deling\...". Aldrig \\?\, \\.\, relative stier, jokertegn,
   alternative datastrømme (":" efter drevet), ".."-led eller led, der ender på punktum/mellemrum
   (Windows fjerner dem stille, så "a.exe." ville være "a.exe"). */
static int tb_local_ok(const wchar_t *p)
{
    size_t n = wcslen(p);
    if (n < 3 || n >= TB_PATH || !tb_clean(p)) return 0;
    size_t start;
    if (((p[0] >= L'A' && p[0] <= L'Z') || (p[0] >= L'a' && p[0] <= L'z')) && p[1] == L':' && p[2] == L'\\') start = 3;
    else if (p[0] == L'\\' && p[1] == L'\\') {
        if (p[2] == L'?' || p[2] == L'.' || p[2] == L'\\' || p[2] == 0) return 0;
        const wchar_t *sh = wcschr(p + 2, L'\\');                 /* \\server\deling */
        if (!sh || sh == p + 2 || sh[1] == 0 || sh[1] == L'\\') return 0;
        start = 2;
    } else return 0;
    for (size_t i = start; i < n; i++) {
        wchar_t ch = p[i];
        if (ch == L'/' || ch == L':' || ch == L'*' || ch == L'?' || ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|') return 0;
    }
    /* leddene */
    size_t i = start;
    while (i < n) {
        size_t j = i;
        while (j < n && p[j] != L'\\') j++;
        size_t l = j - i;
        if (l == 0 && j < n) return 0;                            /* "\\" midt i stien */
        if (l) {
            if ((l == 1 && p[i] == L'.') || (l == 2 && p[i] == L'.' && p[i + 1] == L'.')) return 0;
            if (p[j - 1] == L'.' || p[j - 1] == L' ') return 0;
        }
        i = j + 1;
    }
    return 1;
}

/* navn på en forbindelse i Site Manager */
static int tb_site_ok(const wchar_t *s)
{
    size_t n = wcslen(s);
    return n > 0 && n < 128 && tb_clean(s) && !wcschr(s, L'[') && !wcschr(s, L']') && !wcschr(s, L'\t') && s[0] != L' ' &&
           s[n - 1] != L' ';
}

/* et felt frem til tab eller slut */
static int tb_field(const wchar_t **p, wchar_t *out, size_t cap, int *more)
{
    size_t n = 0;
    while (**p && **p != L'\t') {
        if (n + 1 >= cap) return -1;
        out[n++] = *(*p)++;
    }
    out[n] = 0;
    *more = **p == L'\t';
    if (*more) (*p)++;
    return 0;
}

/* "K\tnavn\ta\tb\tc" → it. 0 = gyldig, -1 = afvist */
int tb_parse(const wchar_t *line, TbItem *it)
{
    memset(it, 0, sizeof *it);
    if (!line || !line[0] || line[1] != L'\t') return -1;
    wchar_t k = line[0];
    if (k != L'C' && k != L'F' && k != L'D' && k != L'S' && k != L'R') return -1;
    const wchar_t *p = line + 2;
    int more = 0;
    if (tb_field(&p, it->label, TB_LABEL, &more) || !more) return -1;
    if (tb_field(&p, it->a, TB_PATH, &more)) return -1;
    if (more && tb_field(&p, it->b, TB_PATH, &more)) return -1;
    if (more && tb_field(&p, it->c, TB_FNAME, &more)) return -1;
    if (more) return -1;                                          /* for mange felter */
    if (!tb_clean(it->label)) return -1;
    it->kind = k;
    switch (k) {
    case L'C': {
        if (!it->a[0] || wcslen(it->a) > 5 || it->b[0] || it->c[0]) return -1;
        long v = 0;
        for (const wchar_t *q = it->a; *q; q++) {
            if (*q < L'0' || *q > L'9') return -1;
            v = v * 10 + (*q - L'0');
        }
        if (v < 1 || v > 65535) return -1;
        return 0;
    }
    case L'F':
    case L'D':
        if (!tb_local_ok(it->a) || it->b[0] || it->c[0]) return -1;
        if (k == L'F' && it->a[wcslen(it->a) - 1] == L'\\') return -1;
        return 0;
    case L'S':
        if (!tb_site_ok(it->a) || it->b[0] || it->c[0]) return -1;
        return 0;
    case L'R':
        if (!tb_site_ok(it->a) || !it->b[0] || !tb_clean(it->b)) return -1;
        if (it->c[0] && (!tb_clean(it->c) || it->c[wcslen(it->c) - 1] == L' ' || wcschr(it->c, L'/') || wcschr(it->c, L'\\') || !wcscmp(it->c, L".") || !wcscmp(it->c, L".."))) return -1;
        return 0;
    }
    return -1;
}

/* it → linje (tomme felter til sidst udelades). 0 = ok, -1 = for lang */
int tb_format(const TbItem *it, wchar_t *out, size_t cap)
{
    const wchar_t *f[4] = {it->label, it->a, it->b, it->c};
    int nf = it->c[0] ? 4 : it->b[0] ? 3 : 2;
    size_t need = 3;
    for (int i = 0; i < nf; i++) need += wcslen(f[i]) + 1;
    if (need > cap) return -1;
    out[0] = it->kind;
    out[1] = L'\t';
    wchar_t *o = out + 2;
    for (int i = 0; i < nf; i++) {
        size_t l = wcslen(f[i]);
        memcpy(o, f[i], l * sizeof(wchar_t));
        o += l;
        if (i < nf - 1) *o++ = L'\t';
    }
    *o = 0;
    return 0;
}

/* den endelse, Windows vil bruge: punktum og mellemrum til sidst tæller ikke ("a.exe. " = .exe) */
int tb_effective_ext(const wchar_t *path, wchar_t *ext, size_t cap)
{
    size_t n = wcslen(path);
    while (n && (path[n - 1] == L'.' || path[n - 1] == L' ')) n--;
    size_t s = n;
    while (s && path[s - 1] != L'\\' && path[s - 1] != L'/' && path[s - 1] != L'.') s--;
    ext[0] = 0;
    if (!s || path[s - 1] != L'.') return 0;
    size_t l = n - s;
    if (!l || l + 1 > cap) return 0;
    for (size_t i = 0; i < l; i++) {
        wchar_t ch = path[s + i];
        ext[i] = (ch >= L'A' && ch <= L'Z') ? (wchar_t)(ch + 32) : ch;
    }
    ext[l] = 0;
    return 1;
}

/* ================= Programfiler ================= */
/* ud over util.c's liste (de typer Windows KØRER): scriptsprog, der ofte er installeret */
static const wchar_t *const TB_EXTRA[] = {L"py", L"pyw", L"pyc", L"pyz", L"rb", L"pl", L"php", L"ahk", L"au3", L"sh", L"bash",
                                          L"psc1", L"ws", L"wsc", L"vb", L"jsx", L"mjs", L"cjs", L"diagcab", L"appinstaller",
                                          L"msixbundle", L"appxbundle", L"ocx", L"lib", L"drv", L"cer", L"crt", L"der", L"p7b",
                                          L"rdp", L"ica", L"sct", L"shs", L"shb", L"xbap", L"vsix", L"bgi", L"one", L"theme",
                                          L"themepack", L"deskthemepack", L"mof", L"mshxml", L"partial", L"search-ms",
                                          L"searchconnector-ms", L"udl", L"hta", L"mht", L"mhtml", L"url", L"scf",
                                          L"library-ms", L"settingcontent-ms", L"lnk", L"pif"};

int tb_is_program(const wchar_t *path)
{
    wchar_t ext[64];
    if (!tb_effective_ext(path, ext, 64)) return 0;
    char e8[80] = "x.";
    WideCharToMultiByte(CP_UTF8, 0, ext, -1, e8 + 2, 78, NULL, NULL);
    if (is_risky_ext(e8)) return 1;
    for (size_t i = 0; i < sizeof TB_EXTRA / sizeof TB_EXTRA[0]; i++) if (!wcscmp(ext, TB_EXTRA[i])) return 1;
    wchar_t dot[66] = L".";
    wcscat(dot, ext);
    if (AssocIsDangerous(dot)) return 1;          /* Windows' egen liste + registreringsdatabasens FTA_AlwaysUnsafe */
    return 0;
}

/* ================= Ikonlinjen ================= */
static const TbHooks *g_hk;
static HWND g_tb, g_tip;
static TbItem g_it[TB_MAX];
static int g_n;
static RECT g_rc[TB_MAX];
static int g_nfit;                  /* knapper, der er plads til; resten under » */
static RECT g_chev;
static int g_hover = -1, g_press = -1, g_dragFrom = -1, g_dragging, g_ins = -1;
static POINT g_downPt;
static HFONT g_glyph, g_txt;
static int g_glyphOk, g_glyphPx, g_dpi = 96;
static wchar_t g_tipText[1400];
#define PXS(x) MulDiv((x), g_dpi, 96)

typedef struct { int id; wchar_t glyph; } CmdGlyph;
static const CmdGlyph CMDG[] = {
    {IDM_CONNECT, 0xE703}, {IDM_DISCONNECT, 0xE8CD}, {IDM_SCRLOCK, 0xE72E}, {IDM_LOCK, 0xE72E}, {IDM_IMPORTAPP, 0xE8B5},
    {IDM_EXIT, 0xE7E8}, {IDM_OPEN, 0xE8E5}, {IDM_ARCOPEN, 0xE7B8}, {IDM_ARCCLOSE, 0xE7B8}, {IDM_ARCNEW, 0xE7B8},
    {IDM_VIEW, 0xE890}, {IDM_EDIT, 0xE70F}, {IDM_NEWFILE, 0xE8A5}, {IDM_COPY, 0xE8C8}, {IDM_COPYAS, 0xE8C8},
    {IDM_MOVE, 0xE8DE}, {IDM_RENAME, 0xE8AC}, {IDM_MKDIR, 0xE8F4}, {IDM_DELETE, 0xE74D}, {IDM_PROPS, 0xE946},
    {IDM_COPYPATH, 0xE71B}, {IDM_SEL_GROUP, 0xE762}, {IDM_UNSEL_GROUP, 0xE762}, {IDM_SEL_ALL, 0xE8B3},
    {IDM_SEL_NONE, 0xE8E6}, {IDM_SEL_INVERT, 0xE8B3}, {IDM_COMPARE, 0xE8F1}, {IDM_SYNC, 0xE895}, {IDM_CMD, 0xE756},
    {IDM_SWAP, 0xE8AB}, {IDM_TARGET_EQ, 0xE8AB}, {IDM_REFRESH, 0xE72C}, {IDM_GOTO, 0xE8DA}, {IDM_FAVS, 0xE734},
    {IDM_SEARCH, 0xE721}, {IDM_HOME, 0xE80F}, {IDM_ROOT, 0xEDA2}, {IDM_PARENT, 0xE74A}, {IDM_DRIVE_L, 0xEDA2},
    {IDM_DRIVE_R, 0xEDA2}, {IDM_TABNEW, 0xECCD}, {IDM_TABCLOSE, 0xE711}, {IDM_HIDDEN, 0xE7B3}, {IDM_QUICKVIEW, 0xE8FF},
    {IDM_SORT_NAME, 0xE8CB}, {IDM_SORT_EXT, 0xE8CB}, {IDM_SORT_TIME, 0xE8CB}, {IDM_SORT_SIZE, 0xE8CB},
    {IDM_APPEARANCE, 0xE771}, {IDM_LOG, 0xE81C}, {IDM_XLOG, 0xE81C}, {IDM_SETTINGS, 0xE713}, {IDM_EXPORT, 0xEDE1},
    {IDM_IMPORT, 0xE8B5}, {IDM_PORTABLE, 0xE88E}, {IDM_HELP, 0xE897}, {IDM_TECH, 0xE83D}, {IDM_LICENSES, 0xE8A5},
    {IDM_UPDATE, 0xE895}, {IDM_ABOUT, 0xE946}, {IDM_TOOLBAR, 0xE90C},
};
static const int DEFCMD[] = {IDM_CONNECT, IDM_REFRESH, IDM_COPY, IDM_MOVE, IDM_MKDIR, IDM_DELETE, IDM_SEARCH};

/* gyldige kommandoer = de faste punkter i programmets egen menu (aldrig dynamiske lister) */
static int g_cmdIds[256], g_ncmd = -1;
static void cmd_collect(HMENU m)
{
    int n = GetMenuItemCount(m);
    for (int i = 0; i < n; i++) {
        HMENU sub = GetSubMenu(m, i);
        if (sub) { cmd_collect(sub); continue; }
        UINT id = GetMenuItemID(m, i);
        if (id == 0 || id == (UINT)-1 || g_ncmd >= 256) continue;
        g_cmdIds[g_ncmd++] = (int)id;
    }
}
int tb_cmd_valid(int id)
{
    if (g_ncmd < 0) {
        g_ncmd = 0;
        HMENU m = LoadMenuW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDR_MENU));
        if (m) { cmd_collect(m); DestroyMenu(m); }
    }
    for (int i = 0; i < g_ncmd; i++) if (g_cmdIds[i] == id) return 1;
    return 0;
}

/* menupunktets tekst uden & og genvejstast (fra den viste menu, ellers fra programmets egen) */
static int cmd_text(int id, wchar_t *out, int cap, int keepKey)
{
    wchar_t t[200];
    HMENU mb = g_hk && g_hk->hwnd ? GetMenu(g_hk->hwnd) : NULL;
    int ok = mb && GetMenuStringW(mb, (UINT)id, t, 200, MF_BYCOMMAND) > 0;
    if (!ok) {
        HMENU m = LoadMenuW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDR_MENU));
        if (m) {
            lang_menu(m);
            ok = GetMenuStringW(m, (UINT)id, t, 200, MF_BYCOMMAND) > 0;
            DestroyMenu(m);
        }
    }
    if (!ok) { out[0] = 0; return 0; }
    wchar_t *tab = wcschr(t, L'\t');
    wchar_t key[60] = L"";
    if (tab) { wcpy(key, tab + 1, 60); *tab = 0; }
    int o = 0;
    for (int i = 0; t[i] && o < cap - 1; i++) {
        if (t[i] == L'&') { if (t[i + 1] == L'&') out[o++] = t[++i]; continue; }
        out[o++] = t[i];
    }
    while (o && (out[o - 1] == L'.' || out[o - 1] == L' ' || out[o - 1] == 0x2026)) o--;    /* "Kopiér..." → "Kopiér" */
    out[o] = 0;
    if (keepKey && key[0]) {
        size_t l = wcslen(out);
        _snwprintf(out + l, (size_t)cap - l, L" (%s)", key);
        out[cap - 1] = 0;
    }
    return 1;
}

static const wchar_t *base_name(const wchar_t *p)
{
    const wchar_t *b = p;
    for (const wchar_t *q = p; *q; q++) if ((*q == L'\\' || *q == L'/') && q[1]) b = q + 1;
    return b;
}

/* knappens navn: brugerens eget, ellers et standardnavn */
static void item_label(const TbItem *it, wchar_t *out, int cap)
{
    if (it->label[0]) { wcpy(out, it->label, cap); return; }
    switch (it->kind) {
    case L'C': if (!cmd_text(_wtoi(it->a), out, cap, 0)) _snwprintf(out, cap, L"#%ls", it->a); break;
    case L'F': case L'D': {
        const wchar_t *b = base_name(it->a);
        if (wcslen(it->a) <= 3) _snwprintf(out, cap, L"%c:", it->a[0]);
        else wcpy(out, b, cap);
        size_t l = wcslen(out);
        if (l > 1 && out[l - 1] == L'\\') out[l - 1] = 0;
        break;
    }
    case L'S': wcpy(out, it->a, cap); break;
    case L'R':
        if (it->c[0]) wcpy(out, it->c, cap);
        else if (!wcscmp(it->b, L"/") || !wcscmp(it->b, L"\\")) wcpy(out, it->a, cap);
        else wcpy(out, base_name(it->b), cap);
        break;
    default: out[0] = 0;
    }
    out[cap - 1] = 0;
}

void tb_line_label(const wchar_t *line, wchar_t *out, int cap)
{
    TbItem it;
    if (tb_parse(line, &it)) { wcpy(out, L"?", cap); return; }
    item_label(&it, out, cap);
}

/* kort beskrivelse til tooltip og listen i Indstillinger */
static void item_desc(const TbItem *it, wchar_t *out, int cap)
{
    switch (it->kind) {
    case L'C': {
        wchar_t t[200];
        if (cmd_text(_wtoi(it->a), t, 200, 1)) _snwprintf(out, cap, TR(L"Kommando: %s"), t);
        else wcpy(out, TR(L"Kommandoen findes ikke i denne version"), cap);
        break;
    }
    case L'F': _snwprintf(out, cap, TR(tb_is_program(it->a) ? L"Program (bekræftes ved start): %s" : L"Fil: %s"), it->a); break;
    case L'D': _snwprintf(out, cap, TR(L"Mappe: %s"), it->a); break;
    case L'S': _snwprintf(out, cap, TR(L"Forbindelse fra Site Manager: %s"), it->a); break;
    case L'R':
        if (it->c[0]) _snwprintf(out, cap, TR(L"Fil på %s: %s%s%s"), it->a, it->b,
                                 it->b[wcslen(it->b) - 1] == L'/' || it->b[wcslen(it->b) - 1] == L'\\' ? L"" : L"/", it->c);
        else _snwprintf(out, cap, TR(L"Mappe på %s: %s"), it->a, it->b);
        break;
    default: out[0] = 0;
    }
    out[cap - 1] = 0;
}

void tb_line_desc(const wchar_t *line, wchar_t *out, int cap)
{
    TbItem it;
    if (tb_parse(line, &it)) { wcpy(out, L"", cap); return; }
    item_desc(&it, out, cap);
}

static wchar_t item_glyph(const TbItem *it)
{
    switch (it->kind) {
    case L'C': {
        int id = _wtoi(it->a);
        for (size_t i = 0; i < sizeof CMDG / sizeof CMDG[0]; i++) if (CMDG[i].id == id) return CMDG[i].glyph;
        return 0xE7C3;
    }
    case L'F': return tb_is_program(it->a) ? 0xE756 : 0xE8A5;
    case L'D': return wcslen(it->a) <= 3 ? 0xEDA2 : 0xE8B7;
    case L'S': return 0xE774;
    case L'R': return it->c[0] ? 0xE8A5 : 0xE753;
    }
    return 0xE7C3;
}

/* Farvede ikoner (Indstillinger → Ikonlinje → Farver): én farve pr. slags handling.
   Mørkt tema bruger lysere udgaver, så kontrasten bevares. Høj kontrast: altid temaets farve. */
enum { K_NONE, K_BLUE, K_GREEN, K_RED, K_AMBER, K_PURPLE, K_TEAL };
static int cmd_kind(int id)
{
    switch (id) {
    case IDM_CONNECT: case IDM_REFRESH: case IDM_UPDATE: case IDM_NEWFILE: case IDM_TABNEW: return K_GREEN;
    case IDM_DISCONNECT: case IDM_DELETE: case IDM_EXIT: case IDM_TABCLOSE: case IDM_CMD: return K_RED;
    case IDM_MKDIR: case IDM_FAVS: case IDM_HOME: case IDM_ROOT: case IDM_PARENT: case IDM_DRIVE_L: case IDM_DRIVE_R:
    case IDM_GOTO: case IDM_OPEN: return K_AMBER;
    case IDM_ARCOPEN: case IDM_ARCCLOSE: case IDM_ARCNEW: case IDM_SCRLOCK: case IDM_LOCK: return K_PURPLE;
    case IDM_COPY: case IDM_COPYAS: case IDM_MOVE: case IDM_SWAP: case IDM_TARGET_EQ: case IDM_SYNC: case IDM_COMPARE:
    case IDM_RENAME: return K_BLUE;
    case IDM_SEARCH: case IDM_VIEW: case IDM_QUICKVIEW: case IDM_EDIT: case IDM_COPYPATH: return K_TEAL;
    }
    return K_NONE;
}
static COLORREF item_color(const TbItem *it, COLORREF fg)
{
    if (!g_set.tbColor || g_th.hc) return fg;
    int k = K_NONE;
    switch (it->kind) {
    case L'C': k = cmd_kind(_wtoi(it->a)); break;
    case L'F': k = tb_is_program(it->a) ? K_RED : K_BLUE; break;
    case L'D': k = K_AMBER; break;
    case L'S': k = K_GREEN; break;
    case L'R': k = K_TEAL; break;
    }
    static const COLORREF LIGHT[] = {0, RGB(0x00, 0x67, 0xC0), RGB(0x10, 0x7C, 0x10), RGB(0xC4, 0x2B, 0x1C),
                                     RGB(0xB8, 0x6E, 0x00), RGB(0x88, 0x4C, 0xC0), RGB(0x00, 0x7C, 0x87)};
    static const COLORREF DARK[] = {0, RGB(0x4C, 0xC2, 0xFF), RGB(0x6C, 0xCB, 0x5F), RGB(0xFF, 0x8A, 0x80),
                                    RGB(0xFF, 0xC8, 0x3D), RGB(0xC5, 0xA3, 0xFF), RGB(0x4F, 0xD1, 0xD9)};
    if (k == K_NONE) return fg;
    return g_th.dark ? DARK[k] : LIGHT[k];
}

/* ---- model ↔ g_set ---- */
void tb_reload(void)
{
    g_n = 0;
    int bad = 0;
    for (int i = 0; i < TB_MAX; i++) {
        if (!g_set.tbItem[i][0]) continue;
        if (tb_parse(g_set.tbItem[i], &g_it[g_n])) { bad++; continue; }
        if (g_it[g_n].kind == L'C' && !tb_cmd_valid(_wtoi(g_it[g_n].a))) { bad++; continue; }
        g_n++;
    }
    if (bad) applogx(LC_SETTINGS, LOG_WARN, "Ikonlinjen: %d ugyldig(e) knap(per) i indstillingerne er sprunget over", bad);
    g_hover = g_press = g_ins = -1;
    if (g_tb) tb_relayout();
}

static void store(void)
{
    int k = 0;
    for (int i = 0; i < g_n && k < TB_MAX; i++)
        if (!tb_format(&g_it[i], g_set.tbItem[k], TB_LINE)) k++;
    for (; k < TB_MAX; k++) g_set.tbItem[k][0] = 0;
    g_set.tbInit = 1;
    if (g_tb) tb_relayout();
    if (g_hk && g_hk->changed) g_hk->changed();
}

int tb_defaults(wchar_t (*out)[TB_LINE], int max)
{
    int n = 0;
    for (size_t i = 0; i < sizeof DEFCMD / sizeof DEFCMD[0] && n < max; i++) {
        TbItem it;
        memset(&it, 0, sizeof it);
        it.kind = L'C';
        _snwprintf(it.a, TB_PATH, L"%d", DEFCMD[i]);
        if (!tb_format(&it, out[n], TB_LINE)) n++;
    }
    for (int i = n; i < max; i++) out[i][0] = 0;
    return n;
}

/* første gang linjen slås til: standardknapperne */
void tb_ensure_defaults(void)
{
    if (g_set.tbInit) return;
    tb_defaults(g_set.tbItem, TB_MAX);
    g_set.tbInit = 1;
    tb_reload();
}

int tb_make_cmd(int id, wchar_t *line, int cap)
{
    if (!tb_cmd_valid(id)) return -1;
    TbItem it;
    memset(&it, 0, sizeof it);
    it.kind = L'C';
    _snwprintf(it.a, TB_PATH, L"%d", id);
    return tb_format(&it, line, (size_t)cap);
}

int tb_editable(void) { return !g_set.tbLocked; }

static int insert_item(const TbItem *it, int pos, int quiet)
{
    if (g_set.tbLocked) {
        if (!quiet) msg_info(g_hk ? g_hk->hwnd : NULL, L"Ikonlinje", L"Knapperne på ikonlinjen er låst og kan ikke ændres.");
        return -1;
    }
    if (g_n >= TB_MAX) {
        if (!quiet) msg_info(g_hk ? g_hk->hwnd : NULL, L"Ikonlinje", L"Der er plads til 40 knapper på ikonlinjen. Slet en først.");
        return -1;
    }
    wchar_t chk[TB_LINE];
    TbItem tmp;
    if (tb_format(it, chk, TB_LINE) || tb_parse(chk, &tmp)) {
        if (!quiet) msg_info(g_hk ? g_hk->hwnd : NULL, L"Ikonlinje",
                             L"Den kan ikke lægges på ikonlinjen (stien er for lang eller indeholder tegn, der ikke er tilladt).");
        return -1;
    }
    for (int i = 0; i < g_n; i++)                                /* samme knap findes allerede */
        if (g_it[i].kind == tmp.kind && !_wcsicmp(g_it[i].a, tmp.a) && !wcscmp(g_it[i].b, tmp.b) && !wcscmp(g_it[i].c, tmp.c)) return 0;
    if (pos < 0 || pos > g_n) pos = g_n;
    memmove(&g_it[pos + 1], &g_it[pos], sizeof(TbItem) * (size_t)(g_n - pos));
    g_it[pos] = tmp;
    g_n++;
    return 1;
}

static int add_and_store(const TbItem *it, int pos)
{
    int r = insert_item(it, pos, 0);
    if (r > 0) store();
    return r;
}

int tb_add_cmd(int id, int pos)
{
    TbItem it;
    memset(&it, 0, sizeof it);
    it.kind = L'C';
    if (!tb_cmd_valid(id)) return -1;
    _snwprintf(it.a, TB_PATH, L"%d", id);
    return add_and_store(&it, pos);
}

int tb_add_site(const wchar_t *site, int pos)
{
    TbItem it;
    memset(&it, 0, sizeof it);
    it.kind = L'S';
    wcpy(it.a, site, TB_PATH);
    return add_and_store(&it, pos);
}

/* lokale filer og mapper (fx fra Stifinder); returnerer antal tilføjede */
int tb_add_local(const wchar_t *const *paths, int n, int pos)
{
    int added = 0, bad = 0, full = 0;
    for (int i = 0; i < n; i++) {
        TbItem it;
        memset(&it, 0, sizeof it);
        wchar_t fp[TB_PATH];
        DWORD l = GetFullPathNameW(paths[i], TB_PATH, fp, NULL);
        if (!l || l >= TB_PATH) { bad++; continue; }
        DWORD a = GetFileAttributesW(fp);                         /* kun ved slip – aldrig ved start */
        if (a == INVALID_FILE_ATTRIBUTES) { bad++; continue; }
        it.kind = (a & FILE_ATTRIBUTE_DIRECTORY) ? L'D' : L'F';
        wcpy(it.a, fp, TB_PATH);
        size_t fl = wcslen(it.a);
        if (it.kind == L'D' && fl > 3 && it.a[fl - 1] == L'\\') it.a[fl - 1] = 0;
        if (g_n >= TB_MAX) { full++; continue; }
        int r = insert_item(&it, pos < 0 ? -1 : pos + added, 1);
        if (r > 0) added++;
        else if (r < 0) { if (g_set.tbLocked) break; bad++; }
    }
    if (added) store();
    if (g_set.tbLocked) msg_info(g_hk ? g_hk->hwnd : NULL, L"Ikonlinje", L"Knapperne på ikonlinjen er låst og kan ikke ændres.");
    else if (full) msg_info(g_hk ? g_hk->hwnd : NULL, L"Ikonlinje", L"Der er plads til 40 knapper på ikonlinjen. Slet en først.");
    else if (bad) msg_info(g_hk ? g_hk->hwnd : NULL, L"Ikonlinje",
                           L"Nogle af elementerne kan ikke lægges på ikonlinjen (findes ikke, for lang sti eller ikke tilladte tegn).");
    return added;
}

/* sted på en server: kun forbindelser fra Site Manager (navnet gemmes – aldrig vært, bruger eller kode) */
int tb_add_remote(const wchar_t *site, const wchar_t *dir, const wchar_t *file, int pos)
{
    TbItem it;
    memset(&it, 0, sizeof it);
    it.kind = L'R';
    wcpy(it.a, site, TB_PATH);
    wcpy(it.b, dir, TB_PATH);
    if (file) wcpy(it.c, file, TB_FNAME);
    return add_and_store(&it, pos);
}

/* ---- tegning ---- */
static COLORREF mix(COLORREF a, COLORREF b, int pct)
{
    return RGB((GetRValue(a) * (100 - pct) + GetRValue(b) * pct) / 100, (GetGValue(a) * (100 - pct) + GetGValue(b) * pct) / 100,
               (GetBValue(a) * (100 - pct) + GetBValue(b) * pct) / 100);
}

static int icon_px(void)
{
    static const int px[3] = {16, 24, 32};
    int s = g_set.tbSize < 0 || g_set.tbSize > 2 ? 1 : g_set.tbSize;
    return PXS(px[s]);
}

static void fonts(void)
{
    if (g_tb) g_dpi = (int)GetDpiForWindow(g_tb);
    if (!g_dpi) g_dpi = 96;
    int px = icon_px();
    if (g_glyph && g_glyphPx == px) return;
    if (g_glyph) DeleteObject(g_glyph);
    if (g_txt) DeleteObject(g_txt);
    g_glyphPx = px;
    g_glyphOk = 0;
    static const wchar_t *const faces[] = {L"Segoe Fluent Icons", L"Segoe MDL2 Assets"};
    for (int i = 0; i < 2 && !g_glyphOk; i++) {
        g_glyph = CreateFontW(-px, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH, faces[i]);
        HDC dc = GetDC(NULL);
        HGDIOBJ o = SelectObject(dc, g_glyph);
        wchar_t got[LF_FACESIZE] = L"";
        GetTextFaceW(dc, LF_FACESIZE, got);
        SelectObject(dc, o);
        ReleaseDC(NULL, dc);
        if (!_wcsicmp(got, faces[i])) g_glyphOk = 1;
        else { DeleteObject(g_glyph); g_glyph = NULL; }
    }
    NONCLIENTMETRICSW nm = {sizeof nm};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof nm, &nm, 0, (UINT)g_dpi);
    g_txt = CreateFontIndirectW(&nm.lfMessageFont);
}

static int text_h(void)
{
    if (!g_set.tbText) return 0;
    HDC dc = GetDC(g_tb);
    HGDIOBJ o = SelectObject(dc, g_txt);
    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, o);
    ReleaseDC(g_tb, dc);
    return tm.tmHeight;
}

int tb_height(void)
{
    if (!g_tb || !g_set.toolbar) return 0;
    fonts();
    int pad = PXS(5);
    return icon_px() + 2 * pad + (g_set.tbText ? text_h() + PXS(1) : 0) + PXS(4);
}

static void tips_rebuild(void)
{
    if (!g_tip) return;
    int cnt = (int)SendMessageW(g_tip, TTM_GETTOOLCOUNT, 0, 0);
    for (int i = cnt - 1; i >= 0; i--) {
        TOOLINFOW ti = {sizeof ti};
        if (SendMessageW(g_tip, TTM_ENUMTOOLSW, (WPARAM)i, (LPARAM)&ti)) SendMessageW(g_tip, TTM_DELTOOLW, 0, (LPARAM)&ti);
    }
    for (int i = 0; i <= g_nfit && i <= g_n; i++) {
        TOOLINFOW ti = {sizeof ti};
        ti.uFlags = TTF_SUBCLASS;
        ti.hwnd = g_tb;
        ti.lpszText = LPSTR_TEXTCALLBACKW;
        if (i < g_nfit) { ti.uId = (UINT_PTR)(i + 1); ti.rect = g_rc[i]; }
        else if (g_nfit < g_n) { ti.uId = 1000; ti.rect = g_chev; }
        else break;
        SendMessageW(g_tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    }
}

void tb_relayout(void)
{
    if (!g_tb) return;
    fonts();
    RECT r;
    GetClientRect(g_tb, &r);
    int pad = PXS(5), gap = PXS(2), ip = icon_px(), th = g_set.tbText ? text_h() + PXS(1) : 0;
    int bh = ip + 2 * pad + th, y = PXS(2), x = PXS(4), chw = PXS(22);
    HDC dc = GetDC(g_tb);
    HGDIOBJ o = SelectObject(dc, g_txt);
    g_nfit = g_n;
    for (int i = 0; i < g_n; i++) {
        int w = ip + 2 * pad;
        if (g_set.tbText) {
            wchar_t lb[TB_LABEL];
            item_label(&g_it[i], lb, TB_LABEL);
            SIZE sz;
            GetTextExtentPoint32W(dc, lb, (int)wcslen(lb), &sz);
            int tw = sz.cx + 2 * PXS(6), mx = PXS(110);
            if (tw > mx) tw = mx;
            if (tw > w) w = tw;
        }
        int limit = r.right - PXS(4) - (i < g_n - 1 ? chw + gap : 0);
        if (x + w > limit) { g_nfit = i; break; }
        SetRect(&g_rc[i], x, y, x + w, y + bh);
        x += w + gap;
    }
    SelectObject(dc, o);
    ReleaseDC(g_tb, dc);
    if (g_nfit < g_n) SetRect(&g_chev, r.right - PXS(4) - chw, y, r.right - PXS(4), y + bh);
    else SetRectEmpty(&g_chev);
    tips_rebuild();
    InvalidateRect(g_tb, NULL, FALSE);
}

static int cmd_enabled(int id)
{
    HMENU mb = g_hk && g_hk->hwnd ? GetMenu(g_hk->hwnd) : NULL;
    if (!mb) return 0;
    UINT st = GetMenuState(mb, (UINT)id, MF_BYCOMMAND);
    return st != (UINT)-1 && !(st & (MF_GRAYED | MF_DISABLED));
}

static void paint(HDC dc, const RECT *cr)
{
    HBRUSH bg = CreateSolidBrush(g_th.bg);
    FillRect(dc, cr, bg);
    DeleteObject(bg);
    HPEN pen = CreatePen(PS_SOLID, 1, g_th.line), op = SelectObject(dc, pen);
    MoveToEx(dc, 0, cr->bottom - 1, NULL);
    LineTo(dc, cr->right, cr->bottom - 1);
    SelectObject(dc, op);
    DeleteObject(pen);
    SetBkMode(dc, TRANSPARENT);
    int ip = icon_px(), pad = PXS(5);
    if (!g_n) {
        HGDIOBJ o = SelectObject(dc, g_txt);
        SetTextColor(dc, mix(g_th.fg, g_th.bg, 45));
        RECT t = *cr;
        t.left += PXS(10);
        DrawTextW(dc, TR(g_set.tbLocked ? L"Ikonlinjen er tom." : L"Træk filer, mapper, forbindelser fra Site Manager og menupunkter hertil."),
                  -1, &t, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, o);
    }
    for (int i = 0; i < g_nfit; i++) {
        RECT b = g_rc[i];
        int en = g_it[i].kind != L'C' || cmd_enabled(_wtoi(g_it[i].a));
        if (en && (i == g_hover || i == g_press) && !g_dragging) {
            HBRUSH hb = CreateSolidBrush(mix(g_th.bg, g_th.selBg, i == g_press ? 45 : 22));
            HPEN np = CreatePen(PS_SOLID, 1, mix(g_th.bg, g_th.selBg, 60));
            HGDIOBJ ob = SelectObject(dc, hb), oq = SelectObject(dc, np);
            RoundRect(dc, b.left, b.top, b.right, b.bottom, PXS(6), PXS(6));
            SelectObject(dc, ob);
            SelectObject(dc, oq);
            DeleteObject(hb);
            DeleteObject(np);
        }
        COLORREF fc = en ? g_th.fg : mix(g_th.fg, g_th.bg, 55);
        SetTextColor(dc, fc);
        RECT gr = {b.left, b.top + pad, b.right, b.top + pad + ip};
        wchar_t lb[TB_LABEL];
        item_label(&g_it[i], lb, TB_LABEL);
        if (g_glyphOk) {
            wchar_t g[2] = {item_glyph(&g_it[i]), 0};
            HGDIOBJ o = SelectObject(dc, g_glyph);
            SetTextColor(dc, en ? item_color(&g_it[i], fc) : fc);
            DrawTextW(dc, g, 1, &gr, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX | DT_NOCLIP);
            SelectObject(dc, o);
            SetTextColor(dc, fc);
        } else {                                                  /* ingen symbolskrift: forbogstav */
            wchar_t g[2] = {lb[0] ? (wchar_t)towupper(lb[0]) : L'?', 0};
            HGDIOBJ o = SelectObject(dc, g_txt);
            DrawTextW(dc, g, 1, &gr, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
            SelectObject(dc, o);
        }
        if (g_it[i].kind == L'F' && tb_is_program(g_it[i].a)) {   /* lille skjold: kræver bekræftelse */
            HBRUSH sb = CreateSolidBrush(RGB(0xD1, 0x34, 0x38));
            RECT d = {gr.left + (gr.right - gr.left + ip) / 2 - PXS(6), gr.bottom - PXS(6), 0, 0};
            d.right = d.left + PXS(6);
            d.bottom = d.top + PXS(6);
            FillRect(dc, &d, sb);
            DeleteObject(sb);
        }
        if (g_set.tbText) {
            RECT tr = {b.left + PXS(3), b.top + pad + ip + PXS(1), b.right - PXS(3), b.bottom};
            HGDIOBJ o = SelectObject(dc, g_txt);
            DrawTextW(dc, lb, -1, &tr, DT_SINGLELINE | DT_CENTER | DT_TOP | DT_END_ELLIPSIS | DT_NOPREFIX);
            SelectObject(dc, o);
        }
    }
    if (!IsRectEmpty(&g_chev)) {
        SetTextColor(dc, g_th.fg);
        HGDIOBJ o = SelectObject(dc, g_txt);
        DrawTextW(dc, L"\x00BB", 1, &g_chev, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
        SelectObject(dc, o);
    }
    if (g_ins >= 0) {                                             /* her lægges knappen */
        int x = g_ins < g_nfit ? g_rc[g_ins].left - PXS(2) : g_nfit ? g_rc[g_nfit - 1].right + PXS(1) : PXS(4);
        RECT m = {x, PXS(2), x + PXS(2), cr->bottom - PXS(3)};
        HBRUSH mb = CreateSolidBrush(g_th.selBg);
        FillRect(dc, &m, mb);
        DeleteObject(mb);
    }
}

static int hit(POINT pt)
{
    for (int i = 0; i < g_nfit; i++) if (PtInRect(&g_rc[i], pt)) return i;
    if (!IsRectEmpty(&g_chev) && PtInRect(&g_chev, pt)) return 1000;
    return -1;
}

/* hvor en knap ville blive lagt ved punktet (klientkoordinater) */
static int ins_at(POINT pt)
{
    for (int i = 0; i < g_nfit; i++) if (pt.x < (g_rc[i].left + g_rc[i].right) / 2) return i;
    return g_nfit < g_n ? g_nfit : g_n;
}

int tb_hit_screen(POINT screen)
{
    if (!g_tb || !IsWindowVisible(g_tb)) return 0;
    RECT r;
    GetWindowRect(g_tb, &r);
    return PtInRect(&r, screen);
}

/* træk ind over linjen (OLE eller eget træk): vis hvor; NULL = træk forladt */
void tb_hover(const POINT *screen)
{
    if (!g_tb) return;
    int ni = -1;
    if (screen && tb_hit_screen(*screen) && !g_set.tbLocked) {
        POINT p = *screen;
        ScreenToClient(g_tb, &p);
        ni = ins_at(p);
    }
    if (ni != g_ins) { g_ins = ni; InvalidateRect(g_tb, NULL, FALSE); }
}

int tb_drop_index(POINT screen)
{
    if (!g_tb) return -1;
    POINT p = screen;
    ScreenToClient(g_tb, &p);
    return ins_at(p);
}

/* ---- handlinger ---- */
static void open_file(const TbItem *it)
{
    HWND ow = g_hk ? g_hk->hwnd : NULL;
    wchar_t full[TB_PATH];
    DWORD l = GetFullPathNameW(it->a, TB_PATH, full, NULL);
    if (!l || l >= TB_PATH || !tb_local_ok(full)) { msg_info(ow, L"Ikonlinje", L"Stien er ikke gyldig."); return; }
    DWORD a = GetFileAttributesW(full);
    if (a == INVALID_FILE_ATTRIBUTES) {
        wchar_t t[700];
        _snwprintf(t, 700, TR(L"Filen findes ikke længere:\n%s"), full);
        t[699] = 0;
        msg_info(ow, L"Ikonlinje", t);
        return;
    }
    if (a & FILE_ATTRIBUTE_DIRECTORY) { if (g_hk && g_hk->local_dir) g_hk->local_dir(full, NULL); return; }
    if (tb_is_program(full)) {
        if (g_set.tbBlockPrograms) {
            msg_info(ow, L"Programfil blokeret", policy_locked(L"ToolbarBlockPrograms")
                     ? L"Din organisation tillader ikke, at programfiler startes fra ikonlinjen."
                     : L"Programfiler startes ikke fra ikonlinjen (Indstillinger → Ikonlinje).");
            applogx(LC_SECURITY, LOG_WARN, "Ikonlinjen: start af programfil blokeret: %ls", full);
            return;
        }
        wchar_t t[1000];
        _snwprintf(t, 1000, TR(L"Du er ved at starte en programfil, som kan køre kode på din pc:\n\n%s\n\n"
                               L"Start kun programmer, du stoler på. Start den?"), full);
        t[999] = 0;
        if (!confirm_no(ow, L"Start programfil?", t)) return;
        applogx(LC_SECURITY, LOG_WARN, "Ikonlinjen: programfil startet efter bekræftelse: %ls", full);
    }
    wchar_t dir[TB_PATH];
    wcpy(dir, full, TB_PATH);
    wchar_t *bs = wcsrchr(dir, L'\\');
    if (bs && bs > dir + 2) *bs = 0;
    else if (bs) bs[1] = 0;
    /* netop dette element (ikke en anden fil, Windows ellers kunne finde, fx "navn" → "navn.exe") */
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(full);
    if (!pidl) { msg_info(ow, L"Ikonlinje", L"Stien er ikke gyldig."); return; }
    SHELLEXECUTEINFOW se;
    memset(&se, 0, sizeof se);
    se.cbSize = sizeof se;
    se.fMask = SEE_MASK_NOASYNC | SEE_MASK_IDLIST;           /* Windows viser selv "Åbn med", hvis intet program passer */
    se.hwnd = ow;
    se.lpIDList = pidl;
    se.lpDirectory = dir;                                         /* aldrig OneSFTP's egen mappe */
    se.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&se)) applogx(LC_PROGRAM, LOG_WARN, "Ikonlinjen: %ls kunne ikke åbnes (fejl %lu)", full, GetLastError());
    ILFree(pidl);
}

static void activate(int i)
{
    if (i < 0 || i >= g_n) return;
    TbItem it = g_it[i];                                          /* kopi: listen kan ændre sig undervejs */
    switch (it.kind) {
    case L'C': {
        int id = _wtoi(it.a);
        if (!tb_cmd_valid(id)) return;
        if (!cmd_enabled(id)) { MessageBeep(MB_ICONWARNING); return; }
        if (g_hk && g_hk->command) g_hk->command(id);
        break;
    }
    case L'F': open_file(&it); break;
    case L'D': {
        if (!tb_local_ok(it.a)) return;
        if (g_hk && g_hk->local_dir) g_hk->local_dir(it.a, NULL);
        break;
    }
    case L'S': if (g_hk && g_hk->site) g_hk->site(it.a, NULL, NULL); break;
    case L'R': if (g_hk && g_hk->site) g_hk->site(it.a, it.b, it.c[0] ? it.c : NULL); break;
    }
}

static void move_item(int from, int to)                          /* to = indsættelsesplads før flytning */
{
    if (from < 0 || from >= g_n || to < 0 || to > g_n || to == from || to == from + 1) return;
    TbItem t = g_it[from];
    memmove(&g_it[from], &g_it[from + 1], sizeof(TbItem) * (size_t)(g_n - from - 1));
    if (to > from) to--;
    memmove(&g_it[to + 1], &g_it[to], sizeof(TbItem) * (size_t)(g_n - 1 - to));
    g_it[to] = t;
    store();
}

static void rename_item(int i)
{
    wchar_t cur[TB_LABEL], buf[TB_LABEL];
    item_label(&g_it[i], cur, TB_LABEL);
    wcpy(buf, g_it[i].label[0] ? g_it[i].label : cur, TB_LABEL);
    if (!dlg_input(g_hk ? g_hk->hwnd : NULL, L"Omdøb knap", L"Knappens navn (tomt = standardnavnet):", buf, TB_LABEL, 0)) return;
    size_t l = wcslen(buf);
    while (l && buf[l - 1] == L' ') buf[--l] = 0;
    if (!tb_clean(buf)) { msg_info(g_hk ? g_hk->hwnd : NULL, L"Ikonlinje", L"Navnet indeholder tegn, der ikke er tilladt."); return; }
    wcpy(g_it[i].label, buf, TB_LABEL);
    store();
}

static void delete_item(int i)
{
    if (i < 0 || i >= g_n) return;
    memmove(&g_it[i], &g_it[i + 1], sizeof(TbItem) * (size_t)(g_n - i - 1));
    g_n--;
    store();
}

static void context_menu(int i, POINT scr)
{
    HMENU m = CreatePopupMenu();
    UINT ed = (!g_set.tbLocked && i >= 0) ? MF_STRING : MF_STRING | MF_GRAYED;
    AppendMenuW(m, ed, 1, L"&Omdøb...");
    AppendMenuW(m, (ed == MF_STRING && i > 0) ? MF_STRING : MF_STRING | MF_GRAYED, 2, L"Flyt til &venstre");
    AppendMenuW(m, (ed == MF_STRING && i < g_n - 1) ? MF_STRING : MF_STRING | MF_GRAYED, 3, L"Flyt til &højre");
    AppendMenuW(m, ed, 4, L"&Slet");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, 5, L"&Indstillinger for ikonlinjen...");
    AppendMenuW(m, policy_locked(L"Toolbar") ? MF_STRING | MF_GRAYED : MF_STRING, 6, L"S&kjul ikonlinjen");
    int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, scr.x, scr.y, 0, g_tb, NULL);
    DestroyMenu(m);
    switch (c) {
    case 1: rename_item(i); break;
    case 2: move_item(i, i - 1); break;
    case 3: move_item(i, i + 2); break;
    case 4: delete_item(i); break;
    case 5: if (g_hk && g_hk->command) g_hk->command(IDM_TBSETTINGS); break;
    case 6: if (g_hk && g_hk->command) g_hk->command(IDM_TOOLBAR); break;
    }
}

static void chevron_menu(void)
{
    HMENU m = CreatePopupMenu();
    for (int i = g_nfit; i < g_n; i++) {
        wchar_t lb[TB_LABEL + 4];
        item_label(&g_it[i], lb, TB_LABEL);
        for (wchar_t *q = lb; *q; q++) if (*q == L'&') *q = L'+';
        int en = g_it[i].kind != L'C' || cmd_enabled(_wtoi(g_it[i].a));
        AppendMenuW(m, en ? MF_STRING : MF_STRING | MF_GRAYED, (UINT_PTR)(i + 1), lb);
    }
    POINT p = {g_chev.left, g_chev.bottom};
    ClientToScreen(g_tb, &p);
    int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, p.x, p.y, 0, g_tb, NULL);
    DestroyMenu(m);
    if (c > 0) activate(c - 1);
}

static LRESULT CALLBACK tb_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;                  /* fokus bliver i panelet */
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r;
        GetClientRect(h, &r);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bm = CreateCompatibleBitmap(dc, r.right ? r.right : 1, r.bottom ? r.bottom : 1);
        HGDIOBJ ob = SelectObject(mem, bm);
        paint(mem, &r);
        BitBlt(dc, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, ob);
        DeleteObject(bm);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_SIZE: tb_relayout(); return 0;
    case WM_DPICHANGED_AFTERPARENT: g_glyphPx = 0; tb_relayout(); return 0;
    case WM_MOUSEMOVE: {
        POINT p = {(short)LOWORD(l), (short)HIWORD(l)};
        if (g_press >= 0 && g_press < g_n && !g_dragging && !g_set.tbLocked &&
            (abs(p.x - g_downPt.x) > GetSystemMetrics(SM_CXDRAG) || abs(p.y - g_downPt.y) > GetSystemMetrics(SM_CYDRAG))) {
            g_dragging = 1;
            g_dragFrom = g_press;
        }
        if (g_dragging) {
            int ni = ins_at(p);
            RECT r;
            GetClientRect(h, &r);
            if (!PtInRect(&r, p)) ni = -1;
            if (ni != g_ins) { g_ins = ni; InvalidateRect(h, NULL, FALSE); }
            SetCursor(LoadCursorW(NULL, ni >= 0 ? IDC_SIZEWE : IDC_NO));
            return 0;
        }
        int hv = hit(p);
        if (hv != g_hover) {
            g_hover = hv;
            InvalidateRect(h, NULL, FALSE);
            TRACKMOUSEEVENT te = {sizeof te, TME_LEAVE, h, 0};
            TrackMouseEvent(&te);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g_hover != -1) { g_hover = -1; InvalidateRect(h, NULL, FALSE); }
        return 0;
    case WM_LBUTTONDOWN: {
        POINT p = {(short)LOWORD(l), (short)HIWORD(l)};
        int i = hit(p);
        if (i == 1000) { chevron_menu(); return 0; }
        g_press = i;
        g_downPt = p;
        g_dragging = 0;
        if (i >= 0) SetCapture(h);
        InvalidateRect(h, NULL, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        POINT p = {(short)LOWORD(l), (short)HIWORD(l)};
        int pressed = g_press, drag = g_dragging, to = g_ins;
        g_press = -1;
        g_dragging = 0;
        g_ins = -1;
        if (GetCapture() == h) ReleaseCapture();
        InvalidateRect(h, NULL, FALSE);
        if (drag) { if (to >= 0) move_item(g_dragFrom, to); g_dragFrom = -1; return 0; }
        if (pressed >= 0 && hit(p) == pressed) activate(pressed);
        return 0;
    }
    case WM_CAPTURECHANGED:
        if ((HWND)l != h && (g_press >= 0 || g_dragging)) {
            g_press = -1;
            g_dragging = 0;
            g_ins = -1;
            InvalidateRect(h, NULL, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if (w == VK_ESCAPE && GetCapture() == h) ReleaseCapture();
        return 0;
    case WM_RBUTTONUP: {
        POINT p = {(short)LOWORD(l), (short)HIWORD(l)}, s = p;
        ClientToScreen(h, &s);
        int i = hit(p);
        context_menu(i == 1000 ? -1 : i, s);
        return 0;
    }
    case WM_NOTIFY: {
        NMHDR *nh = (NMHDR *)l;
        if (nh->hwndFrom == g_tip && nh->code == TTN_GETDISPINFOW) {
            NMTTDISPINFOW *di = (NMTTDISPINFOW *)l;
            int i = (int)nh->idFrom - 1;
            g_tipText[0] = 0;
            if (nh->idFrom == 1000) wcpy(g_tipText, TR(L"Flere knapper"), 1400);
            else if (i >= 0 && i < g_n) {
                wchar_t lb[TB_LABEL], d[1200];
                item_label(&g_it[i], lb, TB_LABEL);
                item_desc(&g_it[i], d, 1200);
                _snwprintf(g_tipText, 1400, L"%s\n%s", lb, d);
                g_tipText[1399] = 0;
            }
            di->lpszText = g_tipText;
            return 0;
        }
        break;
    }
    case WM_DESTROY:
        if (g_glyph) DeleteObject(g_glyph);
        if (g_txt) DeleteObject(g_txt);
        g_glyph = g_txt = NULL;
        g_glyphPx = 0;
        if (g_tip) DestroyWindow(g_tip);
        g_tip = NULL;
        g_tb = NULL;
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

HWND tb_create(HWND parent, const TbHooks *hooks)
{
    g_hk = hooks;
    WNDCLASSW wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = tb_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = L"OneSFTPIconBar";
    RegisterClassW(&wc);
    g_tb = CreateWindowExW(0, L"OneSFTPIconBar", L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 10, 10, parent,
                           (HMENU)(INT_PTR)IDC_TOOLBAR, GetModuleHandleW(NULL), NULL);
    if (!g_tb) return NULL;
    g_tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0, g_tb, NULL,
                            GetModuleHandleW(NULL), NULL);
    if (g_tip) SendMessageW(g_tip, TTM_SETMAXTIPWIDTH, 0, 600);
    if (g_set.toolbar) tb_ensure_defaults();
    tb_reload();
    return g_tb;
}

HWND tb_hwnd(void) { return g_tb; }

/* temaet/ikonstørrelsen er skiftet */
void tb_restyle(void)
{
    g_glyphPx = 0;
    if (g_tb) tb_relayout();
}

/* ---- eget træk (fra Site Manager og menuen): følg musen, til knappen slippes ----
   Returnerer indsættelsespladsen, hvis der blev sluppet over ikonlinjen, ellers -1. */
int tb_track_drag(HWND capture)
{
    if (!g_tb || !IsWindowVisible(g_tb) || g_set.tbLocked) return -1;
    int btn = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    if (GetAsyncKeyState(btn) >= 0) {                             /* allerede sluppet */
        POINT p;
        GetCursorPos(&p);
        return tb_hit_screen(p) ? tb_drop_index(p) : -1;
    }
    SetCapture(capture);
    int res = -1, done = 0;
    MSG msg;
    BOOL gm = TRUE;
    while (!done && GetCapture() == capture && (gm = GetMessageW(&msg, NULL, 0, 0)) > 0) {
        switch (msg.message) {
        case WM_MOUSEMOVE: {
            POINT p;
            GetCursorPos(&p);
            int over = tb_hit_screen(p);
            tb_hover(&p);
            SetCursor(LoadCursorW(NULL, over ? IDC_HAND : IDC_NO));
            break;
        }
        case WM_LBUTTONUP:
        case WM_RBUTTONUP: {
            POINT p;
            GetCursorPos(&p);
            if (tb_hit_screen(p)) res = tb_drop_index(p);
            done = 1;
            break;
        }
        case WM_KEYDOWN:
            if (msg.wParam == VK_ESCAPE) done = 1;
            break;
        default:
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (gm == 0) PostQuitMessage((int)msg.wParam);                /* WM_QUIT må ikke gå tabt */
    if (GetCapture() == capture) ReleaseCapture();
    tb_hover(NULL);
    SetCursor(LoadCursorW(NULL, IDC_ARROW));
    return res;
}

/* menuerne kan trækkes fra (WM_MENUDRAG), når ikonlinjen vises og ikke er låst */
void tb_menu_style(HMENU bar)
{
    if (!bar) return;
    MENUINFO mi = {sizeof mi};
    mi.fMask = MIM_STYLE | MIM_APPLYTOSUBMENUS;
    GetMenuInfo(bar, &mi);
    mi.fMask = MIM_STYLE | MIM_APPLYTOSUBMENUS;
    if (g_set.toolbar && !g_set.tbLocked) mi.dwStyle |= MNS_DRAGDROP;
    else mi.dwStyle &= ~(DWORD)MNS_DRAGDROP;
    SetMenuInfo(bar, &mi);
}

/* tilføj-kommando-menu (Indstillinger): en kopi af programmets menu */
static HMENU clone_menu(HMENU src)
{
    HMENU m = CreatePopupMenu();
    int n = GetMenuItemCount(src);
    for (int i = 0; i < n; i++) {
        wchar_t t[200] = L"";
        MENUITEMINFOW mi = {sizeof mi};
        mi.fMask = MIIM_FTYPE | MIIM_ID | MIIM_SUBMENU | MIIM_STRING;
        mi.dwTypeData = t;
        mi.cch = 200;
        if (!GetMenuItemInfoW(src, (UINT)i, TRUE, &mi)) continue;
        if (mi.fType & MFT_SEPARATOR) { AppendMenuW(m, MF_SEPARATOR, 0, NULL); continue; }
        if (mi.hSubMenu) {
            HMENU sub = clone_menu(mi.hSubMenu);
            if (GetMenuItemCount(sub) > 0) AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, t);
            else DestroyMenu(sub);
        } else if (tb_cmd_valid((int)mi.wID)) AppendMenuW(m, MF_STRING, mi.wID, t);
    }
    return m;
}

int tb_pick_command(HWND owner, POINT scr)
{
    HMENU src = LoadMenuW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDR_MENU));
    if (!src) return 0;
    lang_menu(src);
    HMENU m = clone_menu(src);
    DestroyMenu(src);
    int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, scr.x, scr.y, 0, owner, NULL);
    DestroyMenu(m);
    return c > 0 && tb_cmd_valid(c) ? c : 0;
}

/* ================= Selvtest (/toolbartest) ================= */
int tb_selftest(void (*check)(int ok, const char *what))
{
    TbItem it;
    wchar_t line[TB_LINE];
    int all = 1;
#define T(c, w) do { int _ok = (c); check(_ok, w); all &= _ok; } while (0)
    T(!tb_parse(L"C\t\t1003", &it) && it.kind == L'C', "kommando-knap læses");
    T(tb_parse(L"C\t\t0", &it) && tb_parse(L"C\t\t99999", &it) && tb_parse(L"C\t\t12a", &it), "ugyldige kommando-id'er afvises");
    T(!tb_parse(L"F\tNoter\tC:\\Data\\noter.txt", &it) && !wcscmp(it.label, L"Noter"), "lokal fil læses");
    T(!tb_parse(L"D\t\t\\\\server\\deling\\mappe", &it), "netværksmappe (UNC) læses – uden at røre netværket");
    T(tb_parse(L"F\t\tnoter.txt", &it), "relativ sti afvises");
    T(tb_parse(L"F\t\t\\\\?\\C:\\x.exe", &it) && tb_parse(L"F\t\t\\\\.\\pipe\\x", &it), "\\\\?\\- og enhedsstier afvises");
    T(tb_parse(L"F\t\tC:\\Data\\fil.txt:skjult.exe", &it), "alternative datastrømme afvises");
    T(tb_parse(L"F\t\tC:\\Data\\..\\Windows\\x.exe", &it), "\"..\" i stien afvises");
    T(tb_parse(L"F\t\tC:\\Data\\ondt.exe.", &it) && tb_parse(L"F\t\tC:\\Data\\ondt.exe ", &it), "punktum/mellemrum til sidst afvises");
    T(tb_parse(L"F\tfaktura\x202Etxt.exe\tC:\\a.txt", &it) && tb_parse(L"F\t\tC:\\a\x202Etxt.exe", &it), "retningstegn (RLO) afvises");
    T(tb_parse(L"S\t\tKunde\r\nPass=x", &it) && tb_parse(L"S\t\t[Settings]", &it), "linjeskift og [] i forbindelsens navn afvises");
    T(!tb_parse(L"R\t\tKunde\t/var/www\tindex.php", &it) && !wcscmp(it.c, L"index.php"), "sted på en server læses");
    T(tb_parse(L"R\t\tKunde\t/var\t../etc", &it) && tb_parse(L"R\t\tKunde\t/var\ta/b", &it), "filnavn på en server må ikke være en sti");
    T(tb_parse(L"S\t\tKunde\tekstra", &it) && tb_parse(L"C\t\t1003\t\t\t\t", &it), "for mange felter afvises");
    memset(&it, 0, sizeof it);
    it.kind = L'R';
    wcpy(it.a, L"Kunde", TB_PATH);
    wcpy(it.b, L"/home", TB_PATH);
    TbItem back;
    T(!tb_format(&it, line, TB_LINE) && !tb_parse(line, &back) && !wcscmp(back.b, L"/home"), "skriv → læs giver det samme");
    T(!wcsstr(line, L"Pass") && !wcsstr(line, L"@"), "en forbindelse gemmes kun med navnet");
    T(tb_is_program(L"C:\\x\\setup.exe") && tb_is_program(L"C:\\x\\a.PS1") && tb_is_program(L"C:\\x\\genvej.lnk") &&
      tb_is_program(L"C:\\x\\a.vbs") && tb_is_program(L"C:\\x\\a.msi") && tb_is_program(L"C:\\x\\a.bat") &&
      tb_is_program(L"C:\\x\\a.cmd") && tb_is_program(L"C:\\x\\a.js") && tb_is_program(L"C:\\x\\a.py"),
      "programfiler kendes (exe, ps1, lnk, vbs, msi, bat, cmd, js, py)");
    T(tb_is_program(L"C:\\x\\ondt.exe. . "), "endelse med punktum/mellemrum til sidst kendes stadig");
    T(!tb_is_program(L"C:\\x\\rapport.pdf") && !tb_is_program(L"C:\\x\\noter.txt") && !tb_is_program(L"C:\\x\\README"),
      "almindelige filer er ikke programmer");
    wchar_t def[TB_MAX][TB_LINE];
    int nd = tb_defaults(def, TB_MAX);
    int okd = nd == 7;
    for (int i = 0; i < nd; i++) okd &= !tb_parse(def[i], &it) && it.kind == L'C' && tb_cmd_valid(_wtoi(it.a));
    T(okd, "standardlinjen har 7 gyldige kommandoer");
    T(!tb_cmd_valid(IDM_FAV_BASE) && !tb_cmd_valid(IDM_DRIVE_BASE) && tb_cmd_valid(IDM_REFRESH), "kun faste menupunkter kan blive knapper");
#undef T
    return all;
}

int tb_line_ok(const wchar_t *line)
{
    TbItem it;
    if (tb_parse(line, &it)) return 0;
    return it.kind != L'C' || tb_cmd_valid(_wtoi(it.a));
}

int tb_line_is_program(const wchar_t *line)
{
    TbItem it;
    return !tb_parse(line, &it) && it.kind == L'F' && tb_is_program(it.a);
}
