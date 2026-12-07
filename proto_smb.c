/*
 * OneSFTP - proto_smb.c : Windows-deling / NAS via SMB (Windows' egen SMB-klient)
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Stier i OneSFTP: "/" = delingerne på serveren, "/deling/mappe/fil" = \\server\deling\mappe\fil
 * Forbindelsen oprettes med WNetAddConnection2 (eget brugernavn/kode eller dit Windows-login),
 * selve filarbejdet går gennem den lokale filsystem-driver på UNC-stier.
 */
#define LOG_CAT LC_CONN
#include "onesftp.h"
#include <winnetwk.h>
#include <lm.h>

typedef struct Smb {
    wchar_t server[256];
    wchar_t user[128];
    char pass[512];
    wchar_t shares[64][128];     /* delinger vi selv har forbundet (skal afbrydes igen) */
    int nshares;
    int ipc;
} Smb;

static const char *wnet_err(DWORD e)
{
    switch (e) {
    case ERROR_ACCESS_DENIED: case ERROR_LOGON_FAILURE: return "login afvist – tjek brugernavn og adgangskode";
    case ERROR_BAD_NETPATH: case ERROR_BAD_NET_NAME: return "serveren eller delingen blev ikke fundet";
    case ERROR_SESSION_CREDENTIAL_CONFLICT:
        return "Windows er allerede forbundet til serveren med et andet brugernavn (afbryd den anden forbindelse, fx i Stifinder, eller brug samme bruger)";
    case ERROR_NO_NETWORK: return "intet netværk";
    case ERROR_NETWORK_UNREACHABLE: return "netværket kan ikke nås";
    default: {
        static char b[48];
        snprintf(b, sizeof b, "Windows-fejl %lu", (unsigned long)e);
        return b;
    }
    }
}

static int add_conn(Conn *c, const wchar_t *unc)
{
    Smb *s = c->priv;
    NETRESOURCEW nr;
    memset(&nr, 0, sizeof nr);
    nr.dwType = RESOURCETYPE_ANY;
    nr.lpRemoteName = (wchar_t *)unc;
    wchar_t pw[256] = L"";
    if (s->pass[0]) u2wb(s->pass, pw, 256);
    DWORD e = WNetAddConnection2W(&nr, s->user[0] ? pw : NULL, s->user[0] ? s->user : NULL, 0);
    SecureZeroMemory(pw, sizeof pw);
    if (e == NO_ERROR || e == ERROR_ALREADY_ASSIGNED) return 0;
    if (e == ERROR_SESSION_CREDENTIAL_CONFLICT && !s->user[0]) return 0;
    char *u = w2u(unc);
    conn_err(c, "Kan ikke forbinde til %s: %s", u, wnet_err(e));
    free(u);
    return -1;
}

/* "/deling/a/b" -> "\\server\deling\a\b" (UTF-8), og sørg for at delingen er forbundet */
static int to_unc(Conn *c, const char *path, char *out, int n, int connect)
{
    Smb *s = c->priv;
    while (*path == '/') path++;
    char share[256];
    const char *sl = strchr(path, '/');
    int l = sl ? (int)(sl - path) : (int)strlen(path);
    if (l <= 0 || l >= (int)sizeof share) return conn_err(c, "Vælg en deling først");
    memcpy(share, path, l);
    share[l] = 0;
    char srv[300];
    w2ub(s->server, srv, sizeof srv);
    snprintf(out, n, "\\\\%s\\%s%s", srv, share, sl ? sl : "");
    for (char *p = out; *p; p++) if (*p == '/') *p = '\\';
    if (connect && s->user[0]) {
        wchar_t ws[128];
        u2wb(share, ws, 128);
        int have = 0;
        for (int i = 0; i < s->nshares; i++) if (!_wcsicmp(s->shares[i], ws)) have = 1;
        if (!have) {
            wchar_t unc[400];
            _snwprintf(unc, 400, L"\\\\%s\\%s", s->server, ws);
            if (add_conn(c, unc)) return -1;
            if (s->nshares < 64) wcpy(s->shares[s->nshares++], ws, 128);
        }
    }
    return 0;
}

static int copy_err(Conn *c)
{
    scpy(c->err, g_localConn.err, sizeof c->err);
    return -1;
}

static void smb_disconnect(Conn *c)
{
    Smb *s = c->priv;
    if (!s) return;
    for (int i = 0; i < s->nshares; i++) {
        wchar_t unc[400];
        _snwprintf(unc, 400, L"\\\\%s\\%s", s->server, s->shares[i]);
        WNetCancelConnection2W(unc, 0, FALSE);
    }
    if (s->ipc) {
        wchar_t unc[300];
        _snwprintf(unc, 300, L"\\\\%s\\IPC$", s->server);
        WNetCancelConnection2W(unc, 0, FALSE);
    }
    SecureZeroMemory(s->pass, sizeof s->pass);
    free(s);
    c->priv = NULL;
    c->connected = 0;
}

