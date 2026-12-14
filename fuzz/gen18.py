#!/usr/bin/env python3
# fz18: søg efter filer (Alt+F7) – navnemønstre (* og ?, flere adskilt af ; eller ,) og tekstsøgning i
# filernes indhold (UTF-8, ANSI og UTF-16). Tekstsøgningen kører også på data fra servere (filer op til 5 MB),
# så den behandles som fjendtlig. wild1, wild_any, match_at og buf_contains kopieres ordret fra jobs.c.
import os
from extract import funcs, line_with
H = [r'''/* AUTOGENERERET af gen18.py – ret ikke her, men i ../jobs.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
typedef uint16_t WCHAR;
''']
H.append(funcs('jobs.c', ['wild1', 'wild_any']))
H.append(line_with('jobs.c', 'static WCHAR *g_fold'))
H.append(funcs('jobs.c', ['match_at', 'buf_contains']))
ud = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'soeg18.inc')
open(ud, 'w', encoding='utf-8').write('\n\n'.join(H) + '\n')
print('soeg18.inc skrevet')
