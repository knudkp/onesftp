/*
 * OneSFTP - arkiv.c : arkiver som mapper (zip, 7z, rar, tar.gz, iso …) – lokalt og på servere
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Sikkerhedsmodel
 * ---------------
 * Et arkiv er fremmede data, og arkiv-kode er en klassisk angrebsvej (ZIP-bomber, sti-tricks,
 * fejl i dekomprimering). Derfor læser og skriver OneSFTP ALDRIG selv arkivets indhold:
 *
 *  - Al arkiv-kode (libarchive, zlib, bzip2, xz, zstd) køres i en separat hjælpeproces
 *    (OneSFTP.exe /arkiv-arbejder) i en Windows-sandkasse: AppContainer uden rettigheder
 *    (ingen netværk, ingen adgang til dine filer), ellers lav integritet med fratagne
 *    rettigheder. Kan ingen sandkasse startes, åbnes arkivet ikke.
 *  - Hjælpeprocessen sidder i et job-objekt: højst 1 proces (kan ikke starte andre programmer),
 *    hukommelsesloft, ingen udklipsholder/skrivebord, og den dræbes, når OneSFTP lukker.
 *  - Den ser kun de håndtag, vi giver den: et skrivebeskyttet håndtag til arkivet og (når der
 *    gemmes) et håndtag til den nye fil. Den kender ikke engang filnavnene.
 *  - Alt, hjælpeprocessen sender tilbage, behandles som fjendtligt: rammer har fast maksimal
 *    størrelse, stier renses (.., drevbogstaver, \\, kontroltegn), symbolske links og enheder
 *    vises ikke, udpakning stoppes, hvis en fil fylder mere end oplyst (ZIP-bombe).
 *  - Ændringer gemmes i en ny fil ved siden af originalen, kontrolleres (læses igen) og
 *    erstatter først derefter originalen. På en server uploades under et midlertidigt navn
 *    og byttes til sidst – fejler noget, er originalen urørt.
 */
#define LOG_CAT LC_FILE
#include "onesftp.h"
#include <aclapi.h>
#include <sddl.h>
#include <userenv.h>
#include <shlobj.h>
#ifndef LIBARCHIVE_STATIC
#define LIBARCHIVE_STATIC
#endif
#include <errno.h>
#include <archive.h>
#include <archive_entry.h>

#ifndef PROC_THREAD_ATTRIBUTE_CHILD_PROCESS_POLICY
#define PROC_THREAD_ATTRIBUTE_CHILD_PROCESS_POLICY 0x0002000EUL
#endif
#ifndef PROCESS_CREATION_CHILD_PROCESS_RESTRICTED
#define PROCESS_CREATION_CHILD_PROCESS_RESTRICTED 0x01
#endif

#define ARC_VER      "OneSFTP-arkiv 1"
#define MAXFRAME     (1024 * 1024 + 4096)  /* største ramme, vi tager imod */
#define DATACHUNK    (64 * 1024)
#define MAXENTRIES   1000000               /* poster i ét arkiv */
#define MAXHDRS      2000000
#define MAXPATH8     1000                  /* bytes pr. sti i arkivet */
#define MAXDEPTH     64
#define WORKER_MEM   (1536ull * 1024 * 1024)

/* rammetyper */
enum {
    FR_HELLO = 1, FR_OPEN, FR_PASS, FR_LIST, FR_EXTRACT, FR_BUILD, FR_OP, FR_COPY, FR_ADDDIR, FR_ADDFILE, FR_DATA, FR_END,
    FR_FINISH, FR_ENTRY, FR_ERR, FR_OK, FR_PROG, FR_QUIT
};
/* ændringer (FR_OP) */
enum { OP_DELIDX = 1, OP_RENPFX, OP_DELPFX, OP_MTIME };

#pragma pack(push, 1)
typedef struct FHdr { unsigned type, len; } FHdr;
typedef struct EntryMsg { unsigned idx, kind, mode, flags; u64 size; i64 mtime; } EntryMsg;   /* + navn (UTF-8) */
typedef struct EndMsg { unsigned hdrs, fmt, nfilt, filt[4]; } EndMsg;                          /* + formatnavn */
typedef struct ExtractMsg { unsigned idx; u64 cap; } ExtractMsg;
typedef struct BuildMsg { u64 out; unsigned fmt, nfilt, filt[4], fresh; } BuildMsg;   /* fresh: nyt arkiv uden original */
typedef struct OpMsg { unsigned type, idx; i64 t; unsigned alen; } OpMsg;                       /* + a + b */
typedef struct AddMsg { u64 size; i64 mtime; } AddMsg;                                          /* + navn */
#pragma pack(pop)

/* ===================================================================================
   Fælles: rensning af stier (bruges ens i begge processer, så ændringer rammer rigtigt)
   =================================================================================== */
/* "./a\\b//c" -> "a/b/c". -1 = afvist (.. , for lang, for dyb, ugyldige tegn) */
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

static int pfx_match(const char *path, const char *pfx)     /* path == pfx eller under pfx/ */
{
    size_t l = strlen(pfx);
    return !strncmp(path, pfx, l) && (path[l] == 0 || path[l] == '/');
}

static int fmt_writable(unsigned fmt)
{
    unsigned b = fmt & ARCHIVE_FORMAT_BASE_MASK;
    return b == ARCHIVE_FORMAT_ZIP || b == ARCHIVE_FORMAT_7ZIP || b == ARCHIVE_FORMAT_TAR;
}
static int filt_writable(unsigned f)
{
    return f == ARCHIVE_FILTER_GZIP || f == ARCHIVE_FILTER_BZIP2 || f == ARCHIVE_FILTER_XZ || f == ARCHIVE_FILTER_LZMA ||
           f == ARCHIVE_FILTER_ZSTD || f == ARCHIVE_FILTER_COMPRESS;
}

/* ===================================================================================
   HJÆLPEPROCESSEN (kører i sandkassen)
   =================================================================================== */
static HANDLE g_wp;                  /* rør til OneSFTP (dupleks) */
static HANDLE g_warc = INVALID_HANDLE_VALUE;
static char g_wpw[512];
static unsigned char *g_wbuf;        /* indgående ramme */

static int w_rawio(int wr, void *b, DWORD n)
{
    char *p = b;
    while (n) {
        DWORD k = 0;
        BOOL ok = wr ? WriteFile(g_wp, p, n, &k, NULL) : ReadFile(g_wp, p, n, &k, NULL);
        if (!ok || !k) ExitProcess(3);          /* OneSFTP er væk */
        p += k;
        n -= k;
    }
    return 0;
}
static void w_send(unsigned type, const void *a, unsigned alen, const void *b, unsigned blen)
{
    FHdr h = {type, alen + blen};
    w_rawio(1, &h, sizeof h);
    if (alen) w_rawio(1, (void *)a, alen);
    if (blen) w_rawio(1, (void *)b, blen);
}
static void w_err(const char *what, struct archive *a)
{
    char t[600];
    const char *e = a ? archive_error_string(a) : NULL;
    snprintf(t, sizeof t, "%s%s%s", what, e ? ": " : "", e ? e : "");
    w_send(FR_ERR, t, (unsigned)strlen(t), NULL, 0);
}
static unsigned w_recv(unsigned *len)
{
    FHdr h;
    w_rawio(0, &h, sizeof h);
    if (h.len > MAXFRAME) ExitProcess(4);
    if (h.len) w_rawio(0, g_wbuf, h.len);
    g_wbuf[h.len] = 0;
    *len = h.len;
    return h.type;
}

/* libarchive <-> håndtag */
typedef struct WIn { HANDLE h; char buf[DATACHUNK]; } WIn;
static la_ssize_t w_read_cb(struct archive *a, void *ud, const void **b)
{
    WIn *w = ud;
    DWORD n = 0;
    if (!ReadFile(w->h, w->buf, sizeof w->buf, &n, NULL)) { archive_set_error(a, EIO, "Læsefejl (%lu)", GetLastError()); return -1; }
    *b = w->buf;
    return (la_ssize_t)n;
}
static la_int64_t w_seek_cb(struct archive *a, void *ud, la_int64_t off, int whence)
{
    WIn *w = ud;
    LARGE_INTEGER li, np;
    li.QuadPart = off;
    DWORD m = whence == SEEK_SET ? FILE_BEGIN : whence == SEEK_CUR ? FILE_CURRENT : FILE_END;
    if (!SetFilePointerEx(w->h, li, &np, m)) return ARCHIVE_FATAL;
    (void)a;
    return np.QuadPart;
}
static la_int64_t w_skip_cb(struct archive *a, void *ud, la_int64_t req)
{
    WIn *w = ud;
    LARGE_INTEGER z = {0}, cur, sz;
    if (!SetFilePointerEx(w->h, z, &cur, FILE_CURRENT) || !GetFileSizeEx(w->h, &sz)) return 0;
    if (req > sz.QuadPart - cur.QuadPart) req = sz.QuadPart - cur.QuadPart;
    if (req <= 0) return 0;
    LARGE_INTEGER li;
    li.QuadPart = req;
    if (!SetFilePointerEx(w->h, li, NULL, FILE_CURRENT)) return 0;
    (void)a;
    return req;
}
typedef struct WOut { HANDLE h; } WOut;
static la_ssize_t w_write_cb(struct archive *a, void *ud, const void *b, size_t n)
{
    WOut *w = ud;
    const char *p = b;
    size_t left = n;
    while (left) {
        DWORD k = 0, want = left > (1u << 30) ? (1u << 30) : (DWORD)left;
        if (!WriteFile(w->h, p, want, &k, NULL) || !k) { archive_set_error(a, EIO, "Skrivefejl (%lu)", GetLastError()); return -1; }
        p += k;
        left -= k;
    }
    return (la_ssize_t)n;
}

static WIn g_win;
static struct archive *w_open_reader(void)
{
    if (g_warc == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER z = {0};
    SetFilePointerEx(g_warc, z, NULL, FILE_BEGIN);
    struct archive *a = archive_read_new();
    if (!a) return NULL;
    /* kun indbyggede formater og filtre – aldrig eksterne programmer */
    archive_read_support_filter_gzip(a);
    archive_read_support_filter_bzip2(a);
    archive_read_support_filter_xz(a);
    archive_read_support_filter_lzma(a);
    archive_read_support_filter_zstd(a);
    archive_read_support_filter_compress(a);
    archive_read_support_format_zip(a);
    archive_read_support_format_7zip(a);
    archive_read_support_format_rar(a);
    archive_read_support_format_rar5(a);
    archive_read_support_format_tar(a);
    archive_read_support_format_iso9660(a);
    archive_read_support_format_cab(a);
    archive_read_support_format_cpio(a);
    archive_read_support_format_lha(a);
    archive_read_support_format_ar(a);
    archive_read_support_format_raw(a);
    if (g_wpw[0]) archive_read_add_passphrase(a, g_wpw);
    g_win.h = g_warc;
    archive_read_set_read_callback(a, w_read_cb);
    archive_read_set_seek_callback(a, w_seek_cb);
    archive_read_set_skip_callback(a, w_skip_cb);
    archive_read_set_callback_data(a, &g_win);
    if (archive_read_open1(a) != ARCHIVE_OK) {
        w_err("Arkivet kan ikke åbnes", a);
        archive_read_free(a);
        return NULL;
    }
    return a;
}

static int w_next(struct archive *a, struct archive_entry **e)
{
    int r = archive_read_next_header(a, e);
    if (r == ARCHIVE_WARN) r = ARCHIVE_OK;
    return r;
}

static void w_entname(struct archive_entry *e, char *out, int cap)
{
    out[0] = 0;
    const wchar_t *w = archive_entry_pathname_w(e);
    if (w && WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cap, NULL, NULL) > 0) return;
    const char *u = archive_entry_pathname_utf8(e);
    if (!u) u = archive_entry_pathname(e);
    if (u) scpy(out, u, cap);
}

/* raw-format (fx en enkelt .gz) uden komprimering = ikke et arkiv */
static int w_bad_raw(struct archive *a)
{
    if ((archive_format(a) & ARCHIVE_FORMAT_BASE_MASK) != ARCHIVE_FORMAT_RAW) return 0;
    for (int i = 0; i < archive_filter_count(a); i++) if (archive_filter_code(a, i) != ARCHIVE_FILTER_NONE) return 0;
    return 1;
}

static void w_list(void)
{
    struct archive *a = w_open_reader();
    if (!a) return;
    struct archive_entry *e;
    unsigned idx = 0;
    char name[2048];
    la_int64_t lastprog = 0;
    int r;
    while ((r = w_next(a, &e)) == ARCHIVE_OK) {
        if (idx == 0 && w_bad_raw(a)) { w_send(FR_ERR, "Filen er ikke et kendt arkiv", 28, NULL, 0); archive_read_free(a); return; }
        if (idx >= MAXHDRS) { w_send(FR_ERR, "Arkivet har for mange poster", 28, NULL, 0); archive_read_free(a); return; }
        EntryMsg m;
        memset(&m, 0, sizeof m);
        m.idx = idx++;
        unsigned t = archive_entry_filetype(e);
        m.kind = t == AE_IFDIR ? 1 : (t == AE_IFREG && !archive_entry_hardlink(e)) ? 0 : 2;
        if ((archive_format(a) & ARCHIVE_FORMAT_BASE_MASK) == ARCHIVE_FORMAT_RAW) m.kind = 0;
        m.mode = archive_entry_perm(e);
        if (archive_entry_size_is_set(e) && archive_entry_size(e) >= 0) m.size = (u64)archive_entry_size(e);
        else m.flags |= 2;
        m.mtime = archive_entry_mtime_is_set(e) ? archive_entry_mtime(e) : 0;
        if (archive_entry_is_encrypted(e)) m.flags |= 1;
        w_entname(e, name, sizeof name);
        if (m.kind != 2) w_send(FR_ENTRY, &m, sizeof m, name, (unsigned)strlen(name));
        la_int64_t pos = archive_filter_bytes(a, -1);
        if (pos - lastprog > 4 * 1024 * 1024) { lastprog = pos; u64 p = (u64)pos; w_send(FR_PROG, &p, sizeof p, NULL, 0); }
        archive_read_data_skip(a);
    }
    if (r != ARCHIVE_EOF) {
        if (idx == 0) w_err("Arkivet kan ikke læses", a);
        else w_err("Arkivet er beskadiget", a);
        archive_read_free(a);
        return;
    }
    EndMsg m;
    memset(&m, 0, sizeof m);
    m.hdrs = idx;
    m.fmt = (unsigned)archive_format(a);
    for (int i = 0; i < archive_filter_count(a) && m.nfilt < 4; i++) {
        int c = archive_filter_code(a, i);
        if (c != ARCHIVE_FILTER_NONE) m.filt[m.nfilt++] = (unsigned)c;
    }
    const char *fn = archive_format_name(a);
    if (!fn) fn = "?";
    w_send(FR_END, &m, sizeof m, fn, (unsigned)strlen(fn));
    archive_read_free(a);
}

/* sekventiel læser: næste udpakning af en senere post fortsætter, i stedet for at starte forfra */
static struct archive *g_wr;
static int g_wridx = -1;

