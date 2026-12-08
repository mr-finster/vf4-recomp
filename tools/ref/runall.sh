#!/bin/bash
# Run every measurement script with logging, N at a time, each in its own data folder.
# Usage: runall.sh SCRIPTDIR RUNDIR GAMEZIP [N]
# Needs bin/retrohost and a core under $VF4REF (default ~/vf4-ref). CORE picks the core build folder
# (default build-retro; build-snd for the ARM7 interpreter build). EXTRA adds retrohost options.
set -u
scripts=$1; runs=$2; game=$3; n=${4:-8}
ref=${VF4REF:-$HOME/vf4-ref}
core=${CORE:-build-retro}
extra=${EXTRA:-}
mkdir -p "$runs"

one() {
	s=$1
	name=$(basename "$s" .txt)
	frames=$(sed -n 's/^# frames //p' "$s")
	d="$runs/$name"
	rm -rf "$d"; mkdir -p "$d/out"
	# Frames every 600 calls are enough to follow what happened without filling the disk.
	VF4LOG_DIR="$d/out" "$ref/bin/retrohost" --core "$ref/$core/flycast_libretro.dylib" \
		--game "$game" --data "$d" --frames "$frames" --shot-every 600 --script "$s" \
		--opt reicast_region=Europe --opt reicast_allow_service_buttons=enabled $extra \
		> "$d/stdout.txt" 2>&1
	echo "$name exit=$? $(grep 'retrohost:' "$d/stdout.txt" | tail -1)"
}
export -f one
export runs game ref core extra
ls "$scripts"/*.txt | xargs -P "$n" -I{} bash -c 'one {}'
