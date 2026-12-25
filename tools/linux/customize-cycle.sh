#!/bin/bash
# A Linux package's Customize, in Docker: opened and closed, the game played on between, every one of its boards seen
# to end. Before a release (docs/RELEASE.md, 3f), on each Linux package to be released. The Windows one is
# tools/win/customize-cycle.sh, where the reason is told: until 14 Dec no check took any package but the Mac's
# into Customize.
#
#   tools/linux/customize-cycle.sh PACKAGE.tar.gz ROMS OUT [IMAGE] [PLATFORM]      (NO_TRIM=1: the memory's canary)
#     PACKAGE.tar.gz the Linux package; ROMS the folder with the games' zips; OUT a folder for the run (made again);
#     IMAGE the container to run it in (the Steam runtime's by default; VF4_LINUX_IMAGE too), PLATFORM its
#     architecture for Docker (linux/amd64 by default; linux/arm64 for the arm64 package).
#
# No GPU in a container: the game draws through software GL, off screen. That is not a player's Vulkan, so this
# proves the program's own part (its threads, its boards' ends, its quit), not a driver's.
# PASSED as the Windows one: every close has its "preview's board let go", every "swatches: letting the board go" its
# "the board let go", no "freeze:", "hasn't ended", "crash" or "exit:" line, and "quitting: done" with the game's fields
# gone on to the end.
# And the memory, at the end: under END_MB, each platform its own (16 Dec: one limit for both let x86_64's canary through
# at 3167): x86_64 2500 (ends 1818-1902, its canary 3167-3846), ARM64 3400 (2545-2721, its canary 4021-5088). With AHEAD=1
# 3400 and 4300 (ends 2923-3063 and 3427-3742): what the swatches' board made ahead leaves is kept once, not each time
# (seven goes of it on x86_64, after each: 1327 1379 1546 1457 1790 1506 1469 MB). Linux's kept what each visit freed, rc5's and before: 7.4 GB after
# five and ended by the system (15 Dec, the arm64 package in an 8 GB machine; nothing but this saw it, the Mac and
# Windows give it back). NO_TRIM=1 takes the fix out: it must FAIL. OUT has to be a folder Docker sees (colima: in the
# home folder).
# 25 Dec: the main heap isn't counted any more, and ARM64's limit is 2300. It's the container's software GL that fills it (64 KB pieces, all
# taken in swrast_dri.so, 0.2 to 1.9 GB as it falls behind or not; no real graphics driver's), where the boards' memory is in their threads'
# heaps. The figures above are with it. Without: ARM64 1463 at the end, its canary 3212. (x86-64 under Rosetta: 0 seen, so as before: 1811 and 3727.)
# (silent: the settings' volumes 0 as well as SDL's dummy sound driver, which Wine's build played through anyway, 15 Dec)
set -u
PKG=${1:?the Linux package}; ROMS=${2:?the roms folder}; OUT=${3:?the output folder}
IMAGE=${4:-${VF4_LINUX_IMAGE:-registry.gitlab.steamos.cloud/steamrt/sniper/sdk:latest}}; PLAT=${5:-linux/amd64}
command -v docker > /dev/null || { echo "CUSTOMIZE CYCLE FAILED: no docker"; exit 1; }
rm -rf "${OUT:?}"; mkdir -p "$OUT/pkg" "$OUT/data"; tar -xzf "$PKG" -C "$OUT/pkg" || { echo "CUSTOMIZE CYCLE FAILED: the package didn't unpack"; exit 1; }
N=6; TURN=60000; K=""
for i in $(seq 0 $((N - 1))); do t=$((40000 + i * TURN))
  open="Escape@$t,Down@$((t+400)),Down@$((t+700)),Down@$((t+1000)),Down@$((t+1300)),Return@$((t+1800)),Down@$((t+2400)),Down@$((t+2600)),Down@$((t+2800)),Down@$((t+3000)),Down@$((t+3200)),Down@$((t+3400)),Up@$((t+3700)),Up@$((t+3900)),Return@$((t+4200))"
  case $((i % 3)) in
    0) K="$K,$open,Escape@$((t+9000)),Escape@$((t+10000))";;
    1) K="$K,$open,Escape@$((t+50000)),Escape@$((t+51000))";;
    2) K="$K,$open,E@$((t+6000)),E@$((t+9000)),Escape@$((t+14000)),Escape@$((t+15000))";;
  esac
