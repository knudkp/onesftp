#!/usr/bin/env python3
# fz13: importfilens fortolkere (ini_parse + kontrol af navne og godkendte servere) – kopieret ordret
from extract import funcs, line_with
H = [r'''/* AUTOGENERERET af gen13.py */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wchar.h>
#include <stdint.h>
typedef unsigned char BYTE;
#define SecureZeroMemory(p, n) memset((p), 0, (n))
#define _wcsicmp wcscasecmp
#define _wcsnicmp wcsncasecmp
#define _wcsdup wcsdup
#define L_SITEPFX L"Site:"
/* UTF-8 -> wchar_t (ugyldige bytes bliver U+FFFD), som MultiByteToWideChar */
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
''']
for t in ['typedef struct IniKV', 'typedef struct IniSec', 'struct Ini {']:
    H.append(line_with('ini.c', t))
H.append('typedef struct Ini Ini;\nstatic const wchar_t *ini_get(Ini *ini, const wchar_t *sec, const wchar_t *key);\nstatic void ini_set(Ini *ini, const wchar_t *sec, const wchar_t *key, const wchar_t *val);\nstatic void ini_delsec(Ini *ini, const wchar_t *sec);')
H.append(line_with('ini.c', 'Ini *ini_new(void)'))
H.append(funcs('ini.c', ['sec_find', 'ini_get', 'ini_set', 'ini_delsec', 'ini_parse', 'ini_sections', 'ini_keys', 'ini_free']))
H.append(funcs('export.c', ['xp_name_ok', 'chars_ok', 'xp_hostline_ok']))
out = '\n\n'.join(H) + '\n'
for a in ['const wchar_t *ini_get(', 'void ini_set(', 'void ini_delsec(']:   # gøres static (prototyper står øverst)
    out = out.replace('\n' + a, '\nstatic ' + a)
open('ini13.inc', 'w').write(out)
