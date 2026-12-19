#!/bin/bash
# The card matrix: do the game's card panels show online when they should, and not when they shouldn't, in the
# right language? Before every release (docs/RELEASE.md). Each case is two hidden players (cards named ACARD and
# BCARD) in one online match against a local lobby, each on a data folder that's either fresh or LIVED IN (the game's
# save made by an earlier start: the case rc2 shipped without, 12 Dec, when cards showed online only on a first
# start's save). Each window is shot at the select, the entrance and round 1; a sheet a case, top row player A.
#
#   tools/mac/card-matrix.sh ROMS LOBBY OUT [CASE...]
#     ROMS   the folder with the game's zips        LOBBY  the lobby's folder (its test/serve.mjs)
#     OUT    where the sheets and results.txt go    CASE   only the cases whose name has one of these words
#
# It can't judge the pictures: read results.txt (each side's "the match's cards on|off" line, any out-of-step
# report, and the card readers as the game left them: "held 1 1" is both cards taken, 0 a reader the game never
# used), then LOOK at every sheet: names, records, teams and comments where a card is on, nothing where it's off.
# Needs ImageMagick (magick), node and python3. About 90 s a case.
set -u
ROMS=${1:?the roms folder}; LOBBY=${2:?the lobby folder}; M=${3:?the output folder}; shift 3; ONLY="$*"
HERE=$(cd "$(dirname "$0")/../.." && pwd); B=$HERE/build/bin/vf4play
mkdir -p "$M"; : > "$M/results.txt"
looks() { # to, name, team, comment: a looks.ini with every profile's card text set (the rest the game's defaults)
  local i; : > "$1"; printf 'player1 = 0\nplayer2 = 1\n' >> "$1"
  for i in 1 2 3 4; do printf '\nprofile = %s\nteam = %s\ncomment = %s\nemblem = 0\ntitle = 0\n' "$2" "$3" "$4" >> "$1"; done
}
seed() { # game: a data folder with that game's save and its default looks, made once by a start of its own
  local D=$M/seed-$1; [ -d "$D" ] && return; mkdir -p "$D"; printf 'roms = %s/\nlanguage = en\n' "$ROMS" > "$D/settings.ini"
  (cd "$D" && VF4_DATA=$D VF4PLAY_HIDDEN=1 SDL_AUDIO_DRIVER=dummy VF4PLAY_NO_DIALOGS=1 "$B" --game "$ROMS/$1.zip" --fields 2400 > /dev/null 2>&1)
  rm -f "$D"/log*.txt "$D/running.pid" "$D/settings.ini" "$D/looks.ini"
}
case_() { # name, game, A's folder (s lived in, f fresh), B's, A's settings, B's settings, [quick]
  local PA PB name=$1 g=$2 sa=$3 sb=$4 xa=$5 xb=$6 quick=${7:-} L=$M/$1 w hit=
  if [ -n "$ONLY" ]; then for w in $ONLY; do case $name in *$w*) hit=1;; esac; done; [ -n "$hit" ] || return; fi
  rm -rf "${L:?}"; mkdir -p "$L/a" "$L/b"; seed "$g"
  [ "$sa" = s ] && cp -R "$M/seed-$g/." "$L/a/"; [ "$sb" = s ] && cp -R "$M/seed-$g/." "$L/b/"
  local PORT=$((18700 + RANDOM % 200))
  (cd "$LOBBY" && exec node test/serve.mjs src/index.js $PORT SWITCH_ROOMS2=on > "$L/lobby.log" 2>&1) & local PL=$!
  sleep 2
  printf 'online_lobby = http://127.0.0.1:%s\nroms = %s/\n%s\n' $PORT "$ROMS" "$xa" > "$L/a/settings.ini"
  printf 'online_lobby = http://127.0.0.1:%s\nroms = %s/\n%s\n' $PORT "$ROMS" "$xb" > "$L/b/settings.ini"
  looks "$L/a/looks.ini" ACARD "A TEAM" "from a"; looks "$L/b/looks.ini" BCARD "B TEAM" "from b"
  local SH="" t; for t in 37000 62000 66000 70500 74000; do SH="$SH,${t}:s${t}.bmp"; done; SH=${SH#,}
  local E="VF4PLAY_TEST_CARDS_SAY=1 VF4PLAY_HIDDEN=1 SDL_AUDIO_DRIVER=dummy VF4_TEST_VS_ROUNDS=1 VF4PLAY_NO_DIALOGS=1 VF4PLAY_ROOM2_READY=now VF4PLAY_TEST_MS=1 VF4PLAY_SIZE=960x540"
  if [ "$quick" = quick ]; then
    (cd "$L/a" && exec env $E VF4PLAY_FIGHT_ANY=1 VF4_DATA=$L/a VF4PLAY_NAME=AAA VF4PLAY_RANDOM=1 VF4PLAY_ROOM2_FIGHT=win VF4PLAY_SHOTS="$SH" "$B" --game "$ROMS/$g.zip" > "$L/a.out" 2>&1) & PA=$!
    sleep 3
    (cd "$L/b" && exec env $E VF4PLAY_FIGHT_ANY=1 VF4_DATA=$L/b VF4PLAY_NAME=BBB VF4PLAY_RANDOM=1 VF4PLAY_ROOM2_FIGHT=lose VF4PLAY_SHOTS="$SH" "$B" --game "$ROMS/$g.zip" > "$L/b.out" 2>&1) & PB=$!
  else
    (cd "$L/a" && exec env $E VF4_DATA=$L/a VF4PLAY_NAME=AAA VF4PLAY_ROOM2_CREATE=1 VF4PLAY_ROOM2_FIGHT=win VF4PLAY_SHOTS="$SH" "$B" --game "$ROMS/$g.zip" > "$L/a.out" 2>&1) & PA=$!
    local CODE="" i; for i in $(seq 1 40); do CODE=$(grep -aho "created room [A-Z0-9-]\{5,9\}" "$L/a/log.txt" "$L/a.out" 2>/dev/null | head -1 | awk '{print $3}'); [ -n "$CODE" ] && break; sleep 1; done
    (cd "$L/b" && exec env $E VF4_DATA=$L/b VF4PLAY_NAME=BBB VF4PLAY_ROOM2_ENTER=$CODE VF4PLAY_ROOM2_FIGHT=lose VF4PLAY_SHOTS="$SH" "$B" --game "$ROMS/$g.zip" > "$L/b.out" 2>&1) & PB=$!
  fi
  sleep 78
  kill $PA $PB 2>/dev/null; sleep 2; kill $PL 2>/dev/null   # (its own alone: never another game open on this Mac)
  local p; for p in a b; do
    echo "$name $p: $(grep -a "match's cards" "$L/$p/log.txt" 2>/dev/null | head -1 | sed 's/online: //') | out of step: $(grep -ai 'desync\|out of step' "$L/$p/log.txt" 2>/dev/null | grep -avc 'the desync check') | readers: $(grep -a "(test) cards" "$L/$p/log.txt" 2>/dev/null | tail -1 | sed 's/(test) cards: //') | shots $(ls "$L/$p"/*.bmp 2>/dev/null | wc -l | tr -d ' ')" >> "$M/results.txt"
  done
  magick montage "$L"/a/s37000.bmp "$L"/a/s66000.bmp "$L"/a/s70500.bmp "$L"/b/s37000.bmp "$L"/b/s66000.bmp "$L"/b/s70500.bmp -resize 640x -tile 3x -geometry +1+1 "$M/$name.jpg" && rm -f "$L"/a/*.bmp "$L"/b/*.bmp
}
FT=vf4tuned; EV=vf4evo; EN="language = en"; OFF="language = en
card_panels = 0"
# who has a card: both, each one, neither; lived-in and fresh folders and one of each
case_ 01-ft-both-on-lived-in $FT s s "$EN" "$EN"
case_ 02-ft-A-on-B-off $FT s s "$EN" "$OFF"
case_ 03-ft-A-off-B-on $FT s s "$OFF" "$EN"
case_ 04-ft-both-off-lived-in $FT s s "$OFF" "$OFF"
case_ 05-ft-both-on-fresh $FT f f "$EN" "$EN"
case_ 06-ft-lived-in-vs-fresh $FT s f "$EN" "$EN"
case_ 07-ft-both-off-fresh $FT f f "$OFF" "$OFF"
case_ 08-ft-A-no-card-B-on $FT s s "language = en
no_card_p1 = 1" "$EN"
case_ 09-evo-both-on $EV s s "$EN" "$EN"
case_ 10-evo-both-off $EV s s "$OFF" "$OFF"
case_ 11-evo-A-off-B-on $EV s s "$OFF" "$EN"
case_ 12-ft-quick-match $FT s s "$EN" "$EN" quick
case_ 13-ft-drawn-over-vs-arcade-style $FT s s "language = en
card_style = 2" "language = en
card_style = 1"
# Arcade > Country: an online match is Export's on both sides, whatever each one's own (no out of step)
case_ 31-ft-region-japan-vs-export $FT s s "language = en
region = japan" "$EN"
case_ 32-evo-region-japan-vs-usa $EV s s "language = en
region = japan" "language = en
region = usa"
# the card text's language: the two players' when they share one (two Japanese menus: the game's own), else English
case_ 21-lang-ja-vs-en $FT s s "language = ja" "$EN"
case_ 22-lang-es-vs-ko $FT s s "language = es" "language = ko"
case_ 25-lang-both-es $FT s s "language = es" "language = es"
case_ 26-lang-both-ja $FT s s "language = ja" "language = ja"
echo done >> "$M/results.txt"
cat "$M/results.txt"
