#!/bin/bash
# Customize closed while its last picture is still being told of: the board's end must wait for it. Hidden and silent.
#
#   tools/mac/customize-late-done.sh ROMS OUT
#
# The GPU's thread frees a picture's slot, then calls done(tag), which writes in the board's lists. Till rc6 a board's end
# waited for the slots alone, and one ended in the microseconds between was written to after it was gone: a crash as
# Customize closed ("std::bad_array_new_length"), met once in a dozen runs on arm64 Linux (16 Dec). Here that moment is
# 200 ms long (VF4_TEST_LATE_DONE_MS), through Metal and through SDL's GPU API (Windows' and Linux's way): five visits, no
# crash, a clean quit. Its canary (VF4_TEST_NO_DONE_WAIT=1, not waited for) must end in a crash, both ways.
set -u
ROMS=${1:?the roms folder}; OUT=${2:?the output folder}; B="$(cd "$(dirname "$0")/../.." && pwd)/build/bin/vf4play"; bad=0
K=""; for i in 0 1 2 3 4; do t=$((15000 + i * 14000)); K="$K,Escape@$t,Down@$((t+400)),Down@$((t+700)),Down@$((t+1000)),Down@$((t+1300)),Return@$((t+1800)),Down@$((t+2400)),Down@$((t+2600)),Down@$((t+2800)),Down@$((t+3000)),Down@$((t+3200)),Down@$((t+3400)),Up@$((t+3700)),Up@$((t+3900)),Return@$((t+4200)),Escape@$((t+9000)),Escape@$((t+9400))"; done
run() { # name, extra environment; sets CLOSED, QUIT, RC
  local D="$OUT/$1" p i; rm -rf "${D:?}"; mkdir -p "$D"; printf 'roms = %s/\nvolume = 0\nmusic_volume = 0\n' "$ROMS" > "$D/settings.ini"
  (cd "$D" && exec env $2 VF4_TEST_LATE_DONE_MS=200 VF4_DATA="$D" VF4PLAY_HIDDEN=1 VF4PLAY_NO_DIALOGS=1 SDL_AUDIO_DRIVER=dummy VF4PLAY_SIZE=1280x720 VF4PLAY_TEST_MS=1 VF4PLAY_KEYS="${K#,}" \
    "$B" --game "$ROMS/vf4tuned.zip" --fields 5400 > out.txt 2>&1) 2>/dev/null & p=$!
  for i in $(seq 1 150); do kill -0 $p 2>/dev/null || break; sleep 1; done; kill $p 2>/dev/null; wait $p 2>/dev/null; RC=$?
  CLOSED=$(grep -ac "preview's board let go" "$D/log.txt"); QUIT=$(grep -ac 'quitting: done' "$D/log.txt")
  echo "$1: closed $CLOSED of 5, clean quit $QUIT, the program's rc $RC"
}
for way in "metal X=1" "sdlgpu VF4PLAY_TEST_PREVIEW_SDLGPU=1"; do
  run "${way%% *}" "${way#* }"; [ "$CLOSED" = 5 ] && [ "$QUIT" = 1 ] && [ $RC = 0 ] || bad=1
  run "${way%% *}-canary" "${way#* } VF4_TEST_NO_DONE_WAIT=1"; [ "$QUIT" = 0 ] && [ $RC != 0 ] || { echo "the canary didn't crash: this check sees nothing"; bad=1; }
done
[ $bad = 0 ] && { echo "CUSTOMIZE LATE DONE PASSED"; exit 0; }; echo "CUSTOMIZE LATE DONE FAILED"; exit 1
