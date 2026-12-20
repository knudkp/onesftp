/*
 * OneSFTP - SFTP/SCP/FTP/FTPS/WebDAV-klient til Windows 11
 * (c) 2026 Knud Kjølhede Petersen
 *
 * onesftp.h - fælles typer og funktioner
 */
#ifndef ONESFTP_H
#define ONESFTP_H

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#undef WINVER
#define WINVER 0x0A00
#define WIN32_LEAN_AND_MEAN

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <security.h>
#include <wincrypt.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <time.h>
#include <stdarg.h>
#include "resource.h"

#define APP_NAME   L"OneSFTP"
#define APP_VER    L"1.9.1"
#define APP_VER_A  "1.9.1"
#define SSH2_COMMIT "5a3462b"            /* libssh2-commit (master 2026-12-03) – skal passe med byg.sh */

typedef unsigned long long u64;
typedef long long i64;

/* ---------- Protokoller ---------- */
enum { P_SFTP, P_SCP, P_FTP, P_FTPES, P_FTPS, P_DAV, P_DAVS, P_S3, P_AZURE, P_SMB, P_HTTP, P_HTTPS, P_TFTP, P_COUNT };
#define PROTO_IS_FTP(p) ((p) == P_FTP || (p) == P_FTPES || (p) == P_FTPS)
#define PROTO_IS_SSH(p) ((p) == P_SFTP || (p) == P_SCP)
extern const wchar_t *g_protoNames[P_COUNT];
extern const wchar_t *g_protoSchemes[P_COUNT];
extern const int g_protoPorts[P_COUNT];

/* ---------- Gemt forbindelse ---------- */
typedef struct Site {
    wchar_t name[128];
    int proto, port;
    wchar_t host[256];
    wchar_t user[128];
    wchar_t pass[256];
    int savepass, useagent;
    wchar_t keyfile[MAX_PATH];
    wchar_t rdir[512];
    wchar_t ldir[MAX_PATH];
    wchar_t notes[512];
    wchar_t region[64];  /* S3: region (tom = gæt ud fra værtsnavnet) */
    int passprot;        /* 1 = pass er krypteret i hukommelsen (CryptProtectMemory) */
    int passlocked;      /* 1 = koden er gemt bag master-adgangskoden, som ikke er låst op */
} Site;

/* ---------- Filer ---------- */
typedef struct RFile {
    char *name;          /* UTF-8 */
    u64 size;
    i64 mtime;           /* unix-tid (UTC), 0 = ukendt */
    unsigned perm;       /* unix-rettigheder */
    unsigned char isdir, islink, hidden, hasperm;
    char owner[32];
    char group[32];
    unsigned attr;       /* lokale Windows-attributter (FILE_ATTRIBUTE_*) */
    unsigned char sizecalc;   /* mappe: size er beregnet (Mellemrum / Beregn mappestørrelser) */
} RFile;

typedef struct RList { RFile *v; int n, cap; } RList;
typedef struct Ini Ini;

/* ---------- Filsystem-driver ---------- */
typedef struct Conn Conn;

typedef struct FsOps {
    const char *name;
    char sep;
    int  (*connect)(Conn *);
    void (*disconnect)(Conn *);
    int  (*list)(Conn *, const char *path, RList *out);
    int  (*home)(Conn *, char *out, int n);
    void*(*open_read)(Conn *, const char *path, u64 offset, u64 *size);
    int  (*read)(Conn *, void *h, char *buf, int len);       /* >0 bytes, 0 eof, -1 fejl */
    int  (*close_read)(Conn *, void *h, int complete);
    void*(*open_write)(Conn *, const char *path, u64 size, u64 offset);
    int  (*write)(Conn *, void *h, const char *buf, int len); /* 0 ok, -1 fejl */
    int  (*close_write)(Conn *, void *h, int complete);       /* 0 ok */
    int  (*mkdir)(Conn *, const char *path);
    int  (*rmdir)(Conn *, const char *path);
    int  (*remove)(Conn *, const char *path);
    int  (*rename)(Conn *, const char *from, const char *to);
    int  (*chmod)(Conn *, const char *path, unsigned mode);  /* kan være NULL */
    int  (*setmtime)(Conn *, const char *path, i64 t);       /* kan være NULL */
    int  (*exec)(Conn *, const char *cmd, char **out);       /* kan være NULL */
    int  (*keepalive)(Conn *);                               /* kan være NULL */
} FsOps;

