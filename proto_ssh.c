/*
 * OneSFTP - proto_ssh.c : SFTP og SCP via libssh2 (OpenSSL 3.5 – med kvantesikker nøgleudveksling)
 * (c) 2026 Knud Kjølhede Petersen
 */
#define LOG_CAT LC_CONN
#include "onesftp.h"
#include <libssh2.h>
#include <libssh2_sftp.h>

typedef struct Ssh {
    SOCKET sock;
    LIBSSH2_SESSION *s;
    LIBSSH2_SFTP *sftp;
    char pass[512];
    int pwused;
} Ssh;

/* "Kun stærk kryptografi": ingen SHA1, ingen CBC, ingen DSA.
   Først de kvantesikre hybrider (ML-KEM + klassisk): "gem nu, knæk senere" virker ikke mod dem. */
static const char *KEX_STRONG =
    "mlkem768x25519-sha256,mlkem768nistp256-sha256,mlkem1024nistp384-sha384,"
    "curve25519-sha256,curve25519-sha256@libssh.org,ecdh-sha2-nistp256,ecdh-sha2-nistp384,ecdh-sha2-nistp521,"
    "diffie-hellman-group-exchange-sha256,diffie-hellman-group16-sha512,diffie-hellman-group18-sha512,"
    "diffie-hellman-group14-sha256";
static const char *CIPHER_STRONG =
    "chacha20-poly1305@openssh.com,aes256-gcm@openssh.com,aes128-gcm@openssh.com,aes256-ctr,aes192-ctr,aes128-ctr";
static const char *MAC_STRONG =
    "hmac-sha2-256-etm@openssh.com,hmac-sha2-512-etm@openssh.com,hmac-sha2-256,hmac-sha2-512";
static const char *HOSTKEY_STRONG =
    "ssh-ed25519,ecdsa-sha2-nistp256,ecdsa-sha2-nistp384,ecdsa-sha2-nistp521,rsa-sha2-512,rsa-sha2-256";
static const char *HOSTKEY_ALL =
    "ssh-ed25519,ecdsa-sha2-nistp256,ecdsa-sha2-nistp384,ecdsa-sha2-nistp521,rsa-sha2-512,rsa-sha2-256,ssh-rsa,ssh-dss";

static int has_ci(const char *h, const char *n)
{
    size_t nl = strlen(n);
    for (; *h; h++) if (!_strnicmp(h, n, nl)) return 1;
    return 0;
}

/* Byg værtsnøgle-præference: kendte typer for denne server først (undgår falske alarmer) */
static void hostkey_pref(const char *hp, char *out, int n)
{
    char known[256] = "", tmp[1024] = "";
    kh_types(hp, known, sizeof known);
    for (char *tk_t1 = NULL, *t = strtok_r(known, " ", &tk_t1); t; t = strtok_r(NULL, " ", &tk_t1)) {
        const char *alg = !strcmp(t, "ssh-rsa") ? (g_set.strongCrypto ? "rsa-sha2-512,rsa-sha2-256" : "rsa-sha2-512,rsa-sha2-256,ssh-rsa") : t;
        if (g_set.strongCrypto && !strcmp(t, "ssh-dss")) continue;
        if (strlen(tmp) + strlen(alg) + 2 < sizeof tmp) { if (tmp[0]) strcat(tmp, ","); strcat(tmp, alg); }
    }
    const char *rest = g_set.strongCrypto ? HOSTKEY_STRONG : HOSTKEY_ALL;
    snprintf(out, n, "%s%s%s", tmp, tmp[0] ? "," : "", rest);
}

typedef struct ScpH {
    LIBSSH2_CHANNEL *ch;
    u64 size, done;
} ScpH;

static int g_ssh_inited = 0;

static const char *sftp_errstr(unsigned long e)
{
    switch (e) {
    case LIBSSH2_FX_NO_SUCH_FILE:         return "filen eller mappen findes ikke";
    case LIBSSH2_FX_PERMISSION_DENIED:    return "adgang nægtet";
    case LIBSSH2_FX_FAILURE:              return "handlingen fejlede (findes målet allerede, eller er mappen ikke tom?)";
    case LIBSSH2_FX_OP_UNSUPPORTED:       return "ikke understøttet af serveren";
    case LIBSSH2_FX_FILE_ALREADY_EXISTS:  return "findes allerede";
    case LIBSSH2_FX_NO_SPACE_ON_FILESYSTEM:
    case LIBSSH2_FX_QUOTA_EXCEEDED:       return "der er ikke mere plads på serveren";
    case LIBSSH2_FX_DIR_NOT_EMPTY:        return "mappen er ikke tom";
    case LIBSSH2_FX_NOT_A_DIRECTORY:      return "ikke en mappe";
    case LIBSSH2_FX_INVALID_FILENAME:     return "ugyldigt filnavn";
    case LIBSSH2_FX_WRITE_PROTECT:        return "skrivebeskyttet";
    case LIBSSH2_FX_CONNECTION_LOST:      return "forbindelsen blev afbrudt";
    default: {
        static char b[48];
        snprintf(b, sizeof b, "SFTP-fejl %lu", e);
        return b;
    }
    }
}

