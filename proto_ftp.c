/*
 * OneSFTP - proto_ftp.c : FTP, FTP med TLS (FTPES) og implicit FTPS
 * (c) 2026 Knud Kjølhede Petersen
 */
#define LOG_CAT LC_CONN
#include "onesftp.h"
#define SECURITY_WIN32
#include <security.h>

typedef struct Ftp {
    SOCKET s;
    Tls *tls;
    CredHandle cred;
    int havecred, secure;
    int mlsd, mfmt, utf8, noepsv, nomdtm, tzdone;
    i64 tzoff;
    char host[256];
    struct sockaddr_storage peer;
    int peerlen;
    char rb[8192];
    int rlen;
    char reply[4096];
} Ftp;

typedef struct FtpData {
    SOCKET s;
    Tls *tls;
    int write;
    u64 left;      /* bruges ikke til ftp, men bevares */
} FtpData;

/* ---------- lavniveau ---------- */
static int c_send(Ftp *f, const char *b, int l)
{
    return f->tls ? tls_send(f->tls, b, l) : sock_send_all(f->s, b, l);
}

static int c_recv(Ftp *f, char *b, int l)
{
    return f->tls ? tls_recv(f->tls, b, l) : recv(f->s, b, l, 0);
}

static int c_pending(Ftp *f)
{
    return f->rlen > 0 || (f->tls && tls_pending(f->tls));
}

static int read_line(Conn *c, char *out, int cap)
{
    Ftp *f = c->priv;
    for (;;) {
        char *nl = memchr(f->rb, '\n', f->rlen);
        if (nl) {
            int l = (int)(nl - f->rb) + 1;
            int cl = l < cap ? l : cap - 1;
            memcpy(out, f->rb, cl);
            out[cl] = 0;
            memmove(f->rb, f->rb + l, f->rlen - l);
            f->rlen -= l;
            str_trim(out);
            return 0;
        }
        if (f->rlen >= (int)sizeof f->rb - 1) f->rlen = 0;
        int r = c_recv(f, f->rb + f->rlen, (int)sizeof f->rb - 1 - f->rlen);
        if (r <= 0) {
            c->lost = 1;
            return conn_err(c, "Forbindelsen til serveren blev afbrudt");
        }
        f->rlen += r;
    }
}

/* Læser et (evt. flerlinjet) svar. Returnerer koden eller -1. */
int ftp_mlst_opts(const char *feat, char *out, int cap);
static int get_reply(Conn *c)
{
    Ftp *f = c->priv;
    char line[2048];
    f->reply[0] = 0;
    if (read_line(c, line, sizeof line)) return -1;
    applog("< %s", line);
    int code = atoi(line);
    size_t rl = 0;
    scpy(f->reply, line, sizeof f->reply);
    rl = strlen(f->reply);
    if (strlen(line) > 3 && line[3] == '-') {
        for (;;) {
            if (read_line(c, line, sizeof line)) return -1;
            applog("< %s", line);
            if (rl + strlen(line) + 2 < sizeof f->reply) {
                strcat(f->reply, "\n");
                strcat(f->reply, line);
                rl = strlen(f->reply);
            }
            if (atoi(line) == code && strlen(line) >= 4 && line[3] == ' ') break;
            if (atoi(line) == code && strlen(line) == 3) break;
        }
    }
    if (code == 421) c->lost = 1;
    return code;
}

static int send_cmd(Conn *c, const char *fmt, ...)
{
    Ftp *f = c->priv;
    char buf[2100];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf - 3, fmt, ap);
    va_end(ap);
    if (!_strnicmp(buf, "PASS ", 5)) applog("> PASS ********");
    else applog("> %s", buf);
    strcat(buf, "\r\n");
    if (c_send(f, buf, (int)strlen(buf))) {
        c->lost = 1;
        return conn_err(c, "Kunne ikke sende til serveren");
    }
    return 0;
}

