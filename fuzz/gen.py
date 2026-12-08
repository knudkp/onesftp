#!/usr/bin/env python3
from extract import funcs, typedef, line_with, SRC as SRC_DIR
H = []
H.append(r'''/* AUTOGENERERET af gen.py – funktionerne er kopieret ordret fra OneSFTP's kilde */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>
#include <stdint.h>
#include <stdarg.h>
#include <limits.h>
typedef long long i64;
typedef unsigned long long u64;
typedef unsigned char BYTE;
#define _strnicmp strncasecmp
#define _stricmp strcasecmp
#define _strtoui64 strtoull
#define _strtoi64 strtoll
#define _strdup strdup
#define _mkgmtime64 timegm
#define _mktime64 mktime
#define SecureZeroMemory(p, n) memset((p), 0, (n))
#define localtime_s(tm, t) (localtime_r((t), (tm)) ? 0 : 1)   /* Windows-udgaven har omvendt rækkefølge */
#define NET_BODY_MAX ((size_t)64 << 20)
typedef struct Conn Conn;
static void applog(const char *f, ...) { (void)f; }
static char *xstrdup(const char *s) { char *r = strdup(s ? s : ""); if (!r) abort(); return r; }
''')
H.append(typedef('onesftp.h', 'RFile').replace('typedef struct RFile {', 'typedef struct RFile {'))
H.append('typedef struct RList { RFile *v; int n, cap; } RList;')
H.append(funcs('util.c', ['scpy', 'str_trim', 'hexv', 'url_decode']))
H.append(line_with('util.c', 'static const char B64[]'))
H.append(funcs('util.c', ['b64enc', 'b64dec', 'time_ok', 'mk_utc', 'mk_local', 'month_no', 'parse_perm', 'parse_ls_line',
                          'name_ok', 'rlist_add', 'buf_reserve']))
H.append(funcs('proto_ftp.c', ['ftp_mlst_opts', 'reply_arg', 'ftp_parse_epsv', 'ftp_parse_pasv', 'parse_mlsd_time', 'parse_mlsd']))
H.append(funcs('proto_dav.c', ['xml_find', 'xml_text', 'parse_http_date', 'xml_unescape', 'norm',
                               'dav_parse_multistatus', 'http_parse_index']))
H.append(funcs('proto_s3.c', ['iso_time', 's3_parse_buckets', 's3_parse_objects']))
H.append(funcs('proto_azure.c', ['rfc1123', 'az_parse_containers', 'az_parse_blobs']))
H.append(funcs('proto_tftp.c', ['parse_oack']))
open('parsers.inc', 'w').write('\n\n'.join(H) + '\n')
print('parsers.inc skrevet')

# hjælpefiler til nøgle- og versionsfil-målene
open('b64.inc', 'w').write(line_with('util.c', 'static const char B64[]') + '\n' + funcs('util.c', ['b64enc', 'b64dec']) + '\n')
shim = open('parsers.inc').read().split('/* --- util.c: b64enc')[0]
open('upd.inc', 'w').write(shim + '\n' + typedef('update.c', 'UpdResult') + '\n' +
                           funcs('update.c', ['upd_parse_version', 'upd_newer', 'msg_has_link', 'upd_parse']) + '\n')
import shutil, os
os.makedirs('kc', exist_ok=True)
shutil.copy(os.path.join(SRC_DIR, 'keyconv.c'), 'kc/keyconv.c')
print('b64.inc, upd.inc og kc/keyconv.c skrevet')
