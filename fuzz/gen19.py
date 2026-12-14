#!/usr/bin/env python3
# fz19: ikonlinjen – fortolkning og kontrol af knapperne ("Toolbar1".."Toolbar40" i settings.ini og i importerede filer).
# Linjerne kan komme fra en fremmed eksportfil, så de behandles som fjendtlige. tb_parse, tb_format, tb_effective_ext
# og hjælpefunktionerne kopieres ordret fra ikonlinje.c.
import os
from extract import funcs, typedef, line_with
H = [r'''/* AUTOGENERERET af gen19.py – ret ikke her, men i ../ikonlinje.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <wchar.h>
#define TB_LINE 1024
''']
H.append(line_with('ikonlinje.c', '#define TB_LABEL'))
H.append(line_with('ikonlinje.c', '#define TB_PATH'))
H.append(line_with('ikonlinje.c', '#define TB_FNAME'))
H.append(typedef('ikonlinje.c', 'TbItem'))
H.append(funcs('ikonlinje.c', ['tb_badch', 'tb_clean', 'tb_local_ok', 'tb_site_ok', 'tb_field', 'tb_parse', 'tb_format',
                               'tb_effective_ext']))
ud = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ikon19.inc')
open(ud, 'w', encoding='utf-8').write('\n\n'.join(H) + '\n')
print('ikon19.inc skrevet')