struct Conn {
    Site site;
    const FsOps *ops;
    void *priv;
    int connected, lost, islocal;
    int isarchive;        /* panel inde i et arkiv (zip, 7z, rar, tar …) – se arkiv.c */
    int arcnet;           /* arkivet kommer fra nettet/en server (MOTW og programfil-regler gælder) */
    int tprec;            /* tidspræcision i listningen (sek.), fx 60 for FTP LIST */
    char err[1024];
    char info[256];
    char home[1024];
};

extern const FsOps g_localOps, g_sftpOps, g_scpOps, g_ftpOps, g_davOps, g_httpOps, g_s3Ops, g_azureOps, g_smbOps, g_tftpOps;
const FsOps *ops_for_proto(int proto);
void tftp_remember(Conn *c, const char *name);

/* ---------- Globalt ---------- */
extern volatile LONG g_cancel;
#define CANCELLED() (g_cancel != 0)
extern HWND g_hwndMain;
extern HINSTANCE g_hInst;
extern int g_testmode;
/* Miljøvariabler til selvtestene (ONESFTP_HOME, ONESFTP_NOPOLICY, ONESFTP_TESTPOLICY …).
   Læses KUN, når programmet er startet med en selvtest (/vaulttest, /cfgtest …), så en
   bruger ikke kan omgå organisationens politikker eller flytte datamappen med dem. */
extern int g_selftestEnv;
DWORD selftest_env(const wchar_t *name, wchar_t *buf, DWORD n);

