/*
 * OneSFTP - jobs.c : arbejdstråd – forbind, list, kopiér/flyt, slet, synkronisér
 * (c) 2026 Knud Kjølhede Petersen
 */
#define LOG_CAT LC_XFER
#include "onesftp.h"

#define BUFSZ (256 * 1024)

Conn g_localConn = { .ops = &g_localOps, .connected = 1, .islocal = 1 };

/* ---------------- overførselslog ---------------- */
static CRITICAL_SECTION g_xcs;
static LONG g_xinit = 0;

void xlog_path(wchar_t *out, int cap)
{
    wchar_t d[MAX_PATH];
    app_dir(d, MAX_PATH);
    _snwprintf(out, cap, L"%s\\overførsler.log", d);
    out[cap - 1] = 0;
}

static void fmt_sz8(u64 b, char *out, int cap)
{
    if (b < 1024) snprintf(out, cap, "%llu B", (unsigned long long)b);
    else if (b < 1024 * 1024) snprintf(out, cap, "%.1f KB", b / 1024.0);
    else if (b < 1024ull * 1024 * 1024) snprintf(out, cap, "%.1f MB", b / 1048576.0);
    else snprintf(out, cap, "%.2f GB", b / 1073741824.0);
}

void xlog(const char *action, const Conn *c, const char *a, const char *b, u64 size, int ok)
{
    {                                               /* altid i programmets log */
        static const struct { const char *act, *txt, *ftxt; int cat; } A[] = {
            {"UPLOAD", "Uploadet", "Upload", LC_XFER}, {"DOWNLOAD", "Downloadet", "Download", LC_XFER},
            {"KOPI", "Kopieret", "Kopiering", LC_XFER}, {"FLYT", "Flyttet", "Flytning", LC_XFER},
            {"SYNK", "Synkroniseret", "Synkronisering", LC_XFER},
            {"F4-UPLOAD", "Gemt fra editor (F4) og uploadet", "Upload fra editor (F4)", LC_XFER},
            {"F4-HENT", "Hentet til redigering (F4)", "Hentning til editor (F4)", LC_XFER},
            {"MAPPE", "Mappe oprettet", "Oprettelse af mappe", LC_FILE}, {"SLET", "Slettet", "Sletning", LC_FILE},
            {"SLET-MAPPE", "Mappe slettet", "Sletning af mappe", LC_FILE}, {"OMDØB", "Omdøbt", "Omdøbning", LC_FILE},
            {"NY-FIL", "Ny fil oprettet", "Oprettelse af fil", LC_FILE}, {"CHMOD", "Rettigheder ændret", "Ændring af rettigheder", LC_FILE},
            {"KOMMANDO", "Kommando kørt på serveren", "Kommando på serveren", LC_CONN},
            {"UDPAK", "Udpakket", "Udpakning", LC_XFER}, {"NYT-ARKIV", "Nyt arkiv oprettet", "Oprettelse af arkiv", LC_FILE}, {"PAK", "Pakket i arkiv", "Pakning i arkiv", LC_XFER},
        };
        const char *txt = action, *ftxt = action;
        int cat = LC_FILE;
        for (size_t i = 0; i < sizeof A / sizeof A[0]; i++)
            if (!strcmp(A[i].act, action)) { txt = A[i].txt; ftxt = A[i].ftxt; cat = A[i].cat; }
        char where[400] = "";
        if (c && c->isarchive) {
            wchar_t t[600];
            arc_title((Conn *)c, t, 600);
            snprintf(where, sizeof where, " [arkiv %ls]", t);
        } else if (c && !c->islocal) {
            char h[256];
            w2ub(c->site.host, h, sizeof h);
            snprintf(where, sizeof where, " [%ls %s]", g_protoSchemes[c->site.proto], h);
        }
        char sz[32] = "";
        if (size) { sz[0] = ' '; sz[1] = '('; fmt_sz8(size, sz + 2, 26); strcat(sz, ")"); }
        const char *head = ok ? txt : ftxt;
        if (!strcmp(action, "CHMOD")) applogx(cat, ok ? LOG_INFO : LOG_ERR, "%s%s%s: %s → %s%s", ok ? "" : "FEJL – ", head,
                                              ok ? "" : " mislykkedes", a ? a : "", b ? b : "", where);
        else applogx(cat, ok ? LOG_INFO : LOG_ERR, "%s%s%s: %s%s%s%s%s", ok ? "" : "FEJL – ", head, ok ? "" : " mislykkedes",
                     a ? a : "", b ? " → " : "", b ? b : "", ok ? sz : "", where);
    }
    if (!g_set.xferLog) return;
    if (InterlockedCompareExchange(&g_xinit, 1, 0) == 0) InitializeCriticalSection(&g_xcs);
    wchar_t p[MAX_PATH];
    xlog_path(p, MAX_PATH);
    char who[400] = "lokal";
    if (c && c->isarchive) {
        wchar_t t[600];
        arc_title((Conn *)c, t, 600);
        snprintf(who, sizeof who, "arkiv:%ls", t);
    } else if (c && !c->islocal) {
        char u[128], h[256];
        w2ub(c->site.user, u, sizeof u);
        w2ub(c->site.host, h, sizeof h);
        snprintf(who, sizeof who, "%ls://%s%s%s:%d", g_protoSchemes[c->site.proto], u, u[0] ? "@" : "", h, c->site.port);
    }
    SYSTEMTIME st;
    GetLocalTime(&st);
    EnterCriticalSection(&g_xcs);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    int isnew = !GetFileAttributesExW(p, GetFileExInfoStandard, &fa) || (!fa.nFileSizeLow && !fa.nFileSizeHigh);
    if (!isnew && fa.nFileSizeLow > 5 * 1024 * 1024) {
        isnew = 1;
        wchar_t old[MAX_PATH];
        _snwprintf(old, MAX_PATH, L"%s.1", p);
        MoveFileExW(p, old, MOVEFILE_REPLACE_EXISTING);
    }
    char line[3000];
    snprintf(line, sizeof line, "%04d-%02d-%02d %02d:%02d:%02d\t%-9s\t%s\t%s\t%s%s%s\t%llu", st.wYear, st.wMonth, st.wDay,
             st.wHour, st.wMinute, st.wSecond, action, ok ? "OK" : "FEJL", who, a ? a : "", b ? " -> " : "", b ? b : "", size);
    FILE *f = wfopen_own(p, L"ab", 1);
    if (f) {
        if (isnew) fputs("\xEF\xBB\xBF", f);
        if (vault_full()) {                    /* hele programmet krypteret: også loggen */
            BYTE *v;
            DWORD vn;
            if (!vault_encrypt((BYTE *)line, (DWORD)strlen(line) + 1, &v, &vn)) {
                char *b64 = malloc(vn * 2 + 8);
                b64enc(v, (int)vn, b64, 0);
                fprintf(f, "#%s\r\n", b64);
                free(b64);
                free(v);
            }
        } else fprintf(f, "%s\r\n", line);
        fclose(f);
    }
    SecureZeroMemory(line, sizeof line);
    LeaveCriticalSection(&g_xcs);
}

