/*
 * OneSFTP - proto_tftp.c : TFTP (RFC 1350 + blksize/tsize, RFC 2347-2349)
 * (c) 2026 Knud Kjølhede Petersen
 *
 * TFTP har ingen login og ingen mappeliste. Panelet viser de filer, du har hentet,
 * sendt eller skrevet i adresselinjen (OneSFTP tjekker om de findes på serveren).
 */
#define LOG_CAT LC_CONN
#include "onesftp.h"

#define BLK 1428
enum { RRQ = 1, WRQ, DATA, ACK, ERR, OACK };

typedef struct Tftp {
    SOCKET s;
    struct sockaddr_storage srv;
    int srvlen;
    char known[64][256];
    int nknown;
} Tftp;

typedef struct TH {
    struct sockaddr_storage peer;
    int peerlen, write, blksize, eof;
    unsigned short block;
    char buf[BLK + 4];
    int len, pos;
} TH;

static int t_recv(Conn *c, char *buf, int cap, struct sockaddr_storage *from, int *fl, int ms)
{
    Tftp *t = c->priv;
    DWORD to = (DWORD)ms;
    setsockopt(t->s, SOL_SOCKET, SO_RCVTIMEO, (char *)&to, sizeof to);
    *fl = sizeof *from;
    int r = recvfrom(t->s, buf, cap, 0, (struct sockaddr *)from, fl);
    return r;
}

static int tf_read_any(Conn *c, void *hh, char *buf, int len);

/* smid gamle pakker væk (fx fra en afbrudt størrelses-sondering) */
static void t_drain(Conn *c)
{
    Tftp *t = c->priv;
    char junk[BLK + 8];
    for (;;) {
        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(t->s, &rs);
        struct timeval tv = {0, 0};
        if (select(0, &rs, NULL, NULL, &tv) <= 0) break;
        struct sockaddr_storage f;
        int fl = sizeof f;
        if (recvfrom(t->s, junk, sizeof junk, 0, (struct sockaddr *)&f, &fl) < 0) break;
    }
}

static int same_peer(const struct sockaddr_storage *a, const struct sockaddr_storage *b)
{
    if (a->ss_family != b->ss_family) return 0;
    if (a->ss_family == AF_INET) {
        const struct sockaddr_in *x = (const void *)a, *y = (const void *)b;
        return x->sin_port == y->sin_port && x->sin_addr.s_addr == y->sin_addr.s_addr;
    }
    const struct sockaddr_in6 *x = (const void *)a, *y = (const void *)b;
    return x->sin6_port == y->sin6_port && !memcmp(&x->sin6_addr, &y->sin6_addr, sizeof x->sin6_addr);
}

static int t_error_msg(Conn *c, const char *pkt, int n)
{
    int code = n >= 4 ? ((unsigned char)pkt[2] << 8 | (unsigned char)pkt[3]) : 0;
    const char *m = n > 4 ? pkt + 4 : "";
    static const char *codes[] = {"fejl", "filen findes ikke", "adgang nægtet", "disken er fuld", "ulovlig handling",
                                  "ukendt overførsel", "filen findes allerede", "ukendt bruger", "valg afvist"};
    return conn_err(c, "TFTP-serveren svarede: %s%s%s", code < 9 ? codes[code] : "fejl", m[0] ? " – " : "", m);
}

static void t_send_err(Conn *c, struct sockaddr_storage *to, int tl, const char *msg)
{
    Tftp *t = c->priv;
    char p[128];
    p[0] = 0; p[1] = ERR; p[2] = 0; p[3] = 0;
    int l = 4 + snprintf(p + 4, sizeof p - 4, "%s", msg) + 1;
    sendto(t->s, p, l, 0, (struct sockaddr *)to, tl);
}

static void remember(Tftp *t, const char *name)
{
    for (int i = 0; i < t->nknown; i++) if (!strcmp(t->known[i], name)) return;
    if (t->nknown < 64) scpy(t->known[t->nknown++], name, 256);
}

/* Kaldes fra GUI'en, når brugeren skriver et filnavn i adresselinjen */
void tftp_remember(Conn *c, const char *name)
{
    if (!c || !c->priv || c->ops != &g_tftpOps) return;
    while (*name == '/') name++;
    if (*name) remember(c->priv, name);
}

