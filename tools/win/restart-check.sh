#!/bin/bash
# A restart on Windows (Game > Version) comes back as the first copy, though the one before is slow to end: its log is
# log.txt, not log.copy2.txt (22 Dec, a tester's rc3 log: "started by VirtuaFighter4.exe; copy 2 of 4"). Under Wine,
# hidden and silent. Two versions of the game at least in ROMS.
#
#   tools/win/restart-check.sh PACKAGE.zip ROMS OUT [canary]     (canary: without the wait, which must fail)
# OUT somewhere short: Windows starts no program whose path is over 260 characters ("couldn't start the game again").
set -u
PKG=$(cd "$(dirname "${1:?the package}")" && pwd)/$(basename "$1"); ROMS=${2:?the roms folder}; OUT=${3:?the output folder}; CANARY=${4:-}
command -v wine > /dev/null || { echo "RESTART CHECK FAILED: no wine"; exit 1; }
rm -rf "${OUT:?}"; mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd); (cd "$OUT" && unzip -q "$PKG") || { echo "RESTART CHECK FAILED: the package didn't unpack"; exit 1; }
EXE=$(find "$OUT" -maxdepth 2 -name "*.exe" | head -1); [ -n "$EXE" ] || { echo "RESTART CHECK FAILED: no program in the package"; exit 1; }
DIR=$(dirname "$EXE"); mkdir -p "$DIR/data"; printf 'roms = Z:%s/\nlanguage = en\nvolume = 0\nmusic_volume = 0\n' "$ROMS" > "$DIR/data/settings.ini"
# (Game > Version, the one above the one playing, "Switch and restart": the menu asks with Cancel chosen)
K="Escape@20000,Down@20500,Down@20900,Down@21300,Return@21900"
for i in 0 1 2 3 4 5 6 7; do K="$K,Down@$((22700 + i * 350))"; done
K="$K,Return@25900,Up@26800,Return@27700,Up@28600,Return@29500"
X="X=1"; [ "$CANARY" = canary ] && X="VF4PLAY_TEST_NO_PLACE_WAIT=1"
WAS=" $(pgrep -f "$(basename "$EXE")" | tr '\n' ' ')"   # (those open already: never closed below)
(cd "$DIR" && exec env $X VF4PLAY_TEST_LINGER_MS=2500 VF4_DATA="$PWD/data" VF4PLAY_HIDDEN=1 VF4PLAY_NO_DIALOGS=1 SDL_AUDIO_DRIVER=dummy \
  VF4PLAY_TEST_MS=1 VF4PLAY_KEYS="$K" WINEDEBUG=-all wine "$(basename "$EXE")" --game "Z:$ROMS/vf4tuned.zip" > out.txt 2>&1) &
for i in $(seq 1 120); do sleep 1; [ -f "$DIR/data/log.1.txt" ] || [ -f "$DIR/data/log.copy2.txt" ] && break; done; sleep 12
for q in $(pgrep -f "$(basename "$EXE")"); do case "$WAS" in *" $q "*) ;; *) kill $q 2>/dev/null;; esac; done; sleep 1
said() { [ -f "$1" ] && grep -aoE -m1 "started by .*; copy [0-9]+ of [0-9]+" "$1"; }
for f in log.1.txt log.txt log.copy2.txt; do echo "$f: $(said "$DIR/data/$f" || echo none)"; done
ok=1; said "$DIR/data/log.1.txt" > /dev/null || ok=0; [ -f "$DIR/data/log.copy2.txt" ] && ok=0
said "$DIR/data/log.txt" | grep -q "; copy 1 of" || ok=0   # (by whom: the one before has ended by then, so not said)
if [ "$CANARY" = canary ]; then
  [ $ok = 0 ] && { echo "canary: without the wait it fails, as it must"; exit 0; }
  echo "RESTART CHECK CANARY PASSED WITHOUT THE WAIT: this check sees nothing"; exit 1
fi
[ $ok = 1 ] && { echo "RESTART CHECK PASSED"; exit 0; }
echo "RESTART CHECK FAILED (the logs in $DIR/data)"; exit 1
