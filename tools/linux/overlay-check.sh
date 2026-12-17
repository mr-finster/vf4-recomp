#!/bin/bash
# Customize opened with a Vulkan overlay on that knows one device alone (tools/test/one-device-overlay.c): an ARM64 Linux
# package in Docker, on Mesa's software Vulkan. Customize's boards make devices of their own, with no window; such an
# overlay takes the newest for the window's, and ended the game as the next picture was shown (a tester's HudSight, 16 Dec).
#
#   tools/linux/overlay-check.sh PACKAGE.tar.gz ROMS OUT IMAGE [canary | none]
#     IMAGE: one with a Vulkan loader of 1.3.234 or later, lavapipe, gcc and Vulkan's headers. OUT in a folder Docker sees.
# PASSED when Customize opened, its preview's device was made, the overlay saw the window's alone, and the game went on to
# its end. canary: the overlays let onto those devices too, as till rc6: it must crash. none: with no overlay.
set -u
PKG=${1:?the package}; ROMS=${2:?the roms folder}; OUT=${3:?the output folder}; IMAGE=${4:?the image}; MODE=${5:-}
rm -rf "${OUT:?}"; mkdir -p "$OUT/pkg" "$OUT/data" "$OUT/layer"; tar -xzf "$PKG" -C "$OUT/pkg"
cp "$(dirname "$0")/../test/one-device-overlay.c" "$OUT/layer/"
printf 'roms = /roms/\nvolume = 0\nmusic_volume = 0\n' > "$OUT/data/settings.ini"
cat > "$OUT/layer/overlay.json" <<J
{"file_format_version": "1.2.0", "layer": {"name": "VK_LAYER_TEST_one_device_overlay", "type": "GLOBAL", "library_path": "/l/overlay.so",
 "api_version": "1.3.0", "implementation_version": "1", "description": "a test", "functions": {"vkNegotiateLoaderLayerInterfaceVersion": "vkNegotiateLoaderLayerInterfaceVersion"},
 "disable_environment": {"NO_TEST_OVERLAY": "1"}}}
J
X="VF4PLAY_TEST_NO_LAYERS=1"; [ "$MODE" = canary ] && X="X=1"; L="VK_ADD_IMPLICIT_LAYER_PATH=/l"; [ "$MODE" = none ] && L="Y=1"
K="Escape@30000,Down@30400,Down@30700,Down@31000,Down@31300,Return@31800,Down@32400,Down@32700,Down@33000,Down@33300,Return@33600,Escape@60000,Escape@61000"
docker run --rm --platform linux/arm64 --entrypoint bash -v "$OUT/pkg:/w" -v "$OUT/data:/d" -v "$OUT/layer:/l" -v "$ROMS:/roms:ro" "$IMAGE" -c "
  cc -shared -fPIC -O1 -o /l/overlay.so /l/one-device-overlay.c || exit 9
  cd /w/* && exec timeout 400 env $X $L VK_DRIVER_FILES=\$(ls /usr/share/vulkan/icd.d/lvp_icd*.json | head -1) SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy VF4PLAY_NO_DIALOGS=1 VF4PLAY_SIZE=640x480 \
  VF4_DATA=/d VF4PLAY_TEST_MS=1 VF4PLAY_KEYS='$K' ./VirtuaFighter4 --game /roms/vf4tuned.zip --fields 4500 > /d/out.txt 2>&1"; rc=$?
T="$OUT/data/log.txt"; [ -f "$T" ] || T="$OUT/data/out.txt"
c() { cat "$OUT/data/log.txt" "$OUT/data/out.txt" 2>/dev/null | sort -u | grep -ac "$1"; }
grep -aE "GPU's driver|^crash|^exit|preview|quitting: done" "$T" | head -12 | cut -c1-150
d=$(cat "$OUT/data/out.txt" "$OUT/data/log.txt" 2>/dev/null | grep -ac 'overlay: a device seen'); vk=$(c "the GPU's driver: vulkan"); done=$(c 'quitting: done'); bad=$(c '^crash')
echo "Vulkan $vk; devices the overlay saw $d; crash lines $bad; quit by itself $done; rc $rc"
ok=0; [ "$vk" -ge 1 ] && [ "$done" -ge 1 ] && [ "$bad" = 0 ] && ok=1
if [ "$MODE" = canary ]; then [ $ok = 0 ] && [ "$bad" -ge 1 ] && { echo "canary: the overlay on Customize's device ends the game, as it must"; exit 0; }; echo "OVERLAY CHECK CANARY: no crash: this check sees nothing"; exit 1; fi
[ $ok = 1 ] && { echo "OVERLAY CHECK PASSED"; exit 0; }; echo "OVERLAY CHECK FAILED"; exit 1
