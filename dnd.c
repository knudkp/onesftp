/*
 * OneSFTP - dnd.c : træk og slip (OLE)
 * (c) 2026 Knud Kjølhede Petersen
 *
 * - Træk mellem venstre og højre panel (lokalt <-> server, server <-> server, lokalt <-> lokalt).
 * - Træk filer fra Stifinder ind på et panel (kopiér/upload).
 * - Træk lokale filer ud af OneSFTP til Stifinder eller andre programmer.
 *
 * Hovedvinduet er OLE-mål (IDropTarget). Et træk fra et panel bruger et eget dataobjekt
 * (IDataObject) med OneSFTP's eget format (hvilket panel, hvilken proces) og – for lokale
 * filer – CF_HDROP, så Stifinder også kan modtage dem. Selve kopieringen sker altid via
 * OneSFTP's normale kopiér/flyt med bekræftelse; dataobjektet sletter aldrig noget.
 */
#include "ui.h"
#include <ole2.h>
#include <shlobj.h>

static UINT g_cfPanel;                  /* "OneSFTP Panel": DndInfo */
typedef struct DndInfo { DWORD pid; int side; } DndInfo;
static DndCallbacks g_cb;

/* ---------------- dataobjekt ---------------- */
typedef struct DObj {
    IDataObject iface;
    LONG ref;
    DndInfo info;
    wchar_t *files;                     /* dobbelt-nul-termineret liste, eller NULL */
    size_t fileschars;
} DObj;

static HGLOBAL make_hdrop(DObj *o)
{
    size_t bytes = sizeof(DROPFILES) + o->fileschars * sizeof(wchar_t);
    HGLOBAL g = GlobalAlloc(GHND, bytes);
    if (!g) return NULL;
    DROPFILES *df = GlobalLock(g);
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    memcpy((char *)df + sizeof(DROPFILES), o->files, o->fileschars * sizeof(wchar_t));
    GlobalUnlock(g);
    return g;
}

static int fmt_ok(DObj *o, FORMATETC *f)
{
    if (!(f->tymed & TYMED_HGLOBAL) || f->dwAspect != DVASPECT_CONTENT) return 0;
    if (f->cfFormat == g_cfPanel) return 1;
    if (f->cfFormat == CF_HDROP && o->files) return 1;
    return 0;
}

static HRESULT STDMETHODCALLTYPE do_qi(IDataObject *t, REFIID riid, void **pp)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDataObject)) {
        *pp = t;
        t->lpVtbl->AddRef(t);
        return S_OK;
    }
    *pp = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE do_addref(IDataObject *t) { return (ULONG)InterlockedIncrement(&((DObj *)t)->ref); }
