#!/bin/bash
# Rollback sizing: run every script with retrohost --state-diff on the fast core (no logging,
# Flycast's recompiler), N at a time, each in its own data folder.
# Usage: runstate.sh SCRIPTDIR RUNDIR GAMEZIP [N]
set -u
scripts=$1; runs=$2; game=$3; n=${4:-8}
ref=${VF4REF:-$HOME/vf4-ref}
mkdir -p "$runs"

one() {
	s=$1
	name=$(basename "$s" .txt)
	frames=$(sed -n 's/^# frames //p' "$s")
	d="$runs/$name"
	rm -rf "$d"; mkdir -p "$d"
	VF4STATE_MAP="$d/statemap.txt" "$ref/bin/retrohost" --core "$ref/build-retro/flycast_libretro.dylib" \
		--game "$game" --data "$d" --frames "$frames" --script "$s" --state-diff "$d/statediff.txt" \
		--opt reicast_region=Europe --opt reicast_allow_service_buttons=enabled \
		--opt reicast_enable_dsp=enabled > "$d/stdout.txt" 2>&1
	echo "$name exit=$? $(grep 'retrohost:' "$d/stdout.txt" | tail -1)"
}
export -f one
export runs game ref
ls "$scripts"/*.txt | xargs -P "$n" -I{} bash -c 'one {}'