static int smb_connect(Conn *c)
{
    Smb *s = calloc(1, sizeof *s);
    c->priv = s;
    wcpy(s->server, c->site.host, 256);
    /* "\\server" eller "smb://server" indtastet som vært */
    wchar_t *h = s->server;
    while (*h == L'\\' || *h == L'/') h++;
    memmove(s->server, h, (wcslen(h) + 1) * sizeof(wchar_t));
    wchar_t *sl = wcspbrk(s->server, L"\\/");
    if (sl) *sl = 0;
    wcpy(s->user, c->site.user, 128);
    pass_plain(&c->site, s->pass, sizeof s->pass);
    applog("Forbinder til Windows-delingen \\\\%ls ...", s->server);
    if (s->user[0]) {
        wchar_t unc[300];
        _snwprintf(unc, 300, L"\\\\%s\\IPC$", s->server);
        if (add_conn(c, unc)) {
            /* nogle NAS'er afviser IPC$ – prøv startdelingen direkte, før vi giver op */
            char e[1024], start[600];
            scpy(e, c->err, sizeof e);
            w2ub(c->site.rdir, start, sizeof start);
            char tmp[1024];
            int ok = start[0] && start[strspn(start, "/")] && to_unc(c, start, tmp, sizeof tmp, 1) == 0;
            if (!ok) { smb_disconnect(c); scpy(c->err, e, sizeof c->err); return -1; }
            applog("IPC$ blev afvist (%s) – forbundet direkte til startdelingen; delingslisten kan derfor mangle", e);
        } else s->ipc = 1;
    }
    c->connected = 1;
    char su[128] = "dit Windows-login";
    if (s->user[0]) w2ub(s->user, su, sizeof su);
    snprintf(c->info, sizeof c->info, "SMB – \\\\%ls som %s (krypteres, hvis serveren kræver SMB3-kryptering)", s->server, su);
    applog("Forbundet: %s", c->info);
    return 0;
}

static int smb_home(Conn *c, char *out, int n)
{
    w2ub(c->site.rdir[0] ? c->site.rdir : L"/", out, n);
    for (char *p = out; *p; p++) if (*p == '\\') *p = '/';
    size_t l = strlen(out);
    while (l > 1 && out[l - 1] == '/') out[--l] = 0;
    if (out[0] != '/') { memmove(out + 1, out, strlen(out) + 1); out[0] = '/'; }
    return 0;
}

static int smb_list(Conn *c, const char *path, RList *out)
{
    Smb *s = c->priv;
    if (!strcmp(path, "/") || !path[0]) {
        wchar_t srv[300];
        _snwprintf(srv, 300, L"\\\\%s", s->server);
        SHARE_INFO_1 *buf = NULL;
        DWORD read = 0, total = 0, resume = 0;
        NET_API_STATUS st = NetShareEnum(srv, 1, (LPBYTE *)&buf, MAX_PREFERRED_LENGTH, &read, &total, &resume);
        if (st != NERR_Success && st != ERROR_MORE_DATA) return conn_err(c, "Kan ikke hente delingerne: %s", wnet_err(st));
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
        NetApiBufferFree(buf);
        return 0;
    }
    char unc[2400];
    if (to_unc(c, path, unc, sizeof unc, 1)) return -1;
    return g_localOps.list(&g_localConn, unc, out) ? copy_err(c) : 0;
}

#define WRAP1(name, op, what)                                                        \
    static int name(Conn *c, const char *p)                                          \
    {                                                                                \
        char u[2400];                                                                \
        if (to_unc(c, p, u, sizeof u, 1)) return -1;                                 \
        return g_localOps.op(&g_localConn, u) ? copy_err(c) : 0;                     \
    }
WRAP1(smb_mkdir, mkdir, "")
WRAP1(smb_rmdir, rmdir, "")
WRAP1(smb_remove, remove, "")

static int smb_rename(Conn *c, const char *a, const char *b)
{
    char ua[2400], ub[2400];
    if (to_unc(c, a, ua, sizeof ua, 1) || to_unc(c, b, ub, sizeof ub, 1)) return -1;
    return g_localOps.rename(&g_localConn, ua, ub) ? copy_err(c) : 0;
}

static int smb_setmtime(Conn *c, const char *p, i64 t)
{
    char u[2400];
    if (to_unc(c, p, u, sizeof u, 1)) return -1;
    return g_localOps.setmtime(&g_localConn, u, t);
}

static void *smb_open_read(Conn *c, const char *path, u64 off, u64 *size)
{
    char u[2400];
    if (to_unc(c, path, u, sizeof u, 1)) return NULL;
    void *h = g_localOps.open_read(&g_localConn, u, off, size);
    if (!h) copy_err(c);
    return h;
}

static void *smb_open_write(Conn *c, const char *path, u64 size, u64 off)
{
    char u[2400];
    if (to_unc(c, path, u, sizeof u, 1)) return NULL;
    void *h = g_localOps.open_write(&g_localConn, u, size, off);
    if (!h) copy_err(c);
    return h;
}

static int smb_read(Conn *c, void *h, char *b, int l) { int r = g_localOps.read(&g_localConn, h, b, l); if (r < 0) copy_err(c); return r; }
static int smb_close_read(Conn *c, void *h, int ok) { (void)c; return g_localOps.close_read(&g_localConn, h, ok); }
static int smb_write(Conn *c, void *h, const char *b, int l) { return g_localOps.write(&g_localConn, h, b, l) ? copy_err(c) : 0; }
static int smb_close_write(Conn *c, void *h, int ok) { (void)c; return g_localOps.close_write(&g_localConn, h, ok); }

const FsOps g_smbOps = {
    "SMB", '/', smb_connect, smb_disconnect, smb_list, smb_home,
    smb_open_read, smb_read, smb_close_read, smb_open_write, smb_write, smb_close_write,
    smb_mkdir, smb_rmdir, smb_remove, smb_rename, NULL, smb_setmtime, NULL, NULL
};