static int ssh_err(Conn *c, const char *what, const char *path)
{
    Ssh *p = c->priv;
    char *msg = NULL;
    int len = 0, e = 0;
    if (p && p->s) {
        e = libssh2_session_last_error(p->s, &msg, &len, 0);
    }
    if (e == LIBSSH2_ERROR_SOCKET_SEND || e == LIBSSH2_ERROR_SOCKET_RECV || e == LIBSSH2_ERROR_SOCKET_DISCONNECT ||
        e == LIBSSH2_ERROR_TIMEOUT || e == LIBSSH2_ERROR_SOCKET_TIMEOUT || e == LIBSSH2_ERROR_BAD_SOCKET)
        c->lost = 1;
    if (e == LIBSSH2_ERROR_SFTP_PROTOCOL && p->sftp)
        return conn_err(c, "%s%s%s%s: %s", what, path ? " '" : "", path ? path : "", path ? "'" : "",
                        sftp_errstr(libssh2_sftp_last_error(p->sftp)));
    return conn_err(c, "%s%s%s%s: %s", what, path ? " '" : "", path ? path : "", path ? "'" : "",
                    msg && msg[0] ? msg : "ukendt fejl");
}

static void kbd_cb(const char *name, int name_len, const char *instr, int instr_len, int nprompts,
                   const LIBSSH2_USERAUTH_KBDINT_PROMPT *prompts, LIBSSH2_USERAUTH_KBDINT_RESPONSE *resp,
                   void **abstract)
{
    Conn *c = *abstract;
    Ssh *p = c->priv;
    char head[1024] = "";
    if (name_len > 0) snprintf(head, sizeof head, "%.*s\n", name_len > 300 ? 300 : name_len, name);
    if (instr_len > 0) snprintf(head + strlen(head), sizeof head - strlen(head), "%.*s\n", instr_len > 500 ? 500 : instr_len, instr);
    for (int i = 0; i < nprompts; i++) {
        char pr[512];
        int pl = prompts[i].length < 511 ? (int)prompts[i].length : 511;
        memcpy(pr, prompts[i].text, pl);
        pr[pl] = 0;
        int ispw = !prompts[i].echo && (has_ci(pr, "pass") || has_ci(pr, "adgangskode") || has_ci(pr, "kodeord"));
        if (ispw && !p->pwused && p->pass[0]) {
            resp[i].text = xstrdup(p->pass);
            resp[i].length = (unsigned int)strlen(p->pass);
            p->pwused = 1;
            continue;
        }
        /* fx engangskode / to-faktor: spørg brugeren */
        char txt[1700];
        snprintf(txt, sizeof txt, "%s%s", head, pr);
        applog("Serveren spørger: %s", pr);
        wchar_t *w = u2w(txt), ans[256] = L"";
        int ok = ui_prompt(L"Login – serveren spørger", w, ans, 256, !prompts[i].echo);
        free(w);
        char a8[512] = "";
        if (ok) w2ub(ans, a8, sizeof a8);
        SecureZeroMemory(ans, sizeof ans);
        resp[i].text = xstrdup(a8);
        resp[i].length = (unsigned int)strlen(a8);
        SecureZeroMemory(a8, sizeof a8);
    }
}

static void sq(char *out, int n, const char *s)
{
    int o = 0;
    out[o++] = '\'';
    for (; *s && o < n - 6; s++) {
        if (*s == '\'') { memcpy(out + o, "'\\''", 4); o += 4; }
        else out[o++] = *s;
    }
    out[o++] = '\'';
    out[o] = 0;
}

static void s_disconnect(Conn *c)
{
    Ssh *p = c->priv;
    if (!p) return;
    if (p->sftp) libssh2_sftp_shutdown(p->sftp);
    if (p->s) {
        if (!c->lost) libssh2_session_disconnect(p->s, "Farvel fra OneSFTP");
        libssh2_session_free(p->s);
    }
    if (p->sock != INVALID_SOCKET) closesocket(p->sock);
    SecureZeroMemory(p->pass, sizeof p->pass);
    free(p);
    c->priv = NULL;
    c->connected = 0;
}