static int cmd(Conn *c, const char *fmt, ...)
{
    Ftp *f = c->priv;
    char buf[2100];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    (void)f;
    if (send_cmd(c, "%s", buf)) return -1;
    return get_reply(c);
}

static int reply_err(Conn *c, const char *what)
{
    Ftp *f = c->priv;
    char *last = strrchr(f->reply, '\n');
    return conn_err(c, "%s: %s", what, last ? last + 1 : f->reply);
}

/* Efter afbrudt overførsel: synkronisér svar ved hjælp af NOOP */
static void resync(Conn *c)
{
    if (send_cmd(c, "NOOP")) return;
    for (int i = 0; i < 6; i++) {
        int code = get_reply(c);
        if (code < 0 || code == 200) return;
    }
}

static int do_tls(Conn *c, Tls *t, int verify)
{
    char err[256];
    if (tls_hs_begin(t, err, sizeof err) || tls_hs_finish(t, err, sizeof err)) return conn_err(c, "%s", err);
    if (!verify) return 0;
    char prob[256], fp[96], desc[512], hp[300];
    Ftp *f = c->priv;
    snprintf(hp, sizeof hp, "%s:%d", f->host, c->site.port);
    int vr = tls_verify(t, prob, sizeof prob, fp, sizeof fp, desc, sizeof desc);
    if (!vr) return 0;
    if (vr == 2) return conn_err(c, "%s – forbindelsen afvises.", prob);
    if (kh_check(hp, "x509", fp) == 0) return 0;
    applog("Certifikatproblem: %s (%s)", prob, fp);
    if (g_set.strictHost) return conn_err(c, "Certifikatet kunne ikke verificeres (%s), og streng værtskontrol er slået til.", prob);
    char txt[1500];
    snprintf(txt, sizeof txt,
             "Serverens TLS-certifikat kunne ikke verificeres automatisk.\n\nProblem: %s\n\n%s\nFingeraftryk: %s\n\n"
             "Vil du stole på dette certifikat?", prob, desc, fp);
    wchar_t *w = u2w(txt);
    int r = ui_ask(ASK_CERT, w);
    free(w);
    if (r == R_SAVE) kh_add(hp, "x509", fp);
    if (r == R_CANCEL) return conn_err(c, "Certifikatet blev afvist");
    return 0;
}

/* ---------- forbindelse ---------- */
static void f_disconnect(Conn *c)
{
    Ftp *f = c->priv;
    if (!f) return;
    if (f->s != INVALID_SOCKET && !c->lost) {
        send_cmd(c, "QUIT");
        DWORD to = 2000;
        setsockopt(f->s, SOL_SOCKET, SO_RCVTIMEO, (char *)&to, sizeof to);
        get_reply(c);
    }
    if (f->tls) { tls_shutdown(f->tls); tls_free(f->tls); }
    if (f->s != INVALID_SOCKET) closesocket(f->s);
    if (f->havecred) FreeCredentialsHandle(&f->cred);
    free(f);
    c->priv = NULL;
    c->connected = 0;
}