static int build_req(char *p, int op, const char *name, u64 tsize)
{
    int l = 0;
    p[l++] = 0;
    p[l++] = (char)op;
    l += sprintf(p + l, "%s", name) + 1;
    l += sprintf(p + l, "octet") + 1;
    l += sprintf(p + l, "blksize") + 1;
    l += sprintf(p + l, "%d", BLK) + 1;
    l += sprintf(p + l, "tsize") + 1;
    l += sprintf(p + l, "%llu", tsize) + 1;
    return l;
}

/* læs OACK-værdier */
static void parse_oack(const char *p, int n, int *blk, u64 *tsize)
{
    const char *e = p + n;
    p += 2;
    while (p < e) {
        const char *k = p;
        size_t kl = strnlen(p, (size_t)(e - p));       /* pakken er ikke nødvendigvis 0-termineret */
        if (kl == (size_t)(e - p)) break;
        p += kl + 1;
        if (p >= e) break;
        const char *v = p;
        size_t vl = strnlen(p, (size_t)(e - p));
        if (vl == (size_t)(e - p)) break;
        p += vl + 1;
        if (!_stricmp(k, "blksize")) *blk = atoi(v);
        else if (!_stricmp(k, "tsize") && tsize) *tsize = _strtoui64(v, NULL, 10);
    }
}

static void tf_disconnect(Conn *c)
{
    Tftp *t = c->priv;
    if (!t) return;
    if (t->s != INVALID_SOCKET) closesocket(t->s);
    free(t);
    c->priv = NULL;
    c->connected = 0;
}

static int tf_connect(Conn *c)
{
    Tftp *t = calloc(1, sizeof *t);
    c->priv = t;
    t->s = INVALID_SOCKET;
    char host[256], ps[16];
    w2ub(c->site.host, host, sizeof host);
    snprintf(ps, sizeof ps, "%d", c->site.port ? c->site.port : 69);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, ps, &hints, &res) || !res) { conn_err(c, "Kan ikke finde værten '%s'", host); tf_disconnect(c); return -1; }
    memcpy(&t->srv, res->ai_addr, res->ai_addrlen);
    t->srvlen = (int)res->ai_addrlen;
    t->s = socket(res->ai_family, SOCK_DGRAM, IPPROTO_UDP);
    freeaddrinfo(res);
    if (t->s == INVALID_SOCKET) { conn_err(c, "Kunne ikke oprette UDP-socket"); tf_disconnect(c); return -1; }
    /* tidligere filnavne fra Fjernmappe-feltet: "fil1;fil2" */
    char pre[600];
    w2ub(c->site.rdir, pre, sizeof pre);
    for (char *tk_n1 = NULL, *n = strtok_r(pre, ";, ", &tk_n1); n; n = strtok_r(NULL, ";, ", &tk_n1)) { while (*n == '/') n++; if (*n) remember(t, n); }
    c->connected = 1;
    snprintf(c->info, sizeof c->info, "TFTP – %s (ukrypteret, ingen login)", host);
    applog("Klar: %s", c->info);
    return 0;
}

static int tf_home(Conn *c, char *out, int n) { (void)c; scpy(out, "/", n); return 0; }