typedef struct Settings {
    wchar_t editor[MAX_PATH];
    int confirmDelete, confirmOverwrite, showHidden, keepTime, recycle;
    int sortCol[2], sortDesc[2];
    wchar_t lastLocal[2][MAX_PATH];
    int winX, winY, winW, winH, maximized;
    int splitPm;                   /* skillelinjen: venstre panels andel i promille (500 = lige store) */
    int greenConnect;              /* Forbind-menupunkt og -knap i grønt */
    int redDisconnect;             /* Afbryd forbindelse-menupunkt og -knap i rødt */
    int colw[2][8];
    int colmask[2];                         /* synlige kolonner (bit pr. kolonne) */
    int colorder[2][9];                     /* kolonnernes rækkefølge (logiske id'er 0-7), -1 = slut */
    int rememberPos;
    int startMode[2];                       /* 0 sidst brugte mappe, 1 fast mappe */
    wchar_t startDir[2][MAX_PATH];
    int captureProtect, clipClear;
    int updateCheck;                  /* søg efter opdateringer automatisk (én gang i døgnet) */
    int lockOnWinLock;                /* lås/afbryd når Windows låses eller går i dvale */
    int winLockMode;                  /* 0 = skærmlås (overførsler fortsætter), 1 = afbryd alt */
    int screenLockMin;                /* skærmlås efter så mange min. uden aktivitet (0 = aldrig) */
    int lockAuth;                     /* skærmlås: 0 Windows Hello, 1 master-adgangskode, 2 låsekode */
    int neverSavePass;                /* gem aldrig adgangskoder */
    int connPanel;                    /* nye forbindelser: 0 = højre, 1 = venstre, 2 = aktivt panel */
    int connTimeout;                  /* sek. før et forbindelsesforsøg opgives (5-120) */
    int keepaliveSec;                 /* livstegn efter så mange sek. uden aktivitet (0 = fra) */
    int limitUpKB, limitDownKB;       /* hastighedsgrænse i KB/s (0 = ubegrænset) */
    int theme;                              /* 0 lyst, 1 mørkt, 2 høj kontrast, 3 egne farver */
    int themeBase;                          /* egne farver bygger på: 0 lyst, 1 mørkt */
    unsigned userCol[16];                   /* egne farver (0xFF000000 = grundtemaets) */
    wchar_t language[8];                    /* "da", "de", "en" – tom = følg Windows */
    /* sikkerhed */
    int strongCrypto, allowTls13, strictHost, warnPlain, pasvControlIp, motw, xferLog, idleMin;
    int logToDisk;                 /* programmets log i onesftp.log */
    int msDllsOnly;                /* indlæs kun DLL'er signeret af Microsoft (gælder fra næste start) */
    int extraHardening;            /* ACG, streng håndtagskontrol, EAF/IAF, sidekanal m.m. (gælder fra næste start) */
    int upPermMode;                         /* 0 server, 1 faste, 2 bevar fra kilde */
    unsigned upFilePerm, upDirPerm;
    /* 1.7.3 */
    int tls13Only;                 /* kun TLS 1.3 (FTPS, WebDAV, S3, Azure) */
    int strictRevocation;          /* afvis certifikater, hvis tilbagekaldelsesstatus ikke kan tjekkes */
    int blockPlain;                /* bloker ukrypterede forbindelser (FTP uden TLS, http, TFTP) */
    int exeDownload;               /* hentede programfiler: 0 tillad, 1 advar, 2 bloker */
    int clearHistory;              /* ryd seneste mapper ved lukning */
    int eventLog;                  /* revisionslog til Windows' hændelseslog */
    int autoBackup;                /* backup af data ved ændring */
    int dateFormat;                /* 0 dd-mm-åååå, 1 åååå-mm-dd (ISO), 2 som Windows */
    int sizeUnit;                  /* filstørrelser: 0 automatisk (B/KB/MB/GB), 1 bytes, 2 KB, 3 MB, 4 GB */
    int sizeDec;                   /* decimaler ved KB/MB/GB: 0-2 */
    wchar_t defaultsFile[MAX_PATH];/* fælles standarder (fx \\server\it\onesftp.ini) */
    /* 1.9.0: udseende, lyd og ekstra funktioner (alle ekstra funktioner er slået fra fra start) */
    int accentMode;                /* 0 temaets egne farver, 1 Windows' accentfarve, 2 egen farve */
    unsigned accentCol;            /* egen accentfarve (RGB) */
    int typeColors;                /* farve efter filtype */
    unsigned typeCol[6];           /* gruppernes farver (0xFF000000 = standard) */
    wchar_t typeExt[6][200];       /* gruppernes endelser ("" = standard) */
    int snd[5];                    /* lyde: færdig, fejl, forbundet, afbrudt, menuklik */
    int notify;                    /* Windows-besked, når en lang overførsel er færdig */
    int tabs;                      /* faneblade i panelerne */
    int favorites;                 /* favoritmapper (Ctrl+D) */
    int quickView;                 /* hurtigvisning (Ctrl+Q) */
    wchar_t fav[20][700];          /* favoritter: "sted\tsti" (sted = "" lokal, ellers forbindelsens navn) */
    int listZoom;                  /* skriftstørrelse i panelerne i procent (70-200, Ctrl+hjul) */
    int sndVol;                    /* lydstyrke for de indbyggede lyde (10-100 %) */
    wchar_t tabSave[2][16][700];   /* faneblade ved lukning: "L\tsti" eller "R\tforbindelse\tsti" */
    int tabCur[2];
    /* 1.9.0: ikonlinjen (slået fra fra start) */
#define TB_MAX  40
#define TB_LINE 1024
    int toolbar;                   /* vis ikonlinjen */
    int tbSize;                    /* 0 lille, 1 mellem, 2 stor */
    int tbText;                    /* tekst under ikonerne */
    int tbColor;                   /* 0 sort/hvid (følger temaet), 1 farvede ikoner */
    int tbLocked;                  /* knapperne kan ikke ændres */
    int tbBlockPrograms;           /* programfiler startes aldrig fra ikonlinjen */
    int tbInit;                    /* standardknapperne er lagt på (første gang linjen slås til) */
    wchar_t tbItem[TB_MAX][TB_LINE];   /* "K\tnavn\ta\tb\tc" – se ikonlinje.c; aldrig adgangskoder */
} Settings;
extern Settings g_set;

/* ---------- Spørgsmål fra arbejdstråd til GUI ---------- */
enum { ASK_HOSTKEY = 1, ASK_CERT, ASK_OVERWRITE, ASK_ERROR, ASK_YESNO };
int ui_prompt(const wchar_t *title, const wchar_t *text, wchar_t *out, int cap, int password);
enum { R_CANCEL = 0, R_ONCE = 1, R_SAVE = 2 };
enum { OW_YES = 1, OW_ALL, OW_NO, OW_NONE, OW_RESUME, OW_NEWER, OW_CANCEL };
enum { ER_RETRY = 1, ER_SKIP, ER_SKIPALL, ER_CANCEL };
int ui_ask(int kind, const wchar_t *text);