static int f_connect(Conn *c)
{
    Ftp *f = calloc(1, sizeof *f);
    f->s = INVALID_SOCKET;
    c->priv = f;
    c->lost = 0;
    w2ub(c->site.host, f->host, sizeof f->host);
    int port = c->site.port ? c->site.port : g_protoPorts[c->site.proto];
    f->secure = c->site.proto == P_FTPES || c->site.proto == P_FTPS;
    applog("Forbinder til %s:%d (%s) ...", f->host, port, c->site.proto == P_FTPS ? "FTPS implicit" :
           c->site.proto == P_FTPES ? "FTP med TLS" : "FTP");
    f->s = net_connect(f->host, port, CONN_TIMEOUT_MS, c->err, sizeof c->err);
    if (f->s == INVALID_SOCKET) { applog("FEJL: %s", c->err); goto fail; }
    f->peerlen = sizeof f->peer;
    getpeername(f->s, (struct sockaddr *)&f->peer, &f->peerlen);
    tls_set13(g_set.allowTls13);
    if (f->secure) {
        if (tls_cred(&f->cred)) { conn_err(c, g_set.tls13Only ? "Kun TLS 1.3 er valgt, men Windows kan ikke bruge TLS 1.3 her" : "Kunne ikke initialisere Schannel"); goto fail; }
        f->havecred = 1;
    }
    if (c->site.proto == P_FTPS) {
        f->tls = tls_new(f->s, &f->cred, f->host);
        if (do_tls(c, f->tls, 1)) goto fail;
    }
    int code = get_reply(c);
    if (code != 220) { if (code > 0) reply_err(c, "Serveren afviste forbindelsen"); goto fail; }
    if (c->site.proto == P_FTPES) {
        code = cmd(c, "AUTH TLS");
        if (code != 234) {
            code = cmd(c, "AUTH SSL");
            if (code != 234 && code != 334) {
                reply_err(c, "Serveren understøtter ikke FTP med TLS – vælg evt. ukrypteret FTP");
                goto fail;
            }
        }
        f->tls = tls_new(f->s, &f->cred, f->host);
        if (do_tls(c, f->tls, 1)) goto fail;
    }
    char user[256], pass[512];
    w2ub(c->site.user, user, sizeof user);
    pass_plain(&c->site, pass, sizeof pass);
    if (!user[0]) { strcpy(user, "anonymous"); if (!pass[0]) strcpy(pass, "anonymous@"); }
    code = cmd(c, "USER %s", user);
    if (code == 331) code = cmd(c, "PASS %s", pass);
    SecureZeroMemory(pass, sizeof pass);
    if (code != 230 && code != 202) {
        if (code > 0) reply_err(c, "Login afvist");
        goto fail;
    }
    if (f->secure) {
        cmd(c, "PBSZ 0");
        if (cmd(c, "PROT P") != 200) { reply_err(c, "Serveren afviste krypteret dataforbindelse (PROT P)"); goto fail; }
    }
    if (cmd(c, "FEAT") == 211) {
        char *r = f->reply;
        if (strstr(r, "MLST") || strstr(r, "MLSD")) f->mlsd = 1;
        if (strstr(r, "MFMT")) f->mfmt = 1;
        if (strstr(r, "UTF8")) f->utf8 = 1;
        char opts[200];
        if (f->mlsd && ftp_mlst_opts(r, opts, sizeof opts)) cmd(c, "OPTS MLST %s", opts);   /* fx rettigheder/ejer */
    }
    if (f->utf8) cmd(c, "OPTS UTF8 ON");
    if (cmd(c, "TYPE I") != 200) { reply_err(c, "TYPE I fejlede"); goto fail; }
    c->tprec = f->mlsd ? 1 : 60;
    c->connected = 1;
    char ti[64] = "";
    if (f->tls) tls_info(f->tls, ti, sizeof ti);
    snprintf(c->info, sizeof c->info, "%s%s%s", c->site.proto == P_FTP ? "FTP (ukrypteret)" : "FTPS",
             ti[0] ? " – " : "", ti);
    applog("Forbundet: %s", c->info);
    return 0;
fail:
    {
        char e[1024];
        scpy(e, c->err, sizeof e);
        c->lost = 1;
        f_disconnect(c);
        scpy(c->err, e, sizeof c->err);
    }
    return -1;
}

static int f_keepalive(Conn *c)
{
    return cmd(c, "NOOP") == 200 ? 0 : -1;
}

static int f_home(Conn *c, char *out, int n)
{
    Ftp *f = c->priv;
    if (cmd(c, "PWD") != 257) { scpy(out, "/", n); return 0; }
    char *q = strchr(f->reply, '"');
    if (!q) { scpy(out, "/", n); return 0; }
    int o = 0;
    for (q++; *q && o < n - 1; q++) {
        if (*q == '"') { if (q[1] == '"') { out[o++] = '"'; q++; } else break; }
        else out[o++] = *q;
    }
    out[o] = 0;
    if (!out[0]) scpy(out, "/", n);
    return 0;
}

