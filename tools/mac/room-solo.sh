#!/bin/bash
# A room's holder alone at its table plays their own game meanwhile (15 Dec, a tester's ask: as a Quick match's wait),
# and a challenger's seat takes the board as before. Hidden and silent, on a staging lobby (never the live one).
#
#   VF4_TEST_LOBBY=https://the-staging-lobby tools/mac/room-solo.sh ROMS OUT [GAME]
#
# A makes a room and waits 45 s alone; B enters and loses a match, then leaves; A waits 45 s alone again; C enters.
# PASSED when, on A's log: the own game came back both times ("the player's own game meanwhile", the second "from its
# start"), its fields ran at the game's rate while alone (55-65 a second, never the catching up a held board paid
# back), it was set aside for each challenger, two matches began, none out of step, no crash line.
# Its canary: VF4PLAY_NO_ROOM_SOLO=1 (as before: the board held) must FAIL.
set -u
ROMS=${1:?the roms folder}; OUT=${2:?the output folder}; G=${3:-vf4tuned}; CANARY=${4:-}
: "${VF4_TEST_LOBBY:?the address of the staging lobby, in VF4_TEST_LOBBY}"
B="$(cd "$(dirname "$0")/../.." && pwd)/build/bin/vf4play"
rm -rf "${OUT:?}"; mkdir -p "$OUT/a" "$OUT/b" "$OUT/c"
for p in a b c; do printf 'online_lobby = %s\nroms = %s/\nlanguage = en\nvolume = 0\nmusic_volume = 0\n' "$VF4_TEST_LOBBY" "$ROMS" > "$OUT/$p/settings.ini"; done
E="VF4PLAY_HIDDEN=1 SDL_AUDIO_DRIVER=dummy VF4_TEST_VS_ROUNDS=1 VF4PLAY_NO_DIALOGS=1 VF4PLAY_ROOM2_READY=now VF4PLAY_TEST_MS=1 VF4PLAY_SIZE=960x540"
X="X=1"; [ "$CANARY" = canary ] && X="VF4PLAY_NO_ROOM_SOLO=1"
(cd "$OUT/a" && exec env $E $X VF4_DATA="$OUT/a" VF4PLAY_NAME=AAA VF4PLAY_ROOM2_CREATE=1 VF4PLAY_ROOM2_FIGHT=win "$B" --game "$ROMS/$G.zip" > "$OUT/a.out" 2>&1) & PA=$!
CODE=""; for i in $(seq 1 60); do CODE=$(grep -aho "created room [A-Z0-9-]\{5,9\}" "$OUT/a/log.txt" "$OUT/a.out" 2>/dev/null | head -1 | awk '{print $3}'); [ -n "$CODE" ] && break; sleep 1; done
[ -n "$CODE" ] || { echo "ROOM SOLO FAILED: no room made"; kill $PA 2>/dev/null; exit 1; }
sleep 45
(cd "$OUT/b" && exec env $E VF4_DATA="$OUT/b" VF4PLAY_NAME=BBB VF4PLAY_ROOM2_ENTER="$CODE" VF4PLAY_ROOM2_FIGHT=lose "$B" --game "$ROMS/$G.zip" > "$OUT/b.out" 2>&1) & PB=$!
for i in $(seq 1 240); do grep -aq "match 1.*decided\|the match ended\|YOU WIN\|won the match" "$OUT/a/log.txt" 2>/dev/null && [ "$(grep -ac 'the match begins' "$OUT/a/log.txt")" -ge 1 ] && break; sleep 1; done
sleep 25; kill $PB 2>/dev/null
sleep 60
(cd "$OUT/c" && exec env $E VF4_DATA="$OUT/c" VF4PLAY_NAME=CCC VF4PLAY_ROOM2_ENTER="$CODE" VF4PLAY_ROOM2_FIGHT=lose "$B" --game "$ROMS/$G.zip" > "$OUT/c.out" 2>&1) & PC=$!
for i in $(seq 1 120); do [ "$(grep -ac 'the match begins' "$OUT/a/log.txt" 2>/dev/null)" -ge 2 ] && break; kill -0 $PA 2>/dev/null || break; sleep 1; done
sleep 15; kill $PA $PC 2>/dev/null; sleep 2
L="$OUT/a/log.txt"
solo=$(grep -ac "the player's own game meanwhile" "$L"); again=$(grep -ac "own game meanwhile (from its start)" "$L"); aside=$(grep -ac "own game set aside" "$L")
begun=$(grep -ac 'the match begins' "$L"); bad=$(grep -aciE 'out of step|^crash|^freeze:|desynced' "$L")
# the offline stat lines' rates (not a match's, nor a boot's run unseen: nothing drawn)
rates=$(grep -a 'fields, ' "$L" | grep -av '^\[online\]' | grep -av 'drawing 0\.[01] ms' | sed -E 's/.*fields, ([0-9.]+) per second.*/\1/' | tr '\n' ' ')
fast=$(echo "$rates" | tr ' ' '\n' | awk '$1 > 70 {n++} END {print n+0}'); live=$(echo "$rates" | tr ' ' '\n' | awk '$1 >= 55 && $1 <= 65 {n++} END {print n+0}')
echo "own game back $solo time(s), $again from its start; set aside $aside; matches begun $begun; bad lines $bad; offline rates: $rates(at the game's rate $live, over 70 a second $fast)"
ok=1; [ "$solo" -ge 2 ] && [ "$again" -ge 1 ] && [ "$aside" -ge 2 ] && [ "$begun" -ge 2 ] && [ "$bad" = 0 ] && [ "$live" -ge 2 ] || ok=0
if [ "$CANARY" = canary ]; then [ $ok = 0 ] && { echo "canary: the board held as before fails, as it must"; exit 0; }; echo "ROOM SOLO CANARY PASSED WITHOUT THE CHANGE: this check sees nothing"; exit 1; fi
[ $ok = 1 ] && { echo "ROOM SOLO PASSED"; exit 0; }
grep -aE "Rooms 2: (alone|no longer)|the match (begins|ended)|left room|out of step" "$L" | tail -12 | cut -c1-150 | sed -E 's/room [A-Z0-9]{3}-[A-Z0-9]{3}/room ***/g'
echo "ROOM SOLO FAILED"; exit 1
