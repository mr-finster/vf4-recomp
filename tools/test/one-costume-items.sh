#!/bin/bash
# The items only one costume has a model for (the game's table, vf4_custom_items and vf4_items_not_on): each is
# listed, changes the preview's picture on one costume alone (from four sides: some sit on one side of the fighter),
# and that costume is the one the not-on list leaves.
#   tools/test/one-costume-items.sh GAME.zip OUT    (Final Tuned or Evolution's disc; about ten minutes)
set -u
G=${1:?the game}; O=${2:?the output folder}; R=$(cd "$(dirname "$0")/../.." && pwd); mkdir -p "$O"
VF4PREVIEW_NOT_ON=1 VF4PREVIEW_LIST=all VF4PREVIEW_FIRST=1 "$R/build/bin/vf4preview" "$G" "$O/x" 0:0 > "$O/list.txt" 2>/dev/null
fail=0; seen=0
for f in $(seq 0 15); do
  both=$( { for L in A B; do /usr/bin/grep -E "^fighter $f costume $L:" "$O/list.txt" | sed 's/.*not on it://'; done; } | tr ' ' '\n' | /usr/bin/grep -E '^[0-9]+$' | sort -n | uniq)
  [ -n "$both" ] || continue
  /usr/bin/grep -E "^fighter $f costume .*\.\.\.$" "$O/list.txt" > /dev/null && { echo "fighter $f: the list is cut short"; fail=1; }
  for it in $both; do place=$(/usr/bin/grep -E "^items $f place [0-3]:.* $it( |$)" "$O/list.txt" | sed -E 's/^items [0-9]+ place ([0-3]).*/\1/' | head -1)
    [ -n "$place" ] || { echo "fighter $f item $it: not on a costume, and in no list"; fail=1; continue; }
    eval "pl_$it=$place"; done
  for c in 0 1; do args=("$f:$c"); for it in $both; do eval "p=\$pl_$it" 2>/dev/null; [ -n "${p:-}" ] || continue
      sl=(0 0 0 0); sl[$p]=$it; args+=("$f:$c:${sl[0]},${sl[1]},${sl[2]},${sl[3]}"); done
    for yaw in 20 110 200 290; do d="$O/f${f}_c${c}_y$yaw"; mkdir -p "$d"
      VF4PREVIEW_CAMERA="$yaw,2.8,0" VF4PREVIEW_FIRST=1 "$R/build/bin/vf4preview" "$G" "$d" "${args[@]}" > /dev/null 2>&1; done
  done
  n=1
  for it in $both; do eval "p=\$pl_$it" 2>/dev/null; [ -n "${p:-}" ] || continue; res=""; shows=0
    for c in 0 1; do m=0; for yaw in 20 110 200 290; do d="$O/f${f}_c${c}_y$yaw"
        px=$(magick compare -metric AE -fuzz 2% "$d/r0.ppm" "$d/r$n.ppm" null: 2>&1 | awk '{print int($1)}'); [ "${px:-0}" -gt $m ] && m=$px; done
      L=A; [ $c = 1 ] && L=B; no=0
      /usr/bin/grep -E "^fighter $f costume $L:" "$O/list.txt" | sed 's/.*not on it://' | /usr/bin/grep -qE " $it( |$)" && no=1
      res="$res  $L ${m} px$([ $no = 1 ] && echo ' (not on)')"; [ $m -gt 0 ] && shows=$((shows+1))
      { [ $m -gt 0 ] && [ $no = 1 ]; } && fail=1; { [ $m = 0 ] && [ $no = 0 ]; } && fail=1
    done; [ $shows = 1 ] || fail=1; seen=$((seen+1)); echo "fighter $f item $it:$res"; n=$((n+1)); unset "pl_$it"
  done
done
[ $seen -gt 0 ] || fail=1
[ $fail = 0 ] && { echo "ONE-COSTUME ITEMS PASSED ($seen items)"; exit 0; }
echo "ONE-COSTUME ITEMS FAILED"; exit 1