/* ---------- dataforbindelse ---------- */
static int is_private(const struct sockaddr_in *a)
{
    unsigned char *b = (unsigned char *)&a->sin_addr;
    return b[0] == 10 || b[0] == 127 || b[0] == 0 || (b[0] == 172 && (b[1] & 0xF0) == 16) ||
           (b[0] == 192 && b[1] == 168) || (b[0] == 169 && b[1] == 254);
}

/* FEAT-svaret -> "OPTS MLST"-argument med de valgfrie fakta, OneSFTP bruger, og som serveren
   kender (fx unix.mode uden '*'). 1 = der er noget at slå til. Ren funktion, fuzz-testet. */
int ftp_mlst_opts(const char *feat, char *out, int cap)
{
    static const char *want[] = {"type", "size", "modify", "unix.mode", "unix.owner", "unix.group",
                                 "unix.ownername", "unix.groupname"};
    out[0] = 0;
    const char *p = feat;
    const char *line = NULL;
    while ((p = strstr(p, "MLST"))) {                       /* " MLST type*;size*;..." (ikke MLSD) */
        if ((p == feat || p[-1] == ' ' || p[-1] == '\n') && p[4] == ' ') { line = p + 5; break; }
        p += 4;
    }
    if (!line) return 0;
    size_t ll = strcspn(line, "\r\n");
    int need = 0, o = 0;
    for (size_t i = 0; i < sizeof want / sizeof want[0]; i++) {
        size_t wl = strlen(want[i]);
        const char *f = line, *end = line + ll;
        while (f < end) {
            const char *sc = memchr(f, ';', (size_t)(end - f));
            size_t fl = sc ? (size_t)(sc - f) : (size_t)(end - f);
            int on = fl && f[fl - 1] == '*';
            size_t nl = on ? fl - 1 : fl;
            if (nl == wl && !_strnicmp(f, want[i], wl)) {
                if (!on) need = 1;
                if (o + (int)wl + 2 < cap) {
                    memcpy(out + o, want[i], wl);
                    o += (int)wl;
                    out[o++] = ';';
                    out[o] = 0;
                }
                break;
            }
            if (!sc) break;
            f = sc + 1;
        }
    }
    return need && o > 0;
}

/* tekst efter svarkoden ("213 xxx" -> "xxx"); tom streng hvis svaret er kortere */
static const char *reply_arg(const char *reply)
{
    size_t l = strnlen(reply, 4);
    return l >= 4 ? reply + 4 : reply + l;
}

/* EPSV: "229 Entering Extended Passive Mode (|||port|)". 1 = ok. */
int ftp_parse_epsv(const char *reply, int *port)
{
    const char *p = strchr(reply, '(');
    if (!p || !p[1]) return 0;
    char d = p[1];
    if (d < 33 || d > 126 || p[2] != d || p[3] != d) return 0;      /* afgrænser: |||  */
    const char *q = p + 4;
    long v = 0;
    int digits = 0;
    while (*q >= '0' && *q <= '9' && digits < 6) { v = v * 10 + (*q - '0'); q++; digits++; }
    if (!digits || *q != d || v < 1 || v > 65535) return 0;
    *port = (int)v;
    return 1;
}

/* PASV: "227 Entering Passive Mode (h1,h2,h3,h4,p1,p2)". 1 = ok. */
int ftp_parse_pasv(const char *reply, unsigned char ip[4], int *port)
{
    const char *p = reply_arg(reply);
    const char *paren = strchr(p, '(');
    if (paren) p = paren + 1;
    else while (*p && !(*p >= '0' && *p <= '9')) p++;
    int v[6];
    for (int i = 0; i < 6; i++) {
        int digits = 0;
        long n = 0;
        while (*p >= '0' && *p <= '9' && digits < 4) { n = n * 10 + (*p - '0'); p++; digits++; }
        if (!digits || n > 255) return 0;
        v[i] = (int)n;
        if (i < 5) {
            if (*p != ',') return 0;
            p++;
        }
    }
    int pt = v[4] * 256 + v[5];
    if (pt < 1) return 0;
    for (int i = 0; i < 4; i++) ip[i] = (unsigned char)v[i];
    *port = pt;
    return 1;
}

