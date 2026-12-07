#!/usr/bin/env python3
# fz14: import fra andre programmer (Total Commander, WinSCP, FileZilla, ssh config, Cyberduck, MobaXterm)
# – funktionerne kopieres ordret fra importapp.c, ini.c og util.c
from extract import funcs, line_with, typedef
H = [r'''/* AUTOGENERERET af gen14.py */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wchar.h>
#include <wctype.h>
#include <ctype.h>
#include <stdint.h>
#include <stdarg.h>
#define MAX_PATH 260
#define SecureZeroMemory(p, n) memset((p), 0, (n))
#define _wcsicmp wcscasecmp
#define _wcsnicmp wcsncasecmp
#define _stricmp strcasecmp
#define _wcsdup wcsdup
#define _wtoi(s) ((int)wcstol((s), NULL, 10))
#define CP_ACP 0
static int MultiByteToWideChar(int cp, int fl, const char *s, int n, wchar_t *o, int cap)
{   (void)cp; (void)fl; int i = 0; for (; (n < 0 ? s[i] != 0 : i < n) && i < cap - 1; i++) o[i] = (unsigned char)s[i]; o[i] = 0; return i + 1; }
/* MS-printf: %s er en bred tekst i _snwprintf */
static int _snwprintf(wchar_t *o, size_t n, const wchar_t *fmt, ...)
{
    wchar_t f2[256]; size_t k = 0;
    for (const wchar_t *p = fmt; *p && k < 250; p++) { f2[k++] = *p; if (*p == L'%' && p[1] == L's') f2[k++] = L'l'; }
    f2[k] = 0;
    va_list ap; va_start(ap, fmt); int r = vswprintf(o, n, f2, ap); va_end(ap); return r;
}
enum { P_SFTP, P_SCP, P_FTP, P_FTPES, P_FTPS, P_DAV, P_DAVS, P_S3, P_AZURE, P_SMB, P_HTTP, P_HTTPS, P_TFTP, P_COUNT };
static const int g_protoPorts[P_COUNT] = { 22, 22, 21, 21, 990, 80, 443, 443, 443, 445, 80, 443, 69 };
static void wcpy(wchar_t *d, const wchar_t *s, size_t n);
static wchar_t *u2w(const char *s)
{
    size_t n = strlen(s);
    wchar_t *w = malloc((n + 1) * sizeof(wchar_t)), *o = w;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        unsigned c = *p, need = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : 9;
        if (need == 9) { *o++ = 0xFFFD; p++; continue; }
        unsigned v = need ? c & (0x3F >> need) : c, ok = 1;
        for (unsigned k = 1; k <= need; k++) { if ((p[k] & 0xC0) != 0x80) { ok = 0; break; } v = (v << 6) | (p[k] & 0x3F); }
        if (!ok) { *o++ = 0xFFFD; p++; continue; }
        *o++ = (wchar_t)v; p += need + 1;
    }
    *o = 0;
    return w;
}
static char *w2u(const wchar_t *w)
{
    size_t n = wcslen(w);
    char *u = malloc(n * 4 + 1), *o = u;
    for (size_t i = 0; i < n; i++) {
        unsigned c = (unsigned)w[i];
        if (c < 0x80) *o++ = (char)c;
        else if (c < 0x800) { *o++ = (char)(0xC0 | (c >> 6)); *o++ = (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { *o++ = (char)(0xE0 | (c >> 12)); *o++ = (char)(0x80 | ((c >> 6) & 0x3F)); *o++ = (char)(0x80 | (c & 0x3F)); }
        else { *o++ = (char)(0xF0 | ((c >> 18) & 7)); *o++ = (char)(0x80 | ((c >> 12) & 0x3F)); *o++ = (char)(0x80 | ((c >> 6) & 0x3F)); *o++ = (char)(0x80 | (c & 0x3F)); }
    }
    *o = 0;
    return u;
}
static void scpy(char *d, const char *s, size_t n);
static void u2wb(const char *s, wchar_t *out, int cap) { wchar_t *w = u2w(s); wcpy(out, w, cap); free(w); }
static void w2ub(const wchar_t *s, char *out, int cap) { char *u = w2u(s); scpy(out, u, cap); free(u); }
''']
H.append(typedef('onesftp.h', 'Site').replace('typedef struct Site {', 'typedef struct Site {'))
H.append(funcs('util.c', ['scpy', 'wcpy', 'xstrdup']).replace('\nvoid scpy', '\nstatic void scpy').replace('\nvoid wcpy', '\nstatic void wcpy').replace('\nchar *xstrdup', '\nstatic char *xstrdup'))
H.append(line_with('util.c', 'static const char B64'))
H.append(funcs('util.c', ['b64dec']).replace('\nint b64dec', '\nstatic int b64dec'))
H.append('static void site_defaults(Site *s) { memset(s, 0, sizeof *s); s->proto = P_SFTP; s->port = 22; s->savepass = 1; }')
# ini
for t in ['typedef struct IniKV', 'typedef struct IniSec', 'struct Ini {']:
    H.append(line_with('ini.c', t))
H.append('typedef struct Ini Ini;\nstatic const wchar_t *ini_get(Ini *ini, const wchar_t *sec, const wchar_t *key);\n'
         'static void ini_set(Ini *ini, const wchar_t *sec, const wchar_t *key, const wchar_t *val);\nstatic void ini_delsec(Ini *ini, const wchar_t *sec);')
H.append(line_with('ini.c', 'Ini *ini_new(void)'))
H.append(funcs('ini.c', ['sec_find', 'ini_get', 'ini_set', 'ini_delsec', 'ini_parse', 'ini_sections', 'ini_keys', 'ini_free']))
# importapp
H.append(typedef('importapp.c', 'ImpEnt'))
import os
src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'importapp.c'), encoding='utf-8').read()
import re
m = re.search(r'typedef struct ImpSet \{.*?\} ImpSet;', src, re.S)
H.append(m.group(0))
H.append(line_with('importapp.c', 'static unsigned g_tcs;'))
H.append('static void ssh_config_parse(char *t, ImpSet *set, const wchar_t *prof);')
H.append(funcs('importapp.c', ['set_free', 'set_add', 'split_hostport', 'tc_rand', 'tc_decrypt', 'tc_ftp', 'tc_sftpplug',
                               'wscp_next', 'winscp_decrypt', 'xml_unesc', 'xml_get', 'fz_parse', 'ssh_config_parse',
                               'duck_parse', 'moba_ini']))
out = '\n\n'.join(H) + '\n'
for a in ['const wchar_t *ini_get(', 'void ini_set(', 'void ini_delsec(', 'Ini *ini_parse(', 'int ini_sections(', 'int ini_keys(', 'void ini_free(', 'int tc_decrypt(']:
    out = out.replace('\n' + a, '\nstatic ' + a)
out = out.replace('\nIni *ini_new(void)', '\nstatic Ini *ini_new(void)')
open('imp14.inc', 'w').write(out)
