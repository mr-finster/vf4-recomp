#!/bin/bash
# A room of two with Winner may change character On: after a match the same two play on, and the winner gets a select
# (15 Dec, a tester: "Room is set to winner can change characters, but I cannot change after match"; the arcade's
# play-on keeps its winner in). Hidden and silent, on a staging lobby (never the live one).
#
#   VF4_TEST_LOBBY=https://the-staging-lobby [MATCHES=4] [PING_MS=120] [WATCHER=1] tools/mac/room-repick.sh ROMS OUT [GAME] [off]
#
# A makes the room (the rule On) and wins every match; B enters, loses and mashes Start for the rematch. A's game
# picks (0,0) and (0,1) turn about (VF4_ROOM2_PICK). PASSED when, over MATCHES matches (4), A had a select each time and
# changed fighter at every one, the session was started again for each rematch, every match began on both sides, none
# out of step.
# WATCHER=1: a third player enters and only watches (VF4PLAY_ROOM2_WATCH): it must be shown every match after the one it
# came in on, no desync of its own, and the two at the table as without it.
# WATCHER_FUSED=windows: the watcher's fmac as Windows' own library did it on a CPU without FMA3 (rc5 and before; issue
# 12): it must go out of step at frame 0, so this must FAIL. What src/sh4/fused.h is there for.
# The first VF4 (vf4, vf4cart) has no select this program reads, so no picks are counted there: both players in the game
# at each match's start instead (till 16 Dec neither was ever put in on it: one fought the computer, or the attract ran on).
# off: the rule Off (the control): the session is not started again and the winner picks once only: must not PASS.
set -u
N=${MATCHES:-4}; PING=${PING_MS:-0}
ROMS=${1:?the roms folder}; OUT=${2:?the output folder}; G=${3:-vf4tuned}; RULE=${4:-on}
: "${VF4_TEST_LOBBY:?the address of the staging lobby, in VF4_TEST_LOBBY}"
B="$(cd "$(dirname "$0")/../.." && pwd)/build/bin/vf4play"
rm -rf "${OUT:?}"; mkdir -p "$OUT/a" "$OUT/b"
for p in a b; do printf 'online_lobby = %s\nroms = %s/\nlanguage = en\nvolume = 0\nmusic_volume = 0\n' "$VF4_TEST_LOBBY" "$ROMS" > "$OUT/$p/settings.ini"; done
E="VF4PLAY_HIDDEN=1 SDL_AUDIO_DRIVER=dummy VF4_TEST_VS_ROUNDS=1 VF4PLAY_NO_DIALOGS=1 VF4PLAY_ROOM2_READY=now VF4PLAY_TEST_MS=1 VF4PLAY_SIZE=960x540 VF4PLAY_NO_ROOM_SOLO=1"
[ "$PING" != 0 ] && E="$E VF4PLAY_TEST_PING_MS=$PING"
# (Evolution's (0,0) is Dural's cell, which the cursor never lands on: its two picks are Akira's and Kage's cells. Till
# 20 Dec it asked for (0,0) there too and passed only because follow moved the card's fighter under a held cursor)
PICKS="0,0,6;0,1,6"; case $G in vf4evo|vf4evoct) PICKS="0,1,6;0,2,6";; esac
X="VF4PLAY_ROOM2_RULE_CHANGE=1"; [ "$RULE" = off ] && X="X=1"
(cd "$OUT/a" && exec env $E $X VF4_ROOM2_PICK="$PICKS" VF4_DATA="$OUT/a" VF4PLAY_NAME=AAA VF4PLAY_ROOM2_CREATE=1 VF4PLAY_ROOM2_FIGHT=win "$B" --game "$ROMS/$G.zip" > "$OUT/a.out" 2>&1) & PA=$!
CODE=""; for i in $(seq 1 60); do CODE=$(grep -aho "created room [A-Z0-9-]\{5,9\}" "$OUT/a/log.txt" "$OUT/a.out" 2>/dev/null | head -1 | awk '{print $3}'); [ -n "$CODE" ] && break; sleep 1; done
[ -n "$CODE" ] || { echo "ROOM REPICK FAILED: no room made"; kill $PA 2>/dev/null; exit 1; }
(cd "$OUT/b" && exec env $E VF4_DATA="$OUT/b" VF4PLAY_NAME=BBB VF4PLAY_ROOM2_ENTER="$CODE" VF4PLAY_ROOM2_FIGHT=lose VF4PLAY_ROOM2_SPAM_START=1 "$B" --game "$ROMS/$G.zip" > "$OUT/b.out" 2>&1) & PB=$!
SEE='pick at the select'; case $G in vf4|vf4cart) SEE='in it both, rounds 0-0';; esac
W=$((N * 150 + 120)); [ "$RULE" = off ] && W=300
PC=""
if [ "${WATCHER:-0}" = 1 ]; then
  sleep 5; mkdir -p "$OUT/c"; cp "$OUT/b/settings.ini" "$OUT/c/settings.ini"
  (cd "$OUT/c" && exec env $E ${WATCHER_FUSED:+VF4_TEST_FUSED=$WATCHER_FUSED} VF4_DATA="$OUT/c" VF4PLAY_NAME=CCC VF4PLAY_ROOM2_ENTER="$CODE" VF4PLAY_ROOM2_WATCH=1 VF4PLAY_ROOM2_READY=away "$B" --game "$ROMS/$G.zip" > "$OUT/c.out" 2>&1) & PC=$!