#define WM_APP_ASK      (WM_APP + 1)
#define WM_APP_JOBDONE  (WM_APP + 2)
#define WM_APP_PROMPT   (WM_APP + 3)

/* ---------- util.c ---------- */
wchar_t *u2w(const char *s);
char *w2u(const wchar_t *s);
void u2wb(const char *s, wchar_t *out, int cap);
void w2ub(const wchar_t *s, char *out, int cap);
void scpy(char *d, const char *s, size_t n);
int sappendf(char *b, size_t cap, size_t *o, const char *fmt, ...);   /* sikker tilføjelse; -1 = afkortet */
FILE *wfopen_own(const wchar_t *path, const wchar_t *mode, int priv);    /* "wb"/"ab"; priv=1: kun brugeren */
int mkdir_own(const wchar_t *dir);                                      /* mappe kun for brugeren */
void wcpy(wchar_t *d, const wchar_t *s, size_t n);
char *xstrdup(const char *s);
int  b64enc(const unsigned char *in, int n, char *out, int nopad);
int  b64dec(const char *in, unsigned char *out, int cap);
int  sha256(const void *data, size_t len, unsigned char out[32]);
int  hmac_sha256(const void *key, int klen, const void *data, size_t dlen, unsigned char out[32]);
void hexstr(const unsigned char *in, int n, char *out);
const char *xml_find(const char *p, const char *end, const char *local, int closing);
int  xml_text(const char *blk, const char *end, const char *local, char *out, int cap);
void xml_unescape(char *s);
extern int g_wantLocalOwner;
i64  ft2unix(const FILETIME *ft);
void unix2ft(i64 t, FILETIME *ft);
void fmt_size(u64 v, wchar_t *out, int cap);
void fmt_size_short(u64 v, wchar_t *out, int cap);
void fmt_size_list(u64 v, wchar_t *out, int cap);
void fmt_time(i64 t, wchar_t *out, int cap);
void fmt_perm(unsigned perm, int isdir, int islink, char *out);
unsigned parse_perm(const char *s);
i64  mk_utc(int y, int mo, int d, int h, int mi, int s);
SOCKET net_connect(const char *host, int port, int timeout_ms, char *err, int errn);
SOCKET net_connect_addr(const struct sockaddr *sa, int salen, int timeout_ms, int *wsaerr);
const char *wsa_errstr(int e);
int  sock_send_all(SOCKET s, const char *buf, int len);
void rlist_add(RList *l, const RFile *f);
void rlist_free(RList *l);
void rfile_free(RFile *f);
int  conn_err(Conn *c, const char *fmt, ...);
void path_join(char *out, int n, const char *dir, const char *name, char sep);
void path_parent(char *path, char sep, char *lastname, int ln);
const char *path_name(const char *path, char sep);
int  parse_ls_line(const char *line, RFile *f, int epoch);
void str_trim(char *s);
int  name_ok(const char *n, int forlocal);
void rlist_sanitize(RList *l);
int  is_risky_ext(const char *name);
void pass_protect(Site *s);
void pass_plain(const Site *s, char *out8, int n);
void url_decode(char *s);
const char *drive_kind(UINT type);                    /* local.c */
int  drive_space(const wchar_t *root, UINT type, u64 *total, u64 *freeb);
/* ---------- log (util.c) ----------
   Alt, der sker i programmet, logges med tid, niveau og kategori. applog() bruger filens
   standardkategori (LOG_CAT, sættes øverst i .c-filen før #include); niveauet gættes ud fra
   teksten ("FEJL ..."/"Advarsel ..."), eller angives med applogx(). Adgangskoder logges aldrig. */