/* Liste med sikkerhedsfilter på fjernservere */
static int do_list(Conn *c, const char *path, RList *l)
{
    int r = c->ops->list(c, path, l);
    if (!c->islocal) rlist_sanitize(l);
    return r;
}

/* Mark-of-the-Web: Windows behandler filen som hentet fra internettet */
static void set_motw(Conn *src, const char *localpath, const char *remotepath)
{
    if (!g_set.motw) return;
    if (src->isarchive && !src->arcnet) return;      /* udpakket fra et lokalt arkiv uden "fra nettet"-mærke */
    char ads[2300], host[256];
    snprintf(ads, sizeof ads, "%s:Zone.Identifier", localpath);
    w2ub(src->site.host, host, sizeof host);
    wchar_t *w = u2w(ads);
    HANDLE h = CreateFileW(w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return;
    char z[2600];
    int n = src->isarchive ? snprintf(z, sizeof z, "%s", arc_motw(src))      /* arkivets eget mærke føres videre */
          : snprintf(z, sizeof z, "[ZoneTransfer]\r\nZoneId=3\r\nHostUrl=%ls://%s%s\r\n", g_protoSchemes[src->site.proto],
                     host, remotepath);
    DWORD wr;
    WriteFile(h, z, (DWORD)n, &wr, NULL);
    CloseHandle(h);
}

static const char *xaction(Job *j, Conn *sc, Conn *dc)
{
    if (j->type == J_EDITPUT) return "F4-UPLOAD";
    if (j->type == J_EDITGET) return "F4-HENT";
    if (j->type == J_SYNCRUN) return "SYNK";
    if (j->move) return "FLYT";
    if (sc->isarchive && !dc->isarchive) return "UDPAK";
    if (dc->isarchive) return "PAK";
    if (sc->islocal && !dc->islocal) return "UPLOAD";
    if (!sc->islocal && dc->islocal) return "DOWNLOAD";
    return "KOPI";
}

/* Afvis farlige navne før der skrives noget */
static int check_name(Conn *dc, const char *dp)
{
    const char *nm = path_name(dp, dc->ops->sep);
    if (name_ok(nm, dc->islocal)) return 0;
    return conn_err(dc, "Afvist af sikkerhedshensyn – ugyldigt eller farligt filnavn: \"%s\"", nm);
}

Job *job_new(int type)
{
    Job *j = calloc(1, sizeof *j);
    j->type = type;
    InitializeCriticalSection(&j->cs);
    return j;
}

void job_free(Job *j)
{
    if (!j) return;
    for (int i = 0; i < j->nitems; i++) free(j->items[i].name);
    free(j->items);
    rlist_free(&j->list);
    free(j->output);
    for (int i = 0; i < j->nsync; i++) { free(j->sync[i].src); free(j->sync[i].dst); free(j->sync[i].f.name); }
    free(j->sync);
    DeleteCriticalSection(&j->cs);
    free(j);
}

static void set_cur(Job *j, const char *path, u64 total)
{
    wchar_t *w = u2w(path);
    EnterCriticalSection(&j->cs);
    wcpy(j->curfile, w, 512);
    LeaveCriticalSection(&j->cs);
    free(w);
    j->filebytes = 0;
    j->filetotal = total;
}

static void fail(Job *j, Conn *c)
{
    scpy(j->err, c->err[0] ? c->err : "Ukendt fejl", sizeof j->err);
    j->result = -1;
}

/* Genopret tabt forbindelse */
static int ensure(Job *j, Conn *c)
{
    if (!c || c->islocal) return 0;
    if (c->connected && !c->lost) return 0;
    applog("Forbindelsen er tabt – genopretter ...");
    if (c->priv) c->ops->disconnect(c);
    if (c->ops->connect(c)) { fail(j, c); return -1; }
    return 0;
}

static const RFile *find_in(const RList *l, const char *name, int ci)
{
    for (int i = 0; i < l->n; i++)
        if (ci ? !_stricmp(l->v[i].name, name) : !strcmp(l->v[i].name, name)) return &l->v[i];
    return NULL;
}

/* Spørg om fejl. Returnerer ER_RETRY / ER_SKIP / ER_CANCEL */
static int on_error(Job *j, Conn *c)
{
    if (CANCELLED()) return ER_CANCEL;
    j->failcount++;
    if (j->skipall || j->silent) { scpy(j->err, c->err, sizeof j->err); return ER_SKIP; }
    wchar_t *w = u2w(c->err);
    int r = ui_ask(ASK_ERROR, w);
    free(w);
    if (r == ER_SKIPALL) { j->skipall = 1; r = ER_SKIP; }
    if (r == ER_CANCEL) InterlockedExchange(&g_cancel, 1);
    if (r == ER_SKIP) scpy(j->err, c->err, sizeof j->err);
    if (r == ER_RETRY) { j->failcount--; ensure(j, c); }
    return r;
}

/* ---------------- kopiering af én fil ---------------- */
static int copy_file(Job *j, Conn *sc, const char *sp, Conn *dc, const char *dp, const RFile *f, const RList *dl,
                     int force)
{
    u64 offset = 0;
    const RFile *ex = dl ? find_in(dl, f->name, dc->islocal) : NULL;
    if (ex && !ex->isdir && !force) {
        int ow = j->overwrite;
        if (!ow && !g_set.confirmOverwrite) ow = OW_ALL;
        if (ow == OW_NEWER) {
            if (f->mtime && ex->mtime && f->mtime <= ex->mtime) { j->filesdone++; return 0; }
        } else if (ow == OW_NONE) { j->filesdone++; return 0; }
        else if (ow != OW_ALL) {
            wchar_t sz1[40], sz2[40], t1[40], t2[40], txt[1600];
            fmt_size(f->size, sz1, 40);
            fmt_size(ex->size, sz2, 40);
            fmt_time(f->mtime, t1, 40);
            fmt_time(ex->mtime, t2, 40);
            wchar_t *wp = u2w(dp);
            _snwprintf(txt, 1600, L"Filen findes allerede:\n%s\n\nNy:\t\t%s bytes   %s\nEksisterende:\t%s bytes   %s%s",
                       wp, sz1, t1, sz2, t2,
                       (ex->mtime > f->mtime && f->mtime) ? L"\n\nBemærk: den eksisterende fil er NYERE." : L"");
            free(wp);
            int r = ui_ask(ASK_OVERWRITE, txt);
            switch (r) {
            case OW_ALL: j->overwrite = OW_ALL; break;
            case OW_NONE: j->overwrite = OW_NONE; j->filesdone++; return 0;
            case OW_NEWER:
                j->overwrite = OW_NEWER;
                if (f->mtime && ex->mtime && f->mtime <= ex->mtime) { j->filesdone++; return 0; }
                break;
            case OW_NO: j->filesdone++; return 0;
            case OW_RESUME: if (ex->size < f->size) offset = ex->size; break;
            case OW_CANCEL: InterlockedExchange(&g_cancel, 1); return -2;
            default: break;
            }
        }
    }
    static char *buf = NULL;
    if (!buf) buf = malloc(BUFSZ);
    if (check_name(dc, dp)) {
        xlog(xaction(j, sc, dc), sc->islocal ? dc : sc, sp, dp, 0, 0);
        int r = on_error(j, dc);
        if (r == ER_CANCEL) return -2;
        j->filesdone++;
        return -1;
    }
retry:
    if (CANCELLED()) return -2;
    if (ensure(j, sc) || ensure(j, dc)) return -2;
    set_cur(j, sp, f->size);
    j->filebytes = offset;
    u64 size = f->size;
    Conn *bad = NULL;
    void *rh = sc->ops->open_read(sc, sp, offset, &size);
    if (!rh) bad = sc;
    void *wh = NULL;
    if (rh) {
        if (size != f->size && size) { j->bytestotal += size - f->size; j->filetotal = size; }
        wh = dc->ops->open_write(dc, dp, size, offset);
        if (!wh) { sc->ops->close_read(sc, rh, 0); bad = dc; }
    }
    int ok = 1;
    if (!bad) {
        j->bytesdone += offset;
        /* hastighedsgrænse (Indstillinger → Forbindelse): til en server = upload, fra en server = download */
        int lim = (!dc->islocal && !dc->isarchive) ? g_set.limitUpKB : (!sc->islocal && !sc->isarchive) ? g_set.limitDownKB : 0;
        int chunk = BUFSZ;
        if (lim > 0) {                                   /* mindre bidder => jævn hastighed */
            long long c2 = (long long)lim * 1024 / 4;
            if (c2 < 4096) c2 = 4096;
            if (c2 < chunk) chunk = (int)c2;
        }
        ULONGLONG t0 = GetTickCount64();
        u64 sent = 0;
        for (;;) {
            if (CANCELLED()) { ok = 0; break; }
            int n = sc->ops->read(sc, rh, buf, chunk);
            if (n < 0) { ok = 0; bad = sc; break; }
            if (n == 0) break;
            if (dc->ops->write(dc, wh, buf, n)) { ok = 0; bad = dc; break; }
            j->filebytes += (u64)n;
            j->bytesdone += (u64)n;
            if (lim > 0) {
                sent += (u64)n;
                ULONGLONG want = sent * 1000ULL / ((u64)lim * 1024ULL);
                for (;;) {
                    ULONGLONG el = GetTickCount64() - t0;
                    if (el >= want || CANCELLED()) break;
                    DWORD d = (DWORD)(want - el);
                    Sleep(d > 200 ? 200 : d);
                }
            }
        }
        int r1 = sc->ops->close_read(sc, rh, ok);
        int r2 = dc->ops->close_write(dc, wh, ok);
        if (ok && r2) { ok = 0; bad = dc; }
        else if (ok && r1) { ok = 0; bad = sc; }
    }
    if (bad || !ok) {
        xlog(xaction(j, sc, dc), sc->islocal ? dc : sc, sp, dp, j->filebytes, 0);
        if (CANCELLED()) return -2;
        if (!bad) bad = dc;
        int r = on_error(j, bad);
        if (r == ER_RETRY) { j->bytesdone -= j->filebytes; goto retry; }
        if (r == ER_SKIP) { j->filesdone++; return -1; }
        return -2;
    }
    if (g_set.keepTime && f->mtime > 0 && dc->ops->setmtime) dc->ops->setmtime(dc, dp, f->mtime);
    if (!dc->islocal && dc->ops->chmod && g_set.upPermMode && j->type != J_EDITPUT) {
        unsigned m = (g_set.upPermMode == 2 && f->hasperm) ? (f->perm & 07777) : g_set.upFilePerm;
        dc->ops->chmod(dc, dp, m);
    }
    if (dc->islocal && !sc->islocal) set_motw(sc, dp, sp);
    xlog(xaction(j, sc, dc), sc->islocal ? dc : sc, sp, dp, j->filebytes, 1);
    if (j->move) sc->ops->remove(sc, sp);
    j->filesdone++;
    j->okcount++;
    return 0;
}

/* ---------------- rekursiv kopiering ---------------- */
static int copy_tree(Job *j, Conn *sc, const char *sp, Conn *dc, const char *dp, const RFile *f, const RList *dl)
{
    if (CANCELLED()) return -2;
    if (!f->isdir && g_set.exeDownload == 2 && !sc->islocal && (!sc->isarchive || sc->arcnet) && dc->islocal && is_risky_ext(f->name)) {
        applogx(LC_SECURITY, LOG_WARN, "Download af programfil blokeret: %s", sp);   /* Indstillinger → Sikkerhed → Beskyttelse */
        j->failcount++;
        scpy(j->err, "Download af programfiler er blokeret (Indstillinger → Sikkerhed → Beskyttelse)", sizeof j->err);
        return -1;
    }
    if (!f->isdir) return copy_file(j, sc, sp, dc, dp, f, dl, 0);
    const RFile *ex = dl ? find_in(dl, f->name, dc->islocal) : NULL;
    if (check_name(dc, dp)) {
        int r = on_error(j, dc);
        return r == ER_CANCEL ? -2 : -1;
    }
    for (;;) {
        if (ex) break;
        if (!dc->ops->mkdir(dc, dp)) {
            if (!dc->islocal && dc->ops->chmod && g_set.upPermMode)
                dc->ops->chmod(dc, dp, (g_set.upPermMode == 2 && f->hasperm) ? (f->perm & 07777) : g_set.upDirPerm);
            xlog("MAPPE", sc->islocal ? dc : sc, dp, NULL, 0, 1);
            break;
        }
        int r = on_error(j, dc);
        if (r == ER_RETRY) continue;
        return r == ER_SKIP ? -1 : -2;
    }
    RList sl = {0}, dlist = {0};
    for (;;) {
        set_cur(j, sp, 0);
        if (!do_list(sc, sp, &sl)) break;
        int r = on_error(j, sc);
        if (r == ER_RETRY) { rlist_free(&sl); continue; }
        return r == ER_SKIP ? -1 : -2;
    }
    if (ex) do_list(dc, dp, &dlist);
    int res = 0;
    for (int i = 0; i < sl.n; i++) {
        if (!sl.v[i].isdir) { j->bytestotal += sl.v[i].size; j->filestotal++; }
    }
    for (int i = 0; i < sl.n && res != -2; i++) {
        char s2[2048], d2[2048];
        path_join(s2, sizeof s2, sp, sl.v[i].name, sc->ops->sep);
        path_join(d2, sizeof d2, dp, sl.v[i].name, dc->ops->sep);
        int r = copy_tree(j, sc, s2, dc, d2, &sl.v[i], &dlist);
        if (r) res = r;
    }
    rlist_free(&sl);
    rlist_free(&dlist);
    if (!res && j->move) sc->ops->rmdir(sc, sp);
    return res;
}

/* til arkiv.c: hent én fil med fremdrift og fejlhåndtering */
int job_copy_file(Job *j, Conn *sc, const char *sp, Conn *dc, const char *dp, const RFile *f)
{
    return copy_file(j, sc, sp, dc, dp, f, NULL, 1) ? -1 : 0;
}

/* ---------------- søg efter filer (Alt+F7) ---------------- */
/* jokertegn * og ?; flere mønstre adskilt af ; eller , – store/små bogstaver ens (a-z) */
static int wild1(const char *p, const char *s)
{
    /* klassisk jokertegn-match uden rekursion: højst O(navn × mønster), også for "*a*a*a*b" */
    const char *star = NULL, *ss = s;
    while (*s) {
        if (*p == '*') { star = p++; ss = s; continue; }
        if (*p && (*p == '?' || tolower((unsigned char)*p) == tolower((unsigned char)*s))) { p++; s++; continue; }
        if (star) { p = star + 1; s = ++ss; continue; }
        return 0;
    }
    while (*p == '*') p++;
    return !*p;
}

static int wild_any(const char *pats, const char *name)
{
    if (!pats[0]) return 1;
    char one[256];
    const char *p = pats;
    while (*p) {
        while (*p == ';' || *p == ',' || *p == ' ') p++;
        const char *s = p;
        while (*p && *p != ';' && *p != ',') p++;
        size_t l = (size_t)(p - s);
        while (l && s[l - 1] == ' ') l--;
        if (!l || l >= sizeof one) continue;
        memcpy(one, s, l);
        one[l] = 0;
        if (!strchr(one, '*') && !strchr(one, '?')) {            /* "rapport" = indeholder "rapport" */
            char t[260];
            snprintf(t, sizeof t, "*%s*", one);
            if (wild1(t, name)) return 1;
        } else if (wild1(one, name)) return 1;
    }
    return 0;
}

/* indeholder filen teksten? Store og små bogstaver er ens (også æ/Æ, é/É osv.).
   Filen læses som UTF-8, Windows-tegnsæt (ANSI) og UTF-16, så fx .ini-filer i UTF-16 også findes.
   Lokale filer over 500 MB og filer på servere/i arkiver over 5 MB springes over. */
static WCHAR *g_fold, g_ansi[256];

static void fold_init(void)
{
    if (g_fold) return;
    WCHAR *f = malloc(65536 * sizeof(WCHAR));
    if (!f) return;
    for (int i = 0; i < 65536; i++) f[i] = (WCHAR)i;
    f[0] = 1;                                           /* CharLowerBuff stopper ikke ved 0, men for en sikkerheds skyld */
    CharLowerBuffW(f, 65536);
    f[0] = 0;
    for (int i = 0; i < 256; i++) {
        char c = (char)i;
        WCHAR w = 0;
        if (MultiByteToWideChar(CP_ACP, 0, &c, 1, &w, 1) != 1) w = (WCHAR)i;
        g_ansi[i] = w;
    }
    g_fold = f;
}

/* matcher pattern (allerede gjort til små bogstaver) ved b[i] i én af de tre kodninger */
static int match_at(const unsigned char *b, size_t have, size_t i, const WCHAR *pw, size_t pl)
{
    /* UTF-16 LE */
    size_t j = i, k = 0;
    while (k < pl && j + 1 < have && g_fold[b[j] | (b[j + 1] << 8)] == pw[k]) { j += 2; k++; }
    if (k == pl) return 1;
    /* UTF-8 (ugyldige bytes læses som ANSI) */
    j = i;
    k = 0;
    while (k < pl && j < have) {
        unsigned c = b[j], cp;
        int n = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 0;
        if (n > 1 && j + (size_t)n <= have) {
            cp = c & (n == 2 ? 0x1F : 0x0F);
            for (int m = 1; m < n; m++) {
                if ((b[j + m] & 0xC0) != 0x80) { n = 0; break; }
                cp = (cp << 6) | (b[j + m] & 0x3F);
            }
        } else if (n == 1) cp = c;
        else n = 0;
        if (!n) { cp = g_ansi[c]; n = 1; }
        if (cp > 0xFFFF || g_fold[cp] != pw[k]) break;
        j += (size_t)n;
        k++;
    }
    if (k == pl) return 1;
    /* ANSI (Windows-tegnsæt) */
    j = i;
    k = 0;
    while (k < pl && j < have && g_fold[g_ansi[b[j]]] == pw[k]) { j++; k++; }
    return k == pl;
}

/* teksten gjort klar til match_at: UTF-16 med små bogstaver (NULL = ingen tegntabel) */
static WCHAR *fold_pattern(const char *text, size_t *pl)
{
    fold_init();
    if (!g_fold) return NULL;
    WCHAR *pw = u2w(text);
    if (!pw) return NULL;
    *pl = wcslen(pw);
    for (size_t i = 0; i < *pl; i++) pw[i] = g_fold[pw[i]];
    return pw;
}

/* findes teksten et sted i b[0..have)? */
static int buf_contains(const unsigned char *b, size_t have, const WCHAR *pw, size_t pl)
{
    for (size_t i = 0; i < have; i++) if (match_at(b, have, i, pw, pl)) return 1;
    return 0;
}

static int file_contains(Job *j, const char *path, const char *text)
{
    if (!text[0]) return 1;
    size_t pl = 0;
    WCHAR *pw = fold_pattern(text, &pl);
    if (!pw) return 0;
    size_t over = pl * 4 + 4;                              /* nok til ét fund hen over to bidder */
    wchar_t *w = u2w(path);
    HANDLE h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) { free(pw); return 0; }
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart > 500ll * 1024 * 1024) { CloseHandle(h); free(pw); return 0; }
    const size_t CH = 1024 * 1024;
    unsigned char *b = malloc(CH + over);
    if (!b) { CloseHandle(h); free(pw); return 0; }
    size_t keep = 0;
    int found = 0;
    for (;;) {
        if (CANCELLED()) break;
        DWORD n = 0;
        if (!ReadFile(h, b + keep, (DWORD)CH, &n, NULL) || !n) break;
        size_t have = keep + n;
        if (buf_contains(b, have, pw, pl)) { found = 1; break; }
        keep = over < have ? over : have;
        memmove(b, b + have - keep, keep);
    }
    free(b);
    free(pw);
    CloseHandle(h);
    (void)j;
    return found;
}

