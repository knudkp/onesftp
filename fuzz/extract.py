#!/usr/bin/env python3
"""Trækker navngivne funktioner/typer ORDRET ud af OneSFTP's kildefiler,
så fuzz-testen kører præcis den kode, der ligger i programmet."""
import re, sys
import os
SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '')

def funcs(fn, names):
    lines = open(SRC + fn, encoding='utf-8').read().split('\n')
    out = []
    for name in names:
        rx = re.compile(r'^(?!\s)(?:static\s+)?(?:const\s+)?[\w\s\*]*?\b' + re.escape(name) + r'\s*\(')
        found = False
        for i, l in enumerate(lines):
            if rx.match(l) and not l.rstrip().endswith(';'):
                j = i
                while lines[j] != '}':
                    j += 1
                    if j >= len(lines): raise SystemExit(f'{fn}:{name}: ingen slut-klamme')
                out.append(f'/* --- {fn}: {name} --- */\n' + '\n'.join(lines[i:j + 1]))
                found = True
                break
        if not found: raise SystemExit(f'{fn}: {name} ikke fundet')
    return '\n\n'.join(out)

def line_with(fn, startswith):
    for l in open(SRC + fn, encoding='utf-8'):
        if l.startswith(startswith): return l.rstrip('\n')
    raise SystemExit(f'{fn}: {startswith!r} ikke fundet')

def typedef(fn, name):
    """typedef struct { ... } NAME;"""
    t = open(SRC + fn, encoding='utf-8').read()
    m = re.search(r'typedef struct(?: \w+)? \{[^}]*\} ' + re.escape(name) + ';', t, re.S)
    if not m: raise SystemExit(f'{fn}: typedef {name} ikke fundet')
    return m.group(0)
