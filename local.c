/*
 * OneSFTP - local.c : lokalt filsystem som driver
 * (c) 2026 Knud Kjølhede Petersen
 */
#define LOG_CAT LC_FILE
#include "onesftp.h"
#include <aclapi.h>
#include <sddl.h>
#include <winnetwk.h>
#include <lm.h>

int g_wantLocalOwner = 1;

/* Windows-ejer af en fil (med lille cache pr. SID) */
static void owner_of(const wchar_t *path, char *out, int n)
{
    static struct { BYTE sid[SECURITY_MAX_SID_SIZE]; char name[32]; } cache[64];
    static int nc = 0;
    out[0] = 0;
    PSID sid = NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    if (GetNamedSecurityInfoW(path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &sid, NULL, NULL, NULL, &sd) != ERROR_SUCCESS)
        return;
    for (int i = 0; i < nc; i++)
        if (EqualSid((PSID)cache[i].sid, sid)) { scpy(out, cache[i].name, n); LocalFree(sd); return; }
    wchar_t name[128], dom[128];
    DWORD nl = 128, dl = 128;
    SID_NAME_USE use;
    if (LookupAccountSidW(NULL, sid, name, &nl, dom, &dl, &use)) w2ub(name, out, n);
    else {
        LPWSTR str = NULL;
        if (ConvertSidToStringSidW(sid, &str)) { w2ub(str, out, n); LocalFree(str); }
    }
    if (nc < 64 && GetLengthSid(sid) <= SECURITY_MAX_SID_SIZE) {
        CopySid(SECURITY_MAX_SID_SIZE, (PSID)cache[nc].sid, sid);
        scpy(cache[nc].name, out, 32);
        nc++;
    }
    LocalFree(sd);
}

/* lokal sti -> Windows-sti. Lange stier (over ca. 240 tegn) får \\?\-præfiks, så de virker,
   også når Windows' "lange stier" ikke er slået til i registreringsdatabasen. */
static wchar_t *lw(const char *p)
{
    wchar_t *w = u2w(p);
    if (!w) return w;
    size_t l = wcslen(w);
    if (l < 240 || !wcsncmp(w, L"\\\\?\\", 4)) return w;
    int unc = w[0] == L'\\' && w[1] == L'\\';
    int drv = w[1] == L':' && w[2] == L'\\';
    if (!unc && !drv) return w;
    if (wcsstr(w, L"\\..\\") || wcsstr(w, L"\\.\\")) return w;   /* \\?\ normaliserer ikke . og .. */
    wchar_t *o = malloc((l + 10) * sizeof(wchar_t));
    if (!o) return w;
    if (unc) _snwprintf(o, l + 10, L"\\\\?\\UNC\\%s", w + 2);
    else _snwprintf(o, l + 10, L"\\\\?\\%s", w);
    o[l + 9] = 0;
    for (wchar_t *q = o + 4; *q; q++) if (*q == L'/') *q = L'\\';
    free(w);
    return o;
}

static int lerr(Conn *c, const char *what, const char *path)
{
    DWORD e = GetLastError();
    const char *friendly = NULL;
    switch (e) {
    case ERROR_NOT_READY: friendly = "Der er ingen disk i drevet (eller drevet er ikke klar)"; break;
    case ERROR_BAD_NETPATH: case ERROR_BAD_NET_NAME: case ERROR_NETWORK_UNREACHABLE: case ERROR_NETNAME_DELETED:
    case ERROR_UNEXP_NET_ERR: case ERROR_REM_NOT_LIST:
        friendly = "Netværksdrevet eller -stien kan ikke nås lige nu (er du på netværket / VPN?)"; break;
    case ERROR_WRITE_PROTECT: friendly = "Drevet er skrivebeskyttet (fx en CD/DVD eller et låst SD-kort)"; break;
    case ERROR_DEV_NOT_EXIST: friendly = "Drevet findes ikke længere (er USB-drevet taget ud?)"; break;
    case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: friendly = "Der er ikke mere plads på drevet"; break;
    case ERROR_FILENAME_EXCED_RANGE: friendly = "Stien er for lang"; break;
    case ERROR_CLOUD_FILE_NETWORK_UNAVAILABLE: case ERROR_CLOUD_FILE_PROVIDER_NOT_RUNNING:
        friendly = "Filen ligger kun i skyen (OneDrive), og den kan ikke hentes lige nu"; break;
    case 0x80310000u: case ERROR_ACCESS_DENIED:
        if (path[0] && path[1] == ':' && (!path[2] || (path[2] == '\\' && !path[3]))) {
            wchar_t root[4] = {(wchar_t)path[0], L':', L'\\', 0};
            wchar_t vn[8];
            if (!GetVolumeInformationW(root, vn, 8, NULL, NULL, NULL, NULL, 0) && GetLastError() == 0x80310000u)
                friendly = "Drevet er låst med BitLocker – lås det op i Stifinder først";
        }
        break;
    }
    if (friendly) { conn_err(c, "%s '%s': %s", what, path, friendly); return -1; }
    wchar_t msg[512] = L"";
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, e, 0, msg, 512, NULL);
    char *m = w2u(msg);
    str_trim(m);
    conn_err(c, "%s '%s': %s", what, path, m);
    free(m);
    return -1;
}

