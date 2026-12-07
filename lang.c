/*
 * OneSFTP - lang.c : sprog (dansk, tysk, engelsk)
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Oversættelsesfilerne (sprog\de.txt, sprog\en.txt) er bygget ind i exe-filen. Format pr. linje:
 *     "dansk tekst" = "oversat tekst"
 *    ~"dansk tekst" = "oversat tekst"    (~ = brudstykke, der også oversættes inde i andre tekster)
 * med \n \r \t \" \\ som i C. Tomme linjer og linjer med # ignoreres.
 *
 * Tekster med %-felter (fx "Kopierer %d filer") bruges også til at genkende færdige tekster
 * ("Kopierer 3 filer" -> "Copying 3 files"). En oversættelse skal have præcis de samme %-felter
 * i samme rækkefølge – ellers afvises den, så en fejl i en oversættelse aldrig kan få printf til
 * at læse forkerte argumenter.
 */
#define LANG_IMPL
#define LOG_CAT LC_PROGRAM
#include "ui.h"

typedef struct Spec { wchar_t conv; int lng; } Spec;   /* lng: 0, 1 = l/h-varianter, 2 = ll/I64, 3 = z */
typedef struct Ent {
    wchar_t *k, *v;
    int frag, words;
    int nspec;                 /* -1 = ikke en formattekst */
    wchar_t **klit;            /* nspec+1 bogstavelige stykker af nøglen (%% er gjort til %) */
    size_t *klen;
    wchar_t **vlit;            /* ... og af oversættelsen */
    Spec *spec;
    size_t litsum;             /* samlet længde af de bogstavelige stykker (længst = mest præcis) */
} Ent;
typedef struct Table {
    Ent *e;
    int n, cap, rejected;
    int *hash;
    int hcap;
    int *fmt;                  /* indeks på formattekster, længste først */
    int nfmt;
    int *frg;                  /* brudstykker, længste først (til "Kan ikke slette 'x': ...") */
    int nfrg;
} Table;

static Table g_tab[LG_N];
static int g_lang = LG_DA;

static const wchar_t *const CODES[LG_N] = {L"da", L"de", L"en"};
static const wchar_t *const NAMES[LG_N] = {L"Dansk", L"Deutsch", L"English"};
static const int RES[LG_N] = {0, IDR_LANG_DE, IDR_LANG_EN};

const wchar_t *lang_code(int l) { return l >= 0 && l < LG_N ? CODES[l] : CODES[0]; }
const wchar_t *lang_name(int l) { return l >= 0 && l < LG_N ? NAMES[l] : NAMES[0]; }
int lang_cur(void) { return g_lang; }
int lang_entries(int l) { return l > 0 && l < LG_N ? g_tab[l].n : 0; }
int lang_rejected(int l) { return l > 0 && l < LG_N ? g_tab[l].rejected : 0; }

/* ---------------- indlæsning ---------------- */
static unsigned hashw(const wchar_t *s)
{
    unsigned h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned)*s) * 16777619u;
    return h;
}

static wchar_t *wdup(const wchar_t *s, size_t n)
{
    wchar_t *r = malloc((n + 1) * sizeof(wchar_t));
    if (!r) return NULL;
    memcpy(r, s, n * sizeof(wchar_t));
    r[n] = 0;
    return r;
}

/* læs én "..."-streng (evt. flere efter hinanden) fra p; returnerer ny position eller NULL */
static const char *read_quoted(const char *p, char *out, size_t cap)
{
    size_t o = 0;
    int any = 0;
    for (;;) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p != '"') break;
        any = 1;
        p++;
        while (*p && *p != '"' && *p != '\n') {
            char c = *p++;
            if (c == '\\') {
                c = *p++;
                if (c == 'n') c = '\n';
                else if (c == 'r') c = '\r';
                else if (c == 't') c = '\t';
                else if (c == 0) return NULL;
            }
            if (o + 1 < cap) out[o++] = c;
        }
        if (*p != '"') return NULL;
        p++;
    }
    out[o] = 0;
    return any ? p : NULL;
}

/* opdel en formattekst i bogstavelige stykker og %-felter. Returnerer antal felter, -1 = ingen
   (og ingen %%), -2 = ugyldigt felt */
static int parse_fmt(const wchar_t *s, wchar_t ***lit, size_t **len, Spec **spec)
{
    int n = 0, pct = 0;
    for (const wchar_t *p = s; *p; p++)
        if (*p == L'%') { if (p[1] == L'%') { pct = 1; p++; } else n++; }
    if (!n && !pct) return -1;
    *lit = calloc((size_t)n + 1, sizeof(wchar_t *));
    *len = calloc((size_t)n + 1, sizeof(size_t));
    *spec = calloc((size_t)n + 1, sizeof(Spec));
    wchar_t *buf = malloc((wcslen(s) + 1) * sizeof(wchar_t));
    size_t bl = 0;
    int k = 0;
    for (const wchar_t *p = s;; ) {
        if (*p == 0 || (*p == L'%' && p[1] != L'%')) {
            (*lit)[k] = wdup(buf, bl);
            (*len)[k] = bl;
            bl = 0;
            if (*p == 0) break;
            p++;
            while (*p && wcschr(L"-+ #0", *p)) p++;
            while (*p && (iswdigit(*p) || *p == L'*')) p++;
            if (*p == L'.') { p++; while (*p && (iswdigit(*p) || *p == L'*')) p++; }
            int lng = 0;
            if (*p == L'I' && p[1] == L'6' && p[2] == L'4') { lng = 2; p += 3; }
            else if (*p == L'l' && p[1] == L'l') { lng = 2; p += 2; }
            else if (*p == L'h' && p[1] == L'h') { lng = 4; p += 2; }
            else if (*p == L'l') { lng = 1; p++; }
            else if (*p == L'h') { lng = 5; p++; }
            else if (*p == L'z' || *p == L'j' || *p == L't') { lng = 3; p++; }
            if (!*p || !wcschr(L"sdiuxXcfgeEp", *p)) {     /* ukendt felt: ryd op og afvis */
                for (int j = 0; j <= k; j++) free((*lit)[j]);
                free(*lit); free(*len); free(*spec); free(buf);
                *lit = NULL; *len = NULL; *spec = NULL;
                return -2;
            }
            (*spec)[k].conv = *p++;
            (*spec)[k].lng = lng;
            k++;
            continue;
        }
        if (*p == L'%') { buf[bl++] = L'%'; p += 2; continue; }
        buf[bl++] = *p++;
    }
    free(buf);
    return n;
}