static int s_connect(Conn *c)
{
    if (!g_ssh_inited) { libssh2_init(0); g_ssh_inited = 1; }
    Ssh *p = calloc(1, sizeof *p);
    p->sock = INVALID_SOCKET;
    c->priv = p;
    c->lost = 0;
    char host[256], user[256], key[MAX_PATH * 3];
    w2ub(c->site.host, host, sizeof host);
    w2ub(c->site.user, user, sizeof user);
    pass_plain(&c->site, p->pass, sizeof p->pass);
    int port = c->site.port ? c->site.port : 22;
    applog("Forbinder til %s:%d (%s) ...", host, port, c->site.proto == P_SCP ? "SCP" : "SFTP");

    p->sock = net_connect(host, port, CONN_TIMEOUT_MS, c->err, sizeof c->err);
    if (p->sock == INVALID_SOCKET) { applog("FEJL: %s", c->err); goto fail; }
    p->s = libssh2_session_init_ex(NULL, NULL, NULL, c);
    libssh2_session_set_blocking(p->s, 1);
    libssh2_session_set_timeout(p->s, 60000);
    libssh2_session_flag(p->s, LIBSSH2_FLAG_COMPRESS, 0);
    char hp0[300], hkpref[1400];
    snprintf(hp0, sizeof hp0, "%s:%d", host, port);
    hostkey_pref(hp0, hkpref, sizeof hkpref);
    libssh2_session_method_pref(p->s, LIBSSH2_METHOD_HOSTKEY, hkpref);
    if (g_set.strongCrypto) {
        libssh2_session_method_pref(p->s, LIBSSH2_METHOD_KEX, KEX_STRONG);
        libssh2_session_method_pref(p->s, LIBSSH2_METHOD_CRYPT_CS, CIPHER_STRONG);
        libssh2_session_method_pref(p->s, LIBSSH2_METHOD_CRYPT_SC, CIPHER_STRONG);
        libssh2_session_method_pref(p->s, LIBSSH2_METHOD_MAC_CS, MAC_STRONG);
        libssh2_session_method_pref(p->s, LIBSSH2_METHOD_MAC_SC, MAC_STRONG);
    }
    if (libssh2_session_handshake(p->s, p->sock)) {
        int e = libssh2_session_last_errno(p->s);
        if (g_set.strongCrypto && (e == LIBSSH2_ERROR_KEX_FAILURE || e == LIBSSH2_ERROR_METHOD_NOT_SUPPORTED ||
                                   e == LIBSSH2_ERROR_HOSTKEY_INIT)) {
            conn_err(c, "Serveren tilbyder kun forældet kryptering. Hvis du stoler på serveren, kan du slå "
                        "'Kun stærk kryptografi' fra under Indstillinger → Sikkerhed.");
            goto fail;
        }
        ssh_err(c, "SSH-forhandling fejlede", NULL);
        goto fail;
    }

    /* ---- værtsnøgle ---- */
    size_t klen;
    int ktype;
    libssh2_session_hostkey(p->s, &klen, &ktype);
    const char *hash = libssh2_hostkey_hash(p->s, LIBSSH2_HOSTKEY_HASH_SHA256);
    const char *tname;
    switch (ktype) {
    case LIBSSH2_HOSTKEY_TYPE_RSA:       tname = "ssh-rsa"; break;
    case LIBSSH2_HOSTKEY_TYPE_DSS:       tname = "ssh-dss"; break;
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_256: tname = "ecdsa-sha2-nistp256"; break;
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_384: tname = "ecdsa-sha2-nistp384"; break;
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_521: tname = "ecdsa-sha2-nistp521"; break;
    case LIBSSH2_HOSTKEY_TYPE_ED25519:   tname = "ssh-ed25519"; break;
    default:                             tname = "ukendt";
    }
    char fp[80], b64[64], hp[300];
    b64enc((const unsigned char *)hash, 32, b64, 1);
    snprintf(fp, sizeof fp, "SHA256:%s", b64);
    snprintf(hp, sizeof hp, "%s:%d", host, port);
    int kh = kh_check(hp, tname, fp);
    applog("Værtsnøgle: %s %s", tname, fp);
    if (kh != 0) {
        if (g_set.strictHost && kh == 1) {
            conn_err(c, "Ukendt server (%s, %s). Streng værtskontrol er slået til – slå den midlertidigt fra under "
                        "Indstillinger → Sikkerhed for at godkende serveren første gang.", hp, fp);
            goto fail;
        }
        char txt[1200];
        if (kh == 2)
            snprintf(txt, sizeof txt,
                     "ADVARSEL: Serverens værtsnøgle er ÆNDRET siden sidst!\n\nDet kan betyde, at serveren er "
                     "geninstalleret – eller at nogen forsøger at lytte med (man-in-the-middle).\n\n"
                     "Server: %s\nNøgletype: %s\nNyt fingeraftryk: %s\n\nFortsæt kun hvis du ved, hvorfor nøglen er ændret.",
                     hp, tname, fp);
        else if (kh == 3)
            snprintf(txt, sizeof txt,
                     "Serveren viser en ANDEN TYPE værtsnøgle end den, du har godkendt før.\n\n"
                     "Det sker ved serveropgraderinger, men kan også være et angreb.\n\n"
                     "Server: %s\nNy nøgletype: %s\nFingeraftryk: %s\n\nSpørg evt. din udbyder, før du fortsætter.",
                     hp, tname, fp);
        else
            snprintf(txt, sizeof txt,
                     "Du har ikke forbundet til denne server før.\n\nServer: %s\nNøgletype: %s\nFingeraftryk: %s\n\n"
                     "Stoler du på serveren? (Sammenlign gerne fingeraftrykket med det, din udbyder oplyser.)",
                     hp, tname, fp);
        wchar_t *w = u2w(txt);
        int r = ui_ask(ASK_HOSTKEY, w);
        free(w);
        if (r == R_CANCEL) { conn_err(c, "Værtsnøglen blev afvist"); goto fail; }
        if (r == R_SAVE) kh_add(hp, tname, fp);
    }

    /* ---- login ---- */
    char *methods = libssh2_userauth_list(p->s, user, (unsigned)strlen(user));
    int authed = libssh2_userauth_authenticated(p->s);
    applog("Login-metoder: %s", methods ? methods : "(ingen)");
    if (!authed && c->site.useagent && methods && strstr(methods, "publickey")) {
        LIBSSH2_AGENT *ag = libssh2_agent_init(p->s);
        if (ag && !libssh2_agent_connect(ag) && !libssh2_agent_list_identities(ag)) {
            struct libssh2_agent_publickey *id = NULL, *prev = NULL;
            while (!authed && libssh2_agent_get_identity(ag, &id, prev) == 0) {
                applog("Prøver agent-nøgle: %s", id->comment ? id->comment : "");
                if (!libssh2_agent_userauth(ag, user, id)) authed = 1;
                prev = id;
            }
            libssh2_agent_disconnect(ag);
        } else applog("SSH-agent (Pageant/OpenSSH) blev ikke fundet");
        if (ag) libssh2_agent_free(ag);
    }
    if (!authed && c->site.keyfile[0] && methods && strstr(methods, "publickey")) {
        /* læs og omdan nøglen selv (Unicode-sti, OpenSSH-/PKCS#8-/SEC1-format) – se keyconv.c */
        char *kpriv = NULL, *kpub = NULL, kerr[600];
        size_t kpl = 0, kul = 0;
        w2ub(c->site.keyfile, key, sizeof key);
        applog("Prøver nøglefil: %s", key);
        if (key_prepare(c->site.keyfile, p->pass, &kpriv, &kpl, &kpub, &kul, kerr, sizeof kerr))
            conn_err(c, "Nøglefilen kan ikke bruges: %s", kerr);
        else {
            if (!libssh2_userauth_publickey_frommemory(p->s, user, strlen(user), kpub, kul, kpriv, kpl, p->pass)) {
                authed = 1;
                applog("Logget ind med nøglefil");
            }
            else ssh_err(c, "Serveren afviste nøglen (er den offentlige del lagt i authorized_keys?)", NULL);
            SecureZeroMemory(kpriv, kpl);
            free(kpriv);
            free(kpub);
        }
    }
    if (!authed && methods && strstr(methods, "password")) {
        if (!libssh2_userauth_password_ex(p->s, user, (unsigned)strlen(user), p->pass, (unsigned)strlen(p->pass), NULL))
            authed = 1;
    }
    if (!authed && methods && strstr(methods, "keyboard-interactive")) {
        if (!libssh2_userauth_keyboard_interactive_ex(p->s, user, (unsigned)strlen(user), kbd_cb)) authed = 1;
    }
    if (!authed) {
        char *msg = NULL;
        int l;
        libssh2_session_last_error(p->s, &msg, &l, 0);
        if (c->lost) goto fail;
        conn_err(c, "Login afvist for '%s' – tjek brugernavn og adgangskode/nøgle. (%s)", user,
                 msg && msg[0] ? msg : "ingen metode lykkedes");
        goto fail;
    }
    SecureZeroMemory(p->pass, sizeof p->pass);
    if (c->site.proto == P_SFTP) {
        p->sftp = libssh2_sftp_init(p->s);
        if (!p->sftp) { ssh_err(c, "SFTP-undersystemet kunne ikke startes (prøv SCP)", NULL); goto fail; }
    }
    libssh2_keepalive_config(p->s, 1, 30);
    const char *cr = libssh2_session_methods(p->s, LIBSSH2_METHOD_CRYPT_CS);
    const char *kx = libssh2_session_methods(p->s, LIBSSH2_METHOD_KEX);
    snprintf(c->info, sizeof c->info, "%s – %s, %s", c->site.proto == P_SCP ? "SCP" : "SFTP-3", cr ? cr : "?",
             kx ? kx : "?");
    applog("Forbundet: %s", c->info);
    c->connected = 1;
    return 0;
fail:
    {
        char e[1024];
        scpy(e, c->err, sizeof e);
        c->lost = 1;
        s_disconnect(c);
        scpy(c->err, e, sizeof c->err);
    }
    return -1;
}

