#!/usr/bin/env python3
"""Every key NodeBackend reads/writes in settings.json must be in social/core/settings_schema.cpp (or be a known non-schema key).
Run from the repo root: python3 scripts/check-settings-keys.py   (exit 1 on a mismatch)"""
import re, sys
nb = open('social/ui/nodebackend.cpp', encoding='utf-8').read()
sc = open('social/core/settings_schema.cpp', encoding='utf-8').read()
a = nb.index('void NodeBackend::loadSettings()'); b = nb.index('void NodeBackend::setSettings(')
region = nb[a:b]
used = set(re.findall(r'\b(?:j|o|pvo)\["(\w+)"\]', region))
ovl = set(re.findall(r'\bov\["(\w+)"\]', region))
paths = set(re.findall(r'\{\s*"([\w.]+)"\s*,\s*"(?:profile|voice|share|cache|transfers|chat|overlay)"\s*,\s*SType', sc)) | set(re.findall(r'\{\s*"(overlay\.[\w.]+)"\s*,\s*[\d.]+\s*,', sc))
top = {p.split('.')[0] for p in paths}
extra = {'version', 'saved', 'peerVolume', 'overlay'}
sub = {p.split('.')[2] for p in paths if p.count('.') == 2}
bad = []
for k in sorted(used - top - extra - sub - {'enabled','hotkey','opacity','scale','compact','screen','x','y'}): bad.append('key used by NodeBackend but not in the schema: ' + k)
for k in sorted(top - used): bad.append('schema key never used by NodeBackend: ' + k)
for k in sorted(sub - used): bad.append('overlay sub-key in schema but not used by NodeBackend: ' + k)
if ovl - {'gaming', 'voice'}: bad.append('unexpected overlay windows: ' + ', '.join(sorted(ovl)))
print('\n'.join(bad) if bad else 'settings keys: OK (%d top-level, %d overlay sub-keys)' % (len(top), len(sub)))
sys.exit(1 if bad else 0)