/* fil på en server eller i et arkiv: indeholder den teksten? Filen læses KUN ind i hukommelsen
   (aldrig til disken) og kun, hvis den højst er 5 MB – større filer springes over. */
#define SEARCH_REMOTE_MAX (5u * 1024 * 1024)
static int remote_contains(Job *j, Conn *c, const char *path, const RFile *f, const char *text)
{
    if (!text[0]) return 1;
    if (f->size > SEARCH_REMOTE_MAX || !c->ops->open_read) return 0;
    size_t pl = 0;
    WCHAR *pw = fold_pattern(text, &pl);
    if (!pw) return 0;
    set_cur(j, path, 0);
    u64 sz = 0;
    void *h = c->ops->open_read(c, path, 0, &sz);
    if (!h) { free(pw); return 0; }
    unsigned char *b = sz <= SEARCH_REMOTE_MAX ? malloc(SEARCH_REMOTE_MAX + 1) : NULL;
    if (!b) { c->ops->close_read(c, h, 0); free(pw); return 0; }
    size_t n = 0;
    int r = 0;
    while (n <= SEARCH_REMOTE_MAX && !CANCELLED() && (r = c->ops->read(c, h, (char *)b + n, (int)(SEARCH_REMOTE_MAX + 1 - n))) > 0)
        n += (size_t)r;
    c->ops->close_read(c, h, r == 0 && n <= SEARCH_REMOTE_MAX);
    /* større end listen sagde (over 5 MB), læsefejl eller afbrudt: springes over */
    int found = r == 0 && n <= SEARCH_REMOTE_MAX && !CANCELLED() && buf_contains(b, n, pw, pl);
    SecureZeroMemory(b, n);
    free(b);
    free(pw);
    return found;
}

