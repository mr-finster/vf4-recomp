#!/bin/bash
# Fighters switched quickly in Customize: each shown is the one asked for, in its own textures, whenever the switch before
# was cut short (23 Dec, issue 31: Pai kept on the screen with parts of the next one's textures). Final Tuned, no window:
# Pai, then a fighter plain and MS later in colours, for several MS; each first picture the same byte for byte as with
# nothing cut short. Before a release (docs/RELEASE.md); about a minute.
#
#   tools/mac/customize-switch.sh ROMS OUT [VF4PREVIEW]
set -u
ROMS=${1:?the roms folder}; OUT=${2:?the output folder}; P=${3:-"$(cd "$(dirname "$0")/../.." && pwd)/build/bin/vf4preview"}
rm -rf "${OUT:?}"; mkdir -p "$OUT"
export VF4PREVIEW_FIRST=1 VF4PREVIEW_ALONE=1 VF4PREVIEW_STAGE=16 VF4PREVIEW_SCALE=1
L=(5:0 1:0); for x in 1 0 8 9 2 11 3 14; do L+=(5:0 "$x:0:0,0,0,0,3,3,3,3,0,0"); done
"$P" "$ROMS/vf4tuned.zip" "$OUT/whole" "${L[@]}" > "$OUT/whole.txt" 2>&1
for ms in 130 160 190 220 250 300; do VF4PREVIEW_CUT=$ms "$P" "$ROMS/vf4tuned.zip" "$OUT/$ms" "${L[@]}" > "$OUT/$ms.txt" 2>&1 & done; wait
n=0; bad=0
for ms in 130 160 190 220 250 300; do for i in $(seq 0 $((${#L[@]} - 1))); do
  n=$((n + 1)); cmp -s "$OUT/whole/r$i.ppm" "$OUT/$ms/r$i.ppm" || { bad=$((bad + 1)); echo "  cut at $ms ms: ${L[$i]} isn't as it should be ($OUT/$ms/r$i.ppm)"; }
done; done
[ $n = 108 ] && [ $bad = 0 ] && { echo "CUSTOMIZE SWITCH PASSED ($n pictures)"; exit 0; }
echo "CUSTOMIZE SWITCH FAILED ($bad of $n)"; exit 1
