#!/bin/bash
# The Windows release built with a profile (GCC's): the game built to count what it runs, run hidden under Wine through
# the boot and the attract's fight, then built again from those counts. Measured under Wine, 13 Dec: the picture's
# building 9% quicker, the game's frame 2%. (Newer instructions gave nothing: -march=x86-64-v2 the same times, v3
# not to be judged under Wine and a newer CPU needed.) The game runs the same either way; only the package's exe
# differs. Needs Wine (brew install --cask wine-stable) and the game's zip with its BIOS zip beside it.
#   tools/win/build-pgo.sh ~/roms/vf4tuned.zip      (VF4_VERSION as build.sh's)
set -e
cd "$(dirname "$0")/../.."
GAME=${1:?the game zip to run for the profile}
[ -f "$GAME" ] || { echo "no such file: $GAME"; exit 1; }
command -v wine > /dev/null || { echo "Wine is needed for the profile's run"; exit 1; }
D=$PWD/build/win
clean() { [ -d $D/obj ] && /usr/bin/find $D/obj -name '*.o' -delete -o -name '*.d' -delete; rm -rf $D/bin; }
clean; [ -d $D/obj ] && /usr/bin/find $D/obj -name '*.gcda' -delete
WIN_EXTRA_CFLAGS="-fprofile-generate -fprofile-update=atomic -DVF4_PROFILE_DUMP" WIN_EXTRA_LD="-fprofile-generate" tools/win/build.sh
# the run: 4200 fields (the boot, the attract's fight), hidden and silent, its own data folder; the counts are written
# as it quits (vf4play.cpp, VF4_PROFILE_DUMP)
W=$D/pgo-run; rm -rf $W; cp -R $D/VirtuaFighter4 $W; mkdir -p $W/data
G=$(cd "$(dirname "$GAME")" && pwd)/$(basename "$GAME")
printf 'roms = Z:%s/\n' "$(dirname "$G")" > $W/data/settings.ini
(cd $W && VF4_DATA=$W/data VF4PLAY_HIDDEN=1 VF4PLAY_NO_DIALOGS=1 SDL_AUDIO_DRIVER=dummy WINEDEBUG=-all wine VirtuaFighter4.exe --game "Z:$G" --fields 4200 > $W/out.txt 2>&1) &
P=$!
for i in $(seq 1 420); do kill -0 $P 2>/dev/null || break; sleep 1; done
kill $P 2>/dev/null || true; wait $P 2>/dev/null || true
N=$(/usr/bin/find $D/obj -name '*.gcda' | wc -l | tr -d ' ')
echo "the profile: $N files"
[ "$N" -ge 100 ] || { echo "the profile's run wrote too few counts ($N files): see $W/out.txt"; exit 1; }
rm -rf $W
clean
WIN_EXTRA_CFLAGS="-fprofile-use -fprofile-correction -Wno-missing-profile -Wno-coverage-mismatch" tools/win/build.sh
echo "built with the profile: $D/VirtuaFighter4Recomp-windows.zip"