/* mappestørrelse: alle filer i mappen og dens undermapper (links følges ikke) */
static u64 dirsize_walk(Job *j, Conn *c, const char *dir, int depth)
{
    if (CANCELLED() || depth > 64) return 0;
    set_cur(j, dir, 0);
    RList l = {0};
    if (do_list(c, dir, &l)) { rlist_free(&l); return 0; }
    u64 sum = 0;
    char sep = c->ops->sep;
    for (int i = 0; i < l.n && !CANCELLED(); i++) {
        RFile *f = &l.v[i];
        if (!strcmp(f->name, ".") || !strcmp(f->name, "..")) continue;
        if (f->isdir) {
            if (f->islink) continue;
            char sub[2048];
            path_join(sub, sizeof sub, dir, f->name, sep);
            sum += dirsize_walk(j, c, sub, depth + 1);
        } else {
            sum += f->size;
            j->filesdone++;
        }
    }
    rlist_free(&l);
    return sum;
}

static void search_walk(Job *j, Conn *c, const char *dir, const char *rel, int depth)
{
    if (CANCELLED() || depth > 40 || j->list.n >= 5000) return;
    set_cur(j, dir, 0);
    RList l = {0};
    if (do_list(c, dir, &l)) { rlist_free(&l); return; }
    char sep = c->ops->sep;
    for (int i = 0; i < l.n && !CANCELLED() && j->list.n < 5000; i++) {
        RFile *f = &l.v[i];
        if (!strcmp(f->name, ".") || !strcmp(f->name, "..")) continue;
        char sub[2048], r2[1024];
        path_join(sub, sizeof sub, dir, f->name, sep);
        if (rel[0]) snprintf(r2, sizeof r2, "%s%c%s", rel, sep, f->name);
        else scpy(r2, f->name, sizeof r2);
        int hit = wild_any(j->arg2, f->name);
        if (hit && j->focus[0])
            hit = !f->isdir && (c->islocal ? file_contains(j, sub, j->focus) : remote_contains(j, c, sub, f, j->focus));
        if (hit) {
            RFile g = *f;
            g.name = xstrdup(r2);
            rlist_add(&j->list, &g);
        }
        if (f->isdir && !f->islink && j->move) search_walk(j, c, sub, r2, depth + 1);
    }
    rlist_free(&l);
}

