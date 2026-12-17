#!/bin/bash
# What one room leaves behind in the next (17 Dec, the owner's: a new room's first match had their fighter picked for
# them, the one they'd won with in the room before). Hidden and silent, on a staging or local lobby (never the live one).
#
#   VF4_TEST_LOBBY=... tools/mac/room-next.sh ROMS OUT [GAME] [canary]
#
# A makes a room, B enters, loses a match and goes; A waits alone a while, leaves, makes another room, C enters. PASSED
# when A's first select in the second room was A's own: no "the winner keeps their fighter" before that room's first
# match is decided, both matches begun, nothing out of step. canary: VF4_TEST_ROOM2_PICK_STAYS=1 (as before) must FAIL.
set -u
ROMS=${1:?the roms folder}; OUT=${2:?the output folder}; G=${3:-vf4tuned}; CANARY=${4:-}
: "${VF4_TEST_LOBBY:?the address of the staging lobby, in VF4_TEST_LOBBY}"
B="$(cd "$(dirname "$0")/../.." && pwd)/build/bin/vf4play"
rm -rf "${OUT:?}"; mkdir -p "$OUT/a" "$OUT/b" "$OUT/c"
for p in a b c; do printf 'online_lobby = %s\nroms = %s/\nlanguage = en\nvolume = 0\nmusic_volume = 0\n' "$VF4_TEST_LOBBY" "$ROMS" > "$OUT/$p/settings.ini"; done
E="VF4PLAY_HIDDEN=1 SDL_AUDIO_DRIVER=dummy VF4_TEST_VS_ROUNDS=1 VF4PLAY_NO_DIALOGS=1 VF4PLAY_ROOM2_READY=now VF4PLAY_TEST_MS=1 VF4PLAY_SIZE=640x480"
X="X=1"; [ "$CANARY" = canary ] && X="VF4_TEST_ROOM2_PICK_STAYS=1"
L="$OUT/a/log.txt"
code() { for i in $(seq 1 ${2:-60}); do C=$(grep -aho "created room [A-Z0-9-]\{5,9\}" "$L" 2>/dev/null | sed -n "${1}p" | awk '{print $3}'); [ -n "$C" ] && return 0; sleep 1; done; return 1; }
(cd "$OUT/a" && exec env $E $X ${SHOTS:+VF4PLAY_SHOTS=$SHOTS} VF4_DATA="$OUT/a" VF4PLAY_NAME=AAA VF4PLAY_ROOM2_CREATE=1 VF4PLAY_ROOM2_AGAIN=25 VF4PLAY_ROOM2_FIGHT=win "$B" --game "$ROMS/$G.zip" > "$OUT/a.out" 2>&1) & PA=$!
code 1 || { echo "ROOM NEXT FAILED: no room made"; kill $PA 2>/dev/null; exit 1; }
(cd "$OUT/b" && exec env $E VF4_DATA="$OUT/b" VF4PLAY_NAME=BBB VF4PLAY_ROOM2_ENTER="$C" VF4PLAY_ROOM2_FIGHT=lose "$B" --game "$ROMS/$G.zip" > "$OUT/b.out" 2>&1) & PB=$!
for i in $(seq 1 240); do grep -aq "match 1 decided: this player won" "$L" && break; sleep 1; done; sleep 12; kill $PB 2>/dev/null
code 2 90 || { echo "ROOM NEXT FAILED: no second room made"; kill $PA 2>/dev/null; exit 1; }
N=$(grep -an "created room" "$L" | sed -n 2p | cut -d: -f1)
(cd "$OUT/c" && exec env $E VF4_DATA="$OUT/c" VF4PLAY_NAME=CCC VF4PLAY_ROOM2_ENTER="$C" VF4PLAY_ROOM2_FIGHT=lose "$B" --game "$ROMS/$G.zip" > "$OUT/c.out" 2>&1) & PC=$!
for i in $(seq 1 240); do tail -n +"$N" "$L" | grep -aq "match 1 decided" && break; kill -0 $PA 2>/dev/null || break; sleep 1; done
kill $PA $PC 2>/dev/null; sleep 2
two=$(tail -n +"$N" "$L" | sed '/match 1 decided/q')
kept=$(echo "$two" | grep -ac "the winner keeps their fighter"); own=$(echo "$two" | grep -ac "this player's pick at the select"); dec=$(echo "$two" | grep -ac "match 1 decided")
bad=$(grep -aciE 'out of step|^crash|^freeze:|desynced' "$L")
echo "the second room's first match: picked for the player $kept, by the player $own; decided $dec; bad lines $bad"
if [ "$kept" = 0 ] && [ "$own" = 1 ] && [ "$dec" = 1 ] && [ "$bad" = 0 ]; then
  [ "$CANARY" = canary ] && { echo "ROOM NEXT CANARY PASSED WITHOUT THE CHANGE: this check sees nothing"; exit 1; }
  echo "ROOM NEXT PASSED"; exit 0
fi
[ "$CANARY" = canary ] && [ "$kept" -ge 1 ] && { echo "canary: the last room's fighter picked in the next fails, as it must"; exit 0; }
echo "ROOM NEXT FAILED"; exit 1