static int s_keepalive(Conn *c)
{
    Ssh *p = c->priv;
    int next;
    return libssh2_keepalive_send(p->s, &next) ? -1 : 0;
}

/* ---------- kommando (exec-kanal) ---------- */
static int ssh_run(Conn *c, const char *command, char **out, int *exitcode)
{
    Ssh *p = c->priv;
    applog("$ %s", command);
    LIBSSH2_CHANNEL *ch = libssh2_channel_open_session(p->s);
    if (!ch) return ssh_err(c, "Kunne ikke åbne kanal", NULL);
    libssh2_channel_handle_extended_data2(ch, LIBSSH2_CHANNEL_EXTENDED_DATA_MERGE);
    if (libssh2_channel_exec(ch, command)) {
        libssh2_channel_free(ch);
        return ssh_err(c, "Kommandoen kunne ikke køres", NULL);
    }
    size_t cap = 16384, len = 0;
    char *buf = malloc(cap);
    for (;;) {
        if (!buf || buf_reserve(&buf, &cap, len + 8192 + 1, 16u << 20)) {
            applog("ADVARSEL: kommandoens output er over 16 MB – afkortet");
            break;
        }
        ssize_t r = libssh2_channel_read(ch, buf + len, 8192);
        if (r < 0) { free(buf); libssh2_channel_free(ch); return ssh_err(c, "Læsefejl", NULL); }
        if (r == 0) break;
        len += (size_t)r;
        if (CANCELLED()) break;
    }
    if (!buf) { libssh2_channel_free(ch); return conn_err(c, "Ikke nok hukommelse"); }
    buf[len] = 0;
    libssh2_channel_close(ch);
    libssh2_channel_wait_closed(ch);
    if (exitcode) *exitcode = libssh2_channel_get_exit_status(ch);
    libssh2_channel_free(ch);
    *out = buf;
    return 0;
}