/* ---------------- sletning ---------------- */
static int delete_tree(Job *j, Conn *c, const char *path, const RFile *f)
{
    if (CANCELLED()) return -2;
    set_cur(j, path, 0);
    if (f->isdir && !f->islink) {
        RList l = {0};
        for (;;) {
            if (!do_list(c, path, &l)) break;
            int r = on_error(j, c);
            if (r == ER_RETRY) { rlist_free(&l); continue; }
            return r == ER_SKIP ? -1 : -2;
        }
        int res = 0;
        for (int i = 0; i < l.n && res != -2; i++) {
            char p2[2048];
            path_join(p2, sizeof p2, path, l.v[i].name, c->ops->sep);
            int r = delete_tree(j, c, p2, &l.v[i]);
            if (r) res = r;
        }
        rlist_free(&l);
        if (res) return res;
        for (;;) {
            if (!c->ops->rmdir(c, path)) break;
            int r = on_error(j, c);
            if (r == ER_RETRY) continue;
            xlog("SLET-MAPPE", c, path, NULL, 0, 0);
            return r == ER_SKIP ? -1 : -2;
        }
        xlog("SLET-MAPPE", c, path, NULL, 0, 1);
        j->okcount++;
        return 0;
    }
    for (;;) {
        int rr = (f->isdir && f->islink && !c->islocal) ? c->ops->remove(c, path) : c->ops->remove(c, path);
        if (!rr) break;
        int r = on_error(j, c);
        if (r == ER_RETRY) continue;
        xlog("SLET", c, path, NULL, f->size, 0);
        return r == ER_SKIP ? -1 : -2;
    }
    xlog("SLET", c, path, NULL, f->size, 1);
    j->filesdone++;
    j->okcount++;
    return 0;
}

static int delete_local_recycle(Job *j)
{
    size_t total = 2;
    wchar_t **paths = calloc(j->nitems, sizeof(wchar_t *));
    for (int i = 0; i < j->nitems; i++) {
        char p[2048];
        path_join(p, sizeof p, j->srcdir, j->items[i].name, '\\');
        paths[i] = u2w(p);
        total += wcslen(paths[i]) + 1;
    }
    wchar_t *list = calloc(total, sizeof(wchar_t)), *o = list;
    for (int i = 0; i < j->nitems; i++) {
        wcscpy(o, paths[i]);
        o += wcslen(paths[i]) + 1;
        free(paths[i]);
    }
    free(paths);
    SHFILEOPSTRUCTW op;
    memset(&op, 0, sizeof op);
    op.wFunc = FO_DELETE;
    op.pFrom = list;
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_NO_CONNECTED_ELEMENTS;
    /* skal-funktionerne er hurtigst og stabilest i en STA-tråd (sådan som Stifinder selv kører dem) */
    HRESULT ci = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    int r = SHFileOperationW(&op);
    if (SUCCEEDED(ci)) CoUninitialize();
    free(list);
    if (r || op.fAnyOperationsAborted) {
        snprintf(j->err, sizeof j->err, "Nogle filer kunne ikke flyttes til papirkurven (fejl %d)", r);
        j->result = -1;
    }
    return 0;
}