/* probe=1: kun størrelsen – afbryd med fejlpakke i stedet for at starte overførslen */
static void *open_read2(Conn *c, const char *path, u64 off, u64 *size, int probe)
{
    Tftp *t = c->priv;
    if (off) { conn_err(c, "TFTP kan ikke genoptage overførsler"); return NULL; }
    while (*path == '/') path++;
    char req[600], pkt[BLK + 8];
    int rl = build_req(req, RRQ, path, 0);
    TH *h = calloc(1, sizeof *h);
    h->blksize = 512;
    t_drain(c);
    for (int attempt = 0; attempt < 4; attempt++) {
        sendto(t->s, req, rl, 0, (struct sockaddr *)&t->srv, t->srvlen);
        struct sockaddr_storage from;
        int fl, n = t_recv(c, pkt, sizeof pkt, &from, &fl, 3000);
        if (n < 4) { if (CANCELLED()) break; continue; }
        int op = pkt[1];
        if (op == ERR) { t_error_msg(c, pkt, n); free(h); return NULL; }
        memcpy(&h->peer, &from, fl);
        h->peerlen = fl;
        if (op == OACK) {
            u64 ts = 0;
            parse_oack(pkt, n, &h->blksize, &ts);
            if (h->blksize > BLK || h->blksize < 8) h->blksize = 512;
            if (size) *size = ts;
            if (probe) {
                t_send_err(c, &h->peer, h->peerlen, "kun størrelse");
                h->eof = 1;
                return h;
            }
            char ack[4] = {0, ACK, 0, 0};
            sendto(t->s, ack, 4, 0, (struct sockaddr *)&h->peer, h->peerlen);
            h->block = 0;
            return h;
        }
        if (op == DATA) {                                       /* server uden udvidelser */
            h->block = 1;
            h->len = n - 4;
            memcpy(h->buf, pkt + 4, h->len);
            h->pos = 0;
            h->eof = h->len < 512;
            char ack[4] = {0, ACK, 0, 1};
            sendto(t->s, ack, 4, 0, (struct sockaddr *)&h->peer, h->peerlen);
            if (size) *size = 0;
            if (probe) {                                        /* ingen tsize: læs til ende for størrelsen */
                u64 tot = 0;
                char tmp[BLK];
                int r;
                while ((r = tf_read_any(c, h, tmp, sizeof tmp)) > 0) tot += (u64)r;
                if (r < 0) { free(h); return NULL; }
                if (size) *size = tot;
            }
            return h;
        }
    }
    free(h);
    conn_err(c, "TFTP-serveren svarer ikke (UDP port %d)", c->site.port ? c->site.port : 69);
    return NULL;
}

static int tf_read_any(Conn *c, void *hh, char *buf, int len);
static int tf_read(Conn *c, void *hh, char *buf, int len) { return tf_read_any(c, hh, buf, len); }
static void *tf_open_read(Conn *c, const char *path, u64 off, u64 *size) { return open_read2(c, path, off, size, 0); }

static int tf_read_any(Conn *c, void *hh, char *buf, int len)
{
    Tftp *t = c->priv;
    TH *h = hh;
    if (h->pos < h->len) {
        int n = h->len - h->pos;
        if (n > len) n = len;
        memcpy(buf, h->buf + h->pos, n);
        h->pos += n;
        return n;
    }
    if (h->eof) return 0;
    char pkt[BLK + 8];
    unsigned short want = (unsigned short)(h->block + 1);
    for (int tries = 0; tries < 6 && !CANCELLED(); tries++) {
        struct sockaddr_storage from;
        int fl, n = t_recv(c, pkt, sizeof pkt, &from, &fl, 3000);
        if (n < 4) {                                            /* tidsudløb: send sidste ACK igen */
            char ack[4] = {0, ACK, (char)(h->block >> 8), (char)(h->block & 255)};
            sendto(t->s, ack, 4, 0, (struct sockaddr *)&h->peer, h->peerlen);
            continue;
        }
        if (!same_peer(&from, &h->peer)) continue;              /* fremmed/gammel afsender */
        if (pkt[1] == ERR) return t_error_msg(c, pkt, n);
        unsigned short blk = (unsigned short)((unsigned char)pkt[2] << 8 | (unsigned char)pkt[3]);
        if (pkt[1] == DATA && blk == h->block) {                /* vores ACK gik tabt: kvittér igen */
            char ack[4] = {0, ACK, pkt[2], pkt[3]};
            sendto(t->s, ack, 4, 0, (struct sockaddr *)&h->peer, h->peerlen);
            tries--;
            continue;
        }
        if (pkt[1] != DATA || blk != want) continue;
        h->block = blk;
        char ack[4] = {0, ACK, pkt[2], pkt[3]};
        sendto(t->s, ack, 4, 0, (struct sockaddr *)&h->peer, h->peerlen);
        h->len = n - 4;
        memcpy(h->buf, pkt + 4, h->len);
        h->pos = 0;
        if (h->len < h->blksize) h->eof = 1;
        return tf_read_any(c, hh, buf, len);
    }
    return conn_err(c, "TFTP-overførslen gik i stå");
}

static int tf_close_read(Conn *c, void *hh, int complete)
{
    TH *h = hh;
    if (!complete && !h->eof) t_send_err(c, &h->peer, h->peerlen, "afbrudt");
    free(h);
    return 0;
}