enum { LOG_INFO = 0, LOG_WARN = 1, LOG_ERR = 2, LOG_GUESS = -1 };
enum { LC_PROGRAM = 0, LC_CONN, LC_XFER, LC_FILE, LC_NAV, LC_SETTINGS, LC_SECURITY, LC_UPDATE, LC_N };
extern const wchar_t *const g_logCat[LC_N];
extern const wchar_t *const g_logLvl[3];
typedef struct LogEnt { unsigned long long seq; FILETIME ft; unsigned char lvl, cat; char *msg; } LogEnt;
void applogx(int cat, int lvl, const char *fmt, ...);
#ifndef LOG_CAT
#define LOG_CAT LC_PROGRAM
#endif
#define applog(...) applogx(LOG_CAT, LOG_GUESS, __VA_ARGS__)
char *log_get(void);                                 /* hele loggen som tekst (selvtest) */
void log_clear(void);                                /* tøm hukommelse og logfil */
void log_init(void);
void log_disk(int on);                               /* 1: gem i onesftp.log (og indlæs historik) */
int  log_disk_on(void);
int  log_vfmt(char *out, size_t cap, const char *fmt, va_list ap);
void log_path(wchar_t *out, int cap);
unsigned long long log_lastseq(void);
unsigned log_generation(void);                       /* tælles op, når loggen renses */
int  log_since(unsigned long long seq, LogEnt **out);/* kopi af nyere poster; frigiv med log_free */
void log_free(LogEnt *v, int n);
extern FILE *g_logfile;

/* ---------- sites.c ---------- */
void app_dir(wchar_t *out, int cap);
void appdata_dir(wchar_t *out, int cap);    /* %APPDATA%\\OneSFTP */
void portable_dir(wchar_t *out, int cap);   /* OneSFTP-data ved siden af programmet */
int  portable_active(void);                 /* 1 = bærbar tilstand */
void app_dir_override(const wchar_t *dir);
int  portable_switch(int on, int wipeOld, char *err, int errn);   /* 0 ok, 1 ok med advarsel i err, -1 fejl */
int  portable_target_has_data(int on);
void log_reopen(void);
int  sites_list(wchar_t ***names);
int  site_load(const wchar_t *name, Site *s);
int  site_save(const Site *s);
int  site_delete(const wchar_t *name);
Ini *sites_ini_load(int *status);
int  sites_ini_save(Ini *ini);
wchar_t **sites_take_passwords(Ini *ini, int *n);
void sites_put_passwords(Ini *ini, wchar_t **pw, int n);
char *xlog_read_all(void);
void site_defaults(Site *s);
int  site_from_url(const wchar_t *url, Site *s);
void settings_load(void);
void settings_save(void);
void settings_write(const wchar_t *ini, int portable);
void ini_create_unicode(const wchar_t *path);
int  proto_from_scheme(const wchar_t *s);
char *kh_dump(void);
Ini *portable_settings(void);                       /* export.c: indstillinger uden pc-specifikke ting */
void settings_log_diff(Ini *before);
/* export.c (rene kontrolfunktioner – fuzz-testes) */
int  xp_name_ok(const wchar_t *n);
int  xp_hostline_ok(const char *line, char h[512], char ty[64], char fp[256]);
int  cfg_export_file(const wchar_t *path, int parts, const wchar_t *pw, wchar_t *sum, int cap);
int  cfg_export_file_ex(const wchar_t *path, int parts, const wchar_t *pw, const wchar_t *only, wchar_t *sum, int cap);
int  cfg_import_file(const wchar_t *path, int parts, const wchar_t *pw, wchar_t *sum, int cap);
int  cfg_import_defaults(const wchar_t *path, wchar_t *sum, int cap);
int  cfg_import_info(const wchar_t *path, wchar_t *warn, int cap, int *nsites, int *nhosts, int *npass);
int  kh_check(const char *hostport, const char *type, const char *fp);   /* 0 ok, 1 ukendt, 2 ændret, 3 kendt med anden nøgletype */
int  kh_types(const char *hostport, char *out, int n);
void kh_add(const char *hostport, const char *type, const char *fp);
int  site_unique_name(wchar_t *name);
/* importapp.c */
int  tc_decrypt(const char *hex, char *out, int cap);
int  import_scan_file(int prog, const wchar_t *file, const wchar_t *find, Site *out, int *haspass);

typedef struct Provider {
    const wchar_t *name;
    int proto, port;
    const wchar_t *host;   /* {d} erstattes af domæne */
    const wchar_t *user;
    const wchar_t *rdir;
    const wchar_t *note;
    const wchar_t *region;  /* S3: region ({d} = domænefeltet) */
} Provider;
extern const Provider g_providers[];
extern const int g_nproviders;