fi
for i in $(seq 1 $W); do [ "$(grep -ac "$SEE" "$OUT/a/log.txt" 2>/dev/null)" -ge $N ] && [ "$(grep -ac 'the match begins' "$OUT/a/log.txt")" -ge $N ] && break; kill -0 $PA 2>/dev/null || break; sleep 1; done
sleep 20; kill $PA $PB $PC 2>/dev/null; sleep 2
L="$OUT/a/log.txt"; M="$OUT/b/log.txt"
again=$(cat "$L" "$M" | grep -ac "session started again, both at the select"); told=$(cat "$L" "$M" | grep -ac "for the winner's re-pick")
picks=$(grep -a "this player's pick at the select" "$L" | sed -E 's/.*fighter ([0-9]+).*/\1/' | tr '\n' ' '); kinds=$(echo "$picks" | tr ' ' '\n' | grep -c . ); changed=$(echo "$picks" | tr ' ' '\n' | grep . | awk 'NR > 1 && $1 != p {n++} {p = $1} END {print n+0}')
case $G in vf4|vf4cart) kinds=$(grep -ac "$SEE" "$L"); changed=$kinds; picks="(not read on this version; both in at $kinds starts) ";; esac
ba=$(grep -ac 'the match begins' "$L"); bb=$(grep -ac 'the match begins' "$M"); bad=$(cat "$L" "$M" | grep -aciE 'out of step|^crash|^freeze:')
if [ -n "$PC" ]; then
  C="$OUT/c/log.txt"; shown=$(grep -a "^online: watching AAA vs BBB" "$C" | grep -c .); cbad=$(grep -aciE 'out of step|desync[^ ]* at|^crash|^freeze:' "$C")
  echo "the watcher: shown $shown match(es); bad lines $cbad"; bad=$((bad + cbad)); [ "$shown" -ge $((N - 1)) ] || bad=$((bad + 1))
fi
echo "rule $RULE: the session started again $again time(s) (the other side told $told); the winner's picks: $picks(changed $changed time(s) over $kinds selects); matches begun $ba and $bb; bad lines $bad"
ok=1; [ "$again" -ge $((N - 1)) ] && [ "$kinds" -ge $N ] && [ "$changed" -ge $((N - 1)) ] && [ "$ba" -ge $N ] && [ "$bb" -ge $N ] && [ "$bad" = 0 ] || ok=0
if [ "$RULE" = off ]; then [ $ok = 0 ] && { echo "the rule off: the winner isn't given a second pick, as it must be"; exit 0; }; echo "ROOM REPICK: PASSED WITH THE RULE OFF: this check sees nothing"; exit 1; fi
[ $ok = 1 ] && { echo "ROOM REPICK PASSED"; exit 0; }
cat "$L" | grep -aE "Rooms 2: (the same two|the winner|this player's pick)|the match (begins|ended)|plays on|out of step" | tail -12 | cut -c1-160
echo "ROOM REPICK FAILED"; exit 1