static void w_extract(const ExtractMsg *x)
{
    struct archive_entry *e = NULL;
    if (!g_wr || (int)x->idx <= g_wridx) {
        if (g_wr) archive_read_free(g_wr);
        g_wridx = -1;
        g_wr = w_open_reader();
        if (!g_wr) return;
    }
    int r = ARCHIVE_OK;
    while (g_wridx < (int)x->idx) {
        r = w_next(g_wr, &e);
        if (r != ARCHIVE_OK) break;
        g_wridx++;
    }
    if (r != ARCHIVE_OK || !e) {
        w_err("Filen findes ikke i arkivet", g_wr);
        archive_read_free(g_wr);
        g_wr = NULL;
        g_wridx = -1;
        return;
    }
    static char buf[DATACHUNK];
    u64 total = 0;
    for (;;) {
        la_ssize_t n = archive_read_data(g_wr, buf, sizeof buf);
        if (n == 0) break;
        if (n < 0) {
            w_err("Udpakningen fejlede", g_wr);
            archive_read_free(g_wr);
            g_wr = NULL;
            g_wridx = -1;
            return;
        }
        total += (u64)n;
        if (total > x->cap) {             /* fylder mere end oplyst: ZIP-bombe eller beskadiget */
            w_send(FR_ERR, "Filen fylder mere end oplyst i arkivet (mulig ZIP-bombe) – stoppet", 70, NULL, 0);
            archive_read_free(g_wr);
            g_wr = NULL;
            g_wridx = -1;
            return;
        }
        w_send(FR_DATA, buf, (unsigned)n, NULL, 0);
    }
    w_send(FR_END, &total, sizeof total, NULL, 0);
}

/* ----- gem: nyt arkiv = originalen (med ændringer) + tilføjede filer ----- */
typedef struct WOp { unsigned type, idx; i64 t; char *a, *b; } WOp;
static WOp *g_wops;
static int g_nwops;
static struct archive *g_ww;
static WOut g_wwo;
static unsigned g_wwritten, g_wfmt, g_wfresh;
static char g_wwerr[600];

static void w_build_reset(void)
{
    for (int i = 0; i < g_nwops; i++) { free(g_wops[i].a); free(g_wops[i].b); }
    free(g_wops);
    g_wops = NULL;
    g_nwops = 0;
    if (g_ww) archive_write_free(g_ww);
    g_ww = NULL;
    if (g_wwo.h) CloseHandle(g_wwo.h);
    g_wwo.h = NULL;
    g_wwritten = 0;
    g_wwerr[0] = 0;
}

static void w_build_err(const char *what, struct archive *a)
{
    if (g_wwerr[0]) return;
    const char *e = a ? archive_error_string(a) : NULL;
    snprintf(g_wwerr, sizeof g_wwerr, "%s%s%s", what, e ? ": " : "", e ? e : "");
}

static int w_build_start(const BuildMsg *b)
{
    w_build_reset();
    g_wwo.h = (HANDLE)(uintptr_t)b->out;
    g_wfmt = b->fmt;
    g_wfresh = b->fresh;
    if (!fmt_writable(b->fmt) || b->nfilt > 1) { w_build_err("Formatet kan ikke skrives", NULL); return -1; }
    g_ww = archive_write_new();
    unsigned base = b->fmt & ARCHIVE_FORMAT_BASE_MASK;
    int r = base == ARCHIVE_FORMAT_ZIP ? archive_write_set_format_zip(g_ww)
          : base == ARCHIVE_FORMAT_7ZIP ? archive_write_set_format_7zip(g_ww)
          : archive_write_set_format_pax_restricted(g_ww);
    if (r == ARCHIVE_OK && base == ARCHIVE_FORMAT_ZIP) archive_write_set_options(g_ww, "zip:hdrcharset=UTF-8");
    archive_write_set_bytes_in_last_block(g_ww, 1);   /* ingen nul-udfyldning efter fx zstd (ellers ulæseligt) */
    for (unsigned i = 0; r == ARCHIVE_OK && i < b->nfilt; i++) {
        switch (b->filt[i]) {
        case ARCHIVE_FILTER_GZIP: r = archive_write_add_filter_gzip(g_ww); break;
        case ARCHIVE_FILTER_BZIP2: r = archive_write_add_filter_bzip2(g_ww); break;
        case ARCHIVE_FILTER_XZ: r = archive_write_add_filter_xz(g_ww); break;
        case ARCHIVE_FILTER_LZMA: r = archive_write_add_filter_lzma(g_ww); break;
        case ARCHIVE_FILTER_ZSTD: r = archive_write_add_filter_zstd(g_ww); break;
        case ARCHIVE_FILTER_COMPRESS: r = archive_write_add_filter_compress(g_ww); break;
        default: r = ARCHIVE_FATAL;
        }
    }
    if (r != ARCHIVE_OK || archive_write_open2(g_ww, &g_wwo, NULL, w_write_cb, NULL, NULL) != ARCHIVE_OK) {
        w_build_err("Det nye arkiv kan ikke oprettes", g_ww);
        return -1;
    }
    return 0;
}

static int w_write_hdr(struct archive_entry *e, const char *norm)
{
    int zip = (g_wfmt & ARCHIVE_FORMAT_BASE_MASK) == ARCHIVE_FORMAT_ZIP;
    int mt = zip && g_wwritten == 0 && norm && !strcmp(norm, "mimetype");   /* ODF/EPUB: ukomprimeret og først */
    if (mt) archive_write_zip_set_compression_store(g_ww);
    int r = archive_write_header(g_ww, e);
    if (mt) archive_write_zip_set_compression_deflate(g_ww);
    if (r < ARCHIVE_WARN) { w_build_err("Kan ikke skrive i det nye arkiv", g_ww); return -1; }
    g_wwritten++;
    return 0;
}

static void w_build_copy(void)
{
    if (g_wwerr[0]) { w_send(FR_ERR, g_wwerr, (unsigned)strlen(g_wwerr), NULL, 0); return; }
    if (g_wfresh) { w_send(FR_OK, &g_wwritten, sizeof g_wwritten, NULL, 0); return; }   /* nyt arkiv: intet at kopiere */
    struct archive *r = w_open_reader();
    if (!r) { w_build_err("Originalen kan ikke læses", NULL); return; }
    struct archive_entry *e;
    unsigned idx = 0;
    int rc;
    static char buf[DATACHUNK];
    char name[2048], norm[2048];
    u64 done = 0, lastprog = 0;
    while ((rc = w_next(r, &e)) == ARCHIVE_OK) {
        unsigned my = idx++;
        int del = 0, renamed = 0, mtset = 0;
        i64 mt = 0;
        w_entname(e, name, sizeof name);
        int okn = arc_norm(name, norm, sizeof norm) == 0;
        for (int i = 0; i < g_nwops && !del; i++) {
            WOp *o = &g_wops[i];
            switch (o->type) {
            case OP_DELIDX: if (o->idx == my) del = 1; break;
            case OP_MTIME: if (o->idx == my) { mtset = 1; mt = o->t; } break;
            case OP_DELPFX: if (okn && pfx_match(norm, o->a)) del = 1; break;
            case OP_RENPFX:
                if (okn && pfx_match(norm, o->a)) {
                    char t[2048];
                    snprintf(t, sizeof t, "%s%s", o->b, norm + strlen(o->a));
                    scpy(norm, t, sizeof norm);
                    renamed = 1;
                }
                break;
            }
        }
        if (del) { archive_read_data_skip(r); continue; }
        struct archive_entry *ne = archive_entry_clone(e);
        if (!ne) { w_build_err("Ikke nok hukommelse", NULL); break; }
        if (renamed) {
            int wl = MultiByteToWideChar(CP_UTF8, 0, norm, -1, NULL, 0);
            wchar_t *w = calloc((size_t)wl + 2, sizeof(wchar_t));
            MultiByteToWideChar(CP_UTF8, 0, norm, -1, w, wl);
            if (archive_entry_filetype(ne) == AE_IFDIR) wcscat(w, L"/");
            archive_entry_copy_pathname_w(ne, w);
            free(w);
        }
        if (mtset) archive_entry_set_mtime(ne, (time_t)mt, 0);
        if (w_write_hdr(ne, okn ? norm : NULL)) { archive_entry_free(ne); break; }
        archive_entry_free(ne);
        int failed = 0;
        for (;;) {
            la_ssize_t n = archive_read_data(r, buf, sizeof buf);
            if (n == 0) break;
            if (n < 0) { w_build_err("Originalen kunne ikke læses", r); failed = 1; break; }
            if (archive_write_data(g_ww, buf, (size_t)n) < 0) { w_build_err("Skrivefejl", g_ww); failed = 1; break; }
            done += (u64)n;
            if (done - lastprog > 2 * 1024 * 1024) { lastprog = done; w_send(FR_PROG, &done, sizeof done, NULL, 0); }
        }
        if (failed) break;
    }
    if (!g_wwerr[0] && rc != ARCHIVE_EOF) w_build_err("Originalen er beskadiget", r);
    archive_read_free(r);
    if (g_wwerr[0]) w_send(FR_ERR, g_wwerr, (unsigned)strlen(g_wwerr), NULL, 0);
    else w_send(FR_OK, &g_wwritten, sizeof g_wwritten, NULL, 0);
}

static struct archive_entry *w_new_entry(const char *name8, int isdir, u64 size, i64 mtime)
{
    char norm[2048];
    if (arc_norm(name8, norm, sizeof norm)) return NULL;
    int wl = MultiByteToWideChar(CP_UTF8, 0, norm, -1, NULL, 0);
    wchar_t *w = calloc((size_t)wl + 2, sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, 0, norm, -1, w, wl);
    if (isdir) wcscat(w, L"/");
    struct archive_entry *e = archive_entry_new();
    archive_entry_copy_pathname_w(e, w);
    free(w);
    archive_entry_set_filetype(e, isdir ? AE_IFDIR : AE_IFREG);
    archive_entry_set_perm(e, isdir ? 0755 : 0644);
    archive_entry_set_size(e, isdir ? 0 : (la_int64_t)size);
    archive_entry_set_mtime(e, (time_t)(mtime > 0 ? mtime : (i64)time(NULL)), 0);
    return e;
}

static void w_loop(void)
{
    char hello[] = ARC_VER;
    w_send(FR_HELLO, hello, (unsigned)strlen(hello), NULL, 0);
    int in_add = 0;            /* modtager data til en tilføjet fil */
    u64 add_left = 0;
    for (;;) {
        unsigned len, t = w_recv(&len);
        switch (t) {
        case FR_QUIT: ExitProcess(0);
        case FR_OPEN: {
            if (len < sizeof(u64)) ExitProcess(5);
            u64 hv;
            memcpy(&hv, g_wbuf, sizeof hv);
            if (g_wr) { archive_read_free(g_wr); g_wr = NULL; g_wridx = -1; }
            if (g_warc != INVALID_HANDLE_VALUE) CloseHandle(g_warc);
            g_warc = (HANDLE)(uintptr_t)hv;
            LARGE_INTEGER sz;
            if (!GetFileSizeEx(g_warc, &sz)) { g_warc = INVALID_HANDLE_VALUE; w_send(FR_ERR, "Ugyldigt håndtag", 17, NULL, 0); break; }
            w_send(FR_OK, NULL, 0, NULL, 0);
            break;
        }
        case FR_PASS:
            SecureZeroMemory(g_wpw, sizeof g_wpw);
            scpy(g_wpw, (char *)g_wbuf, sizeof g_wpw);
            SecureZeroMemory(g_wbuf, len);
            if (g_wr) { archive_read_free(g_wr); g_wr = NULL; g_wridx = -1; }
            w_send(FR_OK, NULL, 0, NULL, 0);
            break;
        case FR_LIST: w_list(); break;
        case FR_EXTRACT:
            if (len < sizeof(ExtractMsg)) ExitProcess(5);
            w_extract((const ExtractMsg *)g_wbuf);
            break;
        case FR_BUILD:
            if (len < sizeof(BuildMsg)) ExitProcess(5);
            w_build_start((const BuildMsg *)g_wbuf);    /* svar først ved FR_COPY */
            break;
        case FR_OP: {
            if (len < sizeof(OpMsg)) ExitProcess(5);
            OpMsg m;
            memcpy(&m, g_wbuf, sizeof m);
            if (m.alen > len - sizeof m) ExitProcess(5);
            g_wops = realloc(g_wops, sizeof(WOp) * (size_t)(g_nwops + 1));
            WOp *o = &g_wops[g_nwops++];
            o->type = m.type;
            o->idx = m.idx;
            o->t = m.t;
            o->a = calloc(m.alen + 1, 1);
            memcpy(o->a, g_wbuf + sizeof m, m.alen);
            o->b = xstrdup((char *)g_wbuf + sizeof m + m.alen);
            break;
        }
        case FR_COPY: w_build_copy(); break;
        case FR_ADDDIR: {
            if (len < sizeof(AddMsg) || !g_ww || g_wwerr[0]) break;
            AddMsg m;
            memcpy(&m, g_wbuf, sizeof m);
            struct archive_entry *e = w_new_entry((char *)g_wbuf + sizeof m, 1, 0, m.mtime);
            if (!e) { w_build_err("Ugyldigt mappenavn", NULL); break; }
            w_write_hdr(e, NULL);
            archive_entry_free(e);
            break;
        }
        case FR_ADDFILE: {
            if (len < sizeof(AddMsg)) ExitProcess(5);
            AddMsg m;
            memcpy(&m, g_wbuf, sizeof m);
            in_add = 1;
            add_left = m.size;
            if (!g_ww || g_wwerr[0]) break;
            struct archive_entry *e = w_new_entry((char *)g_wbuf + sizeof m, 0, m.size, m.mtime);
            if (!e) { w_build_err("Ugyldigt filnavn", NULL); break; }
            char norm[2048];
            arc_norm((char *)g_wbuf + sizeof m, norm, sizeof norm);
            w_write_hdr(e, norm);
            archive_entry_free(e);
            break;
        }
        case FR_DATA:
            if (!in_add) ExitProcess(5);
            if (len > add_left) { w_build_err("For mange data til filen", NULL); add_left = 0; break; }
            add_left -= len;
            if (g_ww && !g_wwerr[0] && archive_write_data(g_ww, g_wbuf, len) < 0) w_build_err("Skrivefejl", g_ww);
            break;
        case FR_END:
            if (in_add && add_left) w_build_err("Filen blev kortere undervejs", NULL);
            in_add = 0;
            break;
        case FR_FINISH:
            if (g_ww && !g_wwerr[0] && archive_write_close(g_ww) != ARCHIVE_OK) w_build_err("Det nye arkiv kunne ikke afsluttes", g_ww);
            if (g_wwo.h && !g_wwerr[0] && !FlushFileBuffers(g_wwo.h)) w_build_err("Det nye arkiv kunne ikke gemmes", NULL);
            if (!g_ww && !g_wwerr[0]) w_build_err("Intet arkiv under opbygning", NULL);
            {
                /* luk den nye fil, FØR vi svarer – ellers er den stadig låst, når OneSFTP kontrollerer den */
                char e[sizeof g_wwerr];
                unsigned wn = g_wwritten;
                scpy(e, g_wwerr, sizeof e);
                w_build_reset();
                if (e[0]) w_send(FR_ERR, e, (unsigned)strlen(e), NULL, 0);
                else w_send(FR_OK, &wn, sizeof wn, NULL, 0);
            }
            break;
        default: ExitProcess(6);
        }
    }
}

int arc_worker_main(void)
{
    /* yderligere hærdning indefra (gælder også, hvis Windows ikke tog imod dem ved start) */
    PROCESS_MITIGATION_DYNAMIC_CODE_POLICY dc;
    memset(&dc, 0, sizeof dc);
    dc.ProhibitDynamicCode = 1;
    SetProcessMitigationPolicy(ProcessDynamicCodePolicy, &dc, sizeof dc);
    PROCESS_MITIGATION_STRICT_HANDLE_CHECK_POLICY sh;
    memset(&sh, 0, sizeof sh);
    sh.RaiseExceptionOnInvalidHandleReference = 1;
    sh.HandleExceptionsPermanentlyEnabled = 1;
    SetProcessMitigationPolicy(ProcessStrictHandleCheckPolicy, &sh, sizeof sh);
    PROCESS_MITIGATION_BINARY_SIGNATURE_POLICY sp;       /* kun DLL'er signeret af Microsoft */
    memset(&sp, 0, sizeof sp);
    sp.MicrosoftSignedOnly = 1;
    SetProcessMitigationPolicy(ProcessSignaturePolicy, &sp, sizeof sp);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    g_wp = GetStdHandle(STD_INPUT_HANDLE);
    if (!g_wp || g_wp == INVALID_HANDLE_VALUE) return 2;
    g_wbuf = malloc(MAXFRAME + 1);
    if (!g_wbuf) return 2;
    w_loop();
    return 0;
}

