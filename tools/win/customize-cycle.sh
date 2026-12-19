#!/bin/bash
# The Windows package's Customize, under Wine: opened and closed, the game played on between, and every one of its
# boards seen to end. Before a release (docs/RELEASE.md), on the package to be released.
#
# Why: rc3 and rc4 froze on Windows after Customize ("Not Responding", closed from the task manager; 14 Dec). Each of
# Customize's boards (the preview's, the swatches') has a thread of its own, and on Windows that thread never ended:
# its lighting helpers were joined by a thread_local's destructor, which there never returns. Every check of Customize
# (its memory, the soak) ran the Mac's build, where the thread ends and the boards draw through another rasterizer;
# the Windows package was only ever started and left to play. A freeze leaves no line, so the testers' logs just
# stopped and were read as crashes for two days. This runs what the players run, and looks at what a freeze leaves.
#
#   tools/win/customize-cycle.sh PACKAGE.zip ROMS OUT [canary]
#     PACKAGE.zip the Windows package (build/win/VirtuaFighter4Recomp-windows.zip); ROMS the folder with the games'
#     zips; OUT a folder for the run (made again).
#     canary: the same with the fix taken out (VF4PLAY_TEST_NO_THREAD_END=1): it must FAIL, or this check sees nothing.
#
# Customize's Colors page (the swatches' board starts there alone, rc7), three ways of leaving, twice each, 60 s a turn:
#   a. left with a swatch set half made (the board stopped at once);
#   b. left after the swatches' board has gone idle and been let go by itself (VF4PLAY_TEST_SWATCH_IDLE_S=3);
#   c. the fighter changed, then left.
# PASSED when: every close has its "preview's board let go"; every "swatches: letting the board go" has its "the board
# let go"; no "freeze:", "preview end: ... hasn't ended", "crash" or "exit:" line; the game's fields went on to the end
# (it was still drawing after the last close); and it quit by itself with "quitting: done".
# (silent: the settings' volumes 0 as well as SDL's dummy sound driver, which Wine's build played through anyway, 15 Dec)
set -u
PKG=${1:?the Windows package}; ROMS=${2:?the roms folder}; OUT=${3:?the output folder}; CANARY=${4:-}
command -v wine > /dev/null || { echo "CUSTOMIZE CYCLE FAILED: no wine"; exit 1; }
rm -rf "${OUT:?}"; mkdir -p "$OUT"; (cd "$OUT" && unzip -q "$PKG") || { echo "CUSTOMIZE CYCLE FAILED: the package didn't unpack"; exit 1; }
EXE=$(find "$OUT" -maxdepth 2 -name "*.exe" | head -1); [ -n "$EXE" ] || { echo "CUSTOMIZE CYCLE FAILED: no program in the package"; exit 1; }
DIR=$(dirname "$EXE"); mkdir -p "$DIR/data"; printf 'roms = Z:%s/\nvolume = 0\nmusic_volume = 0\n' "$ROMS" > "$DIR/data/settings.ini"
# (to Colors whatever page Customize was left on, it opens there again: down to the last, two up)
N=6; TURN=60000; K=""
for i in $(seq 0 $((N - 1))); do t=$((30000 + i * TURN))
  open="Escape@$t,Down@$((t+400)),Down@$((t+700)),Down@$((t+1000)),Down@$((t+1300)),Return@$((t+1800)),Down@$((t+2400)),Down@$((t+2600)),Down@$((t+2800)),Down@$((t+3000)),Down@$((t+3200)),Down@$((t+3400)),Up@$((t+3700)),Up@$((t+3900)),Return@$((t+4200))"
  case $((i % 3)) in
    0) K="$K,$open,Escape@$((t+9000)),Escape@$((t+10000))";;                       # (a) half made
    1) K="$K,$open,Escape@$((t+50000)),Escape@$((t+51000))";;                      # (b) idle, let go by itself, then left
    2) K="$K,$open,E@$((t+6000)),E@$((t+9000)),Escape@$((t+14000)),Escape@$((t+15000))";;   # (c) fighters changed
  esac
done
FIELDS=$(( (30 + N * TURN / 1000 + 15) * 60 ))
X="X=1"; [ "$CANARY" = canary ] && X="VF4PLAY_TEST_NO_THREAD_END=1"
WAS=" $(pgrep -f "$(basename "$EXE")" | tr '\n' ' ')"   # (those open already: never closed below)
(cd "$DIR" && exec env $X VF4PLAY_TEST_SWATCH_IDLE_S=3 VF4_DATA="$PWD/data" VF4PLAY_HIDDEN=1 VF4PLAY_NO_DIALOGS=1 SDL_AUDIO_DRIVER=dummy \
  VF4PLAY_TEST_MS=1 VF4PLAY_KEYS="${K#,}" WINEDEBUG=-all wine "$(basename "$EXE")" --game "Z:$ROMS/vf4tuned.zip" --fields $FIELDS > out.txt 2>&1) & P=$!
LIMIT=$((FIELDS / 60 + 400)); alive=1   # (the game's fields stand still while Customize is open)
for i in $(seq 1 $LIMIT); do kill -0 $P 2>/dev/null || { alive=0; break; }; sleep 1; done
[ $alive = 1 ] && { kill $P 2>/dev/null; for q in $(pgrep -f "$(basename "$EXE")"); do case "$WAS" in *" $q "*) ;; *) kill $q 2>/dev/null;; esac; done; }; wait $P 2>/dev/null
L="$DIR/data/log.txt"; [ -f "$L" ] || { echo "CUSTOMIZE CYCLE FAILED: no log"; exit 1; }
c() { grep -ac "$1" "$L"; }
closes=$(c "the preview's board let go"); going=$(c 'swatches: letting the board go'); gone=$(c 'swatches: the board let go')
bad=$(grep -aciE '^freeze:|hasn.t ended after|^crash|^exit:' "$L"); quit=$(c 'quitting: done')
last=$(grep -a 'fields, ' "$L" | tail -1 | sed -E 's/.*\] ([0-9]+) fields.*/\1/'); last=${last:-0}
head -1 "$L" | cut -c1-90
echo "closed $closes of $N; the swatches' board let go $gone of $going; freeze, stuck, crash or exit lines $bad; fields $last of $FIELDS; quit by itself $quit; still running at the limit $alive"
ok=1; [ "$closes" -ge $N ] || ok=0; [ "$going" -ge 3 ] && [ "$gone" = "$going" ] || ok=0; [ "$bad" = 0 ] || ok=0
[ "$quit" = 1 ] && [ $alive = 0 ] || ok=0; [ "$last" -ge $((FIELDS - 700)) ] || ok=0
if [ "$CANARY" = canary ]; then
  [ $ok = 0 ] && { echo "canary: rc4's fault put back fails, as it must"; exit 0; }
  echo "CUSTOMIZE CYCLE CANARY PASSED WITH THE FAULT IN: this check sees nothing"; exit 1
fi
[ $ok = 1 ] && { echo "CUSTOMIZE CYCLE PASSED"; exit 0; }
grep -aE "^freeze:|preview end|swatches:|customize:" "$L" | tail -8 | cut -c1-140
echo "CUSTOMIZE CYCLE FAILED (the log in $DIR/data)"; exit 1
