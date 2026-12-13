/* AUTOGENERERET af gen17.py */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <wchar.h>
typedef uint64_t u64; typedef int64_t i64;
typedef int CRITICAL_SECTION; typedef void *HANDLE; typedef struct { unsigned a, b; } FILETIME;
typedef struct Conn Conn;
#define MAX_PATH 260
static char *xstrdup(const char *s) { size_t n = strlen(s) + 1; char *d = malloc(n); memcpy(d, s, n); return d; }
static void scpy(char *d, const char *s, size_t n) { if (!n) return; size_t l = strlen(s); if (l >= n) l = n - 1; memcpy(d, s, l); d[l] = 0; }
static int DeleteFileW(const wchar_t *p) { (void)p; return 1; }
#define MAXENTRIES 1000000
#define MAXPATH8 1000
#define MAXDEPTH 64


/* --- arkiv.c: arc_norm --- */
static int arc_norm(const char *in, char *out, size_t cap)
{
    size_t o = 0;
    int depth = 0;
    const char *p = in;
    if (((p[0] | 32) >= 'a' && (p[0] | 32) <= 'z') && p[1] == ':') p += 2;   /* drevbogstav */
    while (*p) {
        while (*p == '/' || *p == '\\') p++;
        if (!*p) break;
        const char *s = p;
        while (*p && *p != '/' && *p != '\\') p++;
        size_t l = (size_t)(p - s);
        if (l == 1 && s[0] == '.') continue;
        if (l == 2 && s[0] == '.' && s[1] == '.') return -1;
        if (l > 255 || ++depth > MAXDEPTH || o + l + 2 > cap || o + l + 2 > MAXPATH8) return -1;
        if (o) out[o++] = '/';
        for (size_t i = 0; i < l; i++) {
            unsigned char c = (unsigned char)s[i];
            if (c < 0x20 || c == 0x7F) return -1;
            out[o++] = (char)c;
        }
    }
    out[o] = 0;
    return o ? 0 : -1;
}

/* --- arkiv.c: pfx_match --- */
static int pfx_match(const char *path, const char *pfx)     /* path == pfx eller under pfx/ */
{
    size_t l = strlen(pfx);
    return !strncmp(path, pfx, l) && (path[l] == 0 || path[l] == '/');
}

typedef struct AEnt {
    char *path;              /* "a/b/c" (roden = "") */
    u64 size;
    i64 mtime;
    unsigned mode;
    int idx;                 /* nummer i originalen, -1 = ny/afledt */
    int parent, first, next; /* træ: forælder, første barn, næste søskende */
    unsigned char isdir, enc, del, synth, newdir, sizeunk;
    wchar_t *add;            /* tilføjet fil: midlertidig kopi */
} AEnt;

typedef struct AOp { unsigned type, idx; i64 t; char *a, *b; } AOp;

typedef struct ArcSt {
    CRITICAL_SECTION cs;
    Conn *self, *parent;
    char apath[1024];            /* arkivets sti i beholderen */
    char aname[512];
    wchar_t file[MAX_PATH];      /* den lokale fil, der læses */
    int istemp;                  /* file er vores kopi (arkiv på server/i arkiv) */
    wchar_t tmpdir[MAX_PATH];
    HANDLE hfile;
    FILETIME ftw;                /* originalens ændringstid, da den blev åbnet */
    u64 fsize;
    u64 remsize;
    i64 remmtime;
    HANDLE pipe, proc, job, ev;
    int wokay;
    const char *sandbox;
    AEnt *e;
    int n, cap;
    int *hash;
    int hcap;
    unsigned hdrs, fmt, nfilt, filt[4];
    char fmtname[64];
    int editable;
    char ro[200];
    int hidden;                  /* poster skjult af sikkerhedshensyn */
    int encrypted;
    int dirty;
    AOp *ops;
    int nops;
    char pw[512];
    int havepw;
    int addseq;
    char motw[1100];
    int streaming;               /* en udpakning er i gang */
    int isnew;                   /* nyt arkiv, der endnu ikke findes */
    int bigok;                   /* advarslen om store arkiver er godkendt */
} ArcSt;

