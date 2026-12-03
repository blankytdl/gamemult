#!/usr/bin/env python3
"""Flags C++ lines where a trailing // comment sits in front of more code on the same line (the rest of the line is silently commented out).
During WIP12 this slip removed the profile-name update, live device switching and a button connection without any compiler error.
Usage: scripts/check-swallowed-comments.py <files...>   (exit 1 if anything is found)"""
import re, sys
bad = 0
for f in sys.argv[1:]:
    for i, l in enumerate(open(f, errors='ignore'), 1):
        s = l.rstrip('\n'); inq = False; esc = False; pos = -1
        for k, ch in enumerate(s):
            if esc: esc = False; continue
            if ch == '\\': esc = True; continue
            if ch == '"': inq = not inq
            if not inq and s[k:k+2] == '//' and (k == 0 or s[k-1] != ':'): pos = k; break
        if pos > 0 and s[:pos].strip():
            t = s[pos+2:]
            if re.search(r'\bif \(|\bemit |\breturn |; \}|\belse\b|\bfor \(', t) and t.count(';') >= 2: print(f"{f}:{i}: {s[pos:pos+120]}"); bad = 1
sys.exit(bad)
