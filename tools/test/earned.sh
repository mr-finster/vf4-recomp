#!/bin/bash
# Items earned by playing, on every version found: two players coin up and fight at random (a script made here, the
# same every time) through 24,000 fields of each set, headless, with Game > Items set to earned. A version passes when
# its log has match results ("Items: ...") and its unlocks.ini has fighters with rank points and items. Each version's
# data folder is kept under build/test-earned/<set>/ (open it with VF4_DATA to look at Customize).
#   tools/test/earned.sh [ROM folder] [player]     (defaults: ~/Downloads/vf4-roms, build/bin/vf4play)
# Takes about 7 minutes a version at the game's own speed (sound on the dummy driver); two run at once.
set -u
cd "$(dirname "$0")/../.."
ROMS=${1:-$HOME/Downloads/vf4-roms}
PLAY=${2:-build/bin/vf4play}
OUT=build/test-earned
mkdir -p "$OUT"
python3 - "$OUT/mash.txt" <<'PY'
import random, sys
random.seed(4)
MOVES = ["P", "K", "G", "P,K", "P,G", "K,G", "U", "D", "L", "R", "D,P", "D,K", "R,P", "L,P", "R,K", "U,K", "D,R,P", "L,K", "-"]
lines = ["# both players: a coin and Start every 600 fields, random moves between (made by tools/test/earned.sh)"]
for f in range(600, 24000, 600):
    lines += [f"{f} {f+5} COIN COIN", f"{f+60} {f+65} START START", f"{f+300} {f+305} START START"]
for f in range(700, 24000, 12):
    lines.append(f"{f} {f+3} {random.choice(MOVES)} {random.choice(MOVES)}")
open(sys.argv[1], "w").write("\n".join(lines) + "\n")
PY
run() {
	local set=$1 d="$OUT/$1"
	rm -rf "${d:?}"
	mkdir -p "$d/data"
	printf 'all_items = 0\n' > "$d/data/settings.ini"
	VF4_DATA="$PWD/$d/data" VF4PLAY_HIDDEN=1 VF4PLAY_NO_DIALOGS=1 VF4PLAY_NO_LOG_FILE=1 SDL_AUDIO_DRIVER=dummy \
		SDL_JOYSTICK_HIDAPI=0 SDL_JOYSTICK_MFI=0 SDL_JOYSTICK_IOKIT=0 \
		"$PLAY" --game "$ROMS/$set.zip" --script "$OUT/mash.txt" --fields 24000 > "$d/log.txt" 2>&1
	local matches fighters
	matches=$(grep -c '^Items:' "$d/log.txt")
	fighters=$(grep -c '^fighter = ' "$d/data/unlocks.ini" 2>/dev/null || echo 0)
	if [ "$matches" -gt 0 ] && grep -q 'quitting: saved' "$d/log.txt" && \
		grep '^fighter = ' "$d/data/unlocks.ini" | awk '$5 > 0 && $8 !~ /^0+$/ { ok = 1 } END { exit !ok }'; then
		echo "pass  $set: $matches match results, $fighters fighters recorded"
	else
		echo "FAIL  $set: $matches match results, $fighters fighters recorded (see $d/log.txt)"
	fi
}
sets=()
for s in vf4evoct vf4evo vf4tuned vf4cart vf4; do [ -f "$ROMS/$s.zip" ] && sets+=("$s"); done
[ ${#sets[@]} -gt 0 ] || { echo "no VF4 sets in $ROMS" >&2; exit 2; }
for ((i = 0; i < ${#sets[@]}; i += 2)); do
	run "${sets[i]}" &
	[ -n "${sets[i+1]:-}" ] && run "${sets[i+1]}" &
	wait
done