/* ===================================================================================
   ONESFTP-SIDEN
   =================================================================================== */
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

typedef struct ARd { int kind; HANDLE h; ArcSt *a; unsigned char *buf; unsigned bn, bp; int done; } ARd;
typedef struct AWr { HANDLE h; wchar_t tmp[MAX_PATH]; char path[1024]; u64 n; } AWr;

static const FsOps g_arcOps;
static volatile LONG g_arcCnt;

static ArcSt *ARC(Conn *c) { return c && c->isarchive ? (ArcSt *)c->priv : NULL; }

/* ---------- tabel ---------- */
static unsigned hstr(const char *s)
{
    unsigned h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}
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
static void parent_of(const char *path, char *out, size_t cap)
{
    scpy(out, path, cap);
    char *s = strrchr(out, '/');
    if (s) *s = 0;
    else out[0] = 0;
}
/* sørg for at mappen findes (laves som "afledt", hvis arkivet ikke selv har en post for den) */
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
static void unlink_child(ArcSt *a, int i)
{
    int p = a->e[i].parent;
    if (p < 0) return;
    int *pp = &a->e[p].first;
    while (*pp >= 0 && *pp != i) pp = &a->e[*pp].next;
    if (*pp == i) *pp = a->e[i].next;
    a->e[i].next = -1;
}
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
static void table_init(ArcSt *a)
{
    table_free(a);
    hash_rebuild(a);
    ent_new(a, "", -1, 1);
}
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

/* ---------- hjælpeprocessen: start, sandkasse, rammer ---------- */
static void wk_kill(ArcSt *a)
{
    if (a->proc) { TerminateProcess(a->proc, 1); WaitForSingleObject(a->proc, 2000); CloseHandle(a->proc); }
    if (a->job) CloseHandle(a->job);
    if (a->pipe) CloseHandle(a->pipe);
    if (a->ev) CloseHandle(a->ev);
    a->proc = a->job = a->pipe = a->ev = NULL;
    a->wokay = 0;
    a->streaming = 0;
}

/* -1 fejl, -2 afbrudt. timeout_ms 0 = vent (afbryd-knappen virker altid) */
static int wk_io(ArcSt *a, int wr, void *buf, DWORD n, DWORD timeout_ms)
{
    char *p = buf;
    ULONGLONG t0 = GetTickCount64();
    while (n) {
        OVERLAPPED ov;
        memset(&ov, 0, sizeof ov);
        ov.hEvent = a->ev;
        ResetEvent(a->ev);
        BOOL ok = wr ? WriteFile(a->pipe, p, n, NULL, &ov) : ReadFile(a->pipe, p, n, NULL, &ov);
        if (!ok && GetLastError() != ERROR_IO_PENDING) { wk_kill(a); return -1; }
        for (;;) {
            HANDLE hs[2] = {a->ev, a->proc};
            DWORD w = WaitForMultipleObjects(2, hs, FALSE, 200);
            if (w == WAIT_OBJECT_0) break;
            int die = w == WAIT_OBJECT_0 + 1 || w == WAIT_FAILED;
            if (die && WaitForSingleObject(a->ev, 50) == WAIT_OBJECT_0) break;   /* sidste data kom lige før */
            int cancel = CANCELLED(), tmo = timeout_ms && GetTickCount64() - t0 > timeout_ms;
            if (die || cancel || tmo) {
                CancelIoEx(a->pipe, &ov);
                DWORD x;
                GetOverlappedResult(a->pipe, &ov, &x, TRUE);
                wk_kill(a);
                return cancel && !die ? -2 : -1;
            }
        }
        DWORD got = 0;
        if (!GetOverlappedResult(a->pipe, &ov, &got, FALSE) || !got) { wk_kill(a); return -1; }
        p += got;
        n -= got;
    }
    return 0;
}
static int wk_send(ArcSt *a, unsigned type, const void *x, unsigned xl, const void *y, unsigned yl)
{
    if (!a->pipe) return -1;
    if (xl + yl > MAXFRAME) return -1;
    FHdr h = {type, xl + yl};
    if (wk_io(a, 1, &h, sizeof h, 0)) return -1;
    if (xl && wk_io(a, 1, (void *)x, xl, 0)) return -1;
    if (yl && wk_io(a, 1, (void *)y, yl, 0)) return -1;
    return 0;
}
/* modtag én ramme i buf (MAXFRAME+1). Returnerer typen, -1 fejl, -2 afbrudt */
static int wk_recv(ArcSt *a, unsigned char *buf, unsigned *len, DWORD timeout_ms)
{
    if (!a->pipe) return -1;
    FHdr h;
    int r = wk_io(a, 0, &h, sizeof h, timeout_ms);
    if (r) return r;
    if (h.len > MAXFRAME || h.type == 0 || h.type > FR_QUIT) {            /* hjælpeprocessen opfører sig forkert */
        applogx(LC_SECURITY, LOG_ERR, "Arkiv-hjælpeprocessen sendte ugyldige data – stoppet");
        wk_kill(a);
        return -1;
    }
    if (h.len && (r = wk_io(a, 0, buf, h.len, timeout_ms))) return r;
    buf[h.len] = 0;
    *len = h.len;
    return (int)h.type;
}

typedef HRESULT(WINAPI *PCreateACP)(PCWSTR, PCWSTR, PCWSTR, PSID_AND_ATTRIBUTES, DWORD, PSID *);
typedef HRESULT(WINAPI *PDeriveAC)(PCWSTR, PSID *);
typedef HRESULT(WINAPI *PACFolder)(PCWSTR, PWSTR *);

static PSID ac_sid(wchar_t *tempdir, int cap)
{
    static PSID sid;
    static wchar_t tdir[MAX_PATH];
    static int tried;
    if (!tried) {
        tried = 1;
        HMODULE ue = LoadLibraryExW(L"userenv.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        PCreateACP cr = ue ? (PCreateACP)(void *)GetProcAddress(ue, "CreateAppContainerProfile") : NULL;
        PDeriveAC dv = ue ? (PDeriveAC)(void *)GetProcAddress(ue, "DeriveAppContainerSidFromAppContainerName") : NULL;
        PACFolder fo = ue ? (PACFolder)(void *)GetProcAddress(ue, "GetAppContainerFolderPath") : NULL;
        const wchar_t *nm = L"OneSFTP.Arkivsandkasse";
        if (cr && dv) {
            HRESULT hr = cr(nm, L"OneSFTP – arkiver", L"Isoleret læsning og skrivning af arkiver for OneSFTP", NULL, 0, &sid);
            if (FAILED(hr)) { sid = NULL; if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS) && FAILED(dv(nm, &sid))) sid = NULL; }
        }
        if (sid && fo) {
            LPWSTR ss = NULL, fp = NULL;
            if (ConvertSidToStringSidW(sid, &ss) && SUCCEEDED(fo(ss, &fp)) && fp) {
                _snwprintf(tdir, MAX_PATH, L"%s\\Temp", fp);
                tdir[MAX_PATH - 1] = 0;
                CreateDirectoryW(tdir, NULL);
                CoTaskMemFree(fp);
            }
            if (ss) LocalFree(ss);
        }
    }
    wcpy(tempdir, tdir, cap);
    return sid;
}

/* AppContainer'en må læse og køre selve OneSFTP.exe (ligger den i Program Files, kan den allerede) */
static int ac_grant_exe(const wchar_t *exe, PSID sid)
{
    PACL old = NULL, nw = NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    if (GetNamedSecurityInfoW(exe, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &old, NULL, &sd) != ERROR_SUCCESS) return -1;
    EXPLICIT_ACCESSW ea;
    memset(&ea, 0, sizeof ea);
    ea.grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE;
    ea.grfAccessMode = GRANT_ACCESS;
    ea.grfInheritance = NO_INHERITANCE;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    ea.Trustee.ptstrName = (LPWSTR)sid;
    int r = -1;
    if (SetEntriesInAclW(1, &ea, old, &nw) == ERROR_SUCCESS &&
        SetNamedSecurityInfoW((LPWSTR)exe, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, nw, NULL) == ERROR_SUCCESS) r = 0;
    if (nw) LocalFree(nw);
    if (sd) LocalFree(sd);
    return r;
}

static HANDLE low_token(void)
{
    HANDLE tok = NULL, rt = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &tok)) return NULL;
    /* administratorer kun som "nægt"; alle rettigheder (undtagen at gå gennem mapper) fjernes */
    SID_AND_ATTRIBUTES dis[1];
    BYTE adm[SECURITY_MAX_SID_SIZE];
    DWORD as = sizeof adm;
    int nd = 0;
    if (CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, adm, &as)) { dis[0].Sid = adm; dis[0].Attributes = 0; nd = 1; }
    if (!CreateRestrictedToken(tok, DISABLE_MAX_PRIVILEGE, (DWORD)nd, nd ? dis : NULL, 0, NULL, 0, NULL, &rt)) { CloseHandle(tok); return NULL; }
    CloseHandle(tok);
    BYTE low[SECURITY_MAX_SID_SIZE];
    DWORD ls = sizeof low;
    if (CreateWellKnownSid(WinLowLabelSid, NULL, low, &ls)) {
        TOKEN_MANDATORY_LABEL tml;
        tml.Label.Sid = low;
        tml.Label.Attributes = SE_GROUP_INTEGRITY;
        if (!SetTokenInformation(rt, TokenIntegrityLevel, &tml, sizeof tml + GetLengthSid(low))) { CloseHandle(rt); return NULL; }
    }
    return rt;
}

static int wk_handshake(ArcSt *a)
{
    unsigned char *b = malloc(MAXFRAME + 1);
    unsigned l = 0;
    int t = wk_recv(a, b, &l, 15000);
    int ok = t == FR_HELLO && l == strlen(ARC_VER) && !memcmp(b, ARC_VER, l);
    free(b);
    return ok ? 0 : -1;
}

/* mode 0 = AppContainer, 1 = lav integritet */
static int wk_spawn(ArcSt *a, int mode)
{
    static volatile LONG cnt;
    wchar_t name[128], exe[MAX_PATH], sys[MAX_PATH], tdir[MAX_PATH] = L"";
    unsigned rnd[2] = {0, 0};
    BCryptGenRandom(NULL, (PUCHAR)rnd, sizeof rnd, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    _snwprintf(name, 128, L"\\\\.\\pipe\\OneSFTP-arkiv-%lu-%ld-%08x%08x", (unsigned long)GetCurrentProcessId(),
               InterlockedIncrement(&cnt), rnd[0], rnd[1]);
    name[127] = 0;
    if (!GetModuleFileNameW(NULL, exe, MAX_PATH) || !GetSystemDirectoryW(sys, MAX_PATH)) return -1;
    PSID sid = NULL;
    if (mode == 0) {
        sid = ac_sid(tdir, MAX_PATH);
        if (!sid) return -1;
    } else {
        wchar_t *ll = NULL;
        if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_LocalAppDataLow, 0, NULL, &ll)) && ll) {
            _snwprintf(tdir, MAX_PATH, L"%s\\OneSFTP-arkiv", ll);
            tdir[MAX_PATH - 1] = 0;
            CreateDirectoryW(tdir, NULL);
            CoTaskMemFree(ll);
        }
    }
    HANDLE srv = CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                  PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 20, 1 << 20, 0, NULL);
    if (srv == INVALID_HANDLE_VALUE) return -1;
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
    HANDLE cli = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, &sa, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
    if (cli == INVALID_HANDLE_VALUE) { CloseHandle(srv); return -1; }
    /* kun det absolut nødvendige i miljøet */
    wchar_t env[2 * MAX_PATH + 200];
    int eo = 0;
    eo += _snwprintf(env + eo, 200, L"SystemRoot=%.*s", (int)(wcsrchr(sys, L'\\') ? wcsrchr(sys, L'\\') - sys : 0), sys) + 1;
    if (tdir[0]) {
        eo += _snwprintf(env + eo, MAX_PATH + 10, L"TEMP=%s", tdir) + 1;
        eo += _snwprintf(env + eo, MAX_PATH + 10, L"TMP=%s", tdir) + 1;
    }
    env[eo] = 0;

    SIZE_T asz = 0;
    InitializeProcThreadAttributeList(NULL, 4, 0, &asz);
    LPPROC_THREAD_ATTRIBUTE_LIST al = malloc(asz);
    InitializeProcThreadAttributeList(al, 4, 0, &asz);
    HANDLE inh[1] = {cli};
    UpdateProcThreadAttribute(al, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inh, sizeof inh, NULL, NULL);
    SECURITY_CAPABILITIES sc;
    memset(&sc, 0, sizeof sc);
    sc.AppContainerSid = sid;
    if (mode == 0) UpdateProcThreadAttribute(al, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &sc, sizeof sc, NULL, NULL);
    DWORD cp = PROCESS_CREATION_CHILD_PROCESS_RESTRICTED;
    UpdateProcThreadAttribute(al, 0, PROC_THREAD_ATTRIBUTE_CHILD_PROCESS_POLICY, &cp, sizeof cp, NULL, NULL);
    DWORD64 mp = PROCESS_CREATION_MITIGATION_POLICY_DEP_ENABLE | PROCESS_CREATION_MITIGATION_POLICY_SEHOP_ENABLE |
                 PROCESS_CREATION_MITIGATION_POLICY_HEAP_TERMINATE_ALWAYS_ON |
                 PROCESS_CREATION_MITIGATION_POLICY_BOTTOM_UP_ASLR_ALWAYS_ON |
                 PROCESS_CREATION_MITIGATION_POLICY_HIGH_ENTROPY_ASLR_ALWAYS_ON |
                 PROCESS_CREATION_MITIGATION_POLICY_STRICT_HANDLE_CHECKS_ALWAYS_ON |
                 PROCESS_CREATION_MITIGATION_POLICY_EXTENSION_POINT_DISABLE_ALWAYS_ON |
                 PROCESS_CREATION_MITIGATION_POLICY_PROHIBIT_DYNAMIC_CODE_ALWAYS_ON |
                 PROCESS_CREATION_MITIGATION_POLICY_FONT_DISABLE_ALWAYS_ON |
                 PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_REMOTE_ALWAYS_ON |
                 PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_LOW_LABEL_ALWAYS_ON |
                 PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_PREFER_SYSTEM32_ALWAYS_ON;
    UpdateProcThreadAttribute(al, 0, PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY, &mp, sizeof mp, NULL, NULL);

    STARTUPINFOEXW si;
    memset(&si, 0, sizeof si);
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = cli;
    si.StartupInfo.hStdOutput = cli;
    si.StartupInfo.hStdError = NULL;
    si.lpAttributeList = al;
    wchar_t cmd[MAX_PATH + 40];
    _snwprintf(cmd, MAX_PATH + 40, L"\"%s\" /arkiv-arbejder", exe);
    cmd[MAX_PATH + 39] = 0;
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);
    DWORD fl = EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW;
    BOOL ok;
    if (mode == 0) {
        ok = CreateProcessW(exe, cmd, NULL, NULL, TRUE, fl, env, sys, &si.StartupInfo, &pi);
        if (!ok && GetLastError() == ERROR_ACCESS_DENIED && !ac_grant_exe(exe, sid))
            ok = CreateProcessW(exe, cmd, NULL, NULL, TRUE, fl, env, sys, &si.StartupInfo, &pi);
    } else {
        HANDLE rt = low_token();
        ok = rt && CreateProcessAsUserW(rt, exe, cmd, NULL, NULL, TRUE, fl, env, sys, &si.StartupInfo, &pi);
        if (rt) CloseHandle(rt);
    }
    DeleteProcThreadAttributeList(al);
    free(al);
    CloseHandle(cli);
    if (!ok) { CloseHandle(srv); return -1; }
    HANDLE job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
    memset(&li, 0, sizeof li);
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
                                          JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    li.BasicLimitInformation.ActiveProcessLimit = 1;
    li.ProcessMemoryLimit = (SIZE_T)WORKER_MEM;
    JOBOBJECT_BASIC_UI_RESTRICTIONS ui = {JOB_OBJECT_UILIMIT_ALL};
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li) ||
        !SetInformationJobObject(job, JobObjectBasicUIRestrictions, &ui, sizeof ui) || !AssignProcessToJobObject(job, pi.hProcess)) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        if (job) CloseHandle(job);
        CloseHandle(srv);
        return -1;
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    a->proc = pi.hProcess;
    a->job = job;
    a->pipe = srv;
    a->ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (wk_handshake(a)) { wk_kill(a); return -1; }
    a->sandbox = mode == 0 ? "AppContainer" : "lav integritet";
    return 0;
}

