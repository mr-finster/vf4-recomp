#!/bin/bash
# A room of three played through four matches, hidden, and what each player was shown checked: the checks a reading of
# the code never made (13 Dec, rc3's first day: NEXT said the wrong player between matches, a room's ranks and wins
# stood still, a first match stopped a quarter second to compile, and none of it showed in two games kept in step).
# Before a release (docs/RELEASE.md), on a staging lobby: never the live one (its players would be matched).
#
#   VF4_TEST_LOBBY=https://the-staging-lobby tools/mac/room-scenario.sh ROMS OUT [GAME] [PING_MS] [SLOW_MS]
#     ROMS the folder with the game's zips; OUT a folder for the three players' logs (made again);
#     GAME vf4tuned by default; PING_MS a link of that many ms between the players (VF4PLAY_TEST_PING_MS);
#     SLOW_MS every online frame that much longer, as a slower machine's (VF4PLAY_TEST_SLOW_MS).
#   The lobby's address is read from VF4_TEST_LOBBY and never printed.
#
# A makes the room and wins every match; B and C enter and lose in turn (A-B, A-C, A-B, A-C). Checked, on A's log
# unless said:
#   1. four matches begun, none out of step, on all three;
#   2. between matches NEXT names the challenger coming to the table, never the one after;
#   3. a player's card and record are made again after each result, and B's second hello carries the loss its first
#      had not;
#   4. no step of a match over HITCH_MS (100; with SLOW_MS, 100 + 4 x SLOW_MS);
#   5. nothing compiled after the first match has begun (a later match takes its builds back);
#   6. from a match's decision to the next one's start no more than BETWEEN_S seconds (30).
set -u
ROMS=${1:?the roms folder}; OUT=${2:?the output folder}; G=${3:-vf4tuned}; PING=${4:-0}; SLOW=${5:-0}
: "${VF4_TEST_LOBBY:?the address of the staging lobby, in VF4_TEST_LOBBY}"
B="$(cd "$(dirname "$0")/../.." && pwd)/build/bin/vf4play"
HITCH_MS=${HITCH_MS:-$((100 + 4 * SLOW))}; BETWEEN_S=${BETWEEN_S:-30}
rm -rf "$OUT"; mkdir -p "$OUT/a" "$OUT/b" "$OUT/c"
for p in a b c; do printf 'online_lobby = %s\nroms = %s/\nlanguage = en\n' "$VF4_TEST_LOBBY" "$ROMS" > "$OUT/$p/settings.ini"; done
E="VF4PLAY_HIDDEN=1 SDL_AUDIO_DRIVER=dummy VF4_TEST_VS_ROUNDS=1 VF4PLAY_NO_DIALOGS=1 VF4PLAY_ROOM2_READY=now VF4PLAY_TEST_MS=1 VF4PLAY_SIZE=960x540 VF4_REC_LOG=1"
[ "$PING" != 0 ] && E="$E VF4PLAY_TEST_PING_MS=$PING"
[ "$SLOW" != 0 ] && E="$E VF4PLAY_TEST_SLOW_MS=$SLOW"
(cd "$OUT/a" && exec env $E VF4_DATA="$OUT/a" VF4PLAY_NAME=AAA VF4PLAY_ROOM2_CREATE=1 VF4PLAY_ROOM2_FIGHT=win "$B" --game "$ROMS/$G.zip" > "$OUT/a.out" 2>&1) & PA=$!
CODE=""; for i in $(seq 1 60); do CODE=$(grep -aho "created room [A-Z0-9-]\{5,9\}" "$OUT/a/log.txt" "$OUT/a.out" 2>/dev/null | head -1 | awk '{print $3}'); [ -n "$CODE" ] && break; sleep 1; done
[ -n "$CODE" ] || { echo "ROOM SCENARIO FAILED: no room made"; kill $PA 2>/dev/null; exit 1; }
(cd "$OUT/b" && exec env $E VF4_DATA="$OUT/b" VF4PLAY_NAME=BBB VF4PLAY_ROOM2_ENTER="$CODE" VF4PLAY_ROOM2_FIGHT=lose "$B" --game "$ROMS/$G.zip" > "$OUT/b.out" 2>&1) & PB=$!
sleep 4
(cd "$OUT/c" && exec env $E VF4_DATA="$OUT/c" VF4PLAY_NAME=CCC VF4PLAY_ROOM2_ENTER="$CODE" VF4PLAY_ROOM2_FIGHT=lose "$B" --game "$ROMS/$G.zip" > "$OUT/c.out" 2>&1) & PC=$!
# (four matches of about 100 s; the fourth only has to begin)
for i in $(seq 1 480); do [ "$(grep -ac 'the match begins' "$OUT/a/log.txt" 2>/dev/null)" -ge 4 ] && break; kill -0 $PA 2>/dev/null || break; sleep 1; done
sleep 12; kill $PA $PB $PC 2>/dev/null; sleep 2
# (the logs kept with the lobby's address and the room's code taken out)
for p in a b c; do sed -E 's#https?://[^ ]+#(address)#g; s/[A-Z0-9]{3}-[A-Z0-9]{3}/(code)/g' "$OUT/$p/log.txt" > "$OUT/$p.log" 2>/dev/null; cat "$OUT/$p.out" >> "$OUT/$p.log" 2>/dev/null; rm -rf "$OUT/$p" "$OUT/$p.out"; done
A="$OUT/a.log"; bad=0
say() { if [ "$2" = ok ]; then echo "ok    $1"; else echo "FAIL  $1"; bad=1; fi; }
# 1
for p in a b c; do
  n=$(grep -ac 'the match begins' "$OUT/$p.log"); d=$(grep -ai 'desync\|out of step' "$OUT/$p.log" | grep -avc 'the desync check')
  want=4; [ $p != a ] && want=2
  say "$p: $n matches begun (at least $want), $d out of step" "$([ "$n" -ge $want ] && [ "$d" = 0 ] && echo ok || echo no)"
