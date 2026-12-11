#!/bin/bash
# Final Tuned's own item awards, offline (docs/UNLOCKS.md, docs/ITEMS-RESEARCH.md): a forced arcade mission, headless.
# Player 1's card (Akira) carries three items and 2 coins (Vf4Card::items), on free play (Play style PC's); the
# mission picker's network and free-play tests are skipped and ticket_get made 100 (vf4_missions_patch); then, as tests only (vf4shot's VF4_POKE): every stage's mission chance made certain,
# the game's debug pair set to mission 29 ("win the match") and that mission's prize made the Excellent mission's (an
# item, Akira's 11). The scripted run wins the first two fights. Passes when the card holds the items and coins as
# made, the game gives item 11 after the first fight and 500 G after the second (the item owned), both read back
# ("award ..."), and without the patch no mission comes up. Then a whole challenge run (the route's first each stage,
# Punch pressed now and then, all eight lost: rank C), its coin's chance table made 2.0 everywhere (with ticket_get 100:
# certain): the card's coin count goes from 1 to 2 and is read back. And the forced mission twice more: the profile
# reset mid-credit (Progress > Reset progress) gives nothing back, neither what the card held nor the mission's item;
# another profile picked mid-credit and back again: the item goes to the card's own profile, the other's items never.
#   tools/test/awards.sh [vf4tuned.zip] [vf4shot]   (defaults: ~/Downloads/vf4-roms/vf4tuned.zip, build/bin/vf4shot)
# About six minutes: runs of 10,000, 1,500, 45,000 and twice 6,000 fields.
set -u
cd "$(dirname "$0")/../.."
ROM=${1:-$HOME/Downloads/vf4-roms/vf4tuned.zip}
SHOT=${2:-build/bin/vf4shot}
OUT=build/test-awards
rm -rf "$OUT"
mkdir -p "$OUT"
[ -f "$ROM" ] || { echo "no $ROM" >&2; exit 2; }
POKES=2A0658=1,2A0654=1D,19BD24=9
for i in $(seq 0 11); do POKES=$POKES,$(printf %X $((0x1998F8 + 4 * i)))=8000; done
run() {   # fields, missions on (1) or not, an extra setting (NAME=VALUE) or none
	env ${3:-} SDL_AUDIO_DRIVER=dummy VF4_FREE_PLAY=1 VF4_CARDS="AWARDS,TEST,1,0,0" VF4_CARD_ITEMS="0:5,6,95:2" ${2:+VF4_MISSIONS=1} VF4_POKE=$POKES \
	VF4_PEEK=37E8BE:8,37E8CE:2,2A068C:4,370BC0:4,2A0134:4 "$SHOT" --game "$ROM" --fields "$1" --every 100000 --out "$OUT" \
	--script tools/scripts/coin-akira.txt --rec 2>&1
}
run 10000 1 > "$OUT/on.txt"
run 1500 "" > "$OUT/off.txt"
run 6000 1 VF4_CARD_RESET=3000 > "$OUT/reset.txt"
run 6000 1 VF4_CARD_SWAP=3000,5600 > "$OUT/swap.txt"
python3 - "$OUT/challenge.txt" <<'PY'
import sys
lines = [l for l in open("tools/scripts/coin-akira.txt") if l.startswith("#") or int(l.split()[0]) < 940]   # (coin, Akira)
lines += ["1300 1303 R -\n", "1340 1343 P -\n"]   # (Challenge mode)
lines += [f"{f} {f + 3} P -\n" for f in range(1500, 45000, 40)]
open(sys.argv[1], "w").writelines(lines)
PY
CHANCE=""
for i in $(seq 0 39); do CHANCE=$CHANCE$(printf %X $((0x19C0B0 + 4 * i)))=40000000,; done
env SDL_AUDIO_DRIVER=dummy VF4_FREE_PLAY=1 VF4_CARDS="AWARDS,TEST,1,0,0" VF4_CARD_ITEMS="0:5:1" VF4_MISSIONS=1 VF4_POKE=${CHANCE%,} \
	VF4_PEEK=37E8CE:2 "$SHOT" --game "$ROM" --fields 45000 --every 1000000 --out "$OUT" --script "$OUT/challenge.txt" --rec > "$OUT/challenge-run.txt" 2>&1
fail=0
check() { if grep -qE "$2" "$OUT/$1"; then echo "ok    $3"; else echo "FAIL  $3"; fail=1; fi; }
check on.txt '^peek [0-9]+ 37E8BE: 0300004000000000' "the card holds the profile's items (5, 6, 95)"
check on.txt '^peek [0-9]+ 37E8CE: 1200' "and its 2 coins"
check on.txt '^peek [0-9]+ 370BC0: 01000000' "on free play"
check on.txt '^peek [0-9]+ 2A0134: 64000000' "ticket_get 100"
check on.txt '^peek [0-9]+ 2A068C: 1D000000' "the forced mission comes up"
check on.txt '^award [0-9]+ player 1 fighter 0: items 11 coins -1 money 0 profile 0$' "its item (11) read back"
check on.txt '^award [0-9]+ player 1 fighter 0: items coins -1 money 500 profile 0$' "then 500 G, the item owned"
check reset.txt '^award [0-9]+ player 1 fighter 0: items 11 coins -1 money 0 profile 0 \(dropped: reset since\)$' "reset mid-credit: the mission's item dropped"
if grep -qE '^award .*items [0-9 ]*\b(5|6|95)\b' "$OUT/reset.txt"; then echo "FAIL  reset mid-credit: the card's old items came back"; fail=1; else echo "ok    reset mid-credit: the card's old items not given back"; fi
check swap.txt '^award [0-9]+ player 1 fighter 0: items 11 coins -1 money 0 profile 0$' "another profile mid-credit: the item to the card's own"
if grep -qE '^award .*items [0-9 ]*\b(32|161)\b' "$OUT/swap.txt"; then echo "FAIL  another profile mid-credit: its items leaked"; fail=1; else echo "ok    another profile mid-credit: none of its items"; fi
check challenge-run.txt '^peek [0-9]+ 37E8CE: 0A00' "challenge: the card holds 1 coin"
check challenge-run.txt '^award [0-9]+ player 1 fighter 0: items coins 2 money 0 profile 0$' "challenge: the run's coin read back (2)"
if grep -qE '^peek [0-9]+ 2A068C: 1D000000' "$OUT/off.txt"; then echo "FAIL  no mission without the patch"; fail=1; else echo "ok    no mission without the patch"; fi
rm -f "$OUT"/*.ppm
echo "awards: $([ $fail = 0 ] && echo "the game's own awards read back" || echo FAILED)"
exit $fail
