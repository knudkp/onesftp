#!/usr/bin/env python3
# fz17: arkiver – det, OneSFTP gør med navne og poster fra arkiv-hjælpeprocessen (som behandles som fjendtlig):
# rensning af stier og indholdsfortegnelsen (træ, hashtabel, omdøb, slet) – kopieret ordret fra arkiv.c
from extract import funcs, typedef
H = [r'''/* AUTOGENERERET af gen17.py */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <wchar.h>
typedef uint64_t u64; typedef int64_t i64;
typedef int CRITICAL_SECTION; typedef void *HANDLE; typedef struct { unsigned a, b; } FILETIME;
typedef struct Conn Conn;
#define MAX_PATH 260
static char *xstrdup(const char *s) { size_t n = strlen(s) + 1; char *d = malloc(n); memcpy(d, s, n); return d; }
static void scpy(char *d, const char *s, size_t n) { if (!n) return; size_t l = strlen(s); if (l >= n) l = n - 1; memcpy(d, s, l); d[l] = 0; }
static int DeleteFileW(const wchar_t *p) { (void)p; return 1; }
#define MAXENTRIES 1000000
#define MAXPATH8 1000
#define MAXDEPTH 64
''']
H.append(funcs('arkiv.c', ['arc_norm', 'pfx_match']))
H.append(typedef('arkiv.c', 'AEnt'))
H.append(typedef('arkiv.c', 'AOp'))
H.append(typedef('arkiv.c', 'ArcSt'))
H.append(funcs('arkiv.c', ['hstr', 'hash_rebuild', 'arc_find', 'ent_new', 'parent_of', 'ensure_dir', 'unlink_child',
                           'table_free', 'table_init', 'op_add']))
open('arkiv17.inc', 'w', encoding='utf-8').write('\n\n'.join(H) + '\n')
print('arkiv17.inc skrevet')
