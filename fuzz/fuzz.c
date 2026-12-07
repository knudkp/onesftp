/* libFuzzer-drivere til OneSFTP's fortolkere af serverdata. Byg med -DT=<mål>. */
#include "parsers.inc"

static void rl_free(RList *l) { for (int i = 0; i < l->n; i++) free(l->v[i].name); free(l->v); }

/* kopiér input til en præcist stor, 0-termineret buffer (ASan fanger læsning forbi) */
static char *cstr(const uint8_t *d, size_t n) { char *s = malloc(n + 1); memcpy(s, d, n); s[n] = 0; return s; }

/* del input i "linje 1" (parameter) og resten (krop) */
static void split1(const char *s, char *a, size_t an, const char **rest)
{
    const char *nl = strchr(s, '\n');
    size_t l = nl ? (size_t)(nl - s) : strlen(s);
    if (l >= an) l = an - 1;
    memcpy(a, s, l); a[l] = 0;
    *rest = nl ? nl + 1 : s + strlen(s);
}

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    if (n > 200000) return 0;
    char *s = cstr(d, n);
#if T == 1      /* FTP LIST-linjer (unix + DOS) + filnavnefilter */
    RFile f;
    for (int ep = 0; ep < 2; ep++) {
        if (parse_ls_line(s, &f, ep)) { name_ok(f.name, 0); name_ok(f.name, 1); free(f.name); }
    }
    parse_perm(s);
#elif T == 2    /* FTP MLSD-linje */
    RFile f;
    if (parse_mlsd(s, &f)) free(f.name);
#elif T == 3    /* FTP-svar: PASV / EPSV / tid / argument */
    unsigned char ip[4]; int port;
    ftp_parse_pasv(s, ip, &port);
    ftp_parse_epsv(s, &port);
    parse_mlsd_time(reply_arg(s));
    (void)strtoull(reply_arg(s), NULL, 10);
    char mo[200]; ftp_mlst_opts(s, mo, sizeof mo);
#elif T == 4    /* WebDAV PROPFIND-svar */
    char path[2100]; const char *body;
    split1(s, path, sizeof path, &body);
    if (!path[0]) strcpy(path, "/");
    RList l = {0};
    dav_parse_multistatus(body, path, &l);
    rl_free(&l);
#elif T == 5    /* HTTP-mappeoversigt (HTML) */
    char base[2100]; const char *body;
    split1(s, base, sizeof base, &body);
    RList l = {0};
    http_parse_index(body, base, &l);
    rl_free(&l);
#elif T == 6    /* S3 bucket- og objektlister */
    char prefix[2100]; const char *body;
    split1(s, prefix, sizeof prefix, &body);
    RList l = {0};
    char token[2048];
    s3_parse_buckets(body, &l);
    s3_parse_objects(body, prefix, &l, token, sizeof token);
    rl_free(&l);
#elif T == 7    /* Azure container- og bloblister */
    char prefix[2100]; const char *body;
    split1(s, prefix, sizeof prefix, &body);
    RList l = {0};
    az_parse_containers(body, &l);
    az_parse_blobs(body, prefix, &l);
    rl_free(&l);
#elif T == 8    /* TFTP OACK-pakke (rå netværksbytes, IKKE 0-termineret) */
    free(s);
    char *pkt = malloc(n ? n : 1);
    memcpy(pkt, d, n);
    int blk = 512; u64 ts = 0;
    if (n >= 2) parse_oack(pkt, (int)n, &blk, &ts);
    free(pkt);
    return 0;
#elif T == 9    /* base64, URL- og XML-afkodning, XML-tekst */
    unsigned char out[4096];
    b64dec(s, out, sizeof out);
    char *a = strdup(s); url_decode(a); free(a);
    a = strdup(s); xml_unescape(a); free(a);
    char t[256];
    xml_text(s, s + strlen(s), "a", t, sizeof t);
    parse_http_date(s); iso_time(s); rfc1123(s);
#endif
    free(s);
    return 0;
}
