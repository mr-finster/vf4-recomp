#!/bin/bash
# Record a lockstep reference run (docs/step2-core.md): the build-snd core at the real clock, one retro_run per
# field, the player's own EEPROM and serial-chip files, a fixed clock, blank SRAM.
# Usage: lockref.sh RUNDIR FIELDS [SCRIPT] [TRACE_FROM TRACE_COUNT]
# Writes RUNDIR/state.bin (every field) and, with a trace window, trace.bin, io.bin and sched.txt.
set -u
run=$1; fields=$2; script=${3:-}; from=${4:-}; count=${5:-}
ref=${VF4REF:-$HOME/vf4-ref}
game=${VF4GAME:-$HOME/Downloads/vf4evoct.zip}
bios=$(dirname "$game")/naomi2.zip
rm -rf "$run"; mkdir -p "$run"
unzip -p "$bios" main_eeprom.bin > "$run/main_eeprom.bin"
unzip -p "$bios" x76f100_eeprom.bin > "$run/x76f100_eeprom.bin"
export VF4_MAIN_EEPROM="$run/main_eeprom.bin" VF4_SERIAL="$run/x76f100_eeprom.bin" VF4STATE_DUMP="$run/state.bin"
if [ -n "$from" ]; then
	export VF4TRACE="$run/trace.bin:$from:$count" VF4IOTRACE="$run/io.bin" VF4SCHED="$run/sched.txt"
fi
args=(--core "$ref/build-snd/flycast_libretro.dylib" --game "$game" --data "$run" --frames "$fields" --shot-every ${SHOT_EVERY:-600}
      --opt reicast_region=Europe --opt reicast_enable_dsp=enabled --opt reicast_vblank_pacing=enabled
      --opt reicast_allow_service_buttons=enabled)
[ -n "$script" ] && args+=(--script "$script")
"$ref/bin/retrohost" "${args[@]}" > "$run/stdout.txt" 2>&1
echo "$(basename "$run") exit=$? $(grep 'retrohost:' "$run/stdout.txt" | tail -1)"
