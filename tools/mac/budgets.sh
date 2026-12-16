#!/bin/bash
# What the game costs, measured, with a limit on each: the numbers a reading of the code doesn't see (13 Dec: Customize
# held 6 GB and gave none back, the sound was 10 dB over the other three games and cut off, a frame's cost decides what
# a rollback can afford). Before a release (docs/RELEASE.md). A limit passed is a FAIL: look, then fix or move the
# limit knowingly (they are this Mac's: an M-series; say so if they're run elsewhere).
#
#   tools/mac/budgets.sh ROMS OUT
#
#   1. Customize's memory given back (tools/mac/customize-memory.sh: under 2.4 GB after, its canary over 2.9 GB);
#   2. each version's level at the player's setting, 30 s of a fight: -15 LUFS, 1.5 either way (needs ffmpeg);
#   3. a frame of the rollback stress (vf4net --stress: two boards, every frame run again and compared), timed as
#      the 900 frames between a run of 300 and one of 1200: STEP_MS at most (32; 24.9 on an M4, 13 Dec);
#   4. a start: no game step over START_HITCH_MS (100) in its first 25 s, and under START_MB (2500) of memory then.
set -u
ROMS=${1:?the roms folder}; OUT=${2:?the output folder}
R="$(cd "$(dirname "$0")/../.." && pwd)"; STEP_MS=${STEP_MS:-32}; START_HITCH_MS=${START_HITCH_MS:-100}; START_MB=${START_MB:-2500}
rm -rf "$OUT"; mkdir -p "$OUT"; bad=0
say() { if [ "$2" = ok ]; then echo "ok    $1"; else echo "FAIL  $1"; bad=1; fi; }
# 1
m=$(bash "$R/tools/mac/customize-memory.sh" "$ROMS" "$OUT/cm" 2>&1 | tail -3)
echo "$m" | sed 's/^/      /'
say "Customize's memory given back" "$(echo "$m" | grep -q 'CUSTOMIZE MEMORY PASSED' && echo ok || echo no)"
# 2
if command -v ffmpeg > /dev/null; then
  for g in vf4tuned vf4evo vf4; do
    [ -f "$ROMS/$g.zip" ] || { echo "      ($g.zip not in $ROMS: not measured)"; continue; }
    (cd "$ROMS" && VF4_OUT_GAIN=player "$R/build/bin/vf4shot" --game $g.zip --script "$R/tools/scripts/coin-versus.txt" --from 2500 --fields 4300 --every 100000 --audio "$OUT/level.pcm" --out "$OUT/shots" > /dev/null 2>&1)
    l=$(ffmpeg -hide_banner -nostats -f s16le -ar 44100 -ac 2 -i "$OUT/level.pcm" -af ebur128 -f null - 2>&1 | grep -E "^ +I:" | tail -1 | awk '{print $2}')
    say "$g: a fight at ${l:-?} LUFS (-16.5 to -13.5)" "$(awk -v l="${l:-0}" 'BEGIN{exit !(l <= -13.5 && l >= -16.5)}' && echo ok || echo no)"
  done
  rm -rf "$OUT/level.pcm" "$OUT/shots"
else
  say "the versions' levels: no ffmpeg here to measure them" no
fi
# 3
now() { python3 -c 'import time; print(time.time())'; }
t0=$(now); "$R/build/bin/vf4net" --game "$ROMS/vf4tuned.zip" --stress --frames 300 > /dev/null 2>&1; t1=$(now)
"$R/build/bin/vf4net" --game "$ROMS/vf4tuned.zip" --stress --frames 1200 > "$OUT/stress.txt" 2>&1; t2=$(now)
s=$(grep -aq "all 1200 frames the same" "$OUT/stress.txt" && awk -v a="$t0" -v b="$t1" -v c="$t2" 'BEGIN{printf "%.1f", ((c - b) - (b - a)) / 900 * 1000}')
say "a frame of the rollback stress: ${s:-?} ms (at most $STEP_MS; the 900 frames between a run of 300 and one of 1200)" "$(awk -v s="${s:-99}" -v m="$STEP_MS" 'BEGIN{exit !(s <= m)}' && echo ok || echo no)"
# 4
D="$OUT/start"; mkdir -p "$D"; printf 'roms = %s/\n' "$ROMS" > "$D/settings.ini"
(cd "$D" && exec env VF4_DATA="$D" VF4PLAY_HIDDEN=1 VF4PLAY_NO_DIALOGS=1 SDL_AUDIO_DRIVER=dummy VF4PLAY_SIZE=1280x720 VF4PLAY_TEST_MEMORY_LINE=1 "$R/build/bin/vf4play" --game "$ROMS/vf4tuned.zip" --fields 100000 > out.txt 2>&1) & P=$!
sleep 25; kill $P 2>/dev/null; wait $P 2>/dev/null
h=$(grep -a "^hitch: field" "$D/log.txt" | sed -E 's/.*took ([0-9]+) ms.*/\1/' | sort -n | tail -1); mb=$(grep -a "^memory:" "$D/log.txt" | tail -1 | awk '{print $2}')
say "a start: its longest game step ${h:-0} ms (at most $START_HITCH_MS), ${mb:-?} MB after 25 s (at most $START_MB)" "$([ "${h:-0}" -le "$START_HITCH_MS" ] && [ "${mb:-99999}" -le "$START_MB" ] && echo ok || echo no)"
rm -rf "$D"
if [ $bad = 0 ]; then echo "BUDGETS PASSED"; else echo "BUDGETS FAILED"; exit 1; fi
