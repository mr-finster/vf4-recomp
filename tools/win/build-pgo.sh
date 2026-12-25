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
# the runs, each hidden and silent, its own data folder (the boot, the attract's fight); the counts are written as it quits
# (vf4play.cpp, VF4_PROFILE_DUMP) and add up. The game given with smooth motion on, so its in-between pictures are in them;
# then the other two versions with it off, where they're beside it: with one run, on, a picture with it off was built a
# tenth slower than rc10's (23 Dec)
W=$D/pgo-run; G=$(cd "$(dirname "$GAME")" && pwd)/$(basename "$GAME")
run() {   # GAME SMOOTH FIELDS
	rm -rf "${W:?}"; cp -R $D/VirtuaFighter4 $W; mkdir -p $W/data
	# (volume 0 too: SDL_AUDIO_DRIVER=dummy alone was heard under Wine, three times the day of rc10's checks)
	printf "roms = Z:%s/\nvolume = 0\nmusic_volume = 0\nsmooth_motion_on = $2\n" "$(dirname "$1")" > $W/data/settings.ini
	(cd $W && VF4_DATA=$W/data VF4PLAY_HIDDEN=1 VF4PLAY_NO_DIALOGS=1 SDL_AUDIO_DRIVER=dummy WINEDEBUG=-all wine VirtuaFighter4.exe --game "Z:$1" --fields $3 > $D/pgo-out.txt 2>&1) &
	local P=$!
	for i in $(seq 1 420); do kill -0 $P 2>/dev/null || break; sleep 1; done
	kill $P 2>/dev/null || true; wait $P 2>/dev/null || true
	echo "ran $(basename "$1") (smooth motion $2)"
}
run "$G" 1 4200
for o in vf4 vf4evo vf4tuned; do O=$(dirname "$G")/$o.zip; [ -f "$O" ] && [ "$O" != "$G" ] && run "$O" 0 3600; done
N=$(/usr/bin/find $D/obj -name '*.gcda' | wc -l | tr -d ' ')
echo "the profile: $N files"
[ "$N" -ge 100 ] || { echo "the profile's run wrote too few counts ($N files): see $D/pgo-out.txt"; exit 1; }
rm -rf $W
# VF4_PROFILE_FROM=FOLDER: another build's counts (its obj folder's .gcda files) for the sources not changed since VF4_PROFILE_BASE
# (a commit, that build's). The runs' counts are never quite the same twice, and GCC makes other choices of them: the same source
# built twice had its boot 17.5 and 18.6 s of processor time, the release's 16.9 (25 Dec). With a good build's kept, what a small
# change doesn't touch stays about as quick as it was
if [ -n "$VF4_PROFILE_FROM" ]; then
	changed=$(git diff --name-only "${VF4_PROFILE_BASE:?the commit the kept profile was made at}" -- src third_party)
	kept=0
	for f in $(cd "$VF4_PROFILE_FROM" && /usr/bin/find . -name '*.gcda' | sed 's#^\./##'); do
		echo "$changed" | grep -qE "^${f%.gcda}\.(cpp|c|mm)$" && continue
		[ -f "$D/obj/$f" ] && cp "$VF4_PROFILE_FROM/$f" "$D/obj/$f" && kept=$((kept + 1))
	done
	echo "the profile: $kept files' from $VF4_PROFILE_FROM"
fi
clean
# (what no run reached GCC takes for never run, and makes small and slow: smooth motion's in-betweens were, in every release
# to rc10 (issue 33). -fprofile-partial-training builds that as without a profile, but what the runs did reach came out a
# tenth slower with it: so the runs reach what matters instead)
WIN_EXTRA_CFLAGS="-fprofile-use -fprofile-correction -Wno-missing-profile -Wno-coverage-mismatch" tools/win/build.sh
echo "built with the profile: $D/VirtuaFighter4Recomp-windows.zip"
