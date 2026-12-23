#!/bin/bash
# A color of the player's own, typed in Customize and the menu closed half a second later, is in the fight all the same
# (22 Dec: till rc10 it showed in Customize and in no fight, unless Customize was left open 20 to 30 s more). Final
# Tuned, hidden and silent: purple typed for Wolf's hair, the menu closed, Wolf picked, and the fight's pictures looked
# at for purple. Before a release (docs/RELEASE.md).
#
#   tools/mac/typed-color.sh ROMS OUT [canary] [PROGRAM]     (canary: the fix taken out, which must fail)
set -u
ROMS=${1:?the roms folder}; OUT=${2:?the output folder}; CANARY=${3:-}; B=${4:-"$(cd "$(dirname "$0")/../.." && pwd)/build/bin/vf4play"}
command -v magick > /dev/null || { echo "TYPED COLOR FAILED: no ImageMagick"; exit 1; }
rm -rf "${OUT:?}"; mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd); printf 'roms = %s/\nlanguage = en\nvolume = 0\nmusic_volume = 0\n' "$ROMS" > "$OUT/settings.ini"
# (Start, three right and one down: Wolf; Punch: Type A; Punch: Normal mode; Start: the entrances skipped)
cat > "$OUT/fight.txt" <<'TXT'
960 966 START -
1150 1153 R -
1185 1188 R -
1220 1223 R -
1260 1263 D -
1310 1313 P -
1400 1403 P -
1440 1443 P -
1480 1483 P -
1800 1806 START -
TXT
# (Customize, three fighters on: Wolf; Hair & eyes; the "#" after the hair's own colors: AA00FF; put on; and out of the menu)
K="Escape@8000,Down@8400,Down@8700,Down@9000,Down@9300,Return@9700,E@12000,E@12700,E@13400,Down@15000,Down@15300,Down@15600,Down@15900,Down@16200,Return@17000,Right@17500,Right@17800,Right@18100,Right@18400,Return@18800,A@19300,A@19500,0@19700,0@19900,F@20100,F@20300,Return@20800,Escape@21300,Escape@21600,Escape@21900,Escape@22200"
SHOTS=""; for t in 68000 71000 74000 77000 80000; do SHOTS="$SHOTS${SHOTS:+,}$t:$OUT/s$t.bmp"; done
X="X=1"; [ "$CANARY" = canary ] && X="VF4PLAY_TEST_NO_KEEP=1"
(cd "$OUT" && exec env $X VF4_DATA="$OUT" VF4PLAY_HIDDEN=1 VF4PLAY_NO_DIALOGS=1 SDL_AUDIO_DRIVER=dummy VF4PLAY_SIZE=1280x720 VF4PLAY_TEST_MS=1 \
  VF4PLAY_KEYS="$K" VF4PLAY_SHOTS="$SHOTS" "$B" --game "$ROMS/vf4tuned.zip" --script "$OUT/fight.txt" > "$OUT/out.txt" 2>&1) & P=$!
for i in $(seq 1 130); do kill -0 $P 2>/dev/null || break; [ -f "$OUT/s80000.bmp" ] && break; sleep 1; done; sleep 1; kill $P 2>/dev/null; wait $P 2>/dev/null
seen=0; n=0; say=""
for f in "$OUT"/s*.bmp; do [ -f "$f" ] || continue
  p=$(magick "$f" -resize '1280x720!' -fx '(r>0.3 && b>0.42 && g<r*0.55 && g<b*0.5) ? 1 : 0' -format '%[fx:int(mean*w*h+0.5)]' info:); say="$say $p"; n=$((n + 1)); [ "${p:-0}" -gt 800 ] && seen=$((seen + 1)); done
echo "purple pixels in $n pictures of the fight:$say; $(grep -aE '^swatches: fighter' "$OUT/log.txt" 2>/dev/null | tr '\n' ';' | cut -c1-200)"
if [ "$CANARY" = canary ]; then
  [ $n -ge 4 ] && [ $seen = 0 ] && { echo "canary: without the fix there's none, as it must be"; exit 0; }
  echo "TYPED COLOR CANARY PASSED WITHOUT THE FIX: this check sees nothing"; exit 1
fi
[ $n -ge 4 ] && [ $seen -ge 3 ] && { echo "TYPED COLOR PASSED"; exit 0; }
echo "TYPED COLOR FAILED (the pictures and the log in $OUT)"; exit 1