static int s_exec(Conn *c, const char *command, char **out)
{
    int ec = 0;
    if (ssh_run(c, command, out, &ec)) return -1;
    if (ec) {
        size_t l = strlen(*out);
        char *n = realloc(*out, l + 64);
        if (n) {
            *out = n;
            snprintf(*out + l, 64, "\n[afslutningskode %d]", ec);
        }
    }
    return 0;
}

static int scp_simple(Conn *c, const char *what, const char *fmt, const char *a, const char *b)
{
    char qa[2100], qb[2100], command[4400];
    sq(qa, sizeof qa, a);
    if (b) sq(qb, sizeof qb, b);
    snprintf(command, sizeof command, fmt, qa, b ? qb : "");
    char *out = NULL;
    int ec = 0;
    if (ssh_run(c, command, &out, &ec)) return -1;
    if (ec) {
        str_trim(out);
        conn_err(c, "%s: %s", what, out[0] ? out : "kommandoen fejlede");
        free(out);
        return -1;
    }
    free(out);
    return 0;
}

/* ---------- hjem ---------- */
static int s_home(Conn *c, char *out, int n)
{
    Ssh *p = c->priv;
    if (p->sftp) {
        char buf[1024];
        int r = libssh2_sftp_realpath(p->sftp, ".", buf, sizeof buf);
        if (r > 0) { buf[r] = 0; scpy(out, buf, n); return 0; }
        scpy(out, "/", n);
        return 0;
    }
    char *o = NULL;
    int ec = 0;
    if (ssh_run(c, "pwd", &o, &ec) || ec) { free(o); scpy(out, "/", n); return 0; }
    str_trim(o);
    scpy(out, o[0] == '/' ? o : "/", n);
    free(o);
    return 0;
}

