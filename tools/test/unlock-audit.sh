#!/bin/bash
# Every unlock has a way to it (docs/UNLOCKS.md): each version's item lists read from the game (tools/vf4preview,
# VF4PREVIEW_LIST=all: the same lists Customize shows and a won match draws from), then checked: every playable
# fighter's items have a number earned mode can hold (1-255) and a name, no item is in two places, Dural (who can't
# earn) has none, Final Tuned keeps every Evolution item at its number, and each version's cart and disc have the
# same lists. Prints the items each fighter can earn on each version and the wins that takes.
#   tools/test/unlock-audit.sh [ROM folder] [vf4preview]   (defaults: ~/Downloads/vf4-roms, build/bin/vf4preview)
# About 40 s; two versions at a time.
set -u
cd "$(dirname "$0")/../.."
ROMS=${1:-$HOME/Downloads/vf4-roms}
PREVIEW=${2:-build/bin/vf4preview}
OUT=build/test-unlocks
mkdir -p "$OUT"
sets=()
for s in vf4tuned vf4evo vf4evoct vf4 vf4cart; do [ -f "$ROMS/$s.zip" ] && sets+=("$s"); done
[ ${#sets[@]} -gt 0 ] || { echo "no VF4 sets in $ROMS" >&2; exit 2; }
one() { mkdir -p "$OUT/$1"; VF4PREVIEW_LIST=all VF4PREVIEW_FIRST=1 "$PREVIEW" "$ROMS/$1.zip" "$OUT/$1" 0:0 > "$OUT/$1/list.txt" 2>&1; }
for ((i = 0; i < ${#sets[@]}; i += 2)); do
	one "${sets[i]}" &
	[ -n "${sets[i+1]:-}" ] && one "${sets[i+1]}" &
	wait
done
python3 - "$OUT" "${sets[@]}" <<'PY'
import re, sys
out, sets = sys.argv[1], sys.argv[2:]
names = set()
for line in open("src/host/item_names.inc", encoding="utf-8"):
    m = re.match(r'\{(\d+), (\d+), "', line)
    if m: names.add((int(m[1]), int(m[2])))
FN = ["Akira", "Sarah", "Lau", "Shun", "Jeffry", "Pai", "Jacky", "Kage", "Lion", "Wolf", "Aoi", "Lei-Fei", "Vanessa", "Dural", "Goh", "Brad"]
lists = {}
for s in sets:
    d = {}
    for line in open(f"{out}/{s}/list.txt"):
        m = re.match(r"items (\d+) place (\d+):(.*)", line)
        if m: d[(int(m[1]), int(m[2]))] = [int(x) for x in m[3].split()]
    if not d: print(f"FAIL  {s}: no item lists (see {out}/{s}/list.txt)"); sys.exit(1)
    lists[s] = d
def pool(s, f): return [i for k in range(4) for i in lists[s].get((f, k), [])]
# the rank thresholds (src/host/unlocks.cpp's step): 2 a kyu rank, then 4, 6, ... from 1st dan
starts = [0]
for r in range(30): starts.append(starts[-1] + (2 if r < 10 else 4 + 2 * (r - 10)))
def rank_of(p): return max(r for r in range(31) if starts[r] <= p)
def wins_for(n, per_win):   # wins until the items (one a win, one a new rank) reach n
    w = items = 0
    while items < n:
        w += 1
        items += 1 + rank_of(w * per_win) - rank_of((w - 1) * per_win)
    return w
issues = []
print("items each fighter can earn, and the wins it takes against a person / the computer")
print("fighter  " + "".join(s.rjust(16) for s in sets))
for f in range(16):
    cells = []
    for s in sets:
        n = len(set(pool(s, f)))
        cells.append((f"{n} ({wins_for(n, 2)}/{wins_for(n, 1)})" if n else "-").rjust(16))
    print(FN[f].ljust(9) + "".join(cells))
for s in sets:
    for f in range(16):
        p = pool(s, f)
        if f == 13 and p: issues.append(f"{s}: Dural has {len(p)} items, and Dural's matches don't count")
        if len(p) != len(set(p)): issues.append(f"{s}: {FN[f]} has an item in two places")
        for i in p:
            if not 1 <= i <= 255: issues.append(f"{s}: {FN[f]} item {i} out of earned mode's range")
            if (f, i) not in names: issues.append(f"{s}: {FN[f]} item {i} has no name")
for f in range(16):
    if "vf4evo" in lists and "vf4tuned" in lists and set(pool("vf4evo", f)) - set(pool("vf4tuned", f)):
        issues.append(f"{FN[f]}: Evolution items missing on Final Tuned")
    for a, b in (("vf4evo", "vf4evoct"), ("vf4", "vf4cart")):
        if a in lists and b in lists and set(pool(a, f)) != set(pool(b, f)):
            issues.append(f"{FN[f]}: {a} and {b} have different lists")
for i in issues: print("FAIL  " + i)
print("unlock-audit: " + ("FAILED" if issues else "every unlock has a way to it"))
sys.exit(1 if issues else 0)
PY
