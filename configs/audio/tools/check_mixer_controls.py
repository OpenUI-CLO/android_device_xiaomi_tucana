#!/usr/bin/env python3
# OpenUI (h4-3b): checks the active <ctl> lines of a mixer_paths XML against the kernel SOURCE.
# It is a heuristic, not the phone: a control "exists" if its name is a string literal of the
# audio drivers, or if it splits in "<widget> <kcontrol>" with both halves being literals (DAPM
# mixers and switches). Names built with macros are not found and are listed as "not
# confirmed": those are the ones to look for on the phone (tinymix -D 0 | grep).
#
# Use:  check_mixer_controls.py <mixer_paths.xml> <kernel dir> [more source dirs/files...]
import os
import re
import sys

xml, kernel = sys.argv[1], sys.argv[2]
srcs = [kernel + '/techpack/audio/asoc', kernel + '/techpack/audio/dsp',
        kernel + '/sound/soc/codecs/tfa98xx.c'] + sys.argv[3:]
lit = set()
STR = re.compile(r'"((?:[^"\\\n]|\\.)*)"')
def feed(p):
    try:
        t = open(p, encoding='utf-8', errors='replace').read()
    except OSError:
        return
    for m in STR.finditer(t):
        lit.add(m.group(1))
for s in srcs:
    if os.path.isdir(s):
        for d, _, fs in os.walk(s):
            for f in fs:
                if f.endswith(('.c', '.h')):
                    feed(os.path.join(d, f))
    else:
        feed(s)

def known(name):
    if name in lit:
        return True
    parts = name.split(' ')
    for i in range(1, len(parts)):
        if ' '.join(parts[:i]) in lit and ' '.join(parts[i:]) in lit:
            return True
    return False

CTL = re.compile(r'^\s*<ctl name="([^"]*)".*?value="([^"]*)"')
PATH_OPEN = re.compile(r'^\s*<path name="([^"]*)"\s*>')
cur = None
missing = {}   # name -> set(paths)
values = {}
total = set()
for l in open(xml, encoding='utf-8'):
    if l.lstrip().startswith('<!--'):
        continue
    m = PATH_OPEN.match(l)
    if m and cur is None:
        cur = m.group(1); continue
    if '</path>' in l:
        cur = None; continue
    m = CTL.match(l)
    if not m:
        continue
    name, value = m.group(1), m.group(2)
    total.add(name)
    if not known(name):
        missing.setdefault(name, set()).add(cur or '(default values)')
    elif not re.match(r'^-?\d+$', value) and value not in lit:
        values.setdefault((name, value), set()).add(cur or '(default values)')
print('controls in active lines: %d; found in the kernel source: %d; not confirmed: %d'
      % (len(total), len(total) - len(missing), len(missing)))
print('== controls not confirmed in the source')
for n in sorted(missing):
    ps = sorted(missing[n])
    print('  %-44s %s' % (n, ', '.join(ps[:4]) + (' ...' if len(ps) > 4 else '')))
print('== enum values not confirmed in the source (control found)')
for (n, v) in sorted(values):
    ps = sorted(values[(n, v)])
    print('  %-44s = %-18s %s' % (n, v, ', '.join(ps[:3]) + (' ...' if len(ps) > 3 else '')))