/* start hjælpeprocessen og giv den arkivet */
static int wk_ensure(ArcSt *a)
{
    if (a->wokay && a->proc && WaitForSingleObject(a->proc, 0) == WAIT_TIMEOUT) return 0;
    wk_kill(a);
    if (wk_spawn(a, 0) && wk_spawn(a, 1))
        return conn_err(a->self, "Arkivet kan ikke åbnes sikkert: hjælpeprocessen kunne ikke startes i en sandkasse");
    if (!a->hfile) { a->wokay = 1; return 0; }          /* nyt arkiv: der er intet at læse endnu */
    HANDLE dup = NULL;
    if (!DuplicateHandle(GetCurrentProcess(), a->hfile, a->proc, &dup, GENERIC_READ, FALSE, 0)) {
        wk_kill(a);
        return conn_err(a->self, "Arkivet kunne ikke gives til hjælpeprocessen (fejl %lu)", GetLastError());
    }
    u64 hv = (u64)(uintptr_t)dup;
    unsigned char *b = malloc(MAXFRAME + 1);
    unsigned l;
    int t = wk_send(a, FR_OPEN, &hv, sizeof hv, NULL, 0) ? -1 : wk_recv(a, b, &l, 30000);
    if (t == FR_OK && a->havepw) {
        t = wk_send(a, FR_PASS, a->pw, (unsigned)strlen(a->pw) + 1, NULL, 0) ? -1 : wk_recv(a, b, &l, 30000);
    }
    free(b);
    if (t != FR_OK) { wk_kill(a); return conn_err(a->self, "Hjælpeprocessen svarer ikke"); }
    a->wokay = 1;
    return 0;
}

/* ---------- læs indholdsfortegnelsen ---------- */
static int arc_load(ArcSt *a, Job *j)
{
    if (wk_ensure(a)) return -1;
    table_init(a);
    a->hidden = a->encrypted = 0;
    unsigned char *b = malloc(MAXFRAME + 1);
    unsigned l;
    int res = -1;
    if (wk_send(a, FR_LIST, NULL, 0, NULL, 0)) { free(b); return conn_err(a->self, "Hjælpeprocessen svarer ikke"); }
    for (;;) {
        int t = wk_recv(a, b, &l, 0);
        if (t == -2) { conn_err(a->self, "Afbrudt af brugeren"); break; }
        if (t < 0) { conn_err(a->self, "Hjælpeprocessen stoppede under læsningen (arkivet er måske beskadiget eller for stort)"); break; }
        if (t == FR_ERR) { conn_err(a->self, "%s", (char *)b); break; }
        if (t == FR_PROG && l == sizeof(u64)) {
            if (j) { u64 p; memcpy(&p, b, sizeof p); j->filebytes = p; }
            continue;
        }
        if (t == FR_ENTRY && l >= sizeof(EntryMsg)) {
            EntryMsg m;
            memcpy(&m, b, sizeof m);
            char norm[2048];
            const char *raw = (char *)b + sizeof m;
            int ok = arc_norm(raw, norm, sizeof norm) == 0;
            if (!ok) { a->hidden++; continue; }
            if (a->n >= MAXENTRIES) { a->hidden++; continue; }
            int ex = arc_find(a, norm);
            if (m.kind == 1) {
                if (ex >= 0) {
                    if (!a->e[ex].isdir) { a->hidden++; continue; }
                    if (a->e[ex].synth) { a->e[ex].synth = 0; a->e[ex].idx = (int)m.idx; a->e[ex].mtime = m.mtime; a->e[ex].mode = m.mode; }
                    continue;
                }
            } else if (ex >= 0) {
                if (a->e[ex].isdir) { a->hidden++; continue; }
                a->e[ex].del = 1;        /* senere post med samme navn vinder (som tar) */
                unlink_child(a, ex);
            }
            char par[2048];
            parent_of(norm, par, sizeof par);
            int p = ensure_dir(a, par);
            if (p < 0) { a->hidden++; continue; }
            int i = ent_new(a, norm, p, m.kind == 1);
            if (i < 0) { a->hidden++; continue; }
            AEnt *e = &a->e[i];
            e->idx = (int)m.idx;
            e->size = m.size;
            e->sizeunk = (m.flags & 2) != 0;
            e->mtime = m.mtime;
            e->mode = m.mode;
            e->enc = (m.flags & 1) != 0;
            if (e->enc) a->encrypted++;
            continue;
        }
        if (t == FR_END && l >= sizeof(EndMsg)) {
            EndMsg m;
            memcpy(&m, b, sizeof m);
            a->hdrs = m.hdrs;
            a->fmt = m.fmt;
            a->nfilt = m.nfilt > 4 ? 4 : m.nfilt;
            memcpy(a->filt, m.filt, sizeof a->filt);
            scpy(a->fmtname, (char *)b + sizeof m, sizeof a->fmtname);
            for (char *q = a->fmtname; *q; q++) if ((unsigned char)*q < 0x20) *q = '?';
            res = 0;
            break;
        }
        applogx(LC_SECURITY, LOG_ERR, "Arkiv-hjælpeprocessen sendte en uventet ramme (%d) – stoppet", t);
        wk_kill(a);
        conn_err(a->self, "Hjælpeprocessen opførte sig forkert – arkivet lukkes");
        break;
    }
    free(b);
    if (res) return -1;
    /* raw: én komprimeret fil – opkald efter arkivets navn uden endelsen */
    if ((a->fmt & ARCHIVE_FORMAT_BASE_MASK) == ARCHIVE_FORMAT_RAW) {
        char nm[512];
        scpy(nm, a->aname, sizeof nm);
        char *dot = strrchr(nm, '.');
        if (dot && dot != nm) *dot = 0;
        for (int i = 1; i < a->n; i++)
            if (!a->e[i].del && !a->e[i].isdir) {
                char nn[600];
                if (!name_ok(nm, 0) || arc_norm(nm, nn, sizeof nn)) scpy(nn, "data", sizeof nn);
                free(a->e[i].path);
                a->e[i].path = xstrdup(nn);
                a->e[i].sizeunk = 1;
            }
        hash_rebuild(a);
    }
    /* kan vi gemme ændringer? */
    a->editable = 0;
    if (!fmt_writable(a->fmt)) snprintf(a->ro, sizeof a->ro, "%s kan kun læses", a->fmtname);
    else if (a->nfilt > 1) scpy(a->ro, "flere lag komprimering kan kun læses", sizeof a->ro);
    else if (a->nfilt == 1 && !filt_writable(a->filt[0])) scpy(a->ro, "komprimeringen kan kun læses", sizeof a->ro);
    else if (a->encrypted) scpy(a->ro, "krypterede arkiver kan kun læses", sizeof a->ro);
    else { a->editable = 1; a->ro[0] = 0; }
    int nf = 0, nd = 0;
    for (int i = 1; i < a->n; i++) if (!a->e[i].del) { if (a->e[i].isdir) nd++; else nf++; }
    wchar_t *wf = u2w(a->fmtname);
    char *f8 = w2u(wf);
    snprintf(a->self->info, sizeof a->self->info, "%s · %d fil(er), %d mappe(r)%s%s%s · sandkasse: %s", f8, nf, nd,
             a->editable ? "" : " · skrivebeskyttet (", a->editable ? "" : a->ro, a->editable ? "" : ")", a->sandbox ? a->sandbox : "?");
    free(wf);
    free(f8);
    if (a->hidden) applogx(LC_SECURITY, LOG_WARN, "%d post(er) i %s vises ikke (farlige navne som .. eller for mange poster)", a->hidden, a->aname);
    return 0;
}

/* ---------- FsOps ---------- */
static int a_connect(Conn *c) { (void)c; return 0; }

