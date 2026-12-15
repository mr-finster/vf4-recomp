#!/bin/bash
# A Linux package online: the Mac's build here makes a room on a staging lobby, the package enters it in Docker, and two
# matches are played. What no check did before 16 Dec: the Linux program's own https and WebSocket (the system's libcurl), and a
# Linux player and a Mac player kept in step through whole matches. Before a release, on each Linux package.
# (The Mac makes the room: Docker's datagrams reach it from an address the lobby never gave, its own LAN's, and only a
# session's host answers those. The other way round, a guest drops them and no match starts: Docker's network, no player's.)
#
#   VF4_TEST_LOBBY=URL tools/linux/room.sh PACKAGE.tar.gz ROMS OUT [IMAGE] [PLATFORM] [GAME]
#     CA=FILE the certificates for an image that has none (a bare Ubuntu: a player's system has them);
#     OUT a folder Docker sees (colima: in the home folder); the rest as tools/linux/customize-cycle.sh.
# The address in the package itself is tools/release/check-lobby.sh's: here the staging one is named in settings.ini.
set -u
PKG=${1:?the Linux package}; ROMS=${2:?the roms folder}; OUT=${3:?the output folder}
IMAGE=${4:-${VF4_LINUX_IMAGE:-registry.gitlab.steamos.cloud/steamrt/sniper/sdk:latest}}; PLAT=${5:-linux/amd64}; G=${6:-vf4tuned}
: "${VF4_TEST_LOBBY:?the address of the staging lobby, in VF4_TEST_LOBBY}"
B="$(cd "$(dirname "$0")/../.." && pwd)/build/bin/vf4play"; NAME="vf4-room-$$"
rm -rf "${OUT:?}"; mkdir -p "$OUT/pkg" "$OUT/a" "$OUT/b"; tar -xzf "$PKG" -C "$OUT/pkg" || { echo "LINUX ROOM FAILED: the package didn't unpack"; exit 1; }
set_ini() { printf 'online_lobby = %s\nroms = %s/\nlanguage = en\nvolume = 0\nmusic_volume = 0\n' "$VF4_TEST_LOBBY" "$2" > "$1/settings.ini"; }
set_ini "$OUT/a" /roms; set_ini "$OUT/b" "$ROMS"
E="SDL_AUDIO_DRIVER=dummy VF4_TEST_VS_ROUNDS=1 VF4PLAY_NO_DIALOGS=1 VF4PLAY_ROOM2_READY=now VF4PLAY_TEST_MS=1 VF4PLAY_SIZE=960x540 VF4PLAY_NO_ROOM_SOLO=1"
PA=""; PB=""; finish() { docker stop -t 3 "$NAME" > /dev/null 2>&1; [ -n "$PB" ] && kill $PB 2>/dev/null; wait 2>/dev/null; }
# (the logs kept without the lobby's address or the room's code)
clean() { for p in a b; do for f in log.txt out.txt; do [ -f "$OUT/$p/$f" ] && sed -E 's#(https?|wss?)://[^ ]+#(address)#g; s/[A-Z0-9]{3}-[A-Z0-9]{3}/(code)/g' "$OUT/$p/$f" > "$OUT/$p-$f"; done; done; rm -rf "${OUT:?}/a" "${OUT:?}/b" "${OUT:?}/pkg"; }
(cd "$OUT/b" && exec env $E VF4PLAY_HIDDEN=1 VF4_DATA="$OUT/b" VF4PLAY_NAME=MAC VF4PLAY_ROOM2_CREATE=1 VF4PLAY_ROOM2_FIGHT=win "$B" --game "$ROMS/$G.zip" > out.txt 2>&1) & PB=$!
CODE=""; for i in $(seq 1 120); do CODE=$(grep -aho "created room [A-Z0-9-]\{5,9\}" "$OUT/b/log.txt" "$OUT/b/out.txt" 2>/dev/null | head -1 | awk '{print $3}'); [ -n "$CODE" ] && break; kill -0 $PB 2>/dev/null || break; sleep 1; done
[ -n "$CODE" ] || { finish; clean; echo "LINUX ROOM FAILED: no room made on the Mac (the logs in $OUT)"; grep -ahiE "lobby|curl|online:" "$OUT"/b-*.txt | tail -5 | cut -c1-160; exit 1; }
docker run --rm --name "$NAME" --platform "$PLAT" -v "$OUT/pkg:/w" -v "$OUT/a:/d" -v "$ROMS:/roms:ro" ${CA:+-v "$CA:/etc/ssl/certs/ca-certificates.crt:ro"} "$IMAGE" bash -c "
  cd /w/* && exec timeout 900 env $E SDL_VIDEO_DRIVER=offscreen EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1 VF4_DATA=/d VF4PLAY_NAME=LNX VF4PLAY_ROOM2_ENTER=$CODE VF4PLAY_ROOM2_FIGHT=lose \
  ./VirtuaFighter4 --game /roms/$G.zip > /d/out.txt 2>&1" > /dev/null 2>&1 & PA=$!
for i in $(seq 1 600); do grep -aq 'match 2 decided' "$OUT/a/log.txt" 2>/dev/null && break; kill -0 $PA 2>/dev/null && kill -0 $PB 2>/dev/null || break; sleep 1; done
sleep 5; finish; clean
A="$OUT/a-log.txt"; M="$OUT/b-log.txt"; head -1 "$A" | cut -c1-90
da=$(grep -acE 'match [0-9]+ decided' "$A"); db=$(grep -acE 'match [0-9]+ decided' "$M")
bad=$(cat "$A" "$M" | grep -ai 'desync\|out of step\|^crash\|^freeze:' | grep -avc 'the desync check')
echo "matches decided: $da on Linux, $db on the Mac (2 wanted); out of step, crash or freeze lines: $bad"
[ "$da" -ge 2 ] && [ "$db" -ge 2 ] && [ "$bad" = 0 ] && { echo "LINUX ROOM PASSED"; exit 0; }
echo "LINUX ROOM FAILED (the logs in $OUT)"; exit 1