/* ---------------- synkronisering ---------------- */
static void sync_add(Job *j, const char *s, const char *d, const RFile *f, int action)
{
    j->sync = realloc(j->sync, (j->nsync + 1) * sizeof(SyncItem));
    SyncItem *it = &j->sync[j->nsync++];
    it->src = xstrdup(s);
    it->dst = xstrdup(d);
    it->f = *f;
    it->f.name = xstrdup(f->name);
    it->action = action;
    if (action == 1) { j->nsynccopy++; j->syncbytes += f->size; }
    if (action >= 3) j->nsyncdel++;
}

static int sync_scan(Job *j, Conn *sc, const char *sp, Conn *dc, const char *dp, int dexists)
{
    if (CANCELLED()) return -2;
    set_cur(j, sp, 0);
    RList sl = {0}, dl = {0};
    if (do_list(sc, sp, &sl)) { fail(j, sc); return -2; }
    if (dexists && do_list(dc, dp, &dl)) { rlist_free(&sl); fail(j, dc); return -2; }
    int ci = dc->islocal || sc->islocal;
    int res = 0;
    for (int i = 0; i < sl.n && !res; i++) {
        RFile *f = &sl.v[i];
        if (!g_set.showHidden && f->hidden) continue;
        char s2[2048], d2[2048];
        path_join(s2, sizeof s2, sp, f->name, sc->ops->sep);
        path_join(d2, sizeof d2, dp, f->name, dc->ops->sep);
        const RFile *ex = find_in(&dl, f->name, ci);
        if (f->isdir) {
            if (!ex) sync_add(j, s2, d2, f, 2);
            res = sync_scan(j, sc, s2, dc, d2, ex != NULL);
        } else {
            int need = !ex || ex->isdir || ex->size != f->size;
            int tol = sc->tprec > dc->tprec ? sc->tprec : dc->tprec;
            if (tol < 2) tol = 2;
            if (!need && !j->sizeonly && f->mtime && ex->mtime && f->mtime >= ex->mtime + tol) need = 1;
            if (need) sync_add(j, s2, d2, f, 1);
        }
    }
    if (j->syncdelete && !res) {
        for (int i = 0; i < dl.n; i++) {
            if (!find_in(&sl, dl.v[i].name, ci)) {
                char d2[2048];
                path_join(d2, sizeof d2, dp, dl.v[i].name, dc->ops->sep);
                sync_add(j, "", d2, &dl.v[i], dl.v[i].isdir ? 4 : 3);
            }
        }
    }
    rlist_free(&sl);
    rlist_free(&dl);
    return res;
}

static void sync_run(Job *j)
{
    j->bytestotal = j->syncbytes;
    j->filestotal = j->nsynccopy;
    for (int i = 0; i < j->nsync && !CANCELLED(); i++) {
        SyncItem *it = &j->sync[i];
        int r = 0;
        switch (it->action) {
        case 1: r = copy_file(j, j->src, it->src, j->dst, it->dst, &it->f, NULL, 1); break;
        case 2:
            for (;;) {
                if (!j->dst->ops->mkdir(j->dst, it->dst)) break;
                int e = on_error(j, j->dst);
                if (e != ER_RETRY) { r = e == ER_SKIP ? -1 : -2; break; }
            }
            break;
        case 3:
        case 4: r = delete_tree(j, j->dst, it->dst, &it->f); break;
        }
        if (r == -2) break;
    }
}

/* ---------------- chmod ---------------- */
static void chmod_tree(Job *j, Conn *c, const char *path, const RFile *f)
{
    if (CANCELLED()) return;
    set_cur(j, path, 0);
    unsigned m = j->mode;
    if (f->isdir && j->recursive) {
        RList l = {0};
        if (!do_list(c, path, &l)) {
            for (int i = 0; i < l.n; i++) {
                char p2[2048];
                path_join(p2, sizeof p2, path, l.v[i].name, c->ops->sep);
                chmod_tree(j, c, p2, &l.v[i]);
            }
        }
        rlist_free(&l);
    }
    /* Ved rekursiv: filer mister x-bit hvis brugeren har valgt "kun mapper får x" -> vi holder det enkelt */
    if (c->ops->chmod(c, path, m)) { if (on_error(j, c) == ER_RETRY) c->ops->chmod(c, path, m); }
    else j->okcount++;
    char ms[16];
    snprintf(ms, sizeof ms, "%04o", m);
    xlog("CHMOD", c, path, ms, 0, 1);
}

/* ---------------- hovedfunktion ---------------- */
static const char *job_kind(const Job *j)
{
    switch (j->type) {
    case J_CONNECT: return "Forbind";
    case J_LIST: return "Vis mappe";
    case J_COPY:
        if (j->move) return "Flyt";
        if (j->src && j->dst && j->src->islocal && !j->dst->islocal) return "Upload";
        if (j->src && j->dst && !j->src->islocal && j->dst->islocal) return "Download";
        return "Kopiér";
    case J_DELETE: return "Slet";
    case J_MKDIR: return "Ny mappe";
    case J_RENAME: return "Omdøb";
    case J_CHMOD: return "Rettigheder";
    case J_NEWFILE: return "Ny fil";
    case J_EDITGET: return "Hent til editor";
    case J_EDITPUT: return "Upload fra editor";
    case J_KEEPALIVE: return "Livstegn";
    case J_EXEC: return "Kommando";
    case J_SYNCSCAN: return "Synkronisering – sammenligning";
    case J_SYNCRUN: return "Synkronisering";
    case J_ARCOPEN: return "Åbn arkiv";
    case J_ARCNEW: return "Pak i nyt arkiv";
    case J_PEEK: return "Hurtigvisning";
    case J_SEARCH: return "Søg efter filer";
    case J_DIRSIZE: return "Beregn mappestørrelser";
    }
    return "Handling";
}

static void run_copy(Job *j)
{
    RList dl = {0};
    do_list(j->dst, j->dstdir, &dl);
    for (int i = 0; i < j->nitems; i++) if (!j->items[i].isdir) { j->bytestotal += j->items[i].size; j->filestotal++; }
    for (int i = 0; i < j->nitems && !CANCELLED(); i++) {
        char s2[2048], d2[2048];
        RFile f = j->items[i];
        path_join(s2, sizeof s2, j->srcdir, f.name, j->src->ops->sep);
        const char *tn = (j->nitems == 1 && j->arg2[0]) ? j->arg2 : f.name;   /* "kopiér som" */
        if (j->flat) tn = path_name(f.name, j->src->ops->sep);                 /* fra søgning: kun filnavnet */
        path_join(d2, sizeof d2, j->dstdir, tn, j->dst->ops->sep);
        RFile f2 = f;
        f2.name = (char *)tn;
        if (j->src == j->dst && j->move) {          /* flyt på samme server = omdøb */
            if (j->src->ops->rename(j->src, s2, d2)) { if (on_error(j, j->src) == ER_CANCEL) break; }
            else j->okcount++;
            continue;
        }
        /* f2 bruges til at finde eksisterende fil med det nye navn */
        if (copy_tree(j, j->src, s2, j->dst, d2, &f2, &dl) == -2) break;
    }
    rlist_free(&dl);
    if (CANCELLED() && !j->err[0]) scpy(j->err, "Afbrudt af brugeren", sizeof j->err);
    if (j->failcount && j->result == 0) j->result = -1;
    if (!j->failcount && !CANCELLED()) j->result = 0;
}

