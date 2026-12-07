/* fz15: sprogfiler og oversættelse af færdige beskeder */
#include "lang15.inc"
static void table_free(Table *t)
{
    for (int i = 0; i < t->n; i++) {
        Ent *e = &t->e[i];
        if (e->nspec >= 0) {
            for (int k = 0; k <= e->nspec; k++) { free(e->klit[k]); free(e->vlit[k]); }
            free(e->klit); free(e->vlit); free(e->klen); free(e->spec);
        }
        free(e->k); free(e->v);
    }
    free(t->e); free(t->hash); free(t->fmt); free(t->frg);
    memset(t, 0, sizeof *t);
}
static void load_file(int l, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *t = malloc((size_t)n + 1);
    if (fread(t, 1, (size_t)n, f) != (size_t)n) n = 0;
    t[n] = 0; fclose(f);
    parse_table(&g_tab[l], t);
    free(t);
    build_index(l);
}
static void check(const wchar_t *s)
{
    wchar_t *r = tr_depth(s, 0);
    if (r) { (void)wcslen(r); free(r); }
}
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    static int init;
    if (!init) {                                   /* de rigtige oversættelser (sprog/de.txt) */
        const char *p = getenv("SPROGFIL");
        load_file(LG_DE, p ? p : "../sprog/de.txt");
        if (g_tab[LG_DE].n < 900) { fprintf(stderr, "sprogfilen blev ikke fundet (SPROGFIL)\n"); abort(); }
        init = 1;
    }
    if (n < 1 || n > 100000) return 0;
    char *t = malloc(n + 1);
    memcpy(t, d + 1, n - 1);
    t[n - 1] = 0;
    if (d[0] & 1) {                                /* en fremmed sprogfil: indlæs og oversæt dens egne nøgler */
        Table save = g_tab[LG_EN];
        memset(&g_tab[LG_EN], 0, sizeof(Table));
        parse_table(&g_tab[LG_EN], t);
        build_index(LG_EN);
        g_lang = LG_EN;
        for (int i = 0; i < g_tab[LG_EN].n && i < 50; i++) check(g_tab[LG_EN].e[i].k);
        check(L"Kan ikke slette 'C:\\x': Der er ikke mere plads på drevet");
        table_free(&g_tab[LG_EN]);
        g_tab[LG_EN] = save;
    } else {                                       /* en besked med tekst fra en server: oversæt med de rigtige filer */
        g_lang = LG_DE;
        wchar_t *w = u2w(t);
        check(w);
        free(w);
    }
    free(t);
    return 0;
}