/* ---------- enterprise.c ---------- */
void policy_apply(void);                       /* gruppepolitik/Intune: læs og lås (efter settings_load) */
int  policy_locked(const wchar_t *key);        /* 1 = låst af organisationen */
int  policy_locked_ctl(int ctl);               /* samme, ud fra et felt i Indstillinger */
int  policy_count(void);                       /* antal låste indstillinger */
int  policy_list(wchar_t *out, int cap);       /* navne på låste indstillinger (én pr. linje) */
int  policy_string(const wchar_t *name, wchar_t *out, int cap);   /* streng-politik (DataDir, DefaultsFile, Language) */
void defaults_load(void);                      /* fælles standarder: læs filen (kaldes af settings_load) */
int  defaults_int(const wchar_t *sec, const wchar_t *key, int builtin, int *out);
int  defaults_str(const wchar_t *sec, const wchar_t *key, wchar_t *out, int cap);
int  defaults_value_ok(const wchar_t *key, int v, int builtin);   /* må standardfilen sætte denne værdi? */
int  defaults_status(wchar_t *out, int cap);
void defaults_reset(void);
void defaults_sites(void);                     /* nye forbindelser fra standardfilen (én gang pr. navn) */
void evlog_write(int cat, int lvl, const char *msg);
int  evlog_register(int on);                   /* /registrer-haendelseslog (kræver administrator) */
int  evlog_registered(void);
void custom_dir_get(wchar_t *out, int cap);    /* egen datamappe (HKCU) eller politik – tom = ingen */
int  custom_dir_set(const wchar_t *dir);       /* gem/ryd pegepind til egen datamappe */
int  data_move(int mode, const wchar_t *dir, char *err, int errn);   /* 0 AppData, 1 bærbar, 2 egen mappe */
int  data_mode(void);                          /* nuværende: 0 AppData, 1 bærbar, 2 egen mappe, 3 politik/test */
void backup_after_change(void);                /* automatisk backup, hvis data er ændret */
int  backup_take(int force, wchar_t *name, int cap);   /* 0 = taget, 1 = intet ændret, -1 = fejl */
int  backup_list(wchar_t ***names);            /* nyeste først */
int  backup_restore(const wchar_t *name, char *err, int errn);
void backup_dir(wchar_t *out, int cap);
void backup_clear(void);                      /* overskriv og slet alle backupper */
int  glossary_count(void);
const wchar_t *glossary_term(int i);
const wchar_t *glossary_text(int i);
extern int g_skipSaveOnExit;

/* ---------- tls.c ---------- */
typedef struct Tls Tls;
int  tls_cred(CredHandle *cred);
Tls *tls_new(SOCKET s, CredHandle *cred, const char *host);
int  tls_hs_begin(Tls *t, char *err, int errn);
int  tls_hs_finish(Tls *t, char *err, int errn);
int  tls_send(Tls *t, const char *buf, int len);
int  tls_recv(Tls *t, char *buf, int len);
int  tls_pending(Tls *t);
void tls_shutdown(Tls *t);
void tls_free(Tls *t);
int  tls_verify(Tls *t, char *problem, int pn, char *fp, int fpn, char *desc, int dn);
const char *tls_info(Tls *t, char *out, int n);
void tls_set13(int on);
void tls_set_policy(int only13, int strictRev);
int  winhttp_tls_setup(void *ses);           /* TLS-versioner til WinHTTP-sessioner; -1 = kan ikke opfyldes */
int  winhttp_cert_revoked(void *req);
int  cert_check(PCCERT_CONTEXT cert, const wchar_t *host, char *problem, int pn, char *fp, int fpn, char *desc, int dn);

/* ---------- ini.c ---------- */
Ini *ini_new(void);
Ini *ini_load(const wchar_t *path, int *status);
int  ini_save(Ini *ini, const wchar_t *path, int encrypt);
const wchar_t *ini_get(Ini *ini, const wchar_t *sec, const wchar_t *key);
void ini_set(Ini *ini, const wchar_t *sec, const wchar_t *key, const wchar_t *val);
void ini_delsec(Ini *ini, const wchar_t *sec);
int  ini_sections(Ini *ini, wchar_t ***names);
int  ini_keys(Ini *ini, const wchar_t *sec, wchar_t ***keys);
Ini *ini_parse(const char *raw, size_t len, int maxsec, int maxkeys);
void ini_free(Ini *ini);
char *sfile_read(const wchar_t *path, size_t *len, int *wasenc);
int  sfile_write(const wchar_t *path, const char *data, size_t len, int encrypt);