static void add_entry(Table *t, const char *k8, const char *v8, int frag)
{
    wchar_t *k = u2w(k8), *v = u2w(v8);
    if (!k || !v || !k[0] || !v[0]) { free(k); free(v); return; }
    Ent e;
    memset(&e, 0, sizeof e);
    e.k = k;
    e.v = v;
    e.frag = frag;
    e.nspec = -1;
    wchar_t **kl = NULL, **vl = NULL;
    size_t *kn = NULL, *vn = NULL;
    Spec *ks = NULL, *vs = NULL;
    int a = parse_fmt(k, &kl, &kn, &ks), b = parse_fmt(v, &vl, &vn, &vs);
    int ok = a == b && a != -2;
    for (int i = 0; ok && i < a; i++)
        if (ks[i].conv != vs[i].conv || ks[i].lng != vs[i].lng) ok = 0;
    if (!ok) {                                    /* %-felterne passer ikke: brug den danske tekst */
        t->rejected++;
        free(k);
        free(v);
    } else {
        if (a >= 0) {
            e.nspec = a;
            e.klit = kl;
            e.klen = kn;
            e.vlit = vl;
            e.spec = ks;
            for (int i = 0; i <= a; i++) e.litsum += kn[i];
            kl = NULL; kn = NULL; vl = NULL; ks = NULL;
        }
        int w = 0, inw = 0;
        for (const wchar_t *p = k; *p; p++) {
            if (iswspace(*p)) inw = 0;
            else if (!inw) { inw = 1; w++; }
        }
        e.words = w;
        if (t->n == t->cap) {
            t->cap = t->cap ? t->cap * 2 : 1024;
            t->e = realloc(t->e, (size_t)t->cap * sizeof(Ent));
        }
        t->e[t->n++] = e;
    }
    if (kl) { for (int i = 0; i <= a; i++) free(kl[i]); free(kl); }
    if (vl) { for (int i = 0; i <= b; i++) free(vl[i]); free(vl); }
    free(kn);
    free(vn);
    free(ks);
    free(vs);
}

static int g_sortL;
static int fmt_cmp(const void *a, const void *b)
{
    const Ent *E = g_tab[g_sortL].e;
    size_t x = E[*(const int *)a].litsum, y = E[*(const int *)b].litsum;
    return x < y ? 1 : x > y ? -1 : 0;
}

static int frg_cmp(const void *a, const void *b)
{
    const Ent *E = g_tab[g_sortL].e;
    size_t x = wcslen(E[*(const int *)a].k), y = wcslen(E[*(const int *)b].k);
    return x < y ? 1 : x > y ? -1 : 0;
}

static void build_index(int l)
{
    Table *t = &g_tab[l];
    if (!t->e && t->n) return;
    t->hcap = 1;
    while (t->hcap < t->n * 2 + 16) t->hcap <<= 1;
    t->hash = malloc((size_t)t->hcap * sizeof(int));
    if (!t->hash) { t->hcap = 0; return; }              /* uden opslagstabel: teksterne vises på dansk */
    for (int i = 0; i < t->hcap; i++) t->hash[i] = -1;
    for (int i = 0; i < t->n; i++) {
        unsigned h = hashw(t->e[i].k) & (unsigned)(t->hcap - 1);
        while (t->hash[h] >= 0) {
            if (!wcscmp(t->e[t->hash[h]].k, t->e[i].k)) break;   /* dublet: den første gælder */
            h = (h + 1) & (unsigned)(t->hcap - 1);
        }
        if (t->hash[h] < 0) t->hash[h] = i;
    }
    t->fmt = malloc((size_t)(t->n + 1) * sizeof(int));
    t->nfmt = 0;
    for (int i = 0; i < t->n; i++) {
        const Ent *e = &t->e[i];
        if (e->nspec < 0) continue;
        int letters = 0;                          /* fx "%s (%s)" alene ville passe på alt muligt */
        for (int k = 0; k <= e->nspec; k++)
            for (const wchar_t *q = e->klit[k]; *q; q++) if (iswalpha(*q)) letters++;
        if (letters >= 2) t->fmt[t->nfmt++] = i;
    }
    g_sortL = l;
    qsort(t->fmt, (size_t)t->nfmt, sizeof(int), fmt_cmp);
    t->frg = malloc((size_t)(t->n + 1) * sizeof(int));
    t->nfrg = 0;
    for (int i = 0; i < t->n; i++)
        if (t->e[i].frag && t->e[i].nspec < 0 && wcslen(t->e[i].k) >= 3) t->frg[t->nfrg++] = i;
    qsort(t->frg, (size_t)t->nfrg, sizeof(int), frg_cmp);
}