done
# 2: after each decision on A, the first NEXT line names the challenger and says "between matches"
n2=$(awk '/match [0-9]+ decided/{w=1; next} w && /NEXT on the strip/{ if ($0 ~ /between matches/) good++; else wrong++; w=0 } END{print (good+0) " " (wrong+0)}' "$A")
say "NEXT between matches: the challenger coming ${n2% *} times, something else ${n2#* }" "$([ "${n2% *}" -ge 3 ] && [ "${n2#* }" = 0 ] && echo ok || echo no)"
# 3
m=$(grep -ac 'card and record made again' "$A")
h1=$(grep -a "a player's hello: BBB" "$A" | sed -n 1p | grep -ac '#[0-9a-f]\{3\}\.'); h2=$(grep -a "a player's hello: BBB" "$A" | sed -n 2p | grep -ac '#[0-9a-f]\{3\}\.')
say "cards made again after results: $m times on A; B's record in its first hello: $h1, in its second: $h2" "$([ "$m" -ge 3 ] && [ "$h1" = 0 ] && [ "$h2" = 1 ] && echo ok || echo no)"
# 4
worst=0; for p in a b c; do w=$(grep -a "online: hitch: frame" "$OUT/$p.log" | sed -E 's/.*took ([0-9]+) ms.*/\1/' | sort -n | tail -1); [ -n "$w" ] && [ "$w" -gt "$worst" ] && worst=$w; done
say "the longest step of a match: $worst ms (at most $HITCH_MS)" "$([ "$worst" -le "$HITCH_MS" ] && echo ok || echo no)"
# 5
late=$(awk '/the match begins/{m=1} m && /^rec: build [0-9]+ at/{n++} END{print n+0}' "$A")
say "compiled after the first match began: $late time(s)" "$([ "$late" = 0 ] && echo ok || echo no)"
# 6
gap=$(awk '/^clock:/{c=$2; next} /match [0-9]+ decided/{d=c} /the match begins/{ if (d>0) { g=c-d; if (g>m) m=g; d=0 } } END{printf "%.0f", m+0}' "$A")
say "the longest wait from a decision to the next match's start: $gap s (at most $BETWEEN_S)" "$([ "$gap" -gt 0 ] && [ "$gap" -le "$BETWEEN_S" ] && echo ok || echo no)"
if [ $bad = 0 ]; then echo "ROOM SCENARIO PASSED"; else echo "ROOM SCENARIO FAILED (logs in $OUT)"; exit 1; fi
