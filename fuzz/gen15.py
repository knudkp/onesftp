#!/usr/bin/env python3
# fz15: sprog – sprogfilerne og genkendelsen af færdige beskeder (som kan indeholde tekst fra en server)
# – funktionerne kopieres ordret fra lang.c
import re, os
from extract import funcs, line_with, typedef, SRC
H = [r'''/* AUTOGENERERET af gen15.py */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <stdint.h>
enum { LG_DA = 0, LG_DE = 1, LG_EN = 2, LG_N = 3 };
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
H.append(line_with('lang.c', 'typedef struct Spec'))
H.append(typedef('lang.c', 'Ent'))
H.append(typedef('lang.c', 'Table'))
H.append('static Table g_tab[LG_N];\nstatic int g_lang = LG_DA;')
H.append(funcs('lang.c', ['hashw', 'wdup', 'read_quoted', 'parse_fmt', 'add_entry', 'parse_table']))
H.append(line_with('lang.c', 'static int g_sortL;'))
H.append(funcs('lang.c', ['fmt_cmp', 'frg_cmp', 'build_index', 'find', 'is_num', 'arg_ok']))
H.append(line_with('lang.c', 'typedef struct Cap'))
H.append(funcs('lang.c', ['match_rec']))
H.append(line_with('lang.c', 'static wchar_t *tr_depth(const wchar_t *s, int depth);'))
H.append(funcs('lang.c', ['tr_arg', 'dyn', 'by_prefix', 'by_parts', 'tr_depth']))
open('lang15.inc', 'w').write('\n\n'.join(H) + '\n')
print('lang15.inc skrevet')