done
FIELDS=$(( (40 + N * TURN / 1000 + 15) * 60 )); LIMIT=$((FIELDS / 60 + 500))
printf 'roms = /roms/\nvolume = 0\nmusic_volume = 0\n' > "$OUT/data/settings.ini"
docker run --rm --platform "$PLAT" -v "$OUT/pkg:/w" -v "$OUT/data:/d" -v "$ROMS:/roms:ro" "$IMAGE" bash -c "
  (while sleep 1; do for p in /proc/[0-9]*; do grep -q '^VmRSS:[[:space:]]*[0-9]\{6\}' \$p/status 2>/dev/null && awk '/\[heap\]/{h=1} h&&/^Rss:/{print int(\$2/1024); exit}' \$p/smaps 2>/dev/null; done; done > /d/heap.txt) &
  cd /w/* && exec timeout $LIMIT env SDL_VIDEO_DRIVER=offscreen EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1 SDL_AUDIO_DRIVER=dummy \
  VF4PLAY_NO_DIALOGS=1 VF4PLAY_TEST_MEMORY_LINE=1 ${NO_TRIM:+VF4PLAY_NO_HEAP_TRIM=1} VF4PLAY_TEST_SWATCH_IDLE_S=3 VF4_DATA=/d VF4PLAY_TEST_MS=1 VF4PLAY_KEYS='${K#,}' \
  ./\$(ls | grep -iE '^(vf4play|VirtuaFighter4)\$' | head -1) --game /roms/vf4tuned.zip --fields $FIELDS > /d/out.txt 2>&1"; rc=$?
L="$OUT/data/log.txt"; [ -f "$L" ] || L="$OUT/data/out.txt"; [ -f "$L" ] || { echo "CUSTOMIZE CYCLE FAILED: no log (rc $rc)"; exit 1; }
c() { grep -ac "$1" "$L"; }
closes=$(c "the preview's board let go"); going=$(c 'swatches: letting the board go'); gone=$(c 'swatches: the board let go')
bad=$(grep -aciE '^freeze:|hasn.t ended after|^crash|^exit:' "$L"); quit=$(c 'quitting: done')
last=$(grep -a 'fields, ' "$L" | tail -1 | sed -E 's/.*\] ([0-9]+) fields.*/\1/'); last=${last:-0}
head -1 "$L" | cut -c1-90
case $PLAT in *arm64) lim=2300;; *) lim=2500;; esac
END_MB=${END_MB:-$lim}; mb=$(grep -a '^memory:' "$L" | awk '{print $2}'); end=$(echo "$mb" | tail -1); most=$(echo "$mb" | sort -n | tail -1)
# (without the main heap, software GL's: 25 Dec, above)
heap=$(tail -1 "$OUT/data/heap.txt" 2>/dev/null); heap=${heap:-0}; [ -n "$end" ] && end=$((end - heap))
echo "memory: ${end:-?} MB at the end (at most $END_MB) and $heap MB more in the main heap, software GL's; ${most:-?} MB in all at its most"
echo "closed $closes of $N; the swatches' board let go $gone of $going; freeze, stuck, crash or exit lines $bad; fields $last of $FIELDS; quit by itself $quit; the program's rc $rc"
ok=1; [ "$closes" -ge $N ] || ok=0; [ "$going" -ge 3 ] && [ "$gone" = "$going" ] || ok=0; [ "$bad" = 0 ] || ok=0
[ "${end:-99999}" -le "$END_MB" ] || ok=0
[ "$quit" = 1 ] && [ $rc = 0 ] || ok=0; [ "$last" -ge $((FIELDS - 700)) ] || ok=0
[ $ok = 1 ] && { echo "CUSTOMIZE CYCLE PASSED"; exit 0; }
grep -aE "^freeze:|^crash|^exit:|preview end|swatches:|customize:" "$L" | tail -10 | cut -c1-160
echo "CUSTOMIZE CYCLE FAILED (the log in $OUT/data)"; exit 1