/* ---------- vault.c (master-adgangskode) ---------- */
enum { VL_OFF = 0, VL_PASSWORDS = 1, VL_FULL = 2 };
int  vault_level(void);
int  vault_full(void);                     /* hele opsætningen krypteres (niveau 2 og oplåst) */
int  vault_set_level(int level);           /* kræver oplåst boks */
int  vault_delay_ms(void);                 /* ventetid før næste forsøg (gætte-bremse) */
int  vault_fail_count(void);
int  buf_reserve(char **b, size_t *cap, size_t need, size_t max);
int  sites_saved_passwords(void);                                   /* sites.c: antal gemte koder */
int  sites_forget_passwords(void);                                  /* sites.c: slet alle gemte koder */
#define CONN_TIMEOUT_MS ((g_set.connTimeout >= 5 && g_set.connTimeout <= 120 ? g_set.connTimeout : 20) * 1000)
/* update.c: opdateringsbesked */
#define WM_APP_UPDATE (WM_APP + 41)
void update_check(int silent);
void update_result(LPARAM lp);
void msg_info(HWND owner, const wchar_t *title, const wchar_t *text);   /* util.c: sikker vækst med loft */
#define NET_BODY_MAX ((size_t)64 << 20)                              /* højst 64 MB svar fra en server */
/* keyconv.c: gør en SSH-nøglefil klar til libssh2 (privat PEM + evt. offentlig linje) */
int  ppk_to_openssh(const char *txt, const char *pass, char **out, size_t *outlen, char *err, int errn);   /* ppk.c */
int  key_prepare(const wchar_t *path, const char *pass, char **priv, size_t *pl, char **pub, size_t *ul,
                 char *err, int errn);               /* antal forkerte forsøg i træk */
void vault_reset_all(void);                /* nulstil OneSFTP fuldstændigt */
int  secure_wrap(const BYTE *in, DWORD n, char **b64);
int  secure_unwrap(const char *b64, BYTE **out, DWORD *on);
int  dpapi_crypt(const BYTE *in, DWORD n, BYTE **out, DWORD *on, int protect);
int  vault_enabled(void);
int  vault_unlocked(void);
int  vault_unlock(const wchar_t *pw);
int  lockcode_present(void);                     /* skærmlåsens låsekode (Argon2id) */
int  lockcode_set(const wchar_t *code);
int  lockcode_check(const wchar_t *code);
void lockcode_clear(void);
void vault_lock(void);
int  vault_set(const wchar_t *newpw);      /* kræver oplåst boks hvis aktiv */
int  vault_remove(void);
int  vault_encrypt(const BYTE *in, DWORD n, BYTE **out, DWORD *on);
int  vault_decrypt(const BYTE *in, DWORD n, BYTE **out, DWORD *on);
/* nøgleafledning (vault.c): Argon2id (RFC 9106). PBKDF2 kun for at kunne læse gamle data */
typedef struct Kdf {
    int argon;                      /* 1 = Argon2id, 0 = PBKDF2-HMAC-SHA256 */
    unsigned iter;                  /* Argon2: runder (t) – PBKDF2: runder */
    unsigned memKiB;                /* Argon2: hukommelse i KiB (m) */
    unsigned lanes;                 /* Argon2: spor (p) */
} Kdf;
#define KDF_A2_MEM       262144u    /* 256 MiB */
#define KDF_A2_TIME      3u
#define KDF_A2_LANES     4u
#define KDF_A2_MEM_MIN   19456u     /* 19 MiB (OWASP's minimum) */
#define KDF_A2_MEM_MAX   1048576u   /* 1 GiB */
#define KDF_A2_TIME_MAX  16u
#define KDF_A2_LANES_MAX 16u
void kdf_default(Kdf *k);
int  kdf_valid(const Kdf *k);
int  kdf_derive(const wchar_t *pw, const BYTE *salt, int sl, const Kdf *k, BYTE key[32]);
void kdf_desc(const Kdf *k, char *out, int n);
int  kdf_selftest(void);                    /* RFC 9106-testvektor, 0 = ok */
int  vault_kdf_is_argon(void);
int  vault_set_legacy_for_test(const wchar_t *newpw);
/* eksportfil (export.c): adgangskoder krypteret med en kode, brugeren vælger */
#define XP_ITER     1000000u                /* kun gamle filer (format 1, PBKDF2) */
#define XP_ITER_MIN 100000u
#define XP_ITER_MAX 10000000u
int  xp_derive(const wchar_t *pw, const BYTE *salt, int sl, const Kdf *k, BYTE key[32]);
int  xp_check(const BYTE key[32], BYTE out[32]);
int  xp_seal(const BYTE key[32], const wchar_t *ctx, const wchar_t *pw, char *out, int cap);
int  xp_open(const BYTE key[32], const wchar_t *ctx, const char *b64, wchar_t *out, int cap);
void xp_random(BYTE *b, int n);
void xlog(const char *action, const Conn *c, const char *a, const char *b, u64 size, int ok);
void xlog_path(wchar_t *out, int cap);