static int send_block(Conn *c, TH *h)
{
    Tftp *t = c->priv;
    char pkt[BLK + 8], ack[64];
    h->block++;
    pkt[0] = 0;
    pkt[1] = DATA;
    pkt[2] = (char)(h->block >> 8);
    pkt[3] = (char)(h->block & 255);
    memcpy(pkt + 4, h->buf, h->len);
    for (int tries = 0; tries < 6 && !CANCELLED(); tries++) {
        sendto(t->s, pkt, h->len + 4, 0, (struct sockaddr *)&h->peer, h->peerlen);
        for (;;) {
            struct sockaddr_storage from;
            int fl, n = t_recv(c, ack, sizeof ack, &from, &fl, 3000);
            if (n < 4) break;
            if (!same_peer(&from, &h->peer)) continue;
            if (ack[1] == ERR) return t_error_msg(c, ack, n);
            unsigned short b = (unsigned short)((unsigned char)ack[2] << 8 | (unsigned char)ack[3]);
            if (ack[1] == ACK && b == h->block) { h->len = 0; return 0; }
        }
    }
    return conn_err(c, "TFTP-serveren kvitterede ikke for blok %u", h->block);
}

static void *tf_open_write(Conn *c, const char *path, u64 size, u64 off)
{
    Tftp *t = c->priv;
    if (off) { conn_err(c, "TFTP kan ikke genoptage overførsler"); return NULL; }
    while (*path == '/') path++;
    char req[600], pkt[600];
    int rl = build_req(req, WRQ, path, size);
    TH *h = calloc(1, sizeof *h);
    h->write = 1;
    h->blksize = 512;
    t_drain(c);
    for (int attempt = 0; attempt < 4; attempt++) {
        sendto(t->s, req, rl, 0, (struct sockaddr *)&t->srv, t->srvlen);
        struct sockaddr_storage from;
        int fl, n = t_recv(c, pkt, sizeof pkt, &from, &fl, 3000);
        if (n < 4) { if (CANCELLED()) break; continue; }
        if (pkt[1] == ERR) { t_error_msg(c, pkt, n); free(h); return NULL; }
        memcpy(&h->peer, &from, fl);
        h->peerlen = fl;
        if (pkt[1] == OACK) parse_oack(pkt, n, &h->blksize, NULL);
        else if (pkt[1] != ACK) continue;
        if (h->blksize > BLK || h->blksize < 8) h->blksize = 512;
        remember(t, path);
        return h;
    }
    free(h);
    conn_err(c, "TFTP-serveren svarer ikke (UDP port %d)", c->site.port ? c->site.port : 69);
    return NULL;
}

static int tf_write(Conn *c, void *hh, const char *buf, int len)
{
    TH *h = hh;
    while (len > 0) {
        int n = h->blksize - h->len;
        if (n > len) n = len;
        memcpy(h->buf + h->len, buf, n);
        h->len += n;
        buf += n;
        len -= n;
        if (h->len == h->blksize && send_block(c, h)) return -1;
    }
    return 0;
}

static int tf_close_write(Conn *c, void *hh, int complete)
{
    TH *h = hh;
    int r = 0;
    if (complete) r = send_block(c, h);           /* sidste (evt. tomme) blok afslutter */
    else t_send_err(c, &h->peer, h->peerlen, "afbrudt");
    free(h);
    return r;
}

/* "Liste": tjek de kendte filnavne med en tsize-forespørgsel */
static int tf_list(Conn *c, const char *path, RList *out)
{
    Tftp *t = c->priv;
    (void)path;
    for (int i = 0; i < t->nknown && !CANCELLED(); i++) {
        u64 sz = 0;
        void *h = open_read2(c, t->known[i], 0, &sz, 1);
        if (!h) { applog("TFTP: %s findes ikke (eller kan ikke læses)", t->known[i]); continue; }
        free(h);
        RFile f;
        memset(&f, 0, sizeof f);
        f.name = xstrdup(t->known[i]);
        f.size = sz;
        rlist_add(out, &f);
    }
    c->err[0] = 0;
    return 0;
}

static int tf_no(Conn *c, const char *p) { (void)p; return conn_err(c, "TFTP kan kun hente og sende filer"); }
static int tf_no2(Conn *c, const char *a, const char *b) { (void)a; (void)b; return tf_no(c, NULL); }

const FsOps g_tftpOps = {
    "TFTP", '/', tf_connect, tf_disconnect, tf_list, tf_home,
    tf_open_read, tf_read, tf_close_read, tf_open_write, tf_write, tf_close_write,
    tf_no, tf_no, tf_no, tf_no2, NULL, NULL, NULL, NULL
};