/* ---------- SFTP ---------- */
static int sf_list(Conn *c, const char *path, RList *out)
{
    Ssh *p = c->priv;
    LIBSSH2_SFTP_HANDLE *d = libssh2_sftp_opendir(p->sftp, path);
    if (!d) return ssh_err(c, "Kan ikke åbne mappen", path);
    char name[1024], longe[1024];
    LIBSSH2_SFTP_ATTRIBUTES a;
    for (;;) {
        int r = libssh2_sftp_readdir_ex(d, name, sizeof name, longe, sizeof longe, &a);
        if (r < 0) { libssh2_sftp_closedir(d); return ssh_err(c, "Fejl ved læsning af mappe", path); }
        if (r == 0) break;
        name[r] = 0;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        RFile f;
        memset(&f, 0, sizeof f);
        f.name = xstrdup(name);
        f.hidden = name[0] == '.';
        if (a.flags & LIBSSH2_SFTP_ATTR_SIZE) f.size = a.filesize;
        if (a.flags & LIBSSH2_SFTP_ATTR_ACMODTIME) f.mtime = (i64)a.mtime;
        if (a.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) {
            f.perm = (unsigned)(a.permissions & 07777);
            f.hasperm = 1;
            f.isdir = LIBSSH2_SFTP_S_ISDIR(a.permissions);
            f.islink = LIBSSH2_SFTP_S_ISLNK(a.permissions);
        }
        /* ejer fra "ls -l"-linjen */
        if (longe[0]) {
            char t1[64], t2[64], own[64], grp[64];
            int k = sscanf(longe, "%63s %63s %63s %63s", t1, t2, own, grp);
            if (k >= 3) scpy(f.owner, own, sizeof f.owner);
            if (k >= 4) scpy(f.group, grp, sizeof f.group);
        }
        if (f.islink) {
            char full[2048];
            path_join(full, sizeof full, path, name, '/');
            LIBSSH2_SFTP_ATTRIBUTES t;
            if (!libssh2_sftp_stat(p->sftp, full, &t)) {
                if ((t.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) && LIBSSH2_SFTP_S_ISDIR(t.permissions)) f.isdir = 1;
                else if (t.flags & LIBSSH2_SFTP_ATTR_SIZE) f.size = t.filesize;
            }
        }
        rlist_add(out, &f);
    }
    libssh2_sftp_closedir(d);
    return 0;
}

static void *sf_open_read(Conn *c, const char *path, u64 off, u64 *size)
{
    Ssh *p = c->priv;
    LIBSSH2_SFTP_HANDLE *h = libssh2_sftp_open(p->sftp, path, LIBSSH2_FXF_READ, 0);
    if (!h) { ssh_err(c, "Kan ikke åbne", path); return NULL; }
    if (size) {
        LIBSSH2_SFTP_ATTRIBUTES a;
        *size = 0;
        if (!libssh2_sftp_fstat(h, &a) && (a.flags & LIBSSH2_SFTP_ATTR_SIZE)) *size = a.filesize;
    }
    if (off) libssh2_sftp_seek64(h, off);
    return h;
}

static int sf_read(Conn *c, void *h, char *buf, int len)
{
    ssize_t r = libssh2_sftp_read(h, buf, (size_t)len);
    if (r < 0) return ssh_err(c, "Læsefejl", NULL);
    return (int)r;
}

static int sf_close(Conn *c, void *h, int complete)
{
    (void)complete;
    if (libssh2_sftp_close(h)) return complete ? ssh_err(c, "Fejl ved lukning af fil", NULL) : -1;
    return 0;
}

static void *sf_open_write(Conn *c, const char *path, u64 size, u64 off)
{
    (void)size;
    Ssh *p = c->priv;
    unsigned long fl = LIBSSH2_FXF_WRITE | LIBSSH2_FXF_CREAT | (off ? 0 : LIBSSH2_FXF_TRUNC);
    LIBSSH2_SFTP_HANDLE *h = libssh2_sftp_open(p->sftp, path, fl, 0644);
    if (!h) { ssh_err(c, "Kan ikke skrive", path); return NULL; }
    if (off) libssh2_sftp_seek64(h, off);
    return h;
}