static ULONG STDMETHODCALLTYPE do_release(IDataObject *t)
{
    DObj *o = (DObj *)t;
    LONG r = InterlockedDecrement(&o->ref);
    if (!r) { free(o->files); free(o); }
    return (ULONG)r;
}
static HRESULT STDMETHODCALLTYPE do_getdata(IDataObject *t, FORMATETC *f, STGMEDIUM *m)
{
    DObj *o = (DObj *)t;
    if (!fmt_ok(o, f)) return DV_E_FORMATETC;
    HGLOBAL g;
    if (f->cfFormat == CF_HDROP) g = make_hdrop(o);
    else {
        g = GlobalAlloc(GHND, sizeof(DndInfo));
        if (g) { memcpy(GlobalLock(g), &o->info, sizeof(DndInfo)); GlobalUnlock(g); }
    }
    if (!g) return E_OUTOFMEMORY;
    m->tymed = TYMED_HGLOBAL;
    m->hGlobal = g;
    m->pUnkForRelease = NULL;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE do_getdatahere(IDataObject *t, FORMATETC *f, STGMEDIUM *m) { (void)t; (void)f; (void)m; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE do_querygetdata(IDataObject *t, FORMATETC *f) { return fmt_ok((DObj *)t, f) ? S_OK : DV_E_FORMATETC; }
static HRESULT STDMETHODCALLTYPE do_canon(IDataObject *t, FORMATETC *a, FORMATETC *b) { (void)t; (void)a; b->ptd = NULL; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE do_setdata(IDataObject *t, FORMATETC *f, STGMEDIUM *m, BOOL rel)
{
    (void)t; (void)f; (void)m; (void)rel;
    return E_NOTIMPL;                   /* Stifinder må gerne prøve – vi gemmer intet */
}
static HRESULT STDMETHODCALLTYPE do_enum(IDataObject *t, DWORD dir, IEnumFORMATETC **e)
{
    DObj *o = (DObj *)t;
    if (dir != DATADIR_GET) return E_NOTIMPL;
    FORMATETC f[2] = {{(CLIPFORMAT)g_cfPanel, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
                      {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}};
    return SHCreateStdEnumFmtEtc(o->files ? 2 : 1, f, e);
}
static HRESULT STDMETHODCALLTYPE do_dadvise(IDataObject *t, FORMATETC *f, DWORD a, IAdviseSink *s, DWORD *c) { (void)t; (void)f; (void)a; (void)s; (void)c; return OLE_E_ADVISENOTSUPPORTED; }
static HRESULT STDMETHODCALLTYPE do_dunadvise(IDataObject *t, DWORD c) { (void)t; (void)c; return OLE_E_ADVISENOTSUPPORTED; }
static HRESULT STDMETHODCALLTYPE do_enumadvise(IDataObject *t, IEnumSTATDATA **e) { (void)t; (void)e; return OLE_E_ADVISENOTSUPPORTED; }

static IDataObjectVtbl g_dovt = {do_qi, do_addref, do_release, do_getdata, do_getdatahere, do_querygetdata,
                                 do_canon, do_setdata, do_enum, do_dadvise, do_dunadvise, do_enumadvise};

/* ---------------- kilde ---------------- */
typedef struct DSrc { IDropSource iface; LONG ref; } DSrc;
static HRESULT STDMETHODCALLTYPE ds_qi(IDropSource *t, REFIID riid, void **pp)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDropSource)) { *pp = t; t->lpVtbl->AddRef(t); return S_OK; }
    *pp = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE ds_addref(IDropSource *t) { return (ULONG)InterlockedIncrement(&((DSrc *)t)->ref); }
static ULONG STDMETHODCALLTYPE ds_release(IDropSource *t)
{
    LONG r = InterlockedDecrement(&((DSrc *)t)->ref);
    if (!r) free(t);
    return (ULONG)r;
}
static HRESULT STDMETHODCALLTYPE ds_query(IDropSource *t, BOOL esc, DWORD keys)
{
    (void)t;
    if (esc) return DRAGDROP_S_CANCEL;
    if (!(keys & (MK_LBUTTON | MK_RBUTTON))) return DRAGDROP_S_DROP;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE ds_feedback(IDropSource *t, DWORD eff) { (void)t; (void)eff; return DRAGDROP_S_USEDEFAULTCURSORS; }
static IDropSourceVtbl g_dsvt = {ds_qi, ds_addref, ds_release, ds_query, ds_feedback};

/* Start et træk fra et panel. files = lokale fulde stier (n stk) eller NULL for serverfiler.
   Returnerer den effekt, målet valgte (DROPEFFECT_*). */
DWORD dnd_drag(int side, const wchar_t *const *files, int n)
{
    DObj *o = calloc(1, sizeof *o);
    DSrc *s = calloc(1, sizeof *s);
    if (!o || !s) { free(o); free(s); return DROPEFFECT_NONE; }
    o->iface.lpVtbl = &g_dovt;
    o->ref = 1;
    o->info.pid = GetCurrentProcessId();
    o->info.side = side;
    if (files && n > 0) {
        size_t tot = 1;
        for (int i = 0; i < n; i++) tot += wcslen(files[i]) + 1;
        o->files = calloc(tot, sizeof(wchar_t));
        if (o->files) {
            wchar_t *p = o->files;
            for (int i = 0; i < n; i++) { wcscpy(p, files[i]); p += wcslen(files[i]) + 1; }
            o->fileschars = tot;
        }
    }
    s->iface.lpVtbl = &g_dsvt;
    s->ref = 1;
    DWORD eff = DROPEFFECT_NONE;
    DWORD allowed = DROPEFFECT_COPY | DROPEFFECT_MOVE;
    HRESULT hr = DoDragDrop((IDataObject *)o, (IDropSource *)s, allowed, &eff);
    o->iface.lpVtbl->Release((IDataObject *)o);
    s->iface.lpVtbl->Release((IDropSource *)s);
    return hr == DRAGDROP_S_DROP ? eff : DROPEFFECT_NONE;
}

/* ---------------- mål (hovedvinduet) ---------------- */
typedef struct DTgt {
    IDropTarget iface;
    LONG ref;
    int srcSide;                        /* -1: ikke fra os (Stifinder) */
    int hasFiles;
} DTgt;

static int read_info(IDataObject *d, DndInfo *out)
{
    FORMATETC f = {(CLIPFORMAT)g_cfPanel, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM m;
    if (d->lpVtbl->GetData(d, &f, &m) != S_OK) return 0;
    int ok = 0;
    if (m.tymed == TYMED_HGLOBAL && GlobalSize(m.hGlobal) >= sizeof(DndInfo)) {
        memcpy(out, GlobalLock(m.hGlobal), sizeof(DndInfo));
        GlobalUnlock(m.hGlobal);
        ok = out->pid == GetCurrentProcessId() && (out->side == 0 || out->side == 1);
    }
    ReleaseStgMedium(&m);
    return ok;
}

static DWORD effect_for(DTgt *t, POINTL pt, DWORD keys, DWORD allowed)
{
    POINT p = {pt.x, pt.y};
    int side = g_cb.hit ? g_cb.hit(p) : -1;
    if (side < 0) return DROPEFFECT_NONE;
    DWORD e;
    if (side == 2) {                    /* ikonlinjen: der laves en knap – intet kopieres eller flyttes */
        if (t->srcSide < 0 && !t->hasFiles) return DROPEFFECT_NONE;
        if (allowed & DROPEFFECT_LINK) return DROPEFFECT_LINK;
        return allowed & DROPEFFECT_COPY;
    }
    if (t->srcSide >= 0) {
        if (side == t->srcSide) return DROPEFFECT_NONE;
        e = (keys & MK_SHIFT) ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
    } else if (t->hasFiles) e = DROPEFFECT_COPY;
    else return DROPEFFECT_NONE;
    return (e & allowed) ? e : (allowed & DROPEFFECT_COPY);
}

static HRESULT STDMETHODCALLTYPE dt_qi(IDropTarget *t, REFIID riid, void **pp)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDropTarget)) { *pp = t; t->lpVtbl->AddRef(t); return S_OK; }
    *pp = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE dt_addref(IDropTarget *t) { return (ULONG)InterlockedIncrement(&((DTgt *)t)->ref); }
static ULONG STDMETHODCALLTYPE dt_release(IDropTarget *t)
{
    LONG r = InterlockedDecrement(&((DTgt *)t)->ref);
    if (!r) free(t);
    return (ULONG)r;
}
static HRESULT STDMETHODCALLTYPE dt_enter(IDropTarget *it, IDataObject *d, DWORD keys, POINTL pt, DWORD *eff)
{
    DTgt *t = (DTgt *)it;
    DndInfo info;
    t->srcSide = read_info(d, &info) ? info.side : -1;
    FORMATETC f = {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    t->hasFiles = d->lpVtbl->QueryGetData(d, &f) == S_OK;
    *eff = effect_for(t, pt, keys, *eff);
    POINT p = {pt.x, pt.y};
    if (g_cb.hover) g_cb.hover(*eff != DROPEFFECT_NONE ? &p : NULL);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE dt_over(IDropTarget *it, DWORD keys, POINTL pt, DWORD *eff)
{
    *eff = effect_for((DTgt *)it, pt, keys, *eff);
    POINT p = {pt.x, pt.y};
    if (g_cb.hover) g_cb.hover(*eff != DROPEFFECT_NONE ? &p : NULL);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE dt_leave(IDropTarget *it)
{
    (void)it;
    if (g_cb.hover) g_cb.hover(NULL);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE dt_drop(IDropTarget *it, IDataObject *d, DWORD keys, POINTL pt, DWORD *eff)
{
    DTgt *t = (DTgt *)it;
    DWORD e = effect_for(t, pt, keys, *eff);
    POINT p = {pt.x, pt.y};
    int side = g_cb.hit ? g_cb.hit(p) : -1;
    *eff = DROPEFFECT_NONE;
    if (g_cb.hover) g_cb.hover(NULL);
    if (e == DROPEFFECT_NONE || side < 0) return S_OK;
    if (side == 2 && t->srcSide >= 0) {  /* panel → ikonlinjen: knapperne laves efter trækket */
        PostMessageW(g_cb.hwnd, WM_APP_DND, (WPARAM)t->srcSide | DND_TOOLBAR, MAKELPARAM((short)p.x, (short)p.y));
        *eff = DROPEFFECT_LINK & e ? DROPEFFECT_LINK : DROPEFFECT_COPY;   /* kilden sletter aldrig noget */
        return S_OK;
    }
    if (t->srcSide >= 0) {
        /* vores eget panel: selve kopieringen startes, når trækket er slut (ingen dialoger midt i OLE) */
        PostMessageW(g_cb.hwnd, WM_APP_DND, (WPARAM)t->srcSide, e == DROPEFFECT_MOVE);
        *eff = DROPEFFECT_COPY;          /* kilden skal aldrig selv slette noget */
        return S_OK;
    }
    FORMATETC f = {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM m;
    if (d->lpVtbl->GetData(d, &f, &m) != S_OK) return S_OK;
    HDROP hd = (HDROP)GlobalLock(m.hGlobal);
    UINT n = hd ? DragQueryFileW(hd, 0xFFFFFFFF, NULL, 0) : 0;
    if (n > 100000) n = 100000;
    DndFiles *df = n ? calloc(1, sizeof *df) : NULL;
    if (df) {
        df->side = side;
        df->pt = p;
        df->v = calloc(n, sizeof(wchar_t *));
        for (UINT i = 0; i < n && df->v; i++) {
            UINT l = DragQueryFileW(hd, i, NULL, 0);
            if (!l || l > 32000) continue;
            wchar_t *s = malloc((l + 1) * sizeof(wchar_t));
            if (!s) continue;
            DragQueryFileW(hd, i, s, l + 1);
            df->v[df->n++] = s;
        }
        if (PostMessageW(g_cb.hwnd, WM_APP_DNDFILES, 0, (LPARAM)df)) *eff = DROPEFFECT_COPY;
        else {                                       /* kunne ikke sendes: ryd op */
            for (int i = 0; i < df->n; i++) free(df->v[i]);
            free(df->v);
            free(df);
        }
    }
    if (hd) GlobalUnlock(m.hGlobal);
    ReleaseStgMedium(&m);
    return S_OK;
}
static IDropTargetVtbl g_dtvt = {dt_qi, dt_addref, dt_release, dt_enter, dt_over, dt_leave, dt_drop};
static DTgt *g_target;

void dnd_files_free(DndFiles *df)
{
    if (!df) return;
    for (int i = 0; i < df->n; i++) free(df->v[i]);
    free(df->v);
    free(df);
}

int dnd_init(const DndCallbacks *cb)
{
    g_cb = *cb;
    g_cfPanel = RegisterClipboardFormatW(L"OneSFTP Panel");
    if (FAILED(OleInitialize(NULL))) return -1;
    g_target = calloc(1, sizeof *g_target);
    if (!g_target) return -1;
    g_target->iface.lpVtbl = &g_dtvt;
    g_target->ref = 1;
    g_target->srcSide = -1;
    if (FAILED(RegisterDragDrop(cb->hwnd, (IDropTarget *)g_target))) return -1;
    return 0;
}

void dnd_done(void)
{
    if (g_target) {
        RevokeDragDrop(g_cb.hwnd);
        g_target->iface.lpVtbl->Release((IDropTarget *)g_target);
        g_target = NULL;
    }
    OleUninitialize();
}