static void job_run_inner(Job *j);

void job_run(Job *j)
{
    int quiet = j->type == J_KEEPALIVE || j->type == J_LIST;
    int cat = (j->type == J_COPY || j->type == J_SYNCRUN || j->type == J_SYNCSCAN || j->type == J_EDITGET || j->type == J_EDITPUT) ? LC_XFER
              : j->type == J_CONNECT || j->type == J_EXEC ? LC_CONN : LC_FILE;
    if (!quiet && j->type != J_CONNECT) {
        if (j->nitems) applogx(cat, LOG_INFO, "%s startet: %d element(er) i %s%s%s", job_kind(j), j->nitems, j->srcdir,
                               j->dstdir[0] ? " → " : "", j->dstdir);
        else applogx(cat, LOG_INFO, "%s startet: %s%s%s", job_kind(j), j->arg, j->arg2[0] && j->type != J_EXEC ? " → " : "",
                     j->type != J_EXEC ? j->arg2 : "");
    }
    job_run_inner(j);
    /* arkiver: gem ændringerne tilbage (ny fil ved siden af, kontrolleres, erstatter originalen) */
    if (j->type != J_KEEPALIVE && j->type != J_ARCOPEN && j->type != J_ARCNEW && j->type != J_PEEK && j->type != J_SEARCH && j->type != J_DIRSIZE) {
        Conn *cs[2] = {j->src, j->dst};
        for (int i = 0; i < 2; i++) {
            Conn *c = cs[i];
            if (!c || (i == 1 && c == cs[0]) || !arc_dirty(c)) continue;
            if (CANCELLED()) {                   /* det, der nåede at blive kopieret, gemmes alligevel */
                applog("Gemmer det, der nåede at komme med i arkivet, før afbrydelsen");
                InterlockedExchange(&g_cancel, 0);
            }
            if (arc_flush(c, j)) {
                if (!j->result || !j->err[0]) scpy(j->err, c->err, sizeof j->err);
                else {
                    char t[1024];
                    snprintf(t, sizeof t, "%s – og arkivet kunne ikke gemmes: %s", j->err, c->err);
                    scpy(j->err, t, sizeof j->err);
                }
                j->result = -1;
                applogx(LC_FILE, LOG_ERR, "FEJL – arkivet blev ikke gemt: %s", c->err);
            }
        }
    }
    DWORD ms = GetTickCount() - j->started;
    if (j->type == J_LIST) {
        if (j->result) applogx(LC_NAV, LOG_ERR, "FEJL – mappen kunne ikke vises: %s (%s)", j->arg, j->err);
        else applogx(LC_NAV, LOG_INFO, "Mappe vist på serveren: %s (%d elementer)", j->listpath, j->list.n);
        return;
    }
    if (quiet) return;
    if (j->type == J_CONNECT) {
        if (j->result) applogx(LC_CONN, LOG_ERR, "FEJL – forbindelsen mislykkedes: %s", j->err);
        return;
    }
    char sz[32] = "";
    if (j->bytesdone) {
        fmt_sz8(j->bytesdone, sz, sizeof sz);
        if (ms > 0) {
            char sp[32];
            fmt_sz8((u64)(j->bytesdone * 1000.0 / ms), sp, sizeof sp);
            snprintf(sz + strlen(sz), sizeof sz - strlen(sz), ", %s/s", sp);
        }
    }
    if (!j->result) applogx(cat, LOG_INFO, "%s færdig på %.1f s%s%s%s", job_kind(j), ms / 1000.0, sz[0] ? " (" : "", sz, sz[0] ? ")" : "");
    else applogx(cat, strstr(j->err, "Afbrudt") ? LOG_WARN : LOG_ERR, "%s %s efter %.1f s: %s (%d ok, %d fejl)", job_kind(j),
                 strstr(j->err, "Afbrudt") ? "afbrudt" : "FEJLEDE", ms / 1000.0, j->err[0] ? j->err : "ukendt fejl", j->okcount, j->failcount);
}

