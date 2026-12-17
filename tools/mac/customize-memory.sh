#!/bin/bash
# Customize's memory given back: the game started hidden, Customize opened for 40 s and closed, the game played on
# for 80 s; the log's memory line (the program's own, MB) read before Customize, in it, and at the end. Run twice:
# as it is (the boards let go as the menu closes), and with VF4PLAY_NO_REST=1 (kept, as before 12 Dec: over 5 GB to
# the end). Before a release
# (on its Colors page: the swatches' board is only there since rc7)
# (docs/RELEASE.md): PASSED when the first run ends under 2.4 GB and the second, the canary, stays over 2.9 GB (3 and 3.8 till 16 Dec,
# when Customize was made cheap: 1.5 and 3.6 read).
#
#   tools/mac/customize-memory.sh ROMS OUT [GAME]      (GAME: vf4tuned by default)
set -u
ROMS=${1:?the roms folder}; OUT=${2:?the output folder}; G=${3:-vf4tuned}; B="$(cd "$(dirname "$0")/../.." && pwd)/build/bin/vf4play"
run() {   # name, extra environment
  local D="$OUT/$1"; rm -rf "$D"; mkdir -p "$D"; printf 'roms = %s/\n' "$ROMS" > "$D/settings.ini"
  (cd "$D" && exec env $2 VF4_DATA="$D" VF4PLAY_HIDDEN=1 VF4PLAY_NO_DIALOGS=1 SDL_AUDIO_DRIVER=dummy VF4PLAY_SIZE=1280x720 VF4PLAY_TEST_MS=1 VF4PLAY_TEST_MEMORY_LINE=1 \
     VF4PLAY_KEYS="Escape@30000,Down@30400,Down@30700,Down@31000,Down@31300,Return@31800,Down@32400,Down@32700,Down@33000,Down@33300,Return@33600,Escape@70000,Escape@71000" \
     "$B" --game "$ROMS/$G.zip" --fields 6600 > out.txt 2>&1) &
  local P=$! i; for i in $(seq 1 200); do kill -0 $P 2>/dev/null || break; sleep 1; done; kill $P 2>/dev/null; wait $P 2>/dev/null
  local m; m=$(grep -a "^memory:" "$D/log.txt" | awk '{print $2}')
  BEFORE=$(echo "$m" | sed -n 25p); IN=$(echo "$m" | sed -n 65p); END=$(echo "$m" | tail -1)
  echo "$1: before Customize $BEFORE MB, in it $IN MB, at the end $END MB ($(grep -ac 'board let go' "$D/log.txt") boards let go; $(grep -ac 'quitting: done' "$D/log.txt") clean quit)"
}
run given-back ""; A=$END; run kept VF4PLAY_NO_REST=1; K=$END
if [ "${A:-99999}" -lt 2400 ] && [ "${K:-0}" -gt 2900 ]; then echo "CUSTOMIZE MEMORY PASSED"; else echo "CUSTOMIZE MEMORY FAILED"; exit 1; fi
