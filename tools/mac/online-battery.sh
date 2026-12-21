#!/bin/bash
# The online battery: two boards play each other headless (build/bin/vf4net) over a simulated link, on every version,
# with cards, looks, room rules, rejoins and a stress of random input; then the lobby's own tests. Before every
# release (docs/RELEASE.md), on the commit that's tagged. A step fails if the two sides go out of step, and a step with
# cards fails if the game didn't take them (two sides alike in showing no card passed everything before rc3).
#
#   tools/mac/online-battery.sh ROMS [LOBBY] [FSCA]
#     ROMS the folder with the game's zips; LOBBY the lobby's folder (its npm test), skipped without;
#     FSCA the FSCA table (VF4_FSCA), as the other tools take it
#
# Every step that can is run twice: from a board fresh from the zip, and LIVED IN (VF4NET_SAVED=1: the host's save
# as a player's is at every start but their first). The game treats the two differently (vf4_card_patch turns its
# Card switches off once the save has its record), and players are never on the first. About 40 minutes.
set -u
ROMS=${1:?the roms folder}; LOBBY=${2:-}; export SDL_AUDIO_DRIVER=dummy; [ -n "${3:-}" ] && export VF4_FSCA=$3
cd "$(dirname "$0")/../.."; OUT=$(mktemp -d); bad=0
FT=$ROMS/vf4tuned.zip
t() { # name, then the command (env VAR=... first if any)
  local name=$1 rc; shift
  "$@" > "$OUT/$name.log" 2>&1; rc=$?
  [ $rc = 0 ] || bad=1
  echo "$name rc=$rc | $(grep -E '^host:|^stress:|^cards in|^FAIL|desync' "$OUT/$name.log" | tail -3 | cut -c1-200 | tr '\n' ' ')"
}
both() { # name, then the command: fresh, and lived in
  local name=$1; shift
  t "$name" "$@"; t "$name-lived-in" env VF4NET_SAVED=1 "$@"
}
W="--ping 60 --jitter 8 --loss 0.01 --pace"
both wire-ft build/bin/vf4net --game $FT --frames 4000 $W --seed 1
t wire-ft-far build/bin/vf4net --game $FT --frames 4000 --ping 120 --jitter 15 --loss 0.03 --seed 2 --pace
both wire-evo-cart build/bin/vf4net --game $ROMS/vf4evoct.zip --frames 3000 $W --seed 3
both wire-evo-disc build/bin/vf4net --game $ROMS/vf4evo.zip --frames 3000 $W --seed 4
both wire-vf4-disc build/bin/vf4net --game $ROMS/vf4.zip --frames 3000 $W --seed 5
both rejoin build/bin/vf4net --game $FT --frames 2000 $W --seed 6 --rejoin 600
t spoil build/bin/vf4net --game $FT --frames 1500 --ping 60 --seed 7 --pace --rejoin 600 --spoil
both cards env VF4NET_CARDS=1 build/bin/vf4net --game $FT --frames 2500 $W --seed 8
# (no cards step on Evolution: vf4net's players never get into a game there, so its readers are never used; the card
# matrix plays real matches on it, tools/mac/card-matrix.sh)
both cardtext env VF4NET_CARDS=1 VF4NET_CARD_TEXT=1 VF4NET_CARD_TEXT_B=1 build/bin/vf4net --game $FT --frames 2500 --ping 60 --seed 9 --pace
both champ env VF4NET_CHAMP=0,3 build/bin/vf4net --game $FT --frames 2500 --ping 60 --seed 10 --pace
t shape219 build/bin/vf4net --game $FT --frames 2000 --ping 60 --seed 11 --pace --guest-shape 2
t time30 build/bin/vf4net --game $FT --frames 2000 --ping 60 --seed 12 --pace --time 30
t time60 build/bin/vf4net --game $FT --frames 2000 --ping 60 --seed 13 --pace --time 60
both dural build/bin/vf4net --game $FT --frames 2000 --ping 60 --seed 14 --pace --dural
t words build/bin/vf4net --game $FT --words-check
both stress-ft build/bin/vf4net --game $FT --stress --looks --frames 2000
both stress-evo-cart build/bin/vf4net --game $ROMS/vf4evoct.zip --stress --looks --frames 1500
both stress-evo-disc build/bin/vf4net --game $ROMS/vf4evo.zip --stress --frames 1500
t stress-vf4-disc build/bin/vf4net --game $ROMS/vf4.zip --stress --frames 1500
t stress-vf4-cart build/bin/vf4net --game $ROMS/vf4cart.zip --stress --frames 1500
t stress-rejoin build/bin/vf4net --game $FT --stress --rejoin 600 --frames 1500
for s in 19 20 21 3; do t stress-stage$s env VF4_STAGE=$s build/bin/vf4net --game $FT --stress --frames 1500; done
# a rank up in the middle of a session, on the card in both games (a tester's 17 wins in a row, 17 Dec): player 1 two wins
# from the next rank; the same without the points (VF4NET_NO_POINTS, as before) must leave the card where it was.
# The fighter is the one player 1 won with, read from the run: a card's player moves the select's cursor by the game's
# own code since 20 Dec, and the seed's presses take player 1 off the card's fighter after a loss. 23,000 frames: at
# 22,000 this seed's run stops with player 2 between a game over and the next start, their card not held.
won() { sed -nE 's/^W\/L host player 1:.* fighter ([0-9]+) \+[2-9] won.*/\1/p' "$1" | head -1; }
t rankup env VF4NET_TWO_WINS=1 VF4NET_CARDS=1 build/bin/vf4net --game $FT --frames 23000 --ping 120 --jitter 12 --loss 0.02 --seed 11 --pace
F=$(won "$OUT/rankup.log")
[ -n "$F" ] && [ "$(grep -cE "^the game's card, (host|guest) player 1: fighter $F rank 13" "$OUT/rankup.log")" = 2 ] || { bad=1; echo "rankup: the card didn't go up a rank in both games (player 1 won with fighter ${F:-none})"; }
t rankup-before env VF4NET_NO_POINTS=1 VF4NET_CARDS=1 build/bin/vf4net --game $FT --frames 23000 --ping 120 --jitter 12 --loss 0.02 --seed 11 --pace
F=$(won "$OUT/rankup-before.log")
[ -n "$F" ] && [ "$(grep -cE "^the game's card, (host|guest) player 1: fighter $F rank 12" "$OUT/rankup-before.log")" = 2 ] || { bad=1; echo "rankup-before: the check no longer sees the old way (player 1 won with fighter ${F:-none})"; }
# (the checks themselves checked: rc2's fault put back must fail on a lived-in save)
env VF4NET_CARDS=1 VF4NET_SAVED=1 VF4_TEST_NO_BOOT_CARDS=1 build/bin/vf4net --game $FT --frames 2500 $W --seed 8 > "$OUT/canary.log" 2>&1
if [ $? = 0 ]; then bad=1; echo "canary: rc2's fault put back PASSED: the cards check no longer catches it"; else echo "canary: rc2's fault put back fails, as it must"; fi
if [ -n "$LOBBY" ]; then (cd "$LOBBY" && npm test 2>&1 | tail -1) | tee "$OUT/lobby.log"; grep -q "all passed" "$OUT/lobby.log" || bad=1; fi
[ $bad = 0 ] && echo "BATTERY PASSED" || echo "BATTERY FAILED (logs in $OUT)"
exit $bad
