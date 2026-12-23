#!/bin/bash
# Pads coming and going in the game itself (virtual ones, SDL's), hidden and silent: who holds which, and a held button
# not let go when another pad comes. The rules alone: padseatstest.
#   tools/mac/pads-test.sh ROMS OUT [PROGRAM]
set -u
ROMS=${1:?the roms folder}; OUT=${2:?the output folder}; B=${3:-"$(cd "$(dirname "$0")/../.." && pwd)/build/bin/vf4play"}
rm -rf "${OUT:?}"; mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd); 
run() {   # NAME PADS SETTINGS WANTED (the last line said of the pads) [NOT-SAID]
  local D="$OUT/$1"; mkdir -p "$D"; printf "roms = $ROMS/\nlanguage = en\nvolume = 0\nmusic_volume = 0\n$3" > "$D/settings.ini"
  VF4_DATA="$D" VF4PLAY_HIDDEN=1 VF4PLAY_NO_DIALOGS=1 SDL_AUDIO_DRIVER=dummy SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS=1 VF4PLAY_TEST_PADS="$2" "$B" --game "$ROMS/vf4.zip" --fields 1100 > "$D/out.txt" 2>&1
  local last; last=$(grep -ah '^(test) pads' "$D"/log.txt "$D"/out.txt 2>/dev/null | tail -1 | tr -d '\r' | sed 's/^[^:]*: //')
  if [ "$last" = "$4" ] && ! { [ -n "${5:-}" ] && grep -aqF "$5" "$D/log.txt"; }; then echo "ok: $1: $last"; else echo "BAD: $1: $last (wanted: $4)"; fi
}
run held "A1+400,A1=420-9000,B1+450" "" "player 1 A1 (held), player 2 B1" "player 1 A1, player 2 B1" > "$OUT/held.said" &
run bluetooth-to-usb "A1+400,A1=420-430,A2+450,A1-480" "" "player 1 A2, player 2 none" > "$OUT/bluetooth-to-usb.said" &
run back-to-its-player "A1+400,B1+410,A1=420-430,B1=420-430,A1-450,A1+480" "" "player 1 A1, player 2 B1" > "$OUT/back-to-its-player.said" &
run one-playing "A1+400,B1+410,A1=420-430,A1-450" "" "player 1 B1, player 2 none" > "$OUT/one-playing.said" &
wait; cat "$OUT"/*.said; [ "$(cat "$OUT"/*.said | grep -c "^ok")" = 4 ] && echo "PADS PASSED" || { echo "PADS FAILED"; exit 1; }