static SOCKET open_pasv(Conn *c)
{
    Ftp *f = c->priv;
    struct sockaddr_storage sa;
    memcpy(&sa, &f->peer, sizeof sa);
    int port = -1;
    if (!f->noepsv) {
        int code = cmd(c, "EPSV");
        if (code == 229) {
            if (!ftp_parse_epsv(f->reply, &port)) port = -1;
        } else if (code < 0) return INVALID_SOCKET;
        else f->noepsv = 1;
    }
    if (port < 0) {
        if (f->peer.ss_family != AF_INET) { conn_err(c, "Serveren understøtter ikke EPSV over IPv6"); return INVALID_SOCKET; }
        int code = cmd(c, "PASV");
        if (code != 227) { reply_err(c, "Passiv tilstand fejlede"); return INVALID_SOCKET; }
        unsigned char ip[4];
        if (!ftp_parse_pasv(f->reply, ip, &port)) {
            reply_err(c, "Kunne ikke læse PASV-svar (ugyldig adresse eller port)");
            return INVALID_SOCKET;
        }
        struct sockaddr_in *in = (struct sockaddr_in *)&sa;
        struct sockaddr_in tmp = *in;
        memcpy(&tmp.sin_addr, ip, 4);
        /* Sikkerhed: brug som standard ALTID kontrolforbindelsens IP, så serveren ikke kan sende
           dataforbindelsen til en anden maskine. Ellers kun hvis adressen ikke er privat (NAT). */
        if (!g_set.pasvControlIp && (!is_private(&tmp) || is_private(in))) in->sin_addr = tmp.sin_addr;
        else if (memcmp(&in->sin_addr, &tmp.sin_addr, 4) && !is_private(&tmp))
            applog("Bemærk: PASV-svaret pegede på en anden IP – bruger kontrolforbindelsens IP");
    }
    if (sa.ss_family == AF_INET) ((struct sockaddr_in *)&sa)->sin_port = htons((u_short)port);
    else ((struct sockaddr_in6 *)&sa)->sin6_port = htons((u_short)port);
    int e = 0;
    SOCKET s = net_connect_addr((struct sockaddr *)&sa, f->peerlen, CONN_TIMEOUT_MS, &e);
    if (s == INVALID_SOCKET) conn_err(c, "Kunne ikke åbne dataforbindelse (%s)", wsa_errstr(e));
    return s;
}