static int sf_write(Conn *c, void *h, const char *buf, int len)
{
    while (len > 0) {
        ssize_t r = libssh2_sftp_write(h, buf, (size_t)len);
        if (r < 0) return ssh_err(c, "Skrivefejl", NULL);
        buf += r;
        len -= (int)r;
    }
    return 0;
}

static int sf_mkdir(Conn *c, const char *path)
{
    Ssh *p = c->priv;
    if (libssh2_sftp_mkdir(p->sftp, path, 0755)) {
        LIBSSH2_SFTP_ATTRIBUTES a;
        if (!libssh2_sftp_stat(p->sftp, path, &a) && LIBSSH2_SFTP_S_ISDIR(a.permissions)) return 0;
        return ssh_err(c, "Kan ikke oprette mappe", path);
    }
    return 0;
}

static int sf_rmdir(Conn *c, const char *path)
{
    Ssh *p = c->priv;
    return libssh2_sftp_rmdir(p->sftp, path) ? ssh_err(c, "Kan ikke slette mappe", path) : 0;
}

static int sf_remove(Conn *c, const char *path)
{
    Ssh *p = c->priv;
    return libssh2_sftp_unlink(p->sftp, path) ? ssh_err(c, "Kan ikke slette", path) : 0;
}

static int sf_rename(Conn *c, const char *a, const char *b)
{
    Ssh *p = c->priv;
    if (!libssh2_sftp_rename_ex(p->sftp, a, (unsigned)strlen(a), b, (unsigned)strlen(b),
                                LIBSSH2_SFTP_RENAME_OVERWRITE | LIBSSH2_SFTP_RENAME_ATOMIC | LIBSSH2_SFTP_RENAME_NATIVE))
        return 0;
    /* SFTP v3 kan ikke overskrive: slet målet og prøv igen */
    LIBSSH2_SFTP_ATTRIBUTES at;
    if (!libssh2_sftp_lstat(p->sftp, b, &at) && !LIBSSH2_SFTP_S_ISDIR(at.permissions)) {
        libssh2_sftp_unlink(p->sftp, b);
        if (!libssh2_sftp_rename_ex(p->sftp, a, (unsigned)strlen(a), b, (unsigned)strlen(b), 0)) return 0;
    }
    return ssh_err(c, "Kan ikke omdøbe", a);
}

static int sf_chmod(Conn *c, const char *path, unsigned mode)
{
    Ssh *p = c->priv;
    LIBSSH2_SFTP_ATTRIBUTES a;
    memset(&a, 0, sizeof a);
    a.flags = LIBSSH2_SFTP_ATTR_PERMISSIONS;
    a.permissions = mode & 07777;
    return libssh2_sftp_setstat(p->sftp, path, &a) ? ssh_err(c, "Kan ikke ændre rettigheder", path) : 0;
}

static int sf_setmtime(Conn *c, const char *path, i64 t)
{
    Ssh *p = c->priv;
    LIBSSH2_SFTP_ATTRIBUTES a;
    memset(&a, 0, sizeof a);
    a.flags = LIBSSH2_SFTP_ATTR_ACMODTIME;
    a.atime = a.mtime = (unsigned long)t;
    libssh2_sftp_setstat(p->sftp, path, &a);
    return 0;
}

/* ---------- SCP ---------- */
static int sc_list(Conn *c, const char *path, RList *out)
{
    char q[2100], command[2300];
    sq(q, sizeof q, path);
    char *o = NULL;
    int ec = 0, epoch = 1;
    snprintf(command, sizeof command, "LC_ALL=C ls -la --time-style=+%%s -- %s", q);
    if (ssh_run(c, command, &o, &ec)) return -1;
    if (ec && (strstr(o, "time-style") || strstr(o, "unrecognized") || strstr(o, "illegal") || strstr(o, "invalid"))) {
        free(o);
        epoch = 0;
        snprintf(command, sizeof command, "LC_ALL=C ls -la %s", q);
        if (ssh_run(c, command, &o, &ec)) return -1;
    }
    if (ec) {
        str_trim(o);
        conn_err(c, "Kan ikke åbne mappen '%s': %s", path, o);
        free(o);
        return -1;
    }
    for (char *tk_line2 = NULL, *line = strtok_r(o, "\n", &tk_line2); line; line = strtok_r(NULL, "\n", &tk_line2)) {
        RFile f;
        if (parse_ls_line(line, &f, epoch)) rlist_add(out, &f);
    }
    free(o);
    return 0;
}

