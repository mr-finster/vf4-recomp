#!/bin/bash
# A match watched wider than it's played (src/host/wide_view.h): two players at 16:9 in a room, a third at 21:9 watching.
# Hidden and silent, on a staging lobby (never the live one).
#
#   VF4_TEST_LOBBY=https://the-staging-lobby [SECONDS_ON=90] [ROUNDS=1] [WATCH=21:9] tools/mac/wide-watch.sh ROMS OUT [GAME] [off]
#
# PASSED when the watcher's second board joined, its pictures were shown and stayed (not given up, never gone a way of its
# own), the watched game's own checks against the players' went on matching, its frames kept their pace, and nobody was
# out of step. Its pictures are in OUT (wide-N.bmp): look at them, the sides filled with the stage, not black.
# PLAYERS=4:3: the two players' shape (16:9). PKG=FILE: the watcher a package instead of the Mac's build: Windows' .zip
# (under Wine) or a Linux .tar.gz (in Docker: IMAGE, PLATFORM and CA as tools/linux/room.sh's; OUT in the home folder).
# off: VF4PLAY_NO_WIDE_WATCH=1 (the control): the same watch with no second board; must not PASS.
set -u
ROMS=${1:?the roms folder}; OUT=${2:?the output folder}; G=${3:-vf4tuned}; MODE=${4:-on}; ON=${SECONDS_ON:-90}; WIDE=${WATCH:-21:9}
: "${VF4_TEST_LOBBY:?the address of the staging lobby, in VF4_TEST_LOBBY}"
B="$(cd "$(dirname "$0")/../.." && pwd)/build/bin/vf4play"
rm -rf "${OUT:?}"; mkdir -p "$OUT/a" "$OUT/b" "$OUT/c"
for p in a b c; do s=${PLAYERS:-16:9}; R=$ROMS; [ $p = c ] && { s=$WIDE; case ${PKG:-} in *.zip) R=Z:$ROMS;; *.tar.gz) R=/roms;; esac; }; printf 'online_lobby = %s\nroms = %s/\nlanguage = en\nvolume = 0\nmusic_volume = 0\nshape = %s\n' "$VF4_TEST_LOBBY" "$R" "$s" > "$OUT/$p/settings.ini"; done
E="${ROUNDS:+VF4_TEST_VS_ROUNDS=$ROUNDS} VF4PLAY_HIDDEN=1 SDL_AUDIO_DRIVER=dummy VF4PLAY_NO_DIALOGS=1 VF4PLAY_TEST_MS=1 VF4PLAY_NO_ROOM_SOLO=1"
(cd "$OUT/a" && exec env $E VF4PLAY_SIZE=960x540 VF4PLAY_ROOM2_READY=now VF4_DATA="$OUT/a" VF4PLAY_NAME=AAA VF4PLAY_ROOM2_CREATE=1 VF4PLAY_ROOM2_FIGHT=win "$B" --game "$ROMS/$G.zip" > out.txt 2>&1) & PA=$!
CODE=""; for i in $(seq 1 60); do CODE=$(cat "$OUT/a/log.txt" "$OUT/a/out.txt" 2>/dev/null | grep -ao "created room [A-Z0-9-]\{5,9\}" | head -1 | awk '{print $3}'); [ -n "$CODE" ] && break; sleep 1; done
[ -n "$CODE" ] || { echo "WIDE WATCH FAILED: no room made"; kill $PA 2>/dev/null; exit 1; }
(cd "$OUT/b" && exec env $E VF4PLAY_SIZE=960x540 VF4PLAY_ROOM2_READY=now VF4_DATA="$OUT/b" VF4PLAY_NAME=BBB VF4PLAY_ROOM2_ENTER="$CODE" VF4PLAY_ROOM2_FIGHT=win "$B" --game "$ROMS/$G.zip" > out.txt 2>&1) & PB=$!
for i in $(seq 1 60); do grep -aq 'the match begins' "$OUT/a/log.txt" 2>/dev/null && break; sleep 1; done; sleep 8
X=""; [ "$MODE" = off ] && X="VF4PLAY_NO_WIDE_WATCH=1"
SH=""; for t in ${SHOTS_AT:-30 45 60 75 90 105}; do SH="$SH,$((t * 1000)):wide-$t.bmp"; done
C="$E $X VF4PLAY_SIZE=1260x540 VF4PLAY_SHOTS=${SH#,} VF4PLAY_NAME=CCC VF4PLAY_ROOM2_ENTER=$CODE VF4PLAY_ROOM2_WATCH=1 VF4PLAY_ROOM2_READY=away"
NAME=vf4-wide-$$; CW=0
case ${PKG:-} in
  *.zip) (cd "$OUT" && unzip -q "$PKG" -d pkg); W="$(dirname "$(find "$OUT/pkg" -maxdepth 3 -name 'VirtuaFighter4.exe' | head -1)")"
    WAS=" $(pgrep -f "^VirtuaFighter4.exe" | tr '\n' ' ')"   # (those open already: never closed below)
    (cd "$W" && exec env $C VF4_DATA="$OUT/c" WINEDEBUG=-all wine VirtuaFighter4.exe --game "Z:$ROMS/$G.zip" > "$OUT/c/out.txt" 2>&1) & PC=$!; CW=1;;
  *.tar.gz) mkdir -p "$OUT/pkg"; tar -xzf "$PKG" -C "$OUT/pkg"
    docker run --rm --name "$NAME" --platform "${PLATFORM:-linux/amd64}" -v "$OUT/pkg:/w" -v "$OUT/c:/d" -v "$ROMS:/roms:ro" ${CA:+-v "$CA:/etc/ssl/certs/ca-certificates.crt:ro"} "${IMAGE:-registry.gitlab.steamos.cloud/steamrt/sniper/sdk:latest}" \
      bash -c "cd /w/* && exec env $C SDL_VIDEO_DRIVER=offscreen EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1 VF4_DATA=/d ./VirtuaFighter4 --game /roms/$G.zip > /d/out.txt 2>&1" > /dev/null 2>&1 & PC=$!; CW=2;;
  *) (cd "$OUT/c" && exec env $C VF4_DATA="$OUT/c" "$B" --game "$ROMS/$G.zip" > out.txt 2>&1) & PC=$!;;