/* Sender kommando på kontrolforbindelsen og åbner dataforbindelsen (inkl. TLS). */
static FtpData *start_data(Conn *c, const char *command, u64 rest)
{
    Ftp *f = c->priv;
    SOCKET ds = open_pasv(c);
    if (ds == INVALID_SOCKET) return NULL;
    if (rest) {
        int code = cmd(c, "REST %llu", rest);
        if (code != 350) { closesocket(ds); reply_err(c, "Genoptagelse ikke understøttet"); return NULL; }
    }
    if (send_cmd(c, "%s", command)) { closesocket(ds); return NULL; }
    Tls *dt = NULL;
    char err[256];
    int gotreply = 0, code = 0;
    if (f->secure) {
        dt = tls_new(ds, &f->cred, f->host);
        if (tls_hs_begin(dt, err, sizeof err)) { tls_free(dt); closesocket(ds); conn_err(c, "%s", err); return NULL; }
        /* Vent på enten servers TLS-svar eller et svar på kontrolforbindelsen */
        for (int waited = 0; waited < 60000; waited += 200) {
            if (c_pending(f)) break;
            fd_set rf;
            FD_ZERO(&rf);
            FD_SET(f->s, &rf);
            FD_SET(ds, &rf);
            struct timeval tv = {0, 200000};
            int r = select(0, &rf, NULL, NULL, &tv);
            if (r > 0 && FD_ISSET(ds, &rf)) { code = 0; goto hs; }
            if (r > 0 && FD_ISSET(f->s, &rf)) break;
        }
        code = get_reply(c);
        gotreply = 1;
        if (code < 100 || code >= 200) {
            tls_free(dt);
            closesocket(ds);
            if (code > 0) reply_err(c, "Serveren afviste");
            return NULL;
        }
    hs:
        if (tls_hs_finish(dt, err, sizeof err)) {
            tls_free(dt);
            closesocket(ds);
            conn_err(c, "TLS på dataforbindelsen fejlede: %s", err);
            if (!gotreply) get_reply(c);
            resync(c);
            return NULL;
        }
    }
    if (!gotreply) {
        code = get_reply(c);
        if (code < 100 || code >= 200) {
            if (dt) tls_free(dt);
            closesocket(ds);
            if (code > 0) reply_err(c, "Serveren afviste");
            return NULL;
        }
    }
    FtpData *d = calloc(1, sizeof *d);
    d->s = ds;
    d->tls = dt;
    return d;
}

static int d_recv(FtpData *d, char *b, int l)
{
    return d->tls ? tls_recv(d->tls, b, l) : recv(d->s, b, l, 0);
}

static int end_data(Conn *c, FtpData *d, int complete)
{
    if (d->tls) {
        if (complete || d->write) tls_shutdown(d->tls);
        tls_free(d->tls);
    }
    shutdown(d->s, SD_SEND);
    closesocket(d->s);
    free(d);
    int code = get_reply(c);
    if (!complete) { resync(c); return -1; }
    if (code != 226 && code != 250) return reply_err(c, "Overførslen fejlede");
    return 0;
}

/* ---------- listning ---------- */
static i64 parse_mlsd_time(const char *s)
{
    int y, mo, d, h, mi, se;
    if (sscanf(s, "%4d%2d%2d%2d%2d%2d", &y, &mo, &d, &h, &mi, &se) != 6) return 0;
    return mk_utc(y, mo, d, h, mi, se);
}

static int parse_mlsd(char *line, RFile *r)
{
    memset(r, 0, sizeof *r);
    char *sp = strchr(line, ' ');
    if (!sp) return 0;
    *sp = 0;
    char *name = sp + 1;
    int isfile = 0, ok = 0;
    for (char *tk_fact1 = NULL, *fact = strtok_r(line, ";", &tk_fact1); fact; fact = strtok_r(NULL, ";", &tk_fact1)) {
        char *eq = strchr(fact, '=');
        if (!eq) continue;
        *eq = 0;
        char *v = eq + 1;
        if (!_stricmp(fact, "type")) {
            if (!_stricmp(v, "dir")) { r->isdir = 1; ok = 1; }
            else if (!_stricmp(v, "file")) { isfile = 1; ok = 1; }
            else if (!_stricmp(v, "OS.unix=symlink") || !_strnicmp(v, "OS.unix=slink", 13)) { r->islink = 1; ok = 1; }
            else return 0;                  /* cdir, pdir */
        } else if (!_stricmp(fact, "size") || !_stricmp(fact, "sizd")) r->size = _strtoui64(v, NULL, 10);
        else if (!_stricmp(fact, "modify")) r->mtime = parse_mlsd_time(v);
        else if (!_stricmp(fact, "UNIX.mode")) {
            if (v[0] == '0' && (v[1] == 'o' || v[1] == 'O')) v += 2;          /* pyftpdlib skriver "0o644" */
            char *ep;
            unsigned long m = strtoul(v, &ep, 8);
            if (ep != v && !*ep && m <= 07777) { r->perm = (unsigned)m; r->hasperm = 1; }
        }
        else if (!_stricmp(fact, "UNIX.owner") || !_stricmp(fact, "UNIX.ownername")) scpy(r->owner, v, sizeof r->owner);
        else if (!_stricmp(fact, "UNIX.group") || !_stricmp(fact, "UNIX.groupname")) scpy(r->group, v, sizeof r->group);
    }
    (void)isfile;
    if (!ok || !name[0] || !strcmp(name, ".") || !strcmp(name, "..")) return 0;
    r->name = xstrdup(name);
    r->hidden = name[0] == '.';
    return 1;
}