static void arc_close(ArcSt *a)
{
    if (a->pipe && a->wokay) wk_send(a, FR_QUIT, NULL, 0, NULL, 0);
    wk_kill(a);
    table_free(a);
    if (a->hfile && a->hfile != INVALID_HANDLE_VALUE) CloseHandle(a->hfile);
    a->hfile = NULL;
    if (a->istemp && a->file[0]) DeleteFileW(a->file);
    if (a->tmpdir[0]) {
        WIN32_FIND_DATAW fd;
        wchar_t pat[MAX_PATH + 4];
        _snwprintf(pat, MAX_PATH + 4, L"%s\\*", a->tmpdir);
        pat[MAX_PATH + 3] = 0;
        HANDLE h = FindFirstFileW(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                wchar_t f[MAX_PATH * 2];
                _snwprintf(f, MAX_PATH * 2, L"%s\\%s", a->tmpdir, fd.cFileName);
                f[MAX_PATH * 2 - 1] = 0;
                DeleteFileW(f);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        RemoveDirectoryW(a->tmpdir);
    }
    SecureZeroMemory(a->pw, sizeof a->pw);
    DeleteCriticalSection(&a->cs);
}

static void a_disconnect(Conn *c)
{
    ArcSt *a = ARC(c);
    if (!a) return;
    arc_close(a);
    free(a);
    c->priv = NULL;
    c->connected = 0;
}

static int a_lookup(Conn *c, const char *path, int wantdir)
{
    ArcSt *a = ARC(c);
    char norm[2048];
    if (!strcmp(path, "/") || !path[0]) return 0;
    if (arc_norm(path, norm, sizeof norm)) { conn_err(c, "Ugyldig sti i arkivet: %s", path); return -1; }
    int i = arc_find(a, norm);
    if (i < 0) { conn_err(c, "Findes ikke i arkivet: %s", path); return -1; }
    if (wantdir == 1 && !a->e[i].isdir) { conn_err(c, "Ikke en mappe: %s", path); return -1; }
    if (wantdir == 0 && a->e[i].isdir) { conn_err(c, "Er en mappe: %s", path); return -1; }
    return i;
}

static int a_list(Conn *c, const char *path, RList *out)
{
    ArcSt *a = ARC(c);
    EnterCriticalSection(&a->cs);
    int d = a_lookup(c, path, 1);
    if (d < 0) { LeaveCriticalSection(&a->cs); return -1; }
    for (int i = a->e[d].first; i >= 0; i = a->e[i].next) {
        AEnt *e = &a->e[i];
        if (e->del) continue;
        RFile f;
        memset(&f, 0, sizeof f);
        f.name = xstrdup(path_name(e->path, '/'));
        f.size = e->size;
        f.mtime = e->mtime;
        f.isdir = e->isdir;
        if (e->mode) { f.perm = e->mode & 07777; f.hasperm = 1; }
        rlist_add(out, &f);
    }
    LeaveCriticalSection(&a->cs);
    return 0;
}

static int a_home(Conn *c, char *out, int n) { (void)c; scpy(out, "/", n); return 0; }

static int a_need_pw(ArcSt *a)
{
    if (a->havepw) return 0;
    wchar_t pw[256] = L"", t[700];
    wchar_t *nm = u2w(a->aname);
    _snwprintf(t, 700, L"Filerne i %s er krypteret. Skriv adgangskoden:", nm);
    free(nm);
    if (!ui_prompt(L"Krypteret arkiv", t, pw, 256, 1) || !pw[0]) { SecureZeroMemory(pw, sizeof pw); return conn_err(a->self, "Ingen adgangskode – filen er ikke udpakket"); }
    w2ub(pw, a->pw, sizeof a->pw);
    SecureZeroMemory(pw, sizeof pw);
    a->havepw = 1;
    unsigned char *b = malloc(MAXFRAME + 1);
    unsigned l;
    int r = wk_ensure(a) ? -1 : wk_send(a, FR_PASS, a->pw, (unsigned)strlen(a->pw) + 1, NULL, 0) ? -1 : wk_recv(a, b, &l, 30000);
    free(b);
    if (r != FR_OK) return conn_err(a->self, "Hjælpeprocessen svarer ikke");
    return 0;
}

static void *a_open_read(Conn *c, const char *path, u64 offset, u64 *size)
{
    ArcSt *a = ARC(c);
    EnterCriticalSection(&a->cs);
    int i = a_lookup(c, path, 0);
    ARd *r = NULL;
    if (i < 0) goto out;
    AEnt *e = &a->e[i];
    if (e->add) {
        HANDLE h = CreateFileW(e->add, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        if (h == INVALID_HANDLE_VALUE) { conn_err(c, "Den tilføjede fil kan ikke læses (fejl %lu)", GetLastError()); goto out; }
        LARGE_INTEGER li;
        li.QuadPart = (LONGLONG)offset;
        SetFilePointerEx(h, li, NULL, FILE_BEGIN);
        r = calloc(1, sizeof *r);
        r->kind = 1;
        r->h = h;
        *size = e->size;
        goto out;
    }
    if (a->streaming) { conn_err(c, "Arkivet er optaget af en anden udpakning"); goto out; }
    if (e->enc && a_need_pw(a)) goto out;
    if (wk_ensure(a)) goto out;
    ExtractMsg x;
    x.idx = (unsigned)e->idx;
    if (!e->sizeunk) x.cap = e->size;
    else {
        u64 cap = a->fsize * 2000ull;
        if (cap < (1ull << 30)) cap = 1ull << 30;
        x.cap = cap;
    }
    if (wk_send(a, FR_EXTRACT, &x, sizeof x, NULL, 0)) { conn_err(c, "Hjælpeprocessen svarer ikke"); goto out; }
    r = calloc(1, sizeof *r);
    r->kind = 0;
    r->a = a;
    r->buf = malloc(MAXFRAME + 1);
    a->streaming = 1;
    *size = e->size;
    /* genoptag: spring de første bytes over */
    if (offset) {
        u64 skip = offset;
        char tmp[16384];
        while (skip) {
            int n = c->ops->read(c, r, tmp, skip > sizeof tmp ? (int)sizeof tmp : (int)skip);
            if (n <= 0) { c->ops->close_read(c, r, 0); r = NULL; if (!c->err[0]) conn_err(c, "Filen er kortere end ventet"); break; }
            skip -= (u64)n;
        }
    }
out:
    LeaveCriticalSection(&a->cs);
    return r;
}

static int a_read(Conn *c, void *hh, char *buf, int len)
{
    ARd *r = hh;
    if (r->kind == 1) {
        DWORD n = 0;
        if (!ReadFile(r->h, buf, (DWORD)len, &n, NULL)) return conn_err(c, "Læsefejl (%lu)", GetLastError());
        return (int)n;
    }
    if (r->bp < r->bn) {
        unsigned k = r->bn - r->bp;
        if (k > (unsigned)len) k = (unsigned)len;
        memcpy(buf, r->buf + r->bp, k);
        r->bp += k;
        return (int)k;
    }
    if (r->done) return 0;
    unsigned l = 0;
    int t = wk_recv(r->a, r->buf, &l, 0);
    if (t == FR_DATA) {
        r->bn = l;
        r->bp = 0;
        return a_read(c, hh, buf, len);
    }
    if (t == FR_END) { r->done = 1; return 0; }
    r->done = 2;
    if (t == FR_ERR) {
        if (strstr((char *)r->buf, "assphrase")) {
            r->a->havepw = 0;
            SecureZeroMemory(r->a->pw, sizeof r->a->pw);
            return conn_err(c, "Forkert adgangskode til arkivet");
        }
        return conn_err(c, "%s", (char *)r->buf);
    }
    if (t == -2) return conn_err(c, "Afbrudt af brugeren");
    return conn_err(c, "Hjælpeprocessen stoppede under udpakningen (arkivet er beskadiget, eller filen fylder for meget)");
}

static int a_close_read(Conn *c, void *hh, int complete)
{
    ARd *r = hh;
    int res = 0;
    if (r->kind == 1) CloseHandle(r->h);
    else {
        EnterCriticalSection(&r->a->cs);
        if (!r->done) wk_kill(r->a);           /* ufærdig: hjælpeprocessen startes forfra næste gang */
        r->a->streaming = 0;
        LeaveCriticalSection(&r->a->cs);
        if (complete && r->done != 1) res = -1;
        free(r->buf);
    }
    free(r);
    (void)c;
    return res;
}

static int a_check_edit(Conn *c)
{
    ArcSt *a = ARC(c);
    if (a->editable) return 0;
    return conn_err(c, "Arkivet kan ikke ændres: %s", a->ro);
}

static int a_parent_dir(Conn *c, const char *norm)
{
    ArcSt *a = ARC(c);
    char par[2048];
    parent_of(norm, par, sizeof par);
    int p = arc_find(a, par);
    if (p < 0 || !a->e[p].isdir) return conn_err(c, "Mappen findes ikke i arkivet: /%s", par);
    return p;
}

static void *a_open_write(Conn *c, const char *path, u64 size, u64 offset)
{
    ArcSt *a = ARC(c);
    if (a_check_edit(c)) return NULL;
    if (offset) { conn_err(c, "Genoptagelse er ikke mulig i et arkiv"); return NULL; }
    char norm[2048];
    if (arc_norm(path, norm, sizeof norm)) { conn_err(c, "Ugyldigt navn i arkivet: %s", path); return NULL; }
    EnterCriticalSection(&a->cs);
    AWr *w = NULL;
    int ex = arc_find(a, norm);
    if (ex >= 0 && a->e[ex].isdir) { conn_err(c, "Der findes allerede en mappe med det navn: %s", path); goto out; }
    if (a_parent_dir(c, norm) < 0) goto out;
    w = calloc(1, sizeof *w);
    _snwprintf(w->tmp, MAX_PATH, L"%s\\ny-%d.tmp", a->tmpdir, ++a->addseq);
    w->tmp[MAX_PATH - 1] = 0;
    w->h = CreateFileW(w->tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (w->h == INVALID_HANDLE_VALUE) { conn_err(c, "Midlertidig fil kan ikke oprettes (fejl %lu)", GetLastError()); free(w); w = NULL; goto out; }
    scpy(w->path, norm, sizeof w->path);
    (void)size;
out:
    LeaveCriticalSection(&a->cs);
    return w;
}

static int a_write(Conn *c, void *hh, const char *buf, int len)
{
    AWr *w = hh;
    DWORD k;
    if (!WriteFile(w->h, buf, (DWORD)len, &k, NULL) || k != (DWORD)len) return conn_err(c, "Skrivefejl i midlertidig fil (%lu)", GetLastError());
    w->n += (u64)len;
    return 0;
}

static int a_close_write(Conn *c, void *hh, int complete)
{
    AWr *w = hh;
    ArcSt *a = ARC(c);
    CloseHandle(w->h);
    if (!complete) { DeleteFileW(w->tmp); free(w); return 0; }
    EnterCriticalSection(&a->cs);
    int res = 0;
    int ex = arc_find(a, w->path);
    int p = a_parent_dir(c, w->path);
    if (p < 0 || (ex >= 0 && a->e[ex].isdir)) { DeleteFileW(w->tmp); res = -1; goto out; }
    if (ex >= 0) {                                  /* overskriv */
        AEnt *o = &a->e[ex];
        o->del = 1;
        unlink_child(a, ex);
        if (o->idx >= 0) op_add(a, OP_DELIDX, o->idx, 0, NULL, NULL);
        if (o->add) { DeleteFileW(o->add); free(o->add); o->add = NULL; }
    }
    int i = ent_new(a, w->path, p, 0);
    if (i < 0) { DeleteFileW(w->tmp); res = conn_err(c, "Arkivet har for mange filer"); goto out; }
    a->e[i].add = _wcsdup(w->tmp);
    a->e[i].size = w->n;
    a->e[i].mtime = (i64)time(NULL);
    a->e[i].mode = 0644;
    a->dirty = 1;
out:
    LeaveCriticalSection(&a->cs);
    free(w);
    return res;
}

static int a_mkdir(Conn *c, const char *path)
{
    ArcSt *a = ARC(c);
    if (a_check_edit(c)) return -1;
    char norm[2048];
    if (arc_norm(path, norm, sizeof norm)) return conn_err(c, "Ugyldigt mappenavn: %s", path);
    EnterCriticalSection(&a->cs);
    int res = 0;
    int p;
    if (arc_find(a, norm) >= 0) res = conn_err(c, "Findes allerede: %s", path);
    else if ((p = a_parent_dir(c, norm)) < 0) res = -1;
    else {
        int i = ent_new(a, norm, p, 1);
        if (i < 0) res = conn_err(c, "Arkivet har for mange filer");
        else { a->e[i].newdir = 1; a->e[i].mtime = (i64)time(NULL); a->e[i].mode = 0755; a->dirty = 1; }
    }
    LeaveCriticalSection(&a->cs);
    return res;
}

static int a_rmdir(Conn *c, const char *path)
{
    ArcSt *a = ARC(c);
    if (a_check_edit(c)) return -1;
    EnterCriticalSection(&a->cs);
    int res = 0;
    int i = a_lookup(c, path, 1);
    if (i <= 0) { res = i == 0 ? conn_err(c, "Arkivets rod kan ikke slettes") : -1; goto out; }
    for (int k = a->e[i].first; k >= 0; k = a->e[k].next)
        if (!a->e[k].del) { res = conn_err(c, "Mappen er ikke tom: %s", path); goto out; }
    AEnt *e = &a->e[i];
    e->del = 1;
    unlink_child(a, i);
    if (e->idx >= 0) op_add(a, OP_DELIDX, e->idx, 0, NULL, NULL);
    op_add(a, OP_DELPFX, -1, 0, e->path, NULL);          /* også skjulte poster (fx symbolske links) i mappen */
    a->dirty = 1;
out:
    LeaveCriticalSection(&a->cs);
    return res;
}

static int a_remove(Conn *c, const char *path)
{
    ArcSt *a = ARC(c);
    if (a_check_edit(c)) return -1;
    EnterCriticalSection(&a->cs);
    int res = 0;
    int i = a_lookup(c, path, 0);
    if (i < 0) res = -1;
    else {
        AEnt *e = &a->e[i];
        e->del = 1;
        unlink_child(a, i);
        if (e->idx >= 0) op_add(a, OP_DELIDX, e->idx, 0, NULL, NULL);
        if (e->add) { DeleteFileW(e->add); free(e->add); e->add = NULL; }
        a->dirty = 1;
    }
    LeaveCriticalSection(&a->cs);
    return res;
}

static int a_rename(Conn *c, const char *from, const char *to)
{
    ArcSt *a = ARC(c);
    if (a_check_edit(c)) return -1;
    char nf[2048], nt[2048];
    if (arc_norm(from, nf, sizeof nf) || arc_norm(to, nt, sizeof nt)) return conn_err(c, "Ugyldigt navn i arkivet");
    if (pfx_match(nt, nf)) return conn_err(c, "En mappe kan ikke flyttes ind i sig selv");
    EnterCriticalSection(&a->cs);
    int res = 0;
    int i = arc_find(a, nf), p;
    if (i <= 0) res = conn_err(c, "Findes ikke i arkivet: %s", from);
    else if (arc_find(a, nt) >= 0) res = conn_err(c, "Findes allerede: %s", to);
    else if ((p = a_parent_dir(c, nt)) < 0) res = -1;
    else {
        size_t fl = strlen(nf);
        for (int k = 0; k < a->n; k++) {
            AEnt *e = &a->e[k];
            if (e->del || !pfx_match(e->path, nf)) continue;
            char t[2100];
            snprintf(t, sizeof t, "%s%s", nt, e->path + fl);
            free(e->path);
            e->path = xstrdup(t);
        }
        unlink_child(a, i);
        a->e[i].parent = p;
        a->e[i].next = a->e[p].first;
        a->e[p].first = i;
        op_add(a, OP_RENPFX, -1, 0, nf, nt);
        hash_rebuild(a);
        a->dirty = 1;
    }
    LeaveCriticalSection(&a->cs);
    return res;
}

static int a_setmtime(Conn *c, const char *path, i64 t)
{
    ArcSt *a = ARC(c);
    if (!a->editable) return 0;
    EnterCriticalSection(&a->cs);
    int i = a_lookup(c, path, -1);
    if (i > 0) {
        a->e[i].mtime = t;
        if (a->e[i].idx >= 0 && !a->e[i].add) op_add(a, OP_MTIME, a->e[i].idx, t, NULL, NULL);
        a->dirty = 1;
    }
    LeaveCriticalSection(&a->cs);
    return 0;
}

static const FsOps g_arcOps = {
    "arkiv", '/', a_connect, a_disconnect, a_list, a_home, a_open_read, a_read, a_close_read,
    a_open_write, a_write, a_close_write, a_mkdir, a_rmdir, a_remove, a_rename, NULL, a_setmtime, NULL, NULL,
};

/* ---------- offentlige funktioner ---------- */
int arc_is_archive_name(const char *name)
{
    static const char *ext[] = {".zip", ".7z", ".rar", ".tar", ".tgz", ".tar.gz", ".tbz", ".tbz2", ".tar.bz2", ".txz",
                                ".tar.xz", ".tzst", ".tar.zst", ".tlz", ".tar.lzma", ".gz", ".bz2", ".xz", ".zst", ".lzma",
                                ".iso", ".cab", ".cpio", ".lzh", ".lha", ".taz", ".tar.z"};
    size_t l = strlen(name);
    for (size_t i = 0; i < sizeof ext / sizeof ext[0]; i++) {
        size_t el = strlen(ext[i]);
        if (l > el && !_stricmp(name + l - el, ext[i])) return 1;
    }
    return 0;
}

int arc_dirty(Conn *c) { ArcSt *a = ARC(c); return a && a->dirty; }

/* ---------- nyt arkiv ---------- */
static int new_format(const char *name, unsigned *fmt, unsigned *filt, unsigned *nf)
{
    static const struct { const char *ext; unsigned fmt, filt; } T[] = {
        {".zip", ARCHIVE_FORMAT_ZIP, 0}, {".7z", ARCHIVE_FORMAT_7ZIP, 0}, {".tar", ARCHIVE_FORMAT_TAR_PAX_RESTRICTED, 0},
        {".tar.gz", ARCHIVE_FORMAT_TAR_PAX_RESTRICTED, ARCHIVE_FILTER_GZIP}, {".tgz", ARCHIVE_FORMAT_TAR_PAX_RESTRICTED, ARCHIVE_FILTER_GZIP},
        {".tar.bz2", ARCHIVE_FORMAT_TAR_PAX_RESTRICTED, ARCHIVE_FILTER_BZIP2}, {".tbz2", ARCHIVE_FORMAT_TAR_PAX_RESTRICTED, ARCHIVE_FILTER_BZIP2},
        {".tar.xz", ARCHIVE_FORMAT_TAR_PAX_RESTRICTED, ARCHIVE_FILTER_XZ}, {".txz", ARCHIVE_FORMAT_TAR_PAX_RESTRICTED, ARCHIVE_FILTER_XZ},
        {".tar.zst", ARCHIVE_FORMAT_TAR_PAX_RESTRICTED, ARCHIVE_FILTER_ZSTD}, {".tzst", ARCHIVE_FORMAT_TAR_PAX_RESTRICTED, ARCHIVE_FILTER_ZSTD}};
    size_t l = strlen(name);
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) {
        size_t el = strlen(T[i].ext);
        if (l > el && !_stricmp(name + l - el, T[i].ext)) {
            *fmt = T[i].fmt;
            *filt = T[i].filt;
            *nf = T[i].filt ? 1 : 0;
            return 0;
        }
    }
    return -1;
}

int arc_new_format_ok(const char *name)
{
    unsigned a, b, c;
    return new_format(name, &a, &b, &c) == 0;
}

static int make_tmpdir(ArcSt *a);

Conn *arc_new_conn(Conn *box, const char *path, char *err, int errcap)
{
    unsigned fmt, filt, nf;
    if (new_format(path, &fmt, &filt, &nf)) { scpy(err, "Ukendt arkivformat – brug .zip, .7z, .tar, .tar.gz, .tar.xz, .tar.zst eller .tar.bz2", (size_t)errcap); return NULL; }
    int depth = 0;
    for (Conn *x = box; x && x->isarchive; x = arc_container(x)) depth++;
    if (depth >= 3) { scpy(err, "Højst 3 arkiver inden i hinanden", (size_t)errcap); return NULL; }
    Conn *c = calloc(1, sizeof *c);
    ArcSt *a = calloc(1, sizeof *a);
    InitializeCriticalSection(&a->cs);
    a->self = c;
    a->parent = box;
    c->priv = a;
    c->ops = &g_arcOps;
    c->connected = 1;
    c->isarchive = 1;
    c->tprec = 2;
    a->isnew = 1;
    a->editable = 1;
    a->bigok = 1;
    a->fmt = fmt;
    a->filt[0] = filt;
    a->nfilt = nf;
    scpy(a->apath, path, sizeof a->apath);
    scpy(a->aname, path_name(path, box->ops->sep), sizeof a->aname);
    if (make_tmpdir(a)) { scpy(err, "Midlertidig mappe kan ikke oprettes", (size_t)errcap); a_disconnect(c); free(c); return NULL; }
    if (box->islocal) {
        wchar_t *w = u2w(path);
        wcpy(a->file, w, MAX_PATH);
        free(w);
    } else {
        a->istemp = 1;
        _snwprintf(a->file, MAX_PATH, L"%s\\nyt-arkiv", a->tmpdir);
        a->file[MAX_PATH - 1] = 0;
    }
    table_init(a);
    a->dirty = 1;               /* også et tomt arkiv skal skrives */
    return c;
}

/* ---------- store arkiver: hver ændring skriver hele arkivet ---------- */
u64 arc_bigwarn(Conn *c, int *secs)
{
    ArcSt *a = ARC(c);
    if (!a || a->bigok || !a->editable || a->fsize < 500ull * 1024 * 1024) return 0;
    /* groft skøn over skrivehastigheden (MB/s) efter komprimering */
    unsigned b = a->fmt & ARCHIVE_FORMAT_BASE_MASK, f = a->nfilt ? a->filt[0] : 0;
    int mbs = b == ARCHIVE_FORMAT_7ZIP ? 6 : f == ARCHIVE_FILTER_XZ || f == ARCHIVE_FILTER_LZMA ? 6 : f == ARCHIVE_FILTER_BZIP2 ? 12
            : f == ARCHIVE_FILTER_ZSTD ? 150 : f == ARCHIVE_FILTER_GZIP || b == ARCHIVE_FORMAT_ZIP ? 40 : 250;
    *secs = (int)(a->fsize / ((u64)mbs * 1024 * 1024)) + 1;
    return a->fsize;
}

void arc_bigwarn_ok(Conn *c) { ArcSt *a = ARC(c); if (a) a->bigok = 1; }
Conn *arc_container(Conn *c) { ArcSt *a = ARC(c); return a ? a->parent : NULL; }
const char *arc_motw(Conn *c) { ArcSt *a = ARC(c); return a ? a->motw : ""; }

void arc_title(Conn *c, wchar_t *out, int cap)
{
    ArcSt *a = ARC(c);
    out[0] = 0;
    if (!a) return;
    wchar_t *w = u2w(a->apath);
    if (a->parent->islocal) _snwprintf(out, cap, L"%s", w);
    else if (a->parent->isarchive) {
        wchar_t up[1200];
        arc_title(a->parent, up, 1200);
        _snwprintf(out, cap, L"%s › %s", up, w);
    } else {
        const Site *s = &a->parent->site;
        _snwprintf(out, cap, L"%s://%s%s", g_protoSchemes[s->proto], s->host, w);
    }
    out[cap - 1] = 0;
    free(w);
}

void arc_discard(Conn *c)
{
    ArcSt *a = ARC(c);
    if (!a) return;
    a->dirty = 0;
}

/* privat mappe til midlertidige filer (kun brugeren har adgang) */
static int make_tmpdir(ArcSt *a)
{
    wchar_t t[MAX_PATH], r[MAX_PATH];
    GetTempPathW(MAX_PATH, t);
    _snwprintf(r, MAX_PATH, L"%sOneSFTP", t);
    r[MAX_PATH - 1] = 0;
    mkdir_own(r);
    _snwprintf(a->tmpdir, MAX_PATH, L"%s\\arkiv-%lu-%ld", r, (unsigned long)GetCurrentProcessId(), InterlockedIncrement(&g_arcCnt));
    a->tmpdir[MAX_PATH - 1] = 0;
    if (!mkdir_own(a->tmpdir)) { a->tmpdir[0] = 0; return -1; }
    return 0;
}

static int open_hfile(ArcSt *a)
{
    a->hfile = CreateFileW(a->file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (a->hfile == INVALID_HANDLE_VALUE) { a->hfile = NULL; return conn_err(a->self, "Arkivet kan ikke åbnes (fejl %lu)", GetLastError()); }
    BY_HANDLE_FILE_INFORMATION fi;
    if (GetFileInformationByHandle(a->hfile, &fi)) {
        a->ftw = fi.ftLastWriteTime;
        a->fsize = ((u64)fi.nFileSizeHigh << 32) | fi.nFileSizeLow;
    }
    return 0;
}

/* Zone.Identifier: arkiver fra nettet giver udpakkede filer "hentet fra internettet"-mærket */
static void read_motw(ArcSt *a)
{
    wchar_t ads[MAX_PATH + 32];
    _snwprintf(ads, MAX_PATH + 32, L"%s:Zone.Identifier", a->file);
    ads[MAX_PATH + 31] = 0;
    HANDLE h = CreateFileW(ads, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    char b[1024];
    DWORD n = 0;
    ReadFile(h, b, sizeof b - 1, &n, NULL);
    CloseHandle(h);
    b[n] = 0;
    const char *z = strstr(b, "ZoneId=");
    if (!z || z[7] < '3') return;
    a->self->arcnet = 1;
    /* kun de kendte felter føres videre */
    size_t o = 0;
    o += (size_t)snprintf(a->motw + o, sizeof a->motw - o, "[ZoneTransfer]\r\nZoneId=%c\r\n", z[7] == '4' ? '4' : '3');
    const char *keys[] = {"ReferrerUrl=", "HostUrl="};
    for (int k = 0; k < 2; k++) {
        const char *p = strstr(b, keys[k]);
        if (!p) continue;
        size_t l = strcspn(p, "\r\n");
        if (l > 400) l = 400;
        for (size_t i = 0; i < l; i++) if ((unsigned char)p[i] < 0x20) l = i;
        if (o + l + 3 < sizeof a->motw) { memcpy(a->motw + o, p, l); o += l; memcpy(a->motw + o, "\r\n", 3); o += 2; }
    }
}

void arc_open_job(Job *j)
{
    Conn *pc = j->src;
    Conn *c = calloc(1, sizeof *c);
    ArcSt *a = calloc(1, sizeof *a);
    InitializeCriticalSection(&a->cs);
    a->self = c;
    a->parent = pc;
    c->priv = a;
    c->ops = &g_arcOps;
    c->connected = 1;
    c->isarchive = 1;
    c->site = pc->site;
    SecureZeroMemory(c->site.pass, sizeof c->site.pass);
    c->tprec = 2;
    scpy(a->apath, j->arg, sizeof a->apath);
    scpy(a->aname, path_name(j->arg, pc->ops->sep), sizeof a->aname);
    int depth = 0;
    for (Conn *x = pc; x && x->isarchive; x = arc_container(x)) depth++;
    if (depth >= 3) { conn_err(c, "Højst 3 arkiver inden i hinanden"); goto fail; }
    if (make_tmpdir(a)) { conn_err(c, "Midlertidig mappe kan ikke oprettes"); goto fail; }
    if (pc->islocal) {
        wchar_t *w = u2w(j->arg);
        wcpy(a->file, w, MAX_PATH);
        free(w);
        if (open_hfile(a)) goto fail;
        read_motw(a);
    } else {
        /* hent arkivet til en privat midlertidig kopi */
        const char *dot = strchr(a->aname, '.');
        char ext[64] = "";
        if (dot && strlen(dot) < sizeof ext && name_ok(dot + 1, 1)) scpy(ext, dot, sizeof ext);
        _snwprintf(a->file, MAX_PATH, L"%s\\arkiv%S", a->tmpdir, ext);
        a->file[MAX_PATH - 1] = 0;
        a->istemp = 1;
        char lp[MAX_PATH * 3];
        w2ub(a->file, lp, sizeof lp);
        RFile f = j->items ? j->items[0] : (RFile){0};
        j->bytestotal = f.size;
        if (job_copy_file(j, pc, j->arg, &g_localConn, lp, &f)) {
            scpy(c->err, j->err[0] ? j->err : pc->err, sizeof c->err);
            goto fail;
        }
        a->remsize = f.size;
        a->remmtime = f.mtime;
        if (open_hfile(a)) goto fail;
        c->arcnet = !pc->isarchive || pc->arcnet;
        if (pc->isarchive) scpy(a->motw, arc_motw(pc), sizeof a->motw);
        else {
            char host[256];
            w2ub(pc->site.host, host, sizeof host);
            snprintf(a->motw, sizeof a->motw, "[ZoneTransfer]\r\nZoneId=3\r\nHostUrl=%ls://%s%s\r\n", g_protoSchemes[pc->site.proto], host, j->arg);
        }
    }
    {
        EnterCriticalSection(&j->cs);
        wchar_t *w = u2w(a->aname);
        _snwprintf(j->curfile, 512, L"%s (indholdsfortegnelse)", w);
        free(w);
        LeaveCriticalSection(&j->cs);
    }
    j->filetotal = a->fsize;
    j->filebytes = 0;
    if (arc_load(a, j)) goto fail;
    applogx(LC_FILE, LOG_INFO, "Arkiv åbnet: %s (%s, %u poster, sandkasse: %s)", a->apath, a->fmtname, a->hdrs, a->sandbox);
    if (a_list(c, "/", &j->list)) goto fail;
    scpy(j->listpath, "/", sizeof j->listpath);
    j->dst = c;
    return;
fail:
    scpy(j->err, c->err[0] ? c->err : "Arkivet kunne ikke åbnes", sizeof j->err);
    j->result = -1;
    a_disconnect(c);
    free(c);
}

/* ---------- gem ændringer ---------- */
static void jcur(Job *j, const wchar_t *fmt, const char *s)
{
    if (!j) return;
    wchar_t *w = u2w(s);
    EnterCriticalSection(&j->cs);
    _snwprintf(j->curfile, 512, fmt, w);
    j->curfile[511] = 0;
    LeaveCriticalSection(&j->cs);
    free(w);
}

static int cmp_add(const void *x, const void *y)
{
    const AEnt *const *a = x, *const *b = y;
    return strcmp((*a)->path, (*b)->path);
}

/* skriv det nye arkiv til hout. 0 = ok */
static int build_into(ArcSt *a, HANDLE hout, Job *j, unsigned *written)
{
    Conn *c = a->self;
    if (wk_ensure(a)) return -1;
    HANDLE dup = NULL;
    if (!DuplicateHandle(GetCurrentProcess(), hout, a->proc, &dup, GENERIC_WRITE, FALSE, 0))
        return conn_err(c, "Den nye fil kunne ikke gives til hjælpeprocessen (%lu)", GetLastError());
    BuildMsg bm;
    memset(&bm, 0, sizeof bm);
    bm.out = (u64)(uintptr_t)dup;
    bm.fresh = a->isnew != 0;
    bm.fmt = a->fmt;
    bm.nfilt = a->nfilt;
    memcpy(bm.filt, a->filt, sizeof bm.filt);
    unsigned char *b = malloc(MAXFRAME + 1);
    unsigned l;
    int res = -1, t;
    if (wk_send(a, FR_BUILD, &bm, sizeof bm, NULL, 0)) goto io;
    for (int i = 0; i < a->nops; i++) {
        AOp *o = &a->ops[i];
        OpMsg m = {o->type, o->idx, o->t, (unsigned)strlen(o->a)};
        size_t bl = strlen(o->b) + 1;
        unsigned char *pl = malloc(m.alen + bl);
        memcpy(pl, o->a, m.alen);
        memcpy(pl + m.alen, o->b, bl);
        int r = wk_send(a, FR_OP, &m, sizeof m, pl, (unsigned)(m.alen + bl));
        free(pl);
        if (r) goto io;
    }
    jcur(j, L"%s – kopierer det eksisterende indhold", a->aname);
    if (j) { j->filebytes = 0; j->filetotal = 0; }
    if (wk_send(a, FR_COPY, NULL, 0, NULL, 0)) goto io;
    for (;;) {
        t = wk_recv(a, b, &l, 0);
        if (t == FR_PROG && l == sizeof(u64)) { if (j) { u64 p; memcpy(&p, b, sizeof p); j->filebytes = p; } continue; }
        break;
    }
    if (t == -2) { conn_err(c, "Afbrudt af brugeren"); goto out; }
    if (t == FR_ERR) { conn_err(c, "%s", (char *)b); goto out; }
    if (t != FR_OK) goto io;
    /* nye mapper (forældre før børn), derefter nye filer */
    {
        int na = 0, bad = 0;
        AEnt **add = malloc(sizeof(AEnt *) * (size_t)(a->n + 1));
        for (int i = 1; i < a->n; i++) if (!a->e[i].del && (a->e[i].newdir || a->e[i].add)) add[na++] = &a->e[i];
        qsort(add, (size_t)na, sizeof *add, cmp_add);
        static char buf[DATACHUNK];
        for (int i = 0; i < na && !bad; i++) {
            AddMsg m = {0, add[i]->mtime};
            if (add[i]->newdir && wk_send(a, FR_ADDDIR, &m, sizeof m, add[i]->path, (unsigned)strlen(add[i]->path) + 1)) bad = 1;
        }
        for (int i = 0; i < na && !bad; i++) {
            AEnt *e = add[i];
            if (!e->add) continue;
            AddMsg m = {0, e->mtime};
            HANDLE h = CreateFileW(e->add, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
            LARGE_INTEGER sz;
            if (h == INVALID_HANDLE_VALUE || !GetFileSizeEx(h, &sz)) {
                if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
                conn_err(c, "En tilføjet fil er forsvundet: %s", e->path);
                bad = 2;
                break;
            }
            m.size = (u64)sz.QuadPart;
            jcur(j, L"Pakker %s", e->path);
            if (wk_send(a, FR_ADDFILE, &m, sizeof m, e->path, (unsigned)strlen(e->path) + 1)) { CloseHandle(h); bad = 1; break; }
            u64 left = m.size;
            while (left) {
                if (CANCELLED()) { conn_err(c, "Afbrudt af brugeren"); bad = 2; break; }
                DWORD n = 0;
                if (!ReadFile(h, buf, sizeof buf, &n, NULL) || !n) { conn_err(c, "Læsefejl i %s", e->path); bad = 2; break; }
                if (n > left) n = (DWORD)left;
                if (wk_send(a, FR_DATA, buf, n, NULL, 0)) { bad = 1; break; }
                left -= n;
                if (j) j->bytesdone += n;
            }
            CloseHandle(h);
            if (!bad && wk_send(a, FR_END, NULL, 0, NULL, 0)) bad = 1;
        }
        free(add);
        if (bad == 2) { wk_kill(a); goto out; }
        if (bad) goto io;
    }
    jcur(j, L"%s – afslutter", a->aname);
    if (wk_send(a, FR_FINISH, NULL, 0, NULL, 0)) goto io;
    t = wk_recv(a, b, &l, 0);
    if (t == -2) { conn_err(c, "Afbrudt af brugeren"); goto out; }
    if (t == FR_ERR) { conn_err(c, "%s", (char *)b); goto out; }
    if (t != FR_OK || l != sizeof(unsigned)) goto io;
    memcpy(written, b, sizeof *written);
    res = 0;
    goto out;
io:
    conn_err(c, "Hjælpeprocessen stoppede, mens arkivet blev gemt");
out:
    free(b);
    return res;
}

/* nyt arkiv er bygget i newfile: læs det igen (kontrol) og overtag det. 0 = ok */
static int adopt_new(ArcSt *a, const wchar_t *newfile, unsigned written, Job *j)
{
    /* kontrol: indholdsfortegnelsen skal kunne læses og have det rigtige antal poster */
    ArcSt t;
    memset(&t, 0, sizeof t);
    t.self = a->self;
    InitializeCriticalSection(&t.cs);
    wcpy(t.file, newfile, MAX_PATH);
    wcpy(t.tmpdir, L"", MAX_PATH);
    scpy(t.aname, a->aname, sizeof t.aname);
    int ok = !open_hfile(&t) && !arc_load(&t, NULL) && t.hdrs == written;
    if (!ok && !a->self->err[0]) conn_err(a->self, "Kontrollen af det nye arkiv fejlede (%u af %u poster)", t.hdrs, written);
    if (t.pipe) wk_send(&t, FR_QUIT, NULL, 0, NULL, 0);
    wk_kill(&t);
    table_free(&t);
    if (t.hfile) CloseHandle(t.hfile);
    DeleteCriticalSection(&t.cs);
    (void)j;
    return ok ? 0 : -1;
}

static int same_ft(const FILETIME *x, const FILETIME *y) { return x->dwLowDateTime == y->dwLowDateTime && x->dwHighDateTime == y->dwHighDateTime; }

static int ensure_conn(Conn *c)
{
    if (c->islocal || c->isarchive) return 0;
    if (c->connected && !c->lost) return 0;
    if (c->priv) c->ops->disconnect(c);
    return c->ops->connect(c);
}

static int exists_in(Conn *pc, const char *dir, const char *path)
{
    RList l = {0};
    int r = 0;
    const char *nm = path_name(path, pc->ops->sep);
    if (!pc->ops->list(pc, dir, &l))
        for (int i = 0; i < l.n; i++) if (!strcmp(l.v[i].name, nm)) r = 1;
    rlist_free(&l);
    return r;
}

/* upload til beholderen (server eller ydre arkiv) under midlertidigt navn og byt */
static int put_back(ArcSt *a, const wchar_t *newfile, Job *j)
{
    Conn *pc = a->parent, *c = a->self;
    if (ensure_conn(pc)) return conn_err(c, "Forbindelsen kunne ikke genoprettes: %s", pc->err);
    char dir[1024];
    scpy(dir, a->apath, sizeof dir);
    path_parent(dir, pc->ops->sep, NULL, 0);
    /* er arkivet ændret på serveren, siden vi hentede det? */
    if (!pc->isarchive && !a->isnew) {
        RList l = {0};
        if (!pc->ops->list(pc, dir, &l)) {
            for (int i = 0; i < l.n; i++)
                if (!strcmp(l.v[i].name, a->aname) && !l.v[i].isdir &&
                    (l.v[i].size != a->remsize || (a->remmtime && l.v[i].mtime && l.v[i].mtime != a->remmtime))) {
                    rlist_free(&l);
                    return conn_err(c, "Arkivet er ændret på serveren, siden det blev åbnet – dine ændringer er IKKE gemt. Gå ud af arkivet og åbn det igen.");
                }
        }
        rlist_free(&l);
    }
    char tmpn[1100], oldn[1100];
    snprintf(tmpn, sizeof tmpn, "%s.onesftp-ny", a->apath);
    snprintf(oldn, sizeof oldn, "%s.onesftp-gl", a->apath);
    HANDLE h = CreateFileW(newfile, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE) return conn_err(c, "Det nye arkiv kan ikke læses");
    LARGE_INTEGER sz;
    GetFileSizeEx(h, &sz);
    jcur(j, L"Uploader %s", a->aname);
    if (j) { j->filetotal = (u64)sz.QuadPart; j->filebytes = 0; }
    void *wh = pc->ops->open_write(pc, tmpn, (u64)sz.QuadPart, 0);
    if (!wh) { CloseHandle(h); return conn_err(c, "Upload af arkivet fejlede: %s", pc->err); }
    static char buf[256 * 1024];
    int ok = 1;
    for (;;) {
        if (CANCELLED()) { ok = 0; conn_err(c, "Afbrudt af brugeren"); break; }
        DWORD n = 0;
        if (!ReadFile(h, buf, sizeof buf, &n, NULL)) { ok = 0; conn_err(c, "Læsefejl"); break; }
        if (!n) break;
        if (pc->ops->write(pc, wh, buf, (int)n)) { ok = 0; conn_err(c, "Upload af arkivet fejlede: %s", pc->err); break; }
        if (j) { j->filebytes += n; }
    }
    CloseHandle(h);
    if (pc->ops->close_write(pc, wh, ok) && ok) { ok = 0; conn_err(c, "Upload af arkivet fejlede: %s", pc->err); }
    if (!ok) { pc->ops->remove(pc, tmpn); return -1; }
    if (a->isnew) {                       /* intet at bytte med */
        if (pc->ops->rename(pc, tmpn, a->apath)) {
            char e2[1024];
            scpy(e2, pc->err, sizeof e2);
            pc->ops->remove(pc, tmpn);
            return conn_err(c, "Arkivet kunne ikke få sit navn: %s", e2);
        }
        if (pc->isarchive && arc_flush(pc, j)) return conn_err(c, "Det ydre arkiv kunne ikke gemmes: %s", pc->err);
        return 0;
    }
    /* byt: original -> .onesftp-gl, ny -> original, slet gammel */
    if (exists_in(pc, dir, oldn)) pc->ops->remove(pc, oldn);
    if (pc->ops->rename(pc, a->apath, oldn)) {
        pc->ops->remove(pc, tmpn);
        return conn_err(c, "Originalen kunne ikke erstattes: %s", pc->err);
    }
    if (pc->ops->rename(pc, tmpn, a->apath)) {
        char e2[1024];
        scpy(e2, pc->err, sizeof e2);
        pc->ops->rename(pc, oldn, a->apath);
        pc->ops->remove(pc, tmpn);
        return conn_err(c, "Det nye arkiv kunne ikke få det rigtige navn: %s", e2);
    }
    pc->ops->remove(pc, oldn);
    a->remsize = (u64)sz.QuadPart;
    a->remmtime = 0;
    if (!pc->isarchive) {
        RList l = {0};
        if (!pc->ops->list(pc, dir, &l))
            for (int i = 0; i < l.n; i++) if (!strcmp(l.v[i].name, a->aname)) { a->remsize = l.v[i].size; a->remmtime = l.v[i].mtime; }
        rlist_free(&l);
    }
    if (pc->isarchive) {                     /* ydre arkiv: gem også det */
        if (arc_flush(pc, j)) return conn_err(c, "Det ydre arkiv kunne ikke gemmes: %s", pc->err);
    }
    return 0;
}

int arc_flush(Conn *c, Job *j)
{
    ArcSt *a = ARC(c);
    if (!a || !a->dirty) return 0;
    c->err[0] = 0;
    EnterCriticalSection(&a->cs);
    int res = -1;
    wchar_t out[MAX_PATH];
    if (a->istemp) _snwprintf(out, MAX_PATH, L"%s\\gemmes-%d.tmp", a->tmpdir, ++a->addseq);
    else {
        wchar_t dir[MAX_PATH];
        wcpy(dir, a->file, MAX_PATH);
        wchar_t *s = wcsrchr(dir, L'\\');
        if (s) *s = 0;
        _snwprintf(out, MAX_PATH, L"%s\\.%s.onesftp-%lu-%d.tmp", dir, L"arkiv", (unsigned long)GetCurrentProcessId(), ++a->addseq);
    }
    out[MAX_PATH - 1] = 0;
    HANDLE ho = CreateFileW(out, GENERIC_WRITE | GENERIC_READ, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_HIDDEN, NULL);
    if (ho == INVALID_HANDLE_VALUE) {
        conn_err(c, "Kan ikke skrive i mappen med arkivet (fejl %lu)", GetLastError());
        LeaveCriticalSection(&a->cs);
        return -1;
    }
    unsigned written = 0;
    applogx(LC_FILE, LOG_INFO, "Gemmer ændringer i arkivet %s", a->apath);
    int r = build_into(a, ho, j, &written);
    CloseHandle(ho);
    if (r || adopt_new(a, out, written, j)) { DeleteFileW(out); goto done; }
    if (a->isnew) {                       /* nyt arkiv: læg det på plads (overskriver aldrig) */
        if (!a->istemp) {
            SetFileAttributesW(out, FILE_ATTRIBUTE_NORMAL);
            if (!MoveFileExW(out, a->file, MOVEFILE_WRITE_THROUGH)) {
                conn_err(c, GetLastError() == ERROR_ALREADY_EXISTS ? "Der findes allerede en fil med det navn" : "Arkivet kunne ikke gemmes (fejl %lu)", GetLastError());
                DeleteFileW(out);
                goto done;
            }
        } else if (put_back(a, out, j)) { DeleteFileW(out); goto done; }
        else DeleteFileW(out);
        a->dirty = 0;
        applogx(LC_FILE, LOG_INFO, "Nyt arkiv oprettet: %s (%u poster)", a->apath, written);
        res = 0;
        goto done;
    }
    if (!a->istemp) {
        /* originalen må ikke være ændret af andre imens */
        WIN32_FILE_ATTRIBUTE_DATA fa;
        if (GetFileAttributesExW(a->file, GetFileExInfoStandard, &fa) && !same_ft(&fa.ftLastWriteTime, &a->ftw)) {
            DeleteFileW(out);
            conn_err(c, "Arkivet er ændret af et andet program, siden det blev åbnet – dine ændringer er IKKE gemt");
            goto done;
        }
        wk_kill(a);                       /* hjælpeprocessen har også et håndtag til originalen */
        CloseHandle(a->hfile);
        a->hfile = NULL;
        SetFileAttributesW(out, FILE_ATTRIBUTE_NORMAL);
        if (!ReplaceFileW(a->file, out, NULL, REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS, NULL, NULL) &&
            !MoveFileExW(out, a->file, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            conn_err(c, "Originalen kunne ikke erstattes (fejl %lu) – den er urørt", GetLastError());
            DeleteFileW(out);
            open_hfile(a);
            goto done;
        }
    } else {
        if (put_back(a, out, j)) { DeleteFileW(out); goto done; }
        wk_kill(a);
        CloseHandle(a->hfile);
        a->hfile = NULL;
        if (!MoveFileExW(out, a->file, MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(out); conn_err(c, "Lokal kopi kunne ikke opdateres"); goto reopen_fail; }
    }
    /* overtag: læs indholdet igen (nye numre) */
    a->dirty = 0;
    if (open_hfile(a)) goto reopen_fail;
    wk_kill(a);
    if (arc_load(a, NULL)) goto reopen_fail;
    applogx(LC_FILE, LOG_INFO, "Arkivet %s er gemt (%u poster)", a->apath, written);
    res = 0;
    goto done;
reopen_fail:
    a->editable = 0;
    scpy(a->ro, "det gemte arkiv kunne ikke læses igen", sizeof a->ro);
    applogx(LC_FILE, LOG_ERR, "Arkivet %s blev gemt, men kunne ikke læses igen: %s", a->apath, c->err);
done:
    LeaveCriticalSection(&a->cs);
    return res;
}

/* ===================================================================================
   Selvtest: OneSFTP.exe /archivetest log
   =================================================================================== */
static int t_ok;
#define TCHK(cond, ...) do { if (cond) applog("  OK:   " __VA_ARGS__); else { applog("  FEJL: " __VA_ARGS__); t_ok = 0; } } while (0)

/* lav et testarkiv med libarchive i denne proces (betroede data – kun til testen) */
static int t_make(const wchar_t *path, int fmt, int filt, const char *const *names, int n, int encrypt)
{
    struct archive *w = archive_write_new();
    if (fmt == 0) archive_write_set_format_zip(w);
    else if (fmt == 1) archive_write_set_format_7zip(w);
    else archive_write_set_format_pax_restricted(w);
    if (fmt == 0) archive_write_set_options(w, "zip:hdrcharset=UTF-8");
    if (encrypt) { archive_write_set_options(w, "zip:encryption=aes256"); archive_write_set_passphrase(w, "hemmelig"); }
    if (filt == 1) archive_write_add_filter_gzip(w);
    if (filt == 2) archive_write_add_filter_xz(w);
    if (filt == 3) archive_write_add_filter_zstd(w);
    if (filt == 4) archive_write_add_filter_bzip2(w);
    if (archive_write_open_filename_w(w, path) != ARCHIVE_OK) { archive_write_free(w); return -1; }
    for (int i = 0; i < n; i++) {
        struct archive_entry *e = archive_entry_new();
        wchar_t *wn = u2w(names[i]);
        archive_entry_copy_pathname_w(e, wn);
        free(wn);
        size_t l = strlen(names[i]);
        int dir = names[i][l - 1] == '/';
        char data[200];
        int dl = snprintf(data, sizeof data, "Indhold af %s – æøå\n", names[i]);
        archive_entry_set_filetype(e, dir ? AE_IFDIR : AE_IFREG);
        archive_entry_set_perm(e, 0644);
        archive_entry_set_size(e, dir ? 0 : dl);
        archive_entry_set_mtime(e, 1700000000, 0);
        archive_write_header(w, e);
        if (!dir) archive_write_data(w, data, (size_t)dl);
        archive_entry_free(e);
    }
    archive_write_close(w);
    archive_write_free(w);
    return 0;
}

static Conn *t_open(const char *path8, char *err, int en)
{
    Job *j = job_new(J_ARCOPEN);
    j->src = &g_localConn;
    scpy(j->arg, path8, sizeof j->arg);
    InterlockedExchange(&g_cancel, 0);
    job_run(j);
    Conn *c = j->result ? NULL : j->dst;
    if (err) scpy(err, j->err, (size_t)en);
    job_free(j);
    return c;
}

static int t_listnames(Conn *c, const char *dir, char *out, int cap)
{
    RList l = {0};
    out[0] = 0;
    if (c->ops->list(c, dir, &l)) return -1;
    /* sortér for stabil sammenligning */
    for (int i = 0; i < l.n; i++)
        for (int k = i + 1; k < l.n; k++)
            if (strcmp(l.v[i].name, l.v[k].name) > 0) { RFile t = l.v[i]; l.v[i] = l.v[k]; l.v[k] = t; }
    size_t o = 0;
    for (int i = 0; i < l.n; i++) sappendf(out, (size_t)cap, &o, "%s%s%s", i ? "," : "", l.v[i].name, l.v[i].isdir ? "/" : "");
    rlist_free(&l);
    return 0;
}

static int t_readall(Conn *c, const char *path, char *out, int cap)
{
    u64 sz = 0;
    void *h = c->ops->open_read(c, path, 0, &sz);
    if (!h) return -1;
    int o = 0, n;
    while ((n = c->ops->read(c, h, out + o, cap - 1 - o)) > 0) o += n;
    int r = c->ops->close_read(c, h, n == 0);
    out[o] = 0;
    return n < 0 || r ? -1 : o;
}

static int t_write(Conn *c, const char *path, const char *data)
{
    void *h = c->ops->open_write(c, path, strlen(data), 0);
    if (!h) return -1;
    int r = c->ops->write(c, h, data, (int)strlen(data));
    return c->ops->close_write(c, h, r == 0) || r ? -1 : 0;
}

/* kaldes fra protokol-selvtesten (/test URL): zip på serveren åbnes, ændres, gemmes og genåbnes */
int arc_remote_selftest(Conn *c, const char *rdir)
{
    int ok = 1;
    wchar_t tp[MAX_PATH], lz[MAX_PATH];
    GetTempPathW(MAX_PATH, tp);
    _snwprintf(lz, MAX_PATH, L"%sonesftp-srvarkiv-%lu.zip", tp, (unsigned long)GetCurrentProcessId());
    static const char *const nm[] = {"a.txt", "d/b.txt"};
    if (t_make(lz, 0, 0, nm, 2, 0)) return -1;
    char lz8[MAX_PATH * 3], rp[1100];
    w2ub(lz, lz8, sizeof lz8);
    path_join(rp, sizeof rp, rdir, "server.zip", c->ops->sep);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    GetFileAttributesExW(lz, GetFileExInfoStandard, &fa);
    RFile f = {0};
    f.name = "server.zip";
    f.size = fa.nFileSizeLow;
    Job *j = job_new(J_COPY);
    int r = job_copy_file(j, &g_localConn, lz8, c, rp, &f);
    job_free(j);
    DeleteFileW(lz);
    if (r) { applog("  arkivtest: upload fejlede: %s", c->err); return -1; }
    for (int round = 0; round < 2 && ok; round++) {
        RList l = {0};
        char dir[1100];
        scpy(dir, rdir, sizeof dir);
        c->ops->list(c, dir, &l);
        RFile rf = {0};
        for (int i = 0; i < l.n; i++) if (!strcmp(l.v[i].name, "server.zip")) rf = l.v[i];
        j = job_new(J_ARCOPEN);
        j->src = c;
        scpy(j->arg, rp, sizeof j->arg);
        j->nitems = 1;
        j->items = calloc(1, sizeof(RFile));
        j->items[0] = rf;
        j->items[0].name = xstrdup("server.zip");
        rlist_free(&l);
        InterlockedExchange(&g_cancel, 0);
        job_run(j);
        Conn *ac = j->result ? NULL : j->dst;
        if (!ac) applog("  arkivtest: åbning fejlede: %s", j->err);
        job_free(j);
        if (!ac) return -1;
        char ls[256];
        t_listnames(ac, "/", ls, sizeof ls);
        if (round == 0) {
            applog("  arkivtest: server.zip indeholder %s (%s)", ls, ac->info);
            if (strcmp(ls, "a.txt,d/")) ok = 0;
            if (t_write(ac, "/d/ny.txt", "fra serveren\n") || ac->ops->remove(ac, "/a.txt")) ok = 0;
            Job *fj = job_new(J_LIST);
            if (arc_flush(ac, fj)) { applog("  arkivtest: gem fejlede: %s", ac->err); ok = 0; }
            job_free(fj);
        } else {
            char d[256];
            t_listnames(ac, "/d", d, sizeof d);
            applog("  arkivtest: efter gem: / = %s, /d = %s", ls, d);
            if (strcmp(ls, "d/") || strcmp(d, "b.txt,ny.txt")) ok = 0;
        }
        ac->ops->disconnect(ac);
        free(ac);
    }
    /* ingen midlertidige filer må være tilbage på serveren */
    RList l = {0};
    c->ops->list(c, rdir, &l);
    for (int i = 0; i < l.n; i++) if (strstr(l.v[i].name, ".onesftp-")) { applog("  arkivtest: rest på serveren: %s", l.v[i].name); ok = 0; }
    rlist_free(&l);
    c->ops->remove(c, rp);
    return ok ? 0 : -1;
}

int run_archivetest(const wchar_t *logfile)
{
    g_logfile = wfopen_own(logfile, L"wb", 1);
    g_testmode = 1;
    t_ok = 1;
    applog("=== OneSFTP arkivtest ===");
    wchar_t td[MAX_PATH], tp[MAX_PATH];
    GetTempPathW(MAX_PATH, tp);
    _snwprintf(td, MAX_PATH, L"%sonesftp-arkivtest-%lu", tp, (unsigned long)GetCurrentProcessId());
    CreateDirectoryW(td, NULL);
    char td8[MAX_PATH * 3];
    w2ub(td, td8, sizeof td8);
    static const char *const names[] = {"mappe/", "mappe/en.txt", "mappe/under/to.txt", "rod.txt", "æøå/blåbær.txt",
                                        "../flugt.txt", "C:/drev.txt", "uden-mappe/fil.txt", "mimetype"};
    static const struct { const char *ext; int fmt, filt; } F[] = {
        {"zip", 0, 0}, {"7z", 1, 0}, {"tar", 2, 0}, {"tar.gz", 2, 1}, {"tar.xz", 2, 2}, {"tar.zst", 2, 3}, {"tar.bz2", 2, 4}};
    for (size_t k = 0; k < sizeof F / sizeof F[0]; k++) {
        wchar_t p[MAX_PATH];
        _snwprintf(p, MAX_PATH, L"%s\\test.%S", td, F[k].ext);
        char p8[MAX_PATH * 3], err[1024], ls[2048], buf[4096];
        w2ub(p, p8, sizeof p8);
        applog("--- %s ---", F[k].ext);
        TCHK(!t_make(p, F[k].fmt, F[k].filt, names, 9, 0), "testarkiv lavet");
        Conn *c = t_open(p8, err, sizeof err);
        TCHK(c != NULL, "arkivet åbnes (%s)", c ? c->info : err);
        if (!c) continue;
        ArcSt *a = ARC(c);
        TCHK(a->hidden == 1, "\"../flugt.txt\" skjules (%d skjult)", a->hidden);
        t_listnames(c, "/", ls, sizeof ls);
        TCHK(!strcmp(ls, "drev.txt,mappe/,mimetype,rod.txt,uden-mappe/,æøå/"), "roden: %s", ls);
        t_listnames(c, "/mappe", ls, sizeof ls);
        TCHK(!strcmp(ls, "en.txt,under/"), "/mappe: %s", ls);
        TCHK(t_readall(c, "/mappe/under/to.txt", buf, sizeof buf) > 0 && strstr(buf, "Indhold af mappe/under/to.txt"), "udpak to.txt");
        TCHK(t_readall(c, "/rod.txt", buf, sizeof buf) > 0 && strstr(buf, "rod.txt"), "udpak rod.txt (tidligere post)");
        TCHK(t_readall(c, "/æøå/blåbær.txt", buf, sizeof buf) > 0 && strstr(buf, "æøå"), "udpak æøå/blåbær.txt");
        TCHK(a->editable, "kan ændres (%s)", a->ro);
        /* ændringer */
        TCHK(!t_write(c, "/mappe/ny.txt", "ny fil\n"), "tilføj fil");
        TCHK(!c->ops->mkdir(c, "/tom"), "ny mappe");
        TCHK(!c->ops->remove(c, "/rod.txt"), "slet fil");
        TCHK(!c->ops->rename(c, "/mappe/under", "/mappe/flyttet"), "omdøb mappe");
        TCHK(!t_write(c, "/mappe/en.txt", "overskrevet\n"), "overskriv fil");
        TCHK(c->ops->mkdir(c, "/mappe") != 0, "mappe findes allerede afvises");
        TCHK(c->ops->rmdir(c, "/mappe") != 0, "ikke-tom mappe kan ikke slettes");
        TCHK(c->ops->rename(c, "/mappe", "/mappe/x") != 0, "mappe ind i sig selv afvises");
        Job *j = job_new(J_LIST);
        int fr = arc_flush(c, j);
        job_free(j);
        TCHK(!fr, "gemt (%s)", fr ? c->err : "ok");
        TCHK(!arc_dirty(c), "intet ugemt");
        t_listnames(c, "/", ls, sizeof ls);
        TCHK(!strcmp(ls, "drev.txt,mappe/,mimetype,tom/,uden-mappe/,æøå/"), "roden efter gem: %s", ls);
        t_listnames(c, "/mappe", ls, sizeof ls);
        TCHK(!strcmp(ls, "en.txt,flyttet/,ny.txt"), "/mappe efter gem: %s", ls);
        TCHK(t_readall(c, "/mappe/flyttet/to.txt", buf, sizeof buf) > 0 && strstr(buf, "mappe/under/to.txt"), "flyttet fil har sit indhold");
        TCHK(t_readall(c, "/mappe/en.txt", buf, sizeof buf) > 0 && !strcmp(buf, "overskrevet\n"), "overskrevet fil");
        TCHK(t_readall(c, "/mappe/ny.txt", buf, sizeof buf) > 0 && !strcmp(buf, "ny fil\n"), "ny fil");
        TCHK(a->hidden == 1, "den farlige post er bevaret, men stadig skjult");
        /* tøm en mappe og slet den */
        TCHK(!c->ops->remove(c, "/mappe/flyttet/to.txt") && !c->ops->rmdir(c, "/mappe/flyttet"), "slet mappe");
        j = job_new(J_LIST);
        fr = arc_flush(c, j);
        job_free(j);
        TCHK(!fr, "gemt igen");
        t_listnames(c, "/mappe", ls, sizeof ls);
        TCHK(!strcmp(ls, "en.txt,ny.txt"), "/mappe: %s", ls);
        c->ops->disconnect(c);
        free(c);
    }
    /* krypteret zip: åbnes, er skrivebeskyttet, kan ikke udpakkes uden adgangskode */
    {
        wchar_t p[MAX_PATH];
        _snwprintf(p, MAX_PATH, L"%s\\krypt.zip", td);
        char p8[MAX_PATH * 3], err[1024], buf[512];
        w2ub(p, p8, sizeof p8);
        static const char *const en[] = {"hemmelig.txt"};
        applog("--- krypteret zip ---");
        t_make(p, 0, 0, en, 1, 1);
        Conn *c = t_open(p8, err, sizeof err);
        TCHK(c != NULL, "krypteret arkiv åbnes");
        if (c) {
            TCHK(!ARC(c)->editable, "skrivebeskyttet: %s", ARC(c)->ro);
            TCHK(t_readall(c, "/hemmelig.txt", buf, sizeof buf) < 0, "kan ikke udpakkes uden adgangskode (%s)", c->err);
            scpy(ARC(c)->pw, "forkert", sizeof ARC(c)->pw);
            ARC(c)->havepw = 1;
            wk_kill(ARC(c));
            TCHK(t_readall(c, "/hemmelig.txt", buf, sizeof buf) < 0, "forkert adgangskode afvises (%s)", c->err);
            scpy(ARC(c)->pw, "hemmelig", sizeof ARC(c)->pw);
            ARC(c)->havepw = 1;
            wk_kill(ARC(c));
            TCHK(t_readall(c, "/hemmelig.txt", buf, sizeof buf) > 0 && strstr(buf, "hemmelig.txt"), "rigtig adgangskode udpakker");
            c->ops->disconnect(c);
            free(c);
        }
    }
    /* ikke et arkiv / skrald */
    {
        wchar_t p[MAX_PATH];
        _snwprintf(p, MAX_PATH, L"%s\\skrald.zip", td);
        HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        DWORD w;
        WriteFile(h, "PK\3\4 dette er ikke et rigtigt arkiv ...........", 48, &w, NULL);
        CloseHandle(h);
        char p8[MAX_PATH * 3], err[1024];
        w2ub(p, p8, sizeof p8);
        applog("--- ødelagt arkiv ---");
        Conn *c = t_open(p8, err, sizeof err);
        TCHK(c == NULL, "ødelagt arkiv afvises pænt (%s)", err);
        if (c) { c->ops->disconnect(c); free(c); }
    }
    /* nye arkiver (Alt+F5) – også inde i et andet arkiv */
    {
        applog("--- nye arkiver ---");
        wchar_t kd[MAX_PATH], f1[MAX_PATH], f2[MAX_PATH];
        _snwprintf(kd, MAX_PATH, L"%s\\kilde", td);
        CreateDirectoryW(kd, NULL);
        _snwprintf(f1, MAX_PATH, L"%s\\under", kd);
        CreateDirectoryW(f1, NULL);
        _snwprintf(f1, MAX_PATH, L"%s\\a.txt", kd);
        _snwprintf(f2, MAX_PATH, L"%s\\under\\b.txt", kd);
        DWORD w;
        HANDLE h = CreateFileW(f1, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        WriteFile(h, "AAAA\n", 5, &w, NULL);
        CloseHandle(h);
        h = CreateFileW(f2, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        WriteFile(h, "bbb blåbær\n", (DWORD)strlen("bbb blåbær\n"), &w, NULL);
        CloseHandle(h);
        char kd8[MAX_PATH * 3];
        w2ub(kd, kd8, sizeof kd8);
        static const char *const ne[] = {"zip", "7z", "tar.gz", "tar.zst", "tar.xz"};
        for (size_t k = 0; k < sizeof ne / sizeof ne[0]; k++) {
            Job *j = job_new(J_ARCNEW);
            j->src = &g_localConn;
            j->dst = &g_localConn;
            scpy(j->srcdir, kd8, sizeof j->srcdir);
            j->nitems = 2;
            j->items = calloc(2, sizeof(RFile));
            j->items[0].name = xstrdup("a.txt");
            j->items[0].size = 5;
            j->items[1].name = xstrdup("under");
            j->items[1].isdir = 1;
            snprintf(j->arg, sizeof j->arg, "%s\\ny.%s", td8, ne[k]);
            char p8[1100], err[1024] = "", ls[512] = "", buf[256] = "";
            scpy(p8, j->arg, sizeof p8);
            InterlockedExchange(&g_cancel, 0);
            job_run(j);
            TCHK(j->result == 0, "ny.%s oprettet (%s)", ne[k], j->err);
            job_free(j);
            Conn *c = t_open(p8, err, sizeof err);
            TCHK(c != NULL, "ny.%s kan åbnes (%s)", ne[k], c ? c->info : err);
            if (!c) continue;
            t_listnames(c, "/", ls, sizeof ls);
            TCHK(!strcmp(ls, "a.txt,under/"), "indhold: %s", ls);
            TCHK(t_readall(c, "/under/b.txt", buf, sizeof buf) > 0 && !strcmp(buf, "bbb blåbær\n"), "under/b.txt udpakkes rigtigt");
            c->ops->disconnect(c);
            free(c);
        }
        /* nyt arkiv inde i ny.zip */
        char z8[1100], err[1024] = "", ls[512] = "";
        snprintf(z8, sizeof z8, "%s\\ny.zip", td8);
        Conn *outer = t_open(z8, err, sizeof err);
        if (outer) {
            Job *j = job_new(J_ARCNEW);
            j->src = &g_localConn;
            j->dst = outer;
            scpy(j->srcdir, kd8, sizeof j->srcdir);
            j->nitems = 1;
            j->items = calloc(1, sizeof(RFile));
            j->items[0].name = xstrdup("a.txt");
            j->items[0].size = 5;
            scpy(j->arg, "/under/indre.tar.gz", sizeof j->arg);
            InterlockedExchange(&g_cancel, 0);
            job_run(j);
            TCHK(j->result == 0, "indre.tar.gz oprettet i ny.zip (%s)", j->err);
            job_free(j);
            t_listnames(outer, "/under", ls, sizeof ls);
            TCHK(!strcmp(ls, "b.txt,indre.tar.gz"), "ny.zip/under: %s", ls);
            /* ind i det indre arkiv */
            RList l = {0};
            outer->ops->list(outer, "/under", &l);
            RFile fi = {0};
            for (int i = 0; i < l.n; i++) if (!strcmp(l.v[i].name, "indre.tar.gz")) fi = l.v[i];
            j = job_new(J_ARCOPEN);
            j->src = outer;
            scpy(j->arg, "/under/indre.tar.gz", sizeof j->arg);
            j->nitems = 1;
            j->items = calloc(1, sizeof(RFile));
            j->items[0] = fi;
            j->items[0].name = xstrdup("indre.tar.gz");
            rlist_free(&l);
            job_run(j);
            Conn *in = j->result ? NULL : j->dst;
            TCHK(in != NULL, "indre arkiv åbnes (%s)", j->err);
            job_free(j);
            if (in) {
                char buf[64] = "";
                TCHK(t_readall(in, "/a.txt", buf, sizeof buf) > 0 && !strcmp(buf, "AAAA\n"), "fil i arkiv i arkiv");
                /* ændring i det indre arkiv gemmes helt ud i det ydre */
                TCHK(!t_write(in, "/c.txt", "ccc\n"), "tilføj i indre arkiv");
                Job *fj = job_new(J_LIST);
                int fr = arc_flush(in, fj);
                job_free(fj);
                TCHK(!fr, "indre arkiv gemt ud i det ydre (%s)", fr ? in->err : "ok");
                in->ops->disconnect(in);
                free(in);
            }
            outer->ops->disconnect(outer);
            free(outer);
            /* kontrol udefra: åbn ny.zip igen, gå ind i indre.tar.gz og find c.txt */
            outer = t_open(z8, err, sizeof err);
            if (outer) {
                outer->ops->list(outer, "/under", &l);
                for (int i = 0; i < l.n; i++) if (!strcmp(l.v[i].name, "indre.tar.gz")) fi = l.v[i];
                j = job_new(J_ARCOPEN);
                j->src = outer;
                scpy(j->arg, "/under/indre.tar.gz", sizeof j->arg);
                j->nitems = 1;
                j->items = calloc(1, sizeof(RFile));
                j->items[0] = fi;
                j->items[0].name = xstrdup("indre.tar.gz");
                rlist_free(&l);
                job_run(j);
                in = j->result ? NULL : j->dst;
                job_free(j);
                ls[0] = 0;
                if (in) { t_listnames(in, "/", ls, sizeof ls); in->ops->disconnect(in); free(in); }
                TCHK(!strcmp(ls, "a.txt,c.txt"), "efter genåbning: %s", ls);
                outer->ops->disconnect(outer);
                free(outer);
            }
        } else TCHK(0, "ny.zip kunne ikke genåbnes (%s)", err);
        /* findes allerede: overskrives aldrig */
        Job *j = job_new(J_ARCNEW);
        j->src = &g_localConn;
        j->dst = &g_localConn;
        scpy(j->srcdir, kd8, sizeof j->srcdir);
        j->nitems = 1;
        j->items = calloc(1, sizeof(RFile));
        j->items[0].name = xstrdup("a.txt");
        scpy(j->arg, z8, sizeof j->arg);
        job_run(j);
        TCHK(j->result != 0, "eksisterende arkiv overskrives ikke (%s)", j->err);
        job_free(j);
    }
    /* hjælpeprocessen må ikke kunne starte andre programmer eller nå netværket – tjekkes af sandkassen;
       her tjekker vi bare, at den faktisk kører i en */
    applog("=== %s ===", t_ok ? "ALLE ARKIVTEST OK" : "ARKIVTEST FEJLEDE");
    applog("TEST RESULTAT: %s", t_ok ? "OK" : "FEJL");
    wchar_t cmd[MAX_PATH + 30];
    _snwprintf(cmd, MAX_PATH + 30, L"%s\\", td);
    SHFILEOPSTRUCTW op;
    memset(&op, 0, sizeof op);
    wchar_t from[MAX_PATH + 2];
    memset(from, 0, sizeof from);
    wcpy(from, td, MAX_PATH);
    op.wFunc = FO_DELETE;
    op.pFrom = from;
    op.fFlags = FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    SHFileOperationW(&op);
    return t_ok ? 0 : 1;
}
