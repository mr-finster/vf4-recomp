#!/bin/bash
# A long sitting, hidden: the game left playing its attract for MINUTES, Customize opened for half a minute every two
# and a half (the fighter changed, the menu closed again), and the log's memory line read through it. What a short
# test never shows: memory that climbs a little with every use (13 Dec: six uses looked level, a slow climb couldn't
# be told from none). Before a release (docs/RELEASE.md); half an hour by default.
#
#   tools/mac/soak.sh ROMS OUT [MINUTES] [GAME]
#
# PASSED when the game is still running at the end, quits cleanly, and the memory at rest (the least in the 40 s before each
# Customize) in the last third of the sitting is no more than CLIMB_MB (400) over the first third's.
set -u
ROMS=${1:?the roms folder}; OUT=${2:?the output folder}; MIN=${3:-30}; G=${4:-vf4tuned}; CLIMB_MB=${CLIMB_MB:-400}
B="$(cd "$(dirname "$0")/../.." && pwd)/build/bin/vf4play"
rm -rf "$OUT"; mkdir -p "$OUT"; printf 'roms = %s/\n' "$ROMS" > "$OUT/settings.ini"
N=$(( (MIN * 60 - 60) / 150 )); [ $N -lt 3 ] && N=3
K=""; for i in $(seq 0 $((N - 1))); do t=$((40000 + i * 150000))
  K="$K,Escape@$t,Down@$((t+400)),Down@$((t+700)),Down@$((t+1000)),Down@$((t+1300)),Return@$((t+1800)),E@$((t+8000)),Right@$((t+12000)),E@$((t+16000)),Down@$((t+20000)),Q@$((t+24000)),Escape@$((t+30000)),Escape@$((t+31000))"; done
END=$((40 + N * 150 + 20))
(cd "$OUT" && exec env VF4_DATA="$OUT" VF4PLAY_HIDDEN=1 VF4PLAY_NO_DIALOGS=1 SDL_AUDIO_DRIVER=dummy VF4PLAY_SIZE=1280x720 VF4PLAY_TEST_MS=1 VF4PLAY_TEST_MEMORY_LINE=1 \
  VF4PLAY_KEYS="${K#,}" "$B" --game "$ROMS/$G.zip" --fields $((END * 60)) > out.txt 2>&1) & P=$!
alive=1; for i in $(seq 1 $((END + 90))); do kill -0 $P 2>/dev/null || { alive=0; break; }; sleep 1; done
[ $alive = 1 ] && kill $P 2>/dev/null; wait $P 2>/dev/null
grep -a "^memory:" "$OUT/log.txt" | awk '{print $2}' > "$OUT/memory.txt"
# (the least of the 40 s before each use: what a scene holds for a while comes and goes by hundreds of MB, and one
# reading took a scene's for a climb, 13 Dec; what's never given back lifts the least too)
# (from the second use on: the first is 30 s in, the game still starting, a reading far under every other)
rest=""; for i in $(seq 1 $((N - 1))); do e=$((30 + i * 150)); b=$((e > 40 ? e - 40 : 1)); v=$(sed -n "${b},${e}p" "$OUT/memory.txt" | sort -n | head -1); [ -n "$v" ] && rest="$rest $v"; done
echo "memory at rest before each use of Customize from the second of $N, MB:$rest"
r=$(echo $rest | tr ' ' '\n' | awk '{a[NR]=$1} END{n=NR; t=int(n/3); if(t<1)t=1; for(i=1;i<=t;i++) f+=a[i]; for(i=n-t+1;i<=n;i++) l+=a[i]; printf "%d %d %d", f/t, l/t, l/t-f/t}')
set -- $r; first=${1:-0}; last=${2:-0}; climb=${3:-99999}
quit=$(grep -ac 'quitting: done' "$OUT/log.txt"); crash=$(grep -ac '^crash' "$OUT/log.txt"); let_go=$(grep -ac "board let go" "$OUT/log.txt")
echo "the first third's $first MB, the last third's $last MB: $climb MB over; $let_go boards let go; clean quits $quit; crash lines $crash; the most in the sitting $(sort -n "$OUT/memory.txt" | tail -1) MB"
if [ "$quit" = 1 ] && [ "$crash" = 0 ] && [ "$climb" -le "$CLIMB_MB" ] && [ "$first" -gt 0 ]; then echo "SOAK PASSED ($MIN minutes)"; else echo "SOAK FAILED (the log in $OUT)"; exit 1; fi