/* --- arkiv.c: hstr --- */
static unsigned hstr(const char *s)
{
    unsigned h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

/* --- arkiv.c: hash_rebuild --- */
static void hash_rebuild(ArcSt *a)
{
    free(a->hash);
    a->hcap = 1024;
    while (a->hcap < a->n * 2 + 16) a->hcap <<= 1;
    a->hash = malloc(sizeof(int) * (size_t)a->hcap);
    for (int i = 0; i < a->hcap; i++) a->hash[i] = -1;
    for (int i = 0; i < a->n; i++) {
        if (a->e[i].del) continue;
        unsigned k = hstr(a->e[i].path) & (unsigned)(a->hcap - 1);
        while (a->hash[k] >= 0) k = (k + 1) & (unsigned)(a->hcap - 1);
        a->hash[k] = i;
    }
}

/* --- arkiv.c: arc_find --- */
static int arc_find(ArcSt *a, const char *path)
{
    if (!a->hash) return -1;
    unsigned k = hstr(path) & (unsigned)(a->hcap - 1);
    while (a->hash[k] >= 0) {
        AEnt *e = &a->e[a->hash[k]];
        if (!e->del && !strcmp(e->path, path)) return a->hash[k];
        k = (k + 1) & (unsigned)(a->hcap - 1);
    }
    return -1;
}

/* --- arkiv.c: ent_new --- */
static int ent_new(ArcSt *a, const char *path, int parent, int isdir)
{
    if (a->n >= MAXENTRIES + 64) return -1;
    if (a->n == a->cap) {
        int nc = a->cap ? a->cap * 2 : 256;
        AEnt *nv = realloc(a->e, sizeof(AEnt) * (size_t)nc);
        if (!nv) return -1;
        a->e = nv;
        a->cap = nc;
    }
    int i = a->n++;
    AEnt *e = &a->e[i];
    memset(e, 0, sizeof *e);
    e->path = xstrdup(path);
    e->idx = -1;
    e->isdir = (unsigned char)isdir;
    e->parent = parent;
    e->first = -1;
    e->next = -1;
    if (parent >= 0) { e->next = a->e[parent].first; a->e[parent].first = i; }
    if (a->hcap < a->n * 2 + 16) hash_rebuild(a);
    else {
        unsigned k = hstr(path) & (unsigned)(a->hcap - 1);
        while (a->hash[k] >= 0) k = (k + 1) & (unsigned)(a->hcap - 1);
        a->hash[k] = i;
    }
    return i;
}

/* --- arkiv.c: parent_of --- */
static void parent_of(const char *path, char *out, size_t cap)
{
    scpy(out, path, cap);
    char *s = strrchr(out, '/');
    if (s) *s = 0;
    else out[0] = 0;
}

/* --- arkiv.c: ensure_dir --- */
static int ensure_dir(ArcSt *a, const char *path)
{
    int i = arc_find(a, path);
    if (i >= 0) return a->e[i].isdir ? i : -1;
    char par[2048];
    parent_of(path, par, sizeof par);
    int p = ensure_dir(a, par);
    if (p < 0) return -1;
    i = ent_new(a, path, p, 1);
    if (i >= 0) a->e[i].synth = 1;
    return i;
}

/* --- arkiv.c: unlink_child --- */
static void unlink_child(ArcSt *a, int i)
{
    int p = a->e[i].parent;
    if (p < 0) return;
    int *pp = &a->e[p].first;
    while (*pp >= 0 && *pp != i) pp = &a->e[*pp].next;
    if (*pp == i) *pp = a->e[i].next;
    a->e[i].next = -1;
}

/* --- arkiv.c: table_free --- */
static void table_free(ArcSt *a)
{
    for (int i = 0; i < a->n; i++) {
        free(a->e[i].path);
        if (a->e[i].add) { DeleteFileW(a->e[i].add); free(a->e[i].add); }
    }
    free(a->e);
    free(a->hash);
    a->e = NULL;
    a->hash = NULL;
    a->n = a->cap = a->hcap = 0;
    for (int i = 0; i < a->nops; i++) { free(a->ops[i].a); free(a->ops[i].b); }
    free(a->ops);
    a->ops = NULL;
    a->nops = 0;
}

/* --- arkiv.c: table_init --- */
static void table_init(ArcSt *a)
{
    table_free(a);
    hash_rebuild(a);
    ent_new(a, "", -1, 1);
}

/* --- arkiv.c: op_add --- */
static void op_add(ArcSt *a, unsigned type, int idx, i64 t, const char *s1, const char *s2)
{
    a->ops = realloc(a->ops, sizeof(AOp) * (size_t)(a->nops + 1));
    AOp *o = &a->ops[a->nops++];
    o->type = type;
    o->idx = (unsigned)idx;
    o->t = t;
    o->a = xstrdup(s1 ? s1 : "");
    o->b = xstrdup(s2 ? s2 : "");
}