/* læs en sprogfil (UTF-8, nultermineret, ændres undervejs) ind i en tabel */
static void parse_table(Table *t, char *txt)
{
    char *k = malloc(16384), *v = malloc(16384);
    if (!k || !v) { free(k); free(v); return; }
    for (char *line = txt; line && *line;) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        const char *q = line;
        if (!strncmp(q, "\xEF\xBB\xBF", 3)) q += 3;
        while (*q == ' ' || *q == '\t') q++;
        int frag = 0;
        if (*q == '~') { frag = 1; q++; }
        if (*q == '"') {
            const char *e = read_quoted(q, k, 16384);
            if (e) {
                while (*e == ' ' || *e == '\t') e++;
                if (*e == '=') {
                    e = read_quoted(e + 1, v, 16384);
                    if (e) add_entry(t, k, v, frag);
                }
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(k);
    free(v);
}

static void load_table(int l)
{
    HRSRC r = FindResourceW(g_hInst, MAKEINTRESOURCEW(RES[l]), (LPCWSTR)RT_RCDATA);
    HGLOBAL g = r ? LoadResource(g_hInst, r) : NULL;
    DWORD n = r ? SizeofResource(g_hInst, r) : 0;
    const char *p = g ? LockResource(g) : NULL;
    if (!p || !n) return;
    char *txt = malloc(n + 1);
    if (!txt) return;
    memcpy(txt, p, n);
    txt[n] = 0;
    parse_table(&g_tab[l], txt);
    free(txt);
    build_index(l);
}

static const Ent *find(const wchar_t *s)
{
    Table *t = &g_tab[g_lang];
    if (!t->hash || !s) return NULL;
    unsigned h = hashw(s) & (unsigned)(t->hcap - 1);
    while (t->hash[h] >= 0) {
        const Ent *e = &t->e[t->hash[h]];
        if (!wcscmp(e->k, s)) return e;
        h = (h + 1) & (unsigned)(t->hcap - 1);
    }
    return NULL;
}

void lang_init(void)
{
    for (int l = 1; l < LG_N; l++) if (!g_tab[l].e) load_table(l);
    int chosen = -1;
    for (int l = 0; l < LG_N; l++) if (!wcscmp(g_set.language, CODES[l])) chosen = l;
    if (chosen < 0) chosen = lang_windows();
    g_lang = chosen;
}

/* følg Windows: dansk, tysk – ellers engelsk */
int lang_windows(void)
{
    int prim = PRIMARYLANGID(GetUserDefaultUILanguage());
    return prim == LANG_DANISH ? LG_DA : prim == LANG_GERMAN ? LG_DE : LG_EN;
}

int lang_is_auto(void) { return !g_set.language[0]; }

void lang_set_auto(void)
{
    static const char *const DA[LG_N] = {"dansk", "tysk", "engelsk"};
    g_set.language[0] = 0;
    g_lang = lang_windows();
    settings_save();
    applog("Sprog: følger Windows (%s)", DA[g_lang]);
}

void lang_set(int l)
{
    if (l < 0 || l >= LG_N) return;
    static const char *const DA[LG_N] = {"dansk", "tysk", "engelsk"};
    g_lang = l;
    wcpy(g_set.language, CODES[l], 8);
    settings_save();
    applog("Sprog skiftet til %s", DA[l]);
}

/* ---------------- oversættelse ---------------- */
const wchar_t *TR(const wchar_t *da)
{
    if (g_lang == LG_DA || !da || IS_INTRESOURCE(da)) return da;
    const Ent *e = find(da);
    return e ? e->v : da;
}

static int is_num(const wchar_t *s, size_t n, int hex, int flt)
{
    size_t i = 0;
    if (n && (s[0] == L'-' || s[0] == L'+')) i++;
    if (i >= n) return 0;
    for (; i < n; i++) {
        wchar_t c = s[i];
        if (iswdigit(c)) continue;
        if (hex && iswxdigit(c)) continue;
        if (flt && (c == L'.' || c == L',')) continue;
        return 0;
    }
    return 1;
}

static int arg_ok(const Spec *sp, const wchar_t *s, size_t n)
{
    switch (sp->conv) {
    case L's': return 1;
    case L'c': return n == 1;
    case L'x': case L'X': case L'p': return is_num(s, n, 1, 0);
    case L'f': case L'g': case L'e': case L'E': return is_num(s, n, 0, 1);
    default: return is_num(s, n, 0, 0);
    }
}

typedef struct Cap { size_t a, n; } Cap;

static int match_rec(const Ent *e, int i, const wchar_t *s, size_t pos, size_t len, Cap *cap, int *budget)
{
    if (--*budget < 0) return 0;
    if (i == e->nspec) return pos == len;
    const wchar_t *L = e->klit[i + 1];
    size_t ll = e->klen[i + 1];
    if (i == e->nspec - 1) {                      /* sidste felt: resten minus slutteksten */
        if (len - pos < ll || wcsncmp(s + len - ll, L, ll)) return 0;
        size_t an = len - ll - pos;
        if (!arg_ok(&e->spec[i], s + pos, an)) return 0;
        cap[i].a = pos;
        cap[i].n = an;
        return 1;
    }
    if (!ll) {                                    /* to felter lige efter hinanden: kun tal kan skilles ad */
        if (e->spec[i].conv == L's') return 0;
        size_t q = pos;
        while (q < len && (iswdigit(s[q]) || (q == pos && s[q] == L'-'))) q++;
        if (!arg_ok(&e->spec[i], s + pos, q - pos)) return 0;
        cap[i].a = pos;
        cap[i].n = q - pos;
        return match_rec(e, i + 1, s, q, len, cap, budget);
    }
    for (size_t q = pos; q + ll <= len; q++) {
        if (s[q] != L[0] || wcsncmp(s + q, L, ll)) continue;
        if (!arg_ok(&e->spec[i], s + pos, q - pos)) {
            if (q > pos) return 0;                /* tal med andet i: længere bliver ikke bedre */
            continue;
        }
        cap[i].a = pos;
        cap[i].n = q - pos;
        if (match_rec(e, i + 1, s, q + ll, len, cap, budget)) return 1;
        if (*budget < 0) return 0;
    }
    return 0;
}

static wchar_t *tr_depth(const wchar_t *s, int depth);

/* et indsat stykke (fx "filer" i "Slet 3 filer?") oversættes kun, hvis det er markeret som
   brudstykke, er en hel sætning (mindst 3 ord) eller selv er en genkendt formattekst –
   så et fil- eller servernavn som "Ny mappe" ikke bliver "oversat" */
static wchar_t *tr_arg(const wchar_t *s, int depth)
{
    if (depth > 3 || !s[0]) return NULL;
    const Ent *e = find(s);
    if (e) return (e->frag || e->words >= 3) ? wdup(e->v, wcslen(e->v)) : NULL;
    return tr_depth(s, depth + 1);
}

static wchar_t *dyn(const wchar_t *s, int depth)
{
    Table *t = &g_tab[g_lang];
    size_t len = wcslen(s);
    Cap cap[24];
    for (int fi = 0; fi < t->nfmt; fi++) {
        const Ent *e = &t->e[t->fmt[fi]];
        if (e->nspec > 24 || e->litsum > len) continue;
        if (wcsncmp(s, e->klit[0], e->klen[0])) continue;
        int budget = 4000;
        int ok = e->nspec == 0 ? (len == e->klen[0]) : match_rec(e, 0, s, e->klen[0], len, cap, &budget);
        if (!ok) continue;
        /* byg oversættelsen */
        size_t outcap = wcslen(e->v) + len + 64, o = 0;
        wchar_t *out = malloc(outcap * sizeof(wchar_t));
        if (!out) return NULL;
        for (int i = 0; i <= e->nspec; i++) {
            const wchar_t *L = e->vlit[i];
            size_t ll = wcslen(L);
            if (i > 0) {
                wchar_t *arg = wdup(s + cap[i - 1].a, cap[i - 1].n), *ta = NULL;
                if (arg && e->spec[i - 1].conv == L's') ta = tr_arg(arg, depth);
                const wchar_t *use = ta ? ta : arg ? arg : L"";
                size_t ul = wcslen(use);
                if (o + ul + ll + 1 > outcap) { outcap = (o + ul + ll) * 2 + 16; out = realloc(out, outcap * sizeof(wchar_t)); }
                memcpy(out + o, use, ul * sizeof(wchar_t));
                o += ul;
                free(ta);
                free(arg);
            }
            if (o + ll + 1 > outcap) { outcap = (o + ll) * 2 + 16; out = realloc(out, outcap * sizeof(wchar_t)); }
            memcpy(out + o, L, ll * sizeof(wchar_t));
            o += ll;
        }
        out[o] = 0;
        return out;
    }
    return NULL;
}

/* oversæt hvert stykke mellem skilletegn for sig (afsnit, linjer) */
static wchar_t *by_parts(const wchar_t *s, const wchar_t *sep, int depth)
{
    size_t sl = wcslen(sep), len = wcslen(s);
    if (!wcsstr(s, sep)) return NULL;
    size_t cap = len * 3 + 64, o = 0;
    wchar_t *out = malloc(cap * sizeof(wchar_t));
    int changed = 0;
    const wchar_t *p = s;
    for (;;) {
        const wchar_t *q = wcsstr(p, sep);
        size_t pl = q ? (size_t)(q - p) : wcslen(p);
        wchar_t *part = wdup(p, pl), *tp = part && part[0] ? tr_depth(part, depth + 1) : NULL;
        const wchar_t *use = tp ? tp : part ? part : L"";
        if (tp) changed = 1;
        size_t ul = wcslen(use);
        if (o + ul + sl + 1 > cap) { cap = (o + ul + sl) * 2 + 16; out = realloc(out, cap * sizeof(wchar_t)); }
        memcpy(out + o, use, ul * sizeof(wchar_t));
        o += ul;
        free(tp);
        free(part);
        if (!q) break;
        memcpy(out + o, sep, sl * sizeof(wchar_t));
        o += sl;
        p = q + sl;
    }
    out[o] = 0;
    if (!changed) { free(out); return NULL; }
    return out;
}

/* "Kan ikke slette 'C:\x': Der er ikke mere plads ..." – et kendt brudstykke forrest, så evt. en sti
   i ' ', så ": " og en (evt. kendt) fejltekst. Stien oversættes aldrig. */
static wchar_t *by_prefix(const wchar_t *s, int depth)
{
    Table *t = &g_tab[g_lang];
    size_t len = wcslen(s);
    for (int fi = 0; fi < t->nfrg; fi++) {
        const Ent *e = &t->e[t->frg[fi]];
        size_t kl = wcslen(e->k);
        if (kl >= len || wcsncmp(s, e->k, kl)) continue;
        const wchar_t *p = s + kl, *rest = NULL;
        if (p[0] == L':' && p[1] == L' ') rest = p + 2;
        else if (p[0] == L' ' && p[1] == L'\'') {
            const wchar_t *q = wcsstr(p + 2, L"': ");
            if (q) rest = q + 3;
            else if (p[wcslen(p) - 1] == L'\'') rest = s + len;
        }
        if (!rest) continue;
        wchar_t *tr = *rest ? tr_arg(rest, depth) : NULL;
        const wchar_t *r2 = tr ? tr : rest;
        size_t vl = wcslen(e->v), mid = (size_t)(rest - p), rl = wcslen(r2);
        wchar_t *out = malloc((vl + mid + rl + 1) * sizeof(wchar_t));
        memcpy(out, e->v, vl * sizeof(wchar_t));
        memcpy(out + vl, p, mid * sizeof(wchar_t));
        memcpy(out + vl + mid, r2, (rl + 1) * sizeof(wchar_t));
        free(tr);
        return out;
    }
    return NULL;
}

static wchar_t *tr_depth(const wchar_t *s, int depth)
{
    if (g_lang == LG_DA || !s || !s[0] || depth > 6) return NULL;
    const Ent *e = find(s);
    if (e) return wdup(e->v, wcslen(e->v));
    wchar_t *r0 = dyn(s, depth);
    if (r0) return r0;
    /* mellemrum og linjeskift før og efter: oversæt det inderste */
    size_t len = wcslen(s), a = 0, b = len;
    while (a < len && (s[a] == L' ' || s[a] == L'\r' || s[a] == L'\n' || s[a] == L'\t')) a++;
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\r' || s[b - 1] == L'\n' || s[b - 1] == L'\t')) b--;
    if (a > 0 || b < len) {
        if (a >= b) return NULL;
        wchar_t *core = wdup(s + a, b - a), *tc = core ? tr_depth(core, depth + 1) : NULL;
        free(core);
        if (!tc) return NULL;
        size_t tl = wcslen(tc);
        wchar_t *out = malloc((a + tl + (len - b) + 1) * sizeof(wchar_t));
        memcpy(out, s, a * sizeof(wchar_t));
        memcpy(out + a, tc, tl * sizeof(wchar_t));
        memcpy(out + a + tl, s + b, (len - b) * sizeof(wchar_t));
        out[a + tl + len - b] = 0;
        free(tc);
        return out;
    }
    wchar_t *r = by_prefix(s, depth);
    if (r) return r;
    if ((r = by_parts(s, wcsstr(s, L"\r\n\r\n") ? L"\r\n\r\n" : L"\n\n", depth))) return r;
    if ((r = by_parts(s, wcsstr(s, L"\r\n") ? L"\r\n" : L"\n", depth))) return r;
    return NULL;
}

wchar_t *tr_text(const wchar_t *s)
{
    if (g_lang == LG_DA || !s || IS_INTRESOURCE(s)) return NULL;
    return tr_depth(s, 0);
}

void tr_into(const wchar_t *s, wchar_t *out, int cap)
{
    wchar_t *t = tr_text(s);
    wcpy(out, t ? t : s, (size_t)cap);
    free(t);
}

/* ---------------- menuer og dialoger ---------------- */
void lang_menu(HMENU m)
{
    int n = GetMenuItemCount(m);
    for (int i = 0; i < n; i++) {
        wchar_t t[256];
        MENUITEMINFOW mi = {sizeof mi};
        mi.fMask = MIIM_FTYPE | MIIM_STRING | MIIM_SUBMENU;
        mi.dwTypeData = t;
        mi.cch = 255;
        if (!GetMenuItemInfoW(m, (UINT)i, TRUE, &mi)) continue;
        if (mi.hSubMenu) lang_menu(mi.hSubMenu);
        if (mi.fType & (MFT_SEPARATOR | MFT_BITMAP | MFT_OWNERDRAW) || !t[0]) continue;
        const wchar_t *tr = TR(t);
        if (tr != t) {
            MENUITEMINFOW s = {sizeof s};
            s.fMask = MIIM_STRING;
            s.dwTypeData = (wchar_t *)tr;
            SetMenuItemInfoW(m, (UINT)i, TRUE, &s);
        }
    }
}

static int text_class(HWND h)
{
    wchar_t c[32];
    if (!GetClassNameW(h, c, 32)) return 0;
    return !_wcsicmp(c, L"Static") || !_wcsicmp(c, L"Button") || !_wcsicmp(c, L"SysLink");
}

static BOOL CALLBACK dlg_child(HWND c, LPARAM l)
{
    (void)l;
    if (!text_class(c)) return TRUE;
    LONG st = GetWindowLongW(c, GWL_STYLE);
    wchar_t cls[16];
    GetClassNameW(c, cls, 16);
    if (!_wcsicmp(cls, L"Static") && ((st & SS_TYPEMASK) == SS_ICON || (st & SS_TYPEMASK) == SS_BITMAP)) return TRUE;
    int n = GetWindowTextLengthW(c);
    if (n <= 0 || n > 4000) return TRUE;
    wchar_t *t = malloc(((size_t)n + 1) * sizeof(wchar_t));
    GetWindowTextW(c, t, n + 1);
    wchar_t *tr = tr_text(t);
    if (tr) SetWindowTextW(c, tr);
    free(tr);
    free(t);
    return TRUE;
}

void lang_dialog(HWND dlg)
{
    if (g_lang == LG_DA) return;
    wchar_t t[512];
    if (GetWindowTextW(dlg, t, 512) && t[0]) {
        wchar_t *tr = tr_text(t);
        if (tr) SetWindowTextW(dlg, tr);
        free(tr);
    }
    EnumChildWindows(dlg, dlg_child, 0);
}

void lang_set_raw_text(HWND h, const wchar_t *t) { SetWindowTextW(h, t); }

/* ---------------- flag ---------------- */
static void fill(HDC dc, int x0, int y0, int x1, int y1, COLORREF c)
{
    RECT r = {x0, y0, x1, y1};
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

static void line(HDC dc, int x0, int y0, int x1, int y1, int w, COLORREF c)
{
    LOGBRUSH lb = {BS_SOLID, c, 0};
    HPEN p = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_FLAT, (DWORD)w, &lb, 0, NULL);
    HGDIOBJ o = SelectObject(dc, p);
    MoveToEx(dc, x0, y0, NULL);
    LineTo(dc, x1, y1);
    SelectObject(dc, o);
    DeleteObject(p);
}

static void draw_flag(HDC dc, int l, int W, int H)
{
    if (l == LG_DA) {                             /* Dannebrog 37:28, korset 4 bredt, 12 fra stangen */
        fill(dc, 0, 0, W, H, RGB(200, 16, 46));
        fill(dc, W * 12 / 37, 0, W * 16 / 37, H, RGB(255, 255, 255));
        fill(dc, 0, H * 12 / 28, W, H * 16 / 28, RGB(255, 255, 255));
    } else if (l == LG_DE) {
        fill(dc, 0, 0, W, H / 3, RGB(0, 0, 0));
        fill(dc, 0, H / 3, W, H * 2 / 3, RGB(221, 0, 0));
        fill(dc, 0, H * 2 / 3, W, H, RGB(255, 206, 0));
    } else {                                      /* Union Jack, forenklet til lille størrelse */
        fill(dc, 0, 0, W, H, RGB(1, 33, 105));
        line(dc, 0, 0, W, H, H / 5, RGB(255, 255, 255));
        line(dc, W, 0, 0, H, H / 5, RGB(255, 255, 255));
        line(dc, 0, 0, W, H, H / 15, RGB(200, 16, 46));
        line(dc, W, 0, 0, H, H / 15, RGB(200, 16, 46));
        fill(dc, W / 2 - H / 6, 0, W / 2 + H / 6, H, RGB(255, 255, 255));
        fill(dc, 0, H / 2 - H / 6, W, H / 2 + H / 6, RGB(255, 255, 255));
        fill(dc, W / 2 - H / 10, 0, W / 2 + H / 10, H, RGB(200, 16, 46));
        fill(dc, 0, H / 2 - H / 10, W, H / 2 + H / 10, RGB(200, 16, 46));
    }
}

HBITMAP lang_flag(int l)
{
    static HBITMAP cache[LG_N];
    if (l < 0 || l >= LG_N) return NULL;
    if (cache[l]) return cache[l];
    int w = GetSystemMetrics(SM_CXSMICON), h = w * 3 / 4, k = 4;      /* tegnes 4x større og skaleres ned */
    if (w < 16) w = 16, h = 12;
    int fh = h - 2;                               /* lidt luft over og under */
    HDC sc = GetDC(NULL), big = CreateCompatibleDC(sc);
    HBITMAP bb = CreateCompatibleBitmap(sc, w * k, fh * k);
    HGDIOBJ ob = SelectObject(big, bb);
    draw_flag(big, l, w * k, fh * k);
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w * k;
    bi.bmiHeader.biHeight = -fh * k;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    BYTE *src = malloc((size_t)w * k * fh * k * 4);
    SelectObject(big, ob);
    GetDIBits(big, bb, 0, (UINT)(fh * k), src, &bi, DIB_RGB_COLORS);
    DeleteObject(bb);
    DeleteDC(big);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    void *bits = NULL;
    HBITMAP out = CreateDIBSection(sc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, sc);
    if (!out || !src) { free(src); return NULL; }
    BYTE *d = bits;
    memset(d, 0, (size_t)w * h * 4);
    for (int y = 0; y < fh; y++)
        for (int x = 0; x < w; x++) {
            unsigned r = 0, g = 0, b = 0;
            for (int yy = 0; yy < k; yy++)
                for (int xx = 0; xx < k; xx++) {
                    BYTE *p = src + (((size_t)(y * k + yy) * (size_t)(w * k)) + (size_t)(x * k + xx)) * 4;
                    b += p[0]; g += p[1]; r += p[2];
                }
            BYTE *q = d + ((size_t)(y + 1) * (size_t)w + (size_t)x) * 4;
            int edge = x == 0 || x == w - 1 || y == 0 || y == fh - 1;   /* tynd mørk kant */
            unsigned kk = (unsigned)(k * k);
            q[0] = (BYTE)(b / kk * (edge ? 3u : 4u) / 4u);
            q[1] = (BYTE)(g / kk * (edge ? 3u : 4u) / 4u);
            q[2] = (BYTE)(r / kk * (edge ? 3u : 4u) / 4u);
            q[3] = 255;
        }
    free(src);
    cache[l] = out;
    return out;
}

/* ---------------- tekster i ressourcer (hjælp, teknik) ---------------- */
char *lang_resource(int idDa, int idDe, int idEn, size_t *n)
{
    int id = g_lang == LG_DE ? idDe : g_lang == LG_EN ? idEn : idDa;
    HRSRC r = FindResourceW(g_hInst, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA);
    if (!r && id != idDa) r = FindResourceW(g_hInst, MAKEINTRESOURCEW(idDa), (LPCWSTR)RT_RCDATA);
    HGLOBAL g = r ? LoadResource(g_hInst, r) : NULL;
    DWORD len = r ? SizeofResource(g_hInst, r) : 0;
    const char *p = g ? LockResource(g) : NULL;
    if (!p || !len) return NULL;
    if (len >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3)) { p += 3; len -= 3; }
    size_t lf = 0;
    for (DWORD i = 0; i < len; i++) if (p[i] == '\n') lf++;
    char *t = malloc(len + lf + 1), *o = t;               /* \n -> \r\n til tekstfeltet */
    if (!t) return NULL;
    for (DWORD i = 0; i < len; i++) {
        if (p[i] == '\n' && (i == 0 || p[i - 1] != '\r')) *o++ = '\r';
        *o++ = p[i];
    }
    *o = 0;
    if (n) *n = (size_t)(o - t);
    return t;
}

/* ---------------- kontrol: faste tekster i menuer og dialoger uden oversættelse ---------------- */
typedef struct Miss { wchar_t **v; int n, cap; } Miss;

static void miss_add(Miss *m, const wchar_t *s)
{
    if (!s || !s[0] || find(s)) return;
    int letters = 0;
    for (const wchar_t *p = s; *p; p++) if (iswalpha(*p)) letters++;
    if (letters < 2) return;
    if (!wcscmp(s, L"OneSFTP") || !wcscmp(s, L"OK") || !wcscmp(s, L"Dansk") || !wcscmp(s, L"Deutsch") || !wcscmp(s, L"English"))
        return;
    for (int i = 0; i < m->n; i++) if (!wcscmp(m->v[i], s)) return;
    if (m->n == m->cap) { m->cap = m->cap ? m->cap * 2 : 64; m->v = realloc(m->v, (size_t)m->cap * sizeof(wchar_t *)); }
    m->v[m->n++] = _wcsdup(s);
}

static const WORD *sz_or_ord(const WORD *p, const wchar_t **str, int *ord)
{
    *str = NULL;
    *ord = -1;
    if (*p == 0) return p + 1;
    if (*p == 0xFFFF) { *ord = p[1]; return p + 2; }
    *str = (const wchar_t *)p;
    return p + wcslen((const wchar_t *)p) + 1;
}

static BOOL CALLBACK enum_dlg(HMODULE mod, LPCWSTR type, LPWSTR name, LONG_PTR lp)
{
    (void)type;
    Miss *m = (Miss *)lp;
    HRSRC r = FindResourceW(mod, name, (LPCWSTR)RT_DIALOG);
    const WORD *p = r ? LockResource(LoadResource(mod, r)) : NULL;
    if (!p || p[0] != 1 || p[1] != 0xFFFF) return TRUE;           /* kun DIALOGEX */
    DWORD style = *(const DWORD *)(p + 6);
    WORD cnt = p[8];
    const WORD *q = p + 13;
    const wchar_t *s;
    int ord;
    q = sz_or_ord(q, &s, &ord);                                    /* menu */
    q = sz_or_ord(q, &s, &ord);                                    /* klasse */
    q = sz_or_ord(q, &s, &ord);                                    /* titel */
    miss_add(m, s);
    if (style & (DS_SETFONT | DS_SHELLFONT)) {
        q += 3;                                                    /* punkt, vægt, kursiv+tegnsæt */
        q += wcslen((const wchar_t *)q) + 1;
    }
    for (int i = 0; i < cnt; i++) {
        q = (const WORD *)(((ULONG_PTR)q + 3) & ~(ULONG_PTR)3);
        q += 2 + 2 + 2 + 4 + 2;                                    /* hjælp, exstil, stil, x/y/cx/cy, id */
        const wchar_t *cls;
        int cord;
        q = sz_or_ord(q, &cls, &cord);
        q = sz_or_ord(q, &s, &ord);
        WORD extra = *q++;
        q = (const WORD *)((const BYTE *)q + extra);
        int textual = cord == 0x80 || cord == 0x82 || (cls && (!_wcsicmp(cls, L"Button") || !_wcsicmp(cls, L"Static")));
        if (textual) miss_add(m, s);
    }
    return TRUE;
}

static const WORD *menu_walk(const WORD *p, Miss *m)
{
    for (;;) {
        WORD fl = *p++;
        if (!(fl & MF_POPUP)) p++;                                 /* id */
        const wchar_t *s = (const wchar_t *)p;
        p += wcslen(s) + 1;
        if (s[0]) miss_add(m, s);
        if (fl & MF_POPUP) p = menu_walk(p, m);
        if (fl & MF_END) return p;
    }
}

int lang_missing(int l, wchar_t ***list)
{
    int save = g_lang;
    g_lang = l;
    Miss m = {0};
    EnumResourceNamesW(g_hInst, (LPCWSTR)RT_DIALOG, enum_dlg, (LONG_PTR)&m);
    HRSRC r = FindResourceW(g_hInst, MAKEINTRESOURCEW(IDR_MENU), (LPCWSTR)RT_MENU);
    const WORD *p = r ? LockResource(LoadResource(g_hInst, r)) : NULL;
    if (p) menu_walk(p + 2, &m);
    g_lang = save;
    *list = m.v;
    return m.n;
}

/* ---------------- oversættende Windows-funktioner ---------------- */
static int is_edit(HWND h)
{
    wchar_t c[32];
    if (!h || !GetClassNameW(h, c, 32)) return 0;
    return !_wcsicmp(c, L"Edit") || !_wcsicmp(c, L"ComboBox") || !_wcsnicmp(c, L"RichEdit", 8) || !_wcsicmp(c, L"msctls_hotkey32");
}

BOOL lw_SetWindowTextW(HWND h, LPCWSTR t)
{
    wchar_t *tr = is_edit(h) ? NULL : tr_text(t);
    BOOL r = SetWindowTextW(h, tr ? tr : t);
    free(tr);
    return r;
}

BOOL lw_SetDlgItemTextW(HWND h, int id, LPCWSTR t)
{
    HWND c = GetDlgItem(h, id);
    wchar_t *tr = (!c || is_edit(c)) ? NULL : tr_text(t);
    BOOL r = SetDlgItemTextW(h, id, tr ? tr : t);
    free(tr);
    return r;
}

LRESULT lw_SendMessageW(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (g_lang == LG_DA || !l) return SendMessageW(h, m, w, l);
    switch (m) {
    case WM_SETTEXT: {
        if (is_edit(h)) break;
        wchar_t *tr = tr_text((LPCWSTR)l);
        LRESULT r = SendMessageW(h, m, w, tr ? (LPARAM)tr : l);
        free(tr);
        return r;
    }
    case LVM_INSERTCOLUMNW:
    case LVM_SETCOLUMNW: {
        LVCOLUMNW c = *(const LVCOLUMNW *)l;
        if (!(c.mask & LVCF_TEXT) || !c.pszText || c.pszText == LPSTR_TEXTCALLBACKW) break;
        wchar_t *tr = tr_text(c.pszText);
        if (tr) c.pszText = tr;
        LRESULT r = SendMessageW(h, m, w, (LPARAM)&c);
        free(tr);
        return r;
    }
    case TTM_ADDTOOLW:
    case TTM_UPDATETIPTEXTW:
    case TTM_SETTOOLINFOW: {
        TOOLINFOW ti = *(const TOOLINFOW *)l;
        if (!ti.lpszText || ti.lpszText == LPSTR_TEXTCALLBACKW || IS_INTRESOURCE(ti.lpszText)) break;
        wchar_t *tr = tr_text(ti.lpszText);
        if (tr) ti.lpszText = tr;
        LRESULT r = SendMessageW(h, m, w, (LPARAM)&ti);
        free(tr);
        return r;
    }
    case TTM_SETTITLEW:
    case EM_SETCUEBANNER:
    case BCM_SETNOTE: {
        wchar_t *tr = tr_text((LPCWSTR)l);
        LRESULT r = SendMessageW(h, m, w, tr ? (LPARAM)tr : l);
        free(tr);
        return r;
    }
    }
    return SendMessageW(h, m, w, l);
}

BOOL lw_AppendMenuW(HMENU m, UINT f, UINT_PTR id, LPCWSTR t)
{
    if (f & (MF_BITMAP | MF_OWNERDRAW | MF_SEPARATOR)) return AppendMenuW(m, f, id, t);
    wchar_t *tr = tr_text(t);
    BOOL r = AppendMenuW(m, f, id, tr ? tr : t);
    free(tr);
    return r;
}

int lw_MessageBoxW(HWND h, LPCWSTR t, LPCWSTR c, UINT f)
{
    wchar_t *a = tr_text(t), *b = tr_text(c);
    int r = MessageBoxW(h, a ? a : t, b ? b : c, f);
    free(a);
    free(b);
    return r;
}

HRESULT lw_TaskDialogIndirect(const TASKDIALOGCONFIG *c, int *b, int *r, BOOL *v)
{
    if (g_lang == LG_DA) return TaskDialogIndirect(c, b, r, v);
    TASKDIALOGCONFIG x = *c;
    wchar_t *tmp[12 + 16];
    int nt = 0;
#define T1(f) do { if (x.f && !IS_INTRESOURCE(x.f)) { wchar_t *t_ = tr_text(x.f); if (t_) { tmp[nt++] = t_; x.f = t_; } } } while (0)
    T1(pszWindowTitle);
    T1(pszMainInstruction);
    T1(pszContent);
    T1(pszVerificationText);
    T1(pszExpandedInformation);
    T1(pszExpandedControlText);
    T1(pszCollapsedControlText);
    T1(pszFooter);
#undef T1
    TASKDIALOG_BUTTON bt[16];
    if (x.pButtons && x.cButtons > 0 && x.cButtons <= 16) {
        for (UINT i = 0; i < x.cButtons; i++) {
            bt[i] = x.pButtons[i];
            if (bt[i].pszButtonText && !IS_INTRESOURCE(bt[i].pszButtonText) && nt < 28) {
                wchar_t *t_ = tr_text(bt[i].pszButtonText);
                if (t_) { tmp[nt++] = t_; bt[i].pszButtonText = t_; }
            }
        }
        x.pButtons = bt;
    }
    HRESULT hr = TaskDialogIndirect(&x, b, r, v);
    for (int i = 0; i < nt; i++) free(tmp[i]);
    return hr;
}

/* filtret er "Beskrivelse\0*.ini\0Beskrivelse\0*.*\0\0": oversæt beskrivelserne */
static wchar_t *tr_filter(const wchar_t *f)
{
    if (!f || g_lang == LG_DA) return NULL;
    size_t cap = 1024, o = 0;
    wchar_t *out = malloc(cap * sizeof(wchar_t));
    int i = 0;
    for (const wchar_t *p = f; *p; p += wcslen(p) + 1, i++) {
        wchar_t *t = (i % 2 == 0) ? tr_text(p) : NULL;
        const wchar_t *u = t ? t : p;
        size_t ul = wcslen(u);
        if (o + ul + 2 > cap) { cap = (o + ul) * 2 + 16; out = realloc(out, cap * sizeof(wchar_t)); }
        memcpy(out + o, u, (ul + 1) * sizeof(wchar_t));
        o += ul + 1;
        free(t);
    }
    out[o] = 0;
    return out;
}

static BOOL ofn(OPENFILENAMEW *o, int save)
{
    const wchar_t *oldT = o->lpstrTitle, *oldF = o->lpstrFilter;
    wchar_t *t = tr_text(oldT), *f = tr_filter(oldF);
    if (t) o->lpstrTitle = t;
    if (f) o->lpstrFilter = f;
    BOOL r = save ? GetSaveFileNameW(o) : GetOpenFileNameW(o);
    o->lpstrTitle = oldT;
    o->lpstrFilter = oldF;
    free(t);
    free(f);
    return r;
}

BOOL lw_GetOpenFileNameW(OPENFILENAMEW *o) { return ofn(o, 0); }
BOOL lw_GetSaveFileNameW(OPENFILENAMEW *o) { return ofn(o, 1); }

HWND lw_CreateWindowExW(DWORD ex, LPCWSTR cls, LPCWSTR name, DWORD st, int x, int y, int w, int h, HWND p, HMENU m,
                        HINSTANCE i, LPVOID lp)
{
    wchar_t *tr = NULL;
    if (name && !IS_INTRESOURCE(cls) && (!_wcsicmp(cls, L"BUTTON") || !_wcsicmp(cls, L"STATIC"))) tr = tr_text(name);
    HWND r = CreateWindowExW(ex, cls, tr ? tr : name, st, x, y, w, h, p, m, i, lp);
    free(tr);
    return r;
}
