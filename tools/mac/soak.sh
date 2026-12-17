#!/bin/bash
# A long sitting, hidden: the game left playing its attract for MINUTES, Customize opened for half a minute every two
# and a half (the fighter changed, the menu closed again), and the log's memory line read through it. What a short
# test never shows: memory that climbs a little with every use (13 Dec: six uses looked level, a slow climb couldn't
# be told from none). Before a release (docs/RELEASE.md); half an hour by default.
#
#   tools/mac/soak.sh ROMS OUT [MINUTES] [GAME]
#
# PASSED when the game is still running at the end, quits cleanly, and the memory at rest in the last third of the sitting
# is no more than CLIMB_MB (300) over the first third's (the middle reading of each). At rest: the least between a close of
# Customize's and its next board, none of its boards alive.
#   tools/mac/soak.sh --judge LOG        (a log already made, judged again)
set -u
CLIMB_MB=${CLIMB_MB:-300}
# (none of its boards alive, each said as it starts and as it's let go. The middle one and not the mean:
# what a scene holds for a while comes and goes by a GB, and takes one reading with it)
judge() {
  awk -v lim="$CLIMB_MB" '/^memory:/{m=$2+0; if(on&&(!low||m<low))low=m; next}
    /the preview.s board let go/{closed=1; if(!sw){on=1; low=0; closed=0}; next}
    /swatches: the board let go/{sw=0; if(closed){on=1; low=0; closed=0}; next}
    /swatches: a board started/{sw=1}
    /^customize:/||/swatches: a board started/{if(on&&low)a[++n]=low; on=0; low=0; closed=0}
    function mid(b,t,  i,j,x,v){for(i=1;i<=t;i++)v[i]=a[b+i]; for(i=1;i<=t;i++)for(j=i+1;j<=t;j++)if(v[j]<v[i]){x=v[i];v[i]=v[j];v[j]=x}; return v[int((t+1)/2)]}
    END{if(on&&low)a[++n]=low; t=int(n/3); for(i=1;i<=n;i++)s=s" "a[i]; print "memory at rest after each of "n" uses of Customize, MB:"s
      if(t<1){print "too few uses to judge"; exit 1}
      f=mid(0,t); l=mid(n-t,t); print "the first third\047s "f" MB, the last third\047s "l" MB: "l-f" MB over (at most "lim")"; exit !(l-f<=lim)}' "$1"; }
[ "${1:-}" = --judge ] && { judge "$2"; exit; }
ROMS=${1:?the roms folder}; OUT=${2:?the output folder}; MIN=${3:-30}; G=${4:-vf4tuned}
B="$(cd "$(dirname "$0")/../.." && pwd)/build/bin/vf4play"
rm -rf "$OUT"; mkdir -p "$OUT"; printf 'roms = %s/\n' "$ROMS" > "$OUT/settings.ini"
N=$(( (MIN * 60 - 60) / 150 )); [ $N -lt 3 ] && N=3
K=""; for i in $(seq 0 $((N - 1))); do t=$((40000 + i * 150000))
  K="$K,Escape@$t,Down@$((t+400)),Down@$((t+700)),Down@$((t+1000)),Down@$((t+1300)),Return@$((t+1800)),Down@$((t+2400)),Down@$((t+2600)),Down@$((t+2800)),Down@$((t+3000)),Down@$((t+3200)),Down@$((t+3400)),Up@$((t+3700)),Up@$((t+3900)),Return@$((t+4200)),E@$((t+8000)),Right@$((t+12000)),E@$((t+16000)),Down@$((t+20000)),Q@$((t+24000)),Escape@$((t+30000)),Escape@$((t+31000))"; done
END=$((40 + N * 150 + 20))
(cd "$OUT" && exec env VF4_DATA="$OUT" VF4PLAY_HIDDEN=1 VF4PLAY_NO_DIALOGS=1 SDL_AUDIO_DRIVER=dummy VF4PLAY_SIZE=1280x720 VF4PLAY_TEST_MS=1 VF4PLAY_TEST_MEMORY_LINE=1 \
  VF4PLAY_KEYS="${K#,}" "$B" --game "$ROMS/$G.zip" --fields $((END * 60)) > out.txt 2>&1) & P=$!
alive=1; for i in $(seq 1 $((END + 90))); do kill -0 $P 2>/dev/null || { alive=0; break; }; sleep 1; done
[ $alive = 1 ] && kill $P 2>/dev/null; wait $P 2>/dev/null
grep -a "^memory:" "$OUT/log.txt" | awk '{print $2}' > "$OUT/memory.txt"
judge "$OUT/log.txt"; level=$?
quit=$(grep -ac 'quitting: done' "$OUT/log.txt"); crash=$(grep -ac '^crash' "$OUT/log.txt"); let_go=$(grep -ac "board let go" "$OUT/log.txt")
echo "$let_go boards let go; clean quits $quit; crash lines $crash; the most in the sitting $(sort -n "$OUT/memory.txt" | tail -1) MB"
if [ "$quit" = 1 ] && [ "$crash" = 0 ] && [ "$level" = 0 ]; then echo "SOAK PASSED ($MIN minutes)"; else echo "SOAK FAILED (the log in $OUT)"; exit 1; fi
