#!/usr/bin/env python3
"""Writes src/naomi2/jis0208.inc: each Unicode letter JIS X 0208 has (the kana, signs, full-width letters and kanji of
the game's EUC-JP font) with its two EUC bytes, in Unicode order, from Python's own euc_jp codec.
   python3 tools/gen_jis0208.py > src/naomi2/jis0208.inc"""
rows = []
for c in range(0x80, 0x10000):
    if 0xD800 <= c < 0xE000:
        continue
    try:
        b = chr(c).encode("euc_jp")
    except UnicodeEncodeError:
        continue
    if len(b) == 2 and b[0] >= 0xA1 and b[1] >= 0xA1:   # (JIS X 0208 only: not the half-width kana, nor JIS X 0212)
        rows.append((c, b[0] << 8 | b[1]))
print("// JIS X 0208 by Unicode: {unicode, EUC-JP}, in order (tools/gen_jis0208.py). %d letters." % len(rows))
for i in range(0, len(rows), 8):
    print("".join("{0x%04X,0x%04X}," % r for r in rows[i:i + 8]))