static int f_list(Conn *c, const char *path, RList *out)
{
    Ftp *f = c->priv;
    int code = cmd(c, "CWD %s", path);
    if (code < 0) return -1;
    if (code != 250 && code != 200) return reply_err(c, "Kan ikke åbne mappen");
    FtpData *d = start_data(c, f->mlsd ? "MLSD" : "LIST -a", 0);
    if (!d && !f->mlsd && !c->lost) d = start_data(c, "LIST", 0);
    if (!d) return -1;
    size_t cap = 65536, len = 0;
    char *buf = malloc(cap);
    if (!buf) { end_data(c, d, 0); return conn_err(c, "Ikke nok hukommelse"); }
    for (;;) {
        if (buf_reserve(&buf, &cap, len + 16384 + 1, NET_BODY_MAX * 2)) {
            free(buf);
            end_data(c, d, 0);
            return conn_err(c, "Mappelisten fra serveren er unormalt stor (over %u MB) – afbrudt",
                            (unsigned)(NET_BODY_MAX * 2 >> 20));
        }
        int r = d_recv(d, buf + len, 16384);
        if (r < 0) { free(buf); end_data(c, d, 0); return conn_err(c, "Fejl under modtagelse af mappeliste"); }
        if (r == 0) break;
        len += r;
        if (CANCELLED()) { free(buf); end_data(c, d, 0); return conn_err(c, "Afbrudt"); }
    }
    buf[len] = 0;
    if (end_data(c, d, 1)) { free(buf); return -1; }
    int first = out->n;
    for (char *tk_line2 = NULL, *line = strtok_r(buf, "\n", &tk_line2); line; line = strtok_r(NULL, "\n", &tk_line2)) {
        size_t l = strlen(line);
        if (l && line[l - 1] == '\r') line[l - 1] = 0;
        RFile r;
        if (f->mlsd ? parse_mlsd(line, &r) : parse_ls_line(line, &r, 0)) rlist_add(out, &r);
    }
    free(buf);
    if (!f->mlsd) {
        /* LIST viser tid i serverens tidszone (ukendt). Find forskydningen én gang via MDTM (altid UTC). */
        time_t now = time(NULL);
        for (int i = first; i < out->n && !f->tzdone; i++) {
            RFile *r = &out->v[i];
            if (r->isdir || r->islink || r->mtime < (i64)now - 150 * 86400) continue;
            int code = cmd(c, "MDTM %s", r->name);
            if (code < 0) return -1;
            f->tzdone = 1;
            if (code == 213) {
                i64 utc = parse_mlsd_time(reply_arg(f->reply));
                i64 d = utc - r->mtime;
                if (utc && d > -15 * 3600 && d < 15 * 3600) {
                    f->tzoff = (d >= 0 ? (d + 450) : (d - 450)) / 900 * 900;
                    applog("Serverens tidszone-forskydning: %+lld min.", f->tzoff / 60);
                }
            }
        }
        if (f->tzoff)
            for (int i = first; i < out->n; i++) if (out->v[i].mtime) out->v[i].mtime += f->tzoff;
    }
    return 0;
}

/* ---------- overførsler ---------- */
static void *f_open_read(Conn *c, const char *path, u64 off, u64 *size)
{
    Ftp *f = c->priv;
    char command[2100];
    (void)f;
    if (size) {
        *size = 0;
        if (cmd(c, "SIZE %s", path) == 213) *size = _strtoui64(reply_arg(((Ftp *)c->priv)->reply), NULL, 10);
    }
    snprintf(command, sizeof command, "RETR %s", path);
    return start_data(c, command, off);
}