static void job_run_inner(Job *j)
{
    j->started = GetTickCount();
    Conn *c = j->src;
    switch (j->type) {
    case J_CONNECT:
        if (c->ops->connect(c)) { fail(j, c); break; }
        c->ops->home(c, c->home, sizeof c->home);
        if (c->site.rdir[0] && (PROTO_IS_FTP(c->site.proto) || PROTO_IS_SSH(c->site.proto))) w2ub(c->site.rdir, j->listpath, sizeof j->listpath);
        else scpy(j->listpath, c->home, sizeof j->listpath);
        if (do_list(c, j->listpath, &j->list)) {
            /* startmappe findes ikke: brug hjemmemappen */
            rlist_free(&j->list);
            scpy(j->listpath, c->home, sizeof j->listpath);
            if (do_list(c, j->listpath, &j->list)) fail(j, c);
        }
        break;
    case J_LIST:
        if (ensure(j, c)) break;
        scpy(j->listpath, j->arg, sizeof j->listpath);
        if (do_list(c, j->arg, &j->list)) {
            if (c->lost && !ensure(j, c) && !do_list(c, j->arg, &j->list)) break;
            fail(j, c);
        }
        break;
    case J_COPY:
        if (ensure(j, j->src) || ensure(j, j->dst)) break;
        run_copy(j);
        break;
    case J_ARCNEW: {      /* pak de valgte filer i et nyt arkiv: arg = sti i målet, dst = målet (beholderen) */
        if (ensure(j, j->src) || ensure(j, j->dst)) break;
        Conn *box = j->dst, *ac = arc_new_conn(box, j->arg, j->err, sizeof j->err);
        if (!ac) { j->result = -1; break; }
        j->dst = ac;
        scpy(j->dstdir, "/", sizeof j->dstdir);
        run_copy(j);
        if (!CANCELLED() && ac->ops && arc_dirty(ac)) {
            int fc = j->failcount;
            if (arc_flush(ac, j)) {
                char t[1024];
                snprintf(t, sizeof t, "Arkivet kunne ikke oprettes: %s", ac->err);
                scpy(j->err, t, sizeof j->err);
                j->result = -1;
            } else if (!fc) j->result = 0;
        } else if (CANCELLED()) scpy(j->err, "Afbrudt – arkivet er ikke oprettet", sizeof j->err);
        xlog("NYT-ARKIV", box, j->arg, NULL, 0, !j->result);
        ac->ops->disconnect(ac);
        free(ac);
        j->dst = box;
        break;
    }
    case J_DELETE:
        if (ensure(j, c)) break;
        if (c->islocal && g_set.recycle && strcmp(j->arg2, "norecycle")) { delete_local_recycle(j); break; }
        for (int i = 0; i < j->nitems && !CANCELLED(); i++) {
            char p[2048];
            path_join(p, sizeof p, j->srcdir, j->items[i].name, c->ops->sep);
            if (delete_tree(j, c, p, &j->items[i]) == -2) break;
        }
        if (j->failcount) j->result = -1;
        break;
    case J_MKDIR:
        if (ensure(j, c)) break;
        if (check_name(c, j->arg) || c->ops->mkdir(c, j->arg)) fail(j, c);
        else if (!c->islocal && c->ops->chmod && g_set.upPermMode == 1) c->ops->chmod(c, j->arg, g_set.upDirPerm);
        xlog("MAPPE", c, j->arg, NULL, 0, !j->result);
        break;
    case J_RENAME:
        if (ensure(j, c)) break;
        if (check_name(c, j->arg2) || c->ops->rename(c, j->arg, j->arg2)) fail(j, c);
        xlog("OMDØB", c, j->arg, j->arg2, 0, !j->result);
        break;
    case J_CHMOD:
        if (ensure(j, c)) break;
        for (int i = 0; i < j->nitems && !CANCELLED(); i++) {
            char p[2048];
            path_join(p, sizeof p, j->srcdir, j->items[i].name, c->ops->sep);
            chmod_tree(j, c, p, &j->items[i]);
        }
        if (j->failcount) j->result = -1;
        break;
    case J_NEWFILE: {
        if (ensure(j, c)) break;
        if (check_name(c, j->arg)) { fail(j, c); break; }
        void *h = c->ops->open_write(c, j->arg, 0, 0);
        if (!h || c->ops->close_write(c, h, 1)) fail(j, c);
        xlog("NY-FIL", c, j->arg, NULL, 0, !j->result);
        break;
    }
    case J_PEEK: {      /* hurtigvisning: læs de første 256 KB af arg ind i hukommelsen (intet gemmes på disken) */
        j->silent = 1;
        if (ensure(j, c)) break;
        u64 sz = 0;
        void *h = c->ops->open_read(c, j->arg, 0, &sz);
        if (!h) { scpy(j->err, c->err, sizeof j->err); j->result = -1; break; }
        int cap = j->arg2[0] == 'I' ? 1024 * 1024 : 256 * 1024, n = 0, r = 0;     /* billeder: hele filen (højst 1 MB) */
        j->output = malloc((size_t)cap + 1);
        while (n < cap && !CANCELLED() && (r = c->ops->read(c, h, j->output + n, cap - n)) > 0) n += r;
        c->ops->close_read(c, h, r == 0);
        if (r < 0) { scpy(j->err, c->err, sizeof j->err); j->result = -1; break; }
        j->outlen = n;
        j->output[n] = 0;
        break;
    }
    case J_DIRSIZE:     /* srcdir = mappen, items = mapperne; størrelsen skrives tilbage i items[i].size */
        if (ensure(j, c)) break;
        for (int i = 0; i < j->nitems && !CANCELLED(); i++) {
            char p[2048];
            path_join(p, sizeof p, j->srcdir, j->items[i].name, c->ops->sep);
            j->items[i].size = dirsize_walk(j, c, p, 0);
            j->items[i].sizecalc = !CANCELLED();
        }
        if (CANCELLED()) j->result = -1;
        break;
    case J_SEARCH:      /* arg = mappe, arg2 = navnemønster, focus = tekst (servere: filer op til 5 MB), move = undermapper */
        if (ensure(j, c)) break;
        search_walk(j, c, j->arg, "", 0);
        if (CANCELLED()) j->result = -1;
        break;
    case J_EDITGET: {   /* hent fil til temp (arg = fjernsti, arg2 = lokal sti) */
        j->silent = 1;
        if (ensure(j, c)) break;
        RFile f = j->items[0];
        j->bytestotal = f.size;
        if (copy_file(j, c, j->arg, &g_localConn, j->arg2, &f, NULL, 1)) fail(j, c);
        break;
    }
    case J_EDITPUT: {   /* upload temp-fil (arg2 = lokal, arg = fjern) */
        j->silent = 1;
        if (ensure(j, c)) break;
        RFile f;
        memset(&f, 0, sizeof f);
        f.name = (char *)path_name(j->arg, '/');
        WIN32_FILE_ATTRIBUTE_DATA fa;
        wchar_t *w = u2w(j->arg2);
        if (GetFileAttributesExW(w, GetFileExInfoStandard, &fa)) {
            f.size = ((u64)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
            f.mtime = ft2unix(&fa.ftLastWriteTime);
        }
        free(w);
        j->bytestotal = f.size;
        if (copy_file(j, &g_localConn, j->arg2, c, j->arg, &f, NULL, 1)) fail(j, c);
        break;
    }
    case J_KEEPALIVE:
        j->silent = 1;
        if (c->connected && !c->lost && c->ops->keepalive && c->ops->keepalive(c)) {
            c->lost = 1;
            applog("Keepalive fejlede – forbindelsen genoprettes ved næste handling");
        }
        break;
    case J_EXEC:
        if (ensure(j, c)) break;
        if (!c->ops->exec) { scpy(j->err, "Protokollen understøtter ikke kommandoer", sizeof j->err); j->result = -1; break; }
        if (c->ops->exec(c, j->arg, &j->output)) fail(j, c);
        xlog("KOMMANDO", c, j->arg2[0] ? j->arg2 : j->arg, NULL, 0, !j->result);
        break;
    case J_SYNCSCAN:
        if (ensure(j, j->src) || ensure(j, j->dst)) break;
        if (sync_scan(j, j->src, j->srcdir, j->dst, j->dstdir, 1)) { if (!j->err[0]) scpy(j->err, "Afbrudt", sizeof j->err); j->result = -1; }
        break;
    case J_ARCOPEN:
        if (ensure(j, c)) break;
        arc_open_job(j);
        break;
    case J_SYNCRUN:
        if (ensure(j, j->src) || ensure(j, j->dst)) break;
        sync_run(j);
        if (j->failcount) j->result = -1;
        if (CANCELLED() && !j->err[0]) { scpy(j->err, "Afbrudt af brugeren", sizeof j->err); j->result = -1; }
        break;
    }
}

static DWORD WINAPI job_thread(LPVOID p)
{
    Job *j = p;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    job_run(j);
    CoUninitialize();
    PostMessageW(g_hwndMain, WM_APP_JOBDONE, 0, (LPARAM)j);
    return 0;
}

void job_start(Job *j)
{
    InterlockedExchange(&g_cancel, 0);
    HANDLE h = CreateThread(NULL, 0, job_thread, j, 0, NULL);
    if (h) CloseHandle(h);
}
