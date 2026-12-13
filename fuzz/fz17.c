/* fz17: navne og poster fra arkiv-hjælpeprocessen (fjendtlige data).
   Input: linjer "K navn" (K = f fil, d mappe), derefter "R fra\ttil" (omdøb), "X sti" (slet).
   Samme regler som arc_load/a_rename/a_remove i arkiv.c; træet kontrolleres bagefter. */
#include "arkiv17.inc"

static void add(ArcSt *a, int dir, const char *raw)
{
    char norm[2048], par[2048];
    if (arc_norm(raw, norm, sizeof norm)) return;
    if (strstr(norm, "..") && (!strncmp(norm, "../", 3) || strstr(norm, "/../") || !strcmp(norm, "..")))
        __builtin_trap();                                   /* ".." må aldrig slippe igennem */
    int ex = arc_find(a, norm);
    if (dir && ex >= 0) return;
    if (!dir && ex >= 0) { if (a->e[ex].isdir) return; a->e[ex].del = 1; unlink_child(a, ex); }
    parent_of(norm, par, sizeof par);
    int p = ensure_dir(a, par);
    if (p < 0) return;
    ent_new(a, norm, p, dir);
}

static void check(ArcSt *a)
{
    for (int i = 0; i < a->n; i++) {
        AEnt *e = &a->e[i];
        if (e->del) continue;
        if (arc_find(a, e->path) < 0) __builtin_trap();       /* alle levende poster kan findes */
        if (i && (e->parent < 0 || !a->e[e->parent].isdir)) __builtin_trap();
        int steps = 0;                                         /* barne-lister må ikke løbe i ring */
        for (int k = e->first; k >= 0; k = a->e[k].next) if (++steps > a->n) __builtin_trap();
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    if (n > 100000) return 0;
    char *s = malloc(n + 1);
    memcpy(s, d, n);
    s[n] = 0;
    ArcSt a;
    memset(&a, 0, sizeof a);
    table_init(&a);
    for (char *line = strtok(s, "\n"); line; line = strtok(NULL, "\n")) {
        if (strlen(line) < 2) continue;
        char k = line[0];
        const char *rest = line + 2;
        if (k == 'f' || k == 'd') add(&a, k == 'd', rest);
        else if (k == 'X') {
            char nm[2048];
            if (arc_norm(rest, nm, sizeof nm)) continue;
            int i = arc_find(&a, nm);
            if (i > 0) { a.e[i].del = 1; unlink_child(&a, i); op_add(&a, 3, -1, 0, nm, NULL); }
        } else if (k == 'R') {
            const char *tab = strchr(rest, '\t');
            if (!tab) continue;
            char f8[2048], t8[2048], nf[2048], nt[2048], par[2048];
            size_t l = (size_t)(tab - rest);
            if (l >= sizeof f8) continue;
            memcpy(f8, rest, l); f8[l] = 0;
            scpy(t8, tab + 1, sizeof t8);
            if (arc_norm(f8, nf, sizeof nf) || arc_norm(t8, nt, sizeof nt) || pfx_match(nt, nf)) continue;
            int i = arc_find(&a, nf);
            parent_of(nt, par, sizeof par);
            int p = arc_find(&a, par);
            if (i <= 0 || arc_find(&a, nt) >= 0 || p < 0 || !a.e[p].isdir) continue;
            size_t fl = strlen(nf);
            for (int k2 = 0; k2 < a.n; k2++) {
                AEnt *e = &a.e[k2];
                if (e->del || !pfx_match(e->path, nf)) continue;
                char t[4200];
                snprintf(t, sizeof t, "%s%s", nt, e->path + fl);
                free(e->path);
                e->path = xstrdup(t);
            }
            unlink_child(&a, i);
            a.e[i].parent = p;
            a.e[i].next = a.e[p].first;
            a.e[p].first = i;
            op_add(&a, 2, -1, 0, nf, nt);
            hash_rebuild(&a);
        }
    }
    check(&a);
    table_free(&a);
    free(s);
    return 0;
}