static int f_read(Conn *c, void *h, char *buf, int len)
{
    int r = d_recv(h, buf, len);
    if (r < 0) { c->lost = 1; return conn_err(c, "Fejl under modtagelse"); }
    return r;
}

static int f_close_read(Conn *c, void *h, int complete)
{
    return end_data(c, h, complete);
}

static void *f_open_write(Conn *c, const char *path, u64 size, u64 off)
{
    (void)size;
    char command[2100];
    snprintf(command, sizeof command, "%s %s", off ? "APPE" : "STOR", path);
    FtpData *d = start_data(c, command, 0);
    if (d) d->write = 1;
    return d;
}

static int f_write(Conn *c, void *h, const char *buf, int len)
{
    FtpData *d = h;
    int r = d->tls ? tls_send(d->tls, buf, len) : sock_send_all(d->s, buf, len);
    if (r) { c->lost = 1; return conn_err(c, "Fejl under afsendelse"); }
    return 0;
}

static int f_close_write(Conn *c, void *h, int complete)
{
    return end_data(c, h, complete);
}

/* ---------- filhandlinger ---------- */
static int simple(Conn *c, int ok1, int ok2, const char *what, const char *fmt, const char *arg)
{
    int code = cmd(c, fmt, arg);
    if (code < 0) return -1;
    if (code != ok1 && code != ok2) return reply_err(c, what);
    return 0;
}

static int f_mkdir(Conn *c, const char *p) { return simple(c, 257, 250, "Kan ikke oprette mappe", "MKD %s", p); }
static int f_rmdir(Conn *c, const char *p) { return simple(c, 250, 200, "Kan ikke slette mappe", "RMD %s", p); }
static int f_remove(Conn *c, const char *p) { return simple(c, 250, 200, "Kan ikke slette fil", "DELE %s", p); }

static int f_rename(Conn *c, const char *a, const char *b)
{
    if (simple(c, 350, 350, "Kan ikke omdøbe", "RNFR %s", a)) return -1;
    return simple(c, 250, 200, "Kan ikke omdøbe", "RNTO %s", b);
}

static int f_chmod(Conn *c, const char *p, unsigned mode)
{
    int code = cmd(c, "SITE CHMOD %o %s", mode & 07777, p);
    if (code < 0) return -1;
    if (code != 200 && code != 250) return reply_err(c, "Kan ikke ændre rettigheder");
    return 0;
}

static int f_setmtime(Conn *c, const char *p, i64 t)
{
    Ftp *f = c->priv;
    if (t <= 0) return 0;
    __time64_t tt = t;
    struct tm *tm = _gmtime64(&tt);
    if (!tm) return 0;
    char ts[32];
    snprintf(ts, sizeof ts, "%04d%02d%02d%02d%02d%02d", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
             tm->tm_hour, tm->tm_min, tm->tm_sec);
    if (f->mfmt) { cmd(c, "MFMT %s %s", ts, p); return 0; }
    /* vsftpd/ProFTPD: "MDTM tid fil" sætter tidsstemplet */
    if (!f->nomdtm) {
        int code = cmd(c, "MDTM %s %s", ts, p);
        if (code != 213 && code != 253) f->nomdtm = 1;
    }
    return 0;
}

static int f_exec(Conn *c, const char *command, char **out)
{
    Ftp *f = c->priv;
    int code = cmd(c, "%s", command);
    if (code < 0) return -1;
    *out = xstrdup(f->reply);
    return 0;
}

const FsOps g_ftpOps = {
    "FTP", '/', f_connect, f_disconnect, f_list, f_home,
    f_open_read, f_read, f_close_read, f_open_write, f_write, f_close_write,
    f_mkdir, f_rmdir, f_remove, f_rename, f_chmod, f_setmtime, f_exec, f_keepalive
};