/* drevtype som tekst */
const char *drive_kind(UINT type)
{
    switch (type) {
    case DRIVE_FIXED: return "Lokal disk";
    case DRIVE_REMOVABLE: return "Flytbart drev (USB/SD)";
    case DRIVE_REMOTE: return "Netværksdrev";
    case DRIVE_CDROM: return "CD/DVD/Blu-ray";
    case DRIVE_RAMDISK: return "RAM-disk";
    }
    return "Drev";
}

/* ledig plads på et netværksdrev kan tage lang tid, hvis serveren er væk: højst 1,5 sek. */
typedef struct DQ { wchar_t root[4]; ULARGE_INTEGER total, freeb; volatile LONG done, ok; } DQ;
static DWORD WINAPI dq_thread(LPVOID p)
{
    DQ *q = p;
    q->ok = GetDiskFreeSpaceExW(q->root, NULL, &q->total, &q->freeb) != 0;
    if (InterlockedExchange(&q->done, 1) == 2) free(q);   /* hovedtråden gav op: vi rydder op */
    return 0;
}

int drive_space(const wchar_t *root, UINT type, u64 *total, u64 *freeb)
{
    *total = *freeb = 0;
    if (type != DRIVE_REMOTE) {
        ULARGE_INTEGER t, f;
        if (!GetDiskFreeSpaceExW(root, NULL, &t, &f)) return -1;
        *total = t.QuadPart;
        *freeb = f.QuadPart;
        return 0;
    }
    DQ *q = calloc(1, sizeof *q);
    if (!q) return -1;
    wcpy(q->root, root, 4);
    HANDLE th = CreateThread(NULL, 0, dq_thread, q, 0, NULL);
    if (!th) { free(q); return -1; }
    WaitForSingleObject(th, 1500);
    CloseHandle(th);
    if (InterlockedCompareExchange(&q->done, 2, 0) == 0) return -1;   /* stadig i gang: tråden frigiver */
    int r = q->ok ? 0 : -1;
    *total = q->total.QuadPart;
    *freeb = q->freeb.QuadPart;
    free(q);
    return r;
}

/* "\\\\server" (uden deling): list delingerne */
static int list_shares(Conn *c, const char *path, RList *out)
{
    wchar_t *srv = u2w(path);
    SHARE_INFO_1 *buf = NULL;
    DWORD read = 0, total = 0, resume = 0;
    NET_API_STATUS st = NetShareEnum(srv, 1, (LPBYTE *)&buf, MAX_PREFERRED_LENGTH, &read, &total, &resume);
    free(srv);
    if (st != NERR_Success && st != ERROR_MORE_DATA) { SetLastError(st); return lerr(c, "Kan ikke se delingerne på", path); }
    for (DWORD i = 0; i < read; i++) {
        if ((buf[i].shi1_type & 0xFF) != STYPE_DISKTREE) continue;
        RFile f;
        memset(&f, 0, sizeof f);
        f.name = w2u(buf[i].shi1_netname);
        f.isdir = 1;
        size_t l = strlen(f.name);
        f.hidden = l && f.name[l - 1] == '$';
        if (buf[i].shi1_remark) w2ub(buf[i].shi1_remark, f.owner, sizeof f.owner);
        rlist_add(out, &f);
    }
    if (buf) NetApiBufferFree(buf);
    return 0;
}

