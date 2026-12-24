#!/bin/bash
# A slow processor's first online match (24 Dec: a 2012 one took 18 s over the match's boot, the lobby's 25 s for the two sides
# ran out, the match void): a room's holder with each field of a boot slowed (about 20 s of it), a challenger in 12 s after the
# room's made. PASSED when the match begins with none void, the holder's window never stopped 8 s, the boot made ahead and the
# two sides' starts alike; and the same with the boot ahead off (VF4PLAY_NO_PREBOOT=1), the canary, comes to a void one.
# Against a lobby: VF4_TEST_LOBBY=http://127.0.0.1:PORT, as room-next.sh. About a minute and a half.
#
#   tools/mac/boot-ahead.sh ROMS OUT [GAME]
set -u
ROMS=${1:?the roms folder}; OUT=${2:?the output folder}; G=${3:-vf4tuned}; U=${VF4_TEST_LOBBY:?a lobby}
B="$(cd "$(dirname "$0")/../.." && pwd)/build/bin/vf4play"; rm -rf "${OUT:?}"; mkdir -p "$OUT"
run() {   # name, extra environment for the holder
  local O="$OUT/$1" X=${2:-} C="" i p; mkdir -p "$O/a" "$O/b"
  for p in a b; do printf 'online_lobby = %s\nroms = %s/\nlanguage = en\nvolume = 0\nmusic_volume = 0\n' "$U" "$ROMS" > "$O/$p/settings.ini"; done
  local E="VF4_TEST_LOBBY=$U VF4PLAY_HIDDEN=1 SDL_AUDIO_DRIVER=dummy VF4PLAY_NO_DIALOGS=1 VF4PLAY_ROOM2_READY=now VF4PLAY_TEST_MS=1 VF4PLAY_SIZE=640x480"
  (cd "$O/a" && exec env $E VF4_TEST_SLOW_BOOT=14 $X VF4_DATA="$O/a" VF4PLAY_NAME=SLOW VF4PLAY_ROOM2_CREATE=1 "$B" --game "$ROMS/$G.zip" > "$O/a.out" 2>&1) & local PA=$!
  for i in $(seq 1 60); do C=$(grep -aho "created room [A-Z0-9-]\{5,9\}" "$O/a/log.txt" 2>/dev/null | head -1 | awk '{print $3}'); [ -n "$C" ] && break; sleep 1; done
  sleep 12
  (cd "$O/b" && exec env $E VF4_DATA="$O/b" VF4PLAY_NAME=QUICK VF4PLAY_ROOM2_ENTER="$C" "$B" --game "$ROMS/$G.zip" > "$O/b.out" 2>&1) & local PB=$!
  sleep 55; kill $PA $PB 2>/dev/null; wait $PA $PB 2>/dev/null
}
n() { grep -aicE "$2" "$OUT/$1/a/log.txt"; }
run ahead "" & run canary VF4PLAY_NO_PREBOOT=1 & wait
for r in ahead canary; do echo "$r: matches begun $(n $r 'the match begins'), void $(n $r 'ended: void'), stops of 8 s $(n $r '^freeze: the'), boots made ahead $(n $r 'boot made ahead'), starts unlike $(n $r "weren't alike")"; done
if [ "$(n ahead 'the match begins')" -ge 1 ] && [ "$(n ahead 'ended: void')" = 0 ] && [ "$(n ahead '^freeze: the')" = 0 ] && [ "$(n ahead 'boot made ahead')" -ge 1 ] && [ "$(n ahead "weren't alike")" = 0 ] &&
   [ "$(n canary 'ended: void')" -ge 1 ]; then echo "BOOT AHEAD PASSED"; else echo "BOOT AHEAD FAILED"; exit 1; fi