/* ---------- jobs.c ---------- */
enum { J_CONNECT = 1, J_LIST, J_COPY, J_DELETE, J_MKDIR, J_RENAME, J_CHMOD, J_EDITGET, J_EDITPUT,
       J_EXEC, J_SYNCSCAN, J_SYNCRUN, J_NEWFILE, J_KEEPALIVE, J_ARCOPEN, J_ARCNEW, J_PEEK, J_SEARCH, J_DIRSIZE };

typedef struct SyncItem {
    char *src, *dst;
    RFile f;
    int action;          /* 1 kopiér fil, 2 opret mappe, 3 slet fil i mål, 4 slet mappe i mål */
} SyncItem;

typedef struct Job {
    int type, panel, other;
    Conn *src, *dst;
    char srcdir[1024], dstdir[1024];
    RFile *items;
    int nitems;
    char arg[1024], arg2[1024], focus[512];
    int move, recursive, sizeonly, syncdelete, silent;
    int flat;                       /* J_COPY: items er relative stier (fx fra søgning) – kopieres uden mapperne */
    unsigned mode;
    /* resultat */
    int result;
    char err[1024];
    RList list;
    char listpath[1024];
    char *output;
    int outlen;                     /* J_PEEK: antal bytes i output */
    SyncItem *sync;
    int nsync, nsynccopy, nsyncdel;
    u64 syncbytes;
    wchar_t localfile[MAX_PATH];
    int okcount, failcount;
    /* fremdrift */
    CRITICAL_SECTION cs;
    wchar_t curfile[512];
    volatile u64 bytesdone, bytestotal, filebytes, filetotal;
    volatile LONG filesdone, filestotal;
    int overwrite, skipall;
    DWORD started;
} Job;

Job *job_new(int type);
void job_free(Job *j);
void job_start(Job *j);
void job_run(Job *j);
extern Conn g_localConn;
int job_copy_file(Job *j, Conn *sc, const char *sp, Conn *dc, const char *dp, const RFile *f);

/* ---------- arkiv.c: arkiver som mapper (læses/skrives i en isoleret hjælpeproces) ---------- */
int  arc_worker_main(void);                       /* OneSFTP.exe /arkiv-arbejder */
int  arc_is_archive_name(const char *name);        /* kendt arkiv-endelse (Enter går ind i det) */
void arc_open_job(Job *j);                         /* J_ARCOPEN: j->src/arg = beholder + sti */
int  arc_dirty(Conn *c);
int  arc_flush(Conn *c, Job *j);                   /* gem ændringer tilbage i arkivet */
void arc_discard(Conn *c);                         /* glem ikke-gemte ændringer */
const char *arc_motw(Conn *c);                     /* Zone.Identifier-indhold til udpakkede filer */
void arc_title(Conn *c, wchar_t *out, int cap);    /* "C:\mappe\fil.zip" eller "sftp://…/fil.zip" */
Conn *arc_container(Conn *c);
Conn *arc_new_conn(Conn *box, const char *path, char *err, int errcap);   /* tomt, nyt arkiv (gemmes ved arc_flush) */
int  arc_new_format_ok(const char *name);           /* kan endelsen skrives (.zip .7z .tar.gz …)? */
u64  arc_bigwarn(Conn *c, int *secs);              /* > 500 MB og endnu ikke godkendt: størrelsen */
void arc_bigwarn_ok(Conn *c);
int  run_archivetest(const wchar_t *logfile);
int  arc_remote_selftest(Conn *c, const char *rdir);

#endif