static int l_connect(Conn *c) { c->connected = 1; scpy(c->info, "Lokal", sizeof c->info); return 0; }
static void l_disconnect(Conn *c) { (void)c; }

static int l_list(Conn *c, const char *path, RList *out)
{
    if (!path[0]) {                              /* drevliste: alle drevtyper */
        wchar_t drives[256];
        DWORD n = GetLogicalDriveStringsW(255, drives);
        for (wchar_t *d = drives; d < drives + n && *d; d += wcslen(d) + 1) {
            UINT type = GetDriveTypeW(d);
            if (type == DRIVE_NO_ROOT_DIR) continue;
            RFile f;
            memset(&f, 0, sizeof f);
            char nm[8];
            nm[0] = (char)d[0]; nm[1] = ':'; nm[2] = 0;
            f.name = xstrdup(nm);
            f.isdir = 1;
            wchar_t label[64] = L"", info[200];
            if (type == DRIVE_REMOTE) {                  /* \\server\deling uden at vente på serveren */
                wchar_t dl[3] = {d[0], L':', 0}, remote[MAX_PATH];
                DWORD rl = MAX_PATH;
                if (WNetGetConnectionW(dl, remote, &rl) == NO_ERROR) wcpy(label, remote, 64);
            } else if (type != DRIVE_CDROM || GetVolumeInformationW(d, NULL, 0, NULL, NULL, NULL, NULL, 0))
                GetVolumeInformationW(d, label, 64, NULL, NULL, NULL, NULL, 0);
            u64 total = 0, freeb = 0;
            int has = drive_space(d, type, &total, &freeb) == 0;
            if (has) f.size = total;
            wchar_t *kind = u2w(drive_kind(type));
            if (type == DRIVE_CDROM && !has) _snwprintf(info, 200, L"%s – ingen disk", kind);
            else if (label[0]) _snwprintf(info, 200, L"%s – %s", label, kind);
            else wcpy(info, kind, 200);
            free(kind);
            w2ub(info, f.owner, sizeof f.owner);
            rlist_add(out, &f);
        }
        return 0;
    }
    if (path[0] == '\\' && path[1] == '\\' && path[2] && !strchr(path + 2, '\\')) return list_shares(c, path, out);
    char pat[2048];
    path_join(pat, sizeof pat, path, "*", '\\');
    wchar_t *wp = lw(pat);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(wp, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    free(wp);
    if (h == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) return 0;
        return lerr(c, "Kan ikke læse mappen", path);
    }
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        RFile f;
        memset(&f, 0, sizeof f);
        f.name = w2u(fd.cFileName);
        f.isdir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        f.islink = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        f.hidden = (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0;
        f.size = ((u64)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        f.mtime = ft2unix(&fd.ftLastWriteTime);
        f.attr = fd.dwFileAttributes;
        if (g_wantLocalOwner) {
            char full[2048];
            path_join(full, sizeof full, path, f.name, '\\');
            wchar_t *wf = u2w(full);
            owner_of(wf, f.owner, sizeof f.owner);
            free(wf);
        }
        rlist_add(out, &f);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return 0;
}

static int l_home(Conn *c, char *out, int n)
{
    (void)c;
    wchar_t p[MAX_PATH];
    if (SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, p) != S_OK) wcscpy(p, L"C:\\");
    w2ub(p, out, n);
    return 0;
}

static void *l_open_read(Conn *c, const char *path, u64 off, u64 *size)
{
    wchar_t *wp = lw(path);
    HANDLE h = CreateFileW(wp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    free(wp);
    if (h == INVALID_HANDLE_VALUE) { lerr(c, "Kan ikke åbne", path); return NULL; }
    LARGE_INTEGER sz;
    if (size && GetFileSizeEx(h, &sz)) *size = (u64)sz.QuadPart;
    if (off) {
        LARGE_INTEGER li;
        li.QuadPart = (LONGLONG)off;
        SetFilePointerEx(h, li, NULL, FILE_BEGIN);
    }
    return h;
}

static int l_read(Conn *c, void *h, char *buf, int len)
{
    DWORD got = 0;
    if (!ReadFile((HANDLE)h, buf, (DWORD)len, &got, NULL)) return lerr(c, "Læsefejl", "");
    return (int)got;
}

static int l_close_read(Conn *c, void *h, int complete)
{
    (void)c; (void)complete;
    CloseHandle((HANDLE)h);
    return 0;
}

typedef struct LW { HANDLE h; wchar_t *path; } LW;

static void *l_open_write(Conn *c, const char *path, u64 size, u64 off)
{
    (void)size;
    wchar_t *wp = lw(path);
    SetFileAttributesW(wp, FILE_ATTRIBUTE_NORMAL);
    HANDLE h = CreateFileW(wp, GENERIC_WRITE, FILE_SHARE_READ, NULL, off ? OPEN_ALWAYS : CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) { free(wp); lerr(c, "Kan ikke skrive", path); return NULL; }
    if (off) {
        LARGE_INTEGER li;
        li.QuadPart = (LONGLONG)off;
        SetFilePointerEx(h, li, NULL, FILE_BEGIN);
        SetEndOfFile(h);
    }
    LW *w = calloc(1, sizeof *w);
    w->h = h;
    w->path = wp;
    return w;
}

static int l_write(Conn *c, void *h, const char *buf, int len)
{
    LW *w = h;
    DWORD put = 0;
    if (!WriteFile(w->h, buf, (DWORD)len, &put, NULL) || put != (DWORD)len) return lerr(c, "Skrivefejl", "");
    return 0;
}

static int l_close_write(Conn *c, void *h, int complete)
{
    (void)c; (void)complete;
    LW *w = h;
    CloseHandle(w->h);
    free(w->path);
    free(w);
    return 0;
}

static int l_mkdir(Conn *c, const char *path)
{
    wchar_t *wp = lw(path);
    BOOL ok = CreateDirectoryW(wp, NULL);
    DWORD e = GetLastError();
    free(wp);
    if (!ok && e != ERROR_ALREADY_EXISTS) { SetLastError(e); return lerr(c, "Kan ikke oprette mappe", path); }
    return 0;
}

static int l_rmdir(Conn *c, const char *path)
{
    wchar_t *wp = lw(path);
    BOOL ok = RemoveDirectoryW(wp);
    free(wp);
    return ok ? 0 : lerr(c, "Kan ikke slette mappe", path);
}

static int l_remove(Conn *c, const char *path)
{
    wchar_t *wp = lw(path);
    SetFileAttributesW(wp, FILE_ATTRIBUTE_NORMAL);
    BOOL ok = DeleteFileW(wp);
    free(wp);
    return ok ? 0 : lerr(c, "Kan ikke slette", path);
}

static int l_rename(Conn *c, const char *a, const char *b)
{
    wchar_t *wa = lw(a), *wb = lw(b);
    BOOL ok = MoveFileExW(wa, wb, MOVEFILE_COPY_ALLOWED | MOVEFILE_REPLACE_EXISTING);
    free(wa);
    free(wb);
    return ok ? 0 : lerr(c, "Kan ikke omdøbe", a);
}

static int l_setmtime(Conn *c, const char *path, i64 t)
{
    (void)c;
    wchar_t *wp = lw(path);
    HANDLE h = CreateFileW(wp, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(wp);
    if (h == INVALID_HANDLE_VALUE) return -1;
    FILETIME ft;
    unix2ft(t, &ft);
    SetFileTime(h, NULL, NULL, &ft);
    CloseHandle(h);
    return 0;
}

const FsOps g_localOps = {
    "Lokal", '\\', l_connect, l_disconnect, l_list, l_home,
    l_open_read, l_read, l_close_read, l_open_write, l_write, l_close_write,
    l_mkdir, l_rmdir, l_remove, l_rename, NULL, l_setmtime, NULL, NULL
};