esac
sleep "$ON"; sleep 20; [ $CW = 2 ] && docker stop -t 3 "$NAME" > /dev/null 2>&1; [ $CW = 1 ] && { pkill -f "$OUT/pkg" 2>/dev/null; for q in $(pgrep -f "^VirtuaFighter4.exe"); do case "$WAS" in *" $q "*) ;; *) kill $q 2>/dev/null;; esac; done; }
kill $PA $PB $PC 2>/dev/null; sleep 4
find "$OUT/pkg" -name "wide-*.bmp" -exec mv {} "$OUT/" \; 2>/dev/null; /bin/rm -rf "${OUT:?}/pkg"   # (a package writes them where it runs)
L="$OUT/c/log.txt"; mv "$OUT"/c/wide-*.bmp "$OUT/" 2>/dev/null
c() { grep -ac "$1" "$L"; }
grep -aE '^wide view|watching: (frame|caught)|^online: watching A|out of step|different ways|\[recompiled\]|\[online\]' "$L" | tail -${TAIL:-16} | cut -c1-260 | sed -E 's/[A-Z0-9]{3}-[A-Z0-9]{3}/(code)/g'
hashes=$(grep -a "hashes matched" "$L" | tail -1 | sed -E 's/.*behind, ([0-9]+) of.*/\1/'); bad=$(cat "$OUT"/?/log.txt | grep -aciE 'went out of step|^crash|^freeze:|desync[^ ]* at')
echo "joined $(c 'wide view: joined'), shown $(c 'wide view: shown'), back to the match's own $(c 'wide view: not shown'), given up $(c 'given up'); the players' hashes matched ${hashes:-0}; bad lines $bad"
[ "$(c 'wide view: shown')" -ge 1 ] && [ "$(c 'wide view: left')" -le 1 ] && [ "$(c 'given up')" = 0 ] && [ "${hashes:-0}" -ge 10 ] && [ "$bad" = 0 ] && { echo "WIDE WATCH PASSED (look at $OUT/wide-*.bmp)"; exit 0; }
echo "WIDE WATCH FAILED"; exit 1
