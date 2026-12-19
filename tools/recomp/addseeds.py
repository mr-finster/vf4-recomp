#!/usr/bin/env python3
"""Adds `vf4run --rec --unmapped` files' seeds to a map made by mkmap.py (src/rec/*_map.cpp): code the recompiler had
no label for, run by the interpreter after field 1,100 (docs/step3-recompiler.md).

    tools/recomp/addseeds.py MAP.cpp "WHAT THE RUN WAS" UNMAPPED.txt [UNMAPPED.txt ...]

The RAM the BIOS keeps copying code into is left out (0C018000-0C01A000, 0C01E000-0C01F000), as mkmap.py --exclude's.
"""
import re
import sys

path, what, files = sys.argv[1], sys.argv[2], sys.argv[3:]
s = open(path).read()
m = re.search(r'(const u32 seeds\[\] = \{\n)(.*?)(\n\};)', s, re.S)
had = {int(x, 16) for x in re.findall(r'0x[0-9A-F]{8}', m[2])}
new = set()
for f in files:
    for line in open(f):
        a = int(line.split()[1], 16)
        if not (0x0C018000 <= a < 0x0C01A000 or 0x0C01E000 <= a < 0x0C01F000):
            new.add(a)
new -= had
every = sorted(had | new)
rows = ['\t' + ', '.join('0x%08X' % a for a in every[i:i + 8]) + ',' for i in range(0, len(every), 8)]
s = s[:m.start(2)] + '\n'.join(rows) + s[m.end(2):]
s = s.replace('#include "sh4_rec.h"', '// %s (%d seeds more).\n#include "sh4_rec.h"' % (what, len(new)), 1)
open(path, 'w').write(s)
print('%s: %d seeds had, %d more' % (path, len(had), len(new)))