static void *sc_open_read(Conn *c, const char *path, u64 off, u64 *size)
{
    Ssh *p = c->priv;
    if (off) { conn_err(c, "SCP kan ikke genoptage overførsler"); return NULL; }
    libssh2_struct_stat st;
    LIBSSH2_CHANNEL *ch = libssh2_scp_recv2(p->s, path, &st);
    if (!ch) { ssh_err(c, "Kan ikke hente", path); return NULL; }
    ScpH *h = calloc(1, sizeof *h);
    h->ch = ch;
    h->size = (u64)st.st_size;
    if (size) *size = h->size;
    return h;
}

static int sc_read(Conn *c, void *hh, char *buf, int len)
{
    ScpH *h = hh;
    if (h->done >= h->size) return 0;
    if ((u64)len > h->size - h->done) len = (int)(h->size - h->done);
    ssize_t r = libssh2_channel_read(h->ch, buf, (size_t)len);
    if (r < 0) return ssh_err(c, "Læsefejl", NULL);
    h->done += (u64)r;
    return (int)r;
}

static int sc_close_read(Conn *c, void *hh, int complete)
{
    (void)c; (void)complete;
    ScpH *h = hh;
    libssh2_channel_free(h->ch);
    free(h);
    return 0;
}

static void *sc_open_write(Conn *c, const char *path, u64 size, u64 off)
{
    Ssh *p = c->priv;
    if (off) { conn_err(c, "SCP kan ikke genoptage overførsler"); return NULL; }
    LIBSSH2_CHANNEL *ch = libssh2_scp_send64(p->s, path, 0644, (libssh2_int64_t)size, 0, 0);
    if (!ch) { ssh_err(c, "Kan ikke skrive", path); return NULL; }
    ScpH *h = calloc(1, sizeof *h);
    h->ch = ch;
    h->size = size;
    return h;
}

static int sc_write(Conn *c, void *hh, const char *buf, int len)
{
    ScpH *h = hh;
    while (len > 0) {
        ssize_t r = libssh2_channel_write(h->ch, buf, (size_t)len);
        if (r < 0) return ssh_err(c, "Skrivefejl", NULL);
        buf += r;
        len -= (int)r;
        h->done += (u64)r;
    }
    return 0;
}

static int sc_close_write(Conn *c, void *hh, int complete)
{
    (void)c;
    ScpH *h = hh;
    if (complete) {
        libssh2_channel_send_eof(h->ch);
        libssh2_channel_wait_eof(h->ch);
        libssh2_channel_wait_closed(h->ch);
    }
    libssh2_channel_free(h->ch);
    free(h);
    return 0;
}

static int sc_mkdir(Conn *c, const char *p) { return scp_simple(c, "Kan ikke oprette mappe", "mkdir -p -- %s", p, NULL); }
static int sc_rmdir(Conn *c, const char *p) { return scp_simple(c, "Kan ikke slette mappe", "rmdir -- %s", p, NULL); }
static int sc_remove(Conn *c, const char *p) { return scp_simple(c, "Kan ikke slette", "rm -f -- %s", p, NULL); }
static int sc_rename(Conn *c, const char *a, const char *b) { return scp_simple(c, "Kan ikke omdøbe", "mv -f -- %s %s", a, b); }

static int sc_chmod(Conn *c, const char *p, unsigned mode)
{
    char m[32];
    snprintf(m, sizeof m, "chmod %o -- %%s", mode & 07777);
    return scp_simple(c, "Kan ikke ændre rettigheder", m, p, NULL);
}

static int sc_setmtime(Conn *c, const char *p, i64 t)
{
    char m[64];
    snprintf(m, sizeof m, "touch -m -d @%lld -- %%s", t);
    scp_simple(c, "touch", m, p, NULL);
    return 0;
}

const FsOps g_sftpOps = {
    "SFTP", '/', s_connect, s_disconnect, sf_list, s_home,
    sf_open_read, sf_read, sf_close, sf_open_write, sf_write, sf_close,
    sf_mkdir, sf_rmdir, sf_remove, sf_rename, sf_chmod, sf_setmtime, s_exec, s_keepalive
};

const FsOps g_scpOps = {
    "SCP", '/', s_connect, s_disconnect, sc_list, s_home,
    sc_open_read, sc_read, sc_close_read, sc_open_write, sc_write, sc_close_write,
    sc_mkdir, sc_rmdir, sc_remove, sc_rename, sc_chmod, sc_setmtime, s_exec, s_keepalive
};
