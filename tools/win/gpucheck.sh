#!/bin/bash
# The graphics checks that need no game, built for Windows: gpucheck.exe (the 3D and the Sharp upscaler on SDL's GPU
# API against the CPU's) and crttest.exe (the CRT colours' shader, pixel by pixel), console programs, beside the
# SDL3.dll given: the one a release ships is the one to ask (GitHub issue 25 was that DLL's own vertex shader against
# our fragment shader). With CANARY_REF (a tag: v1.0.0-rc7), crttest-canary.exe too, with that tag's shaders: on
# Direct3D 12 it must fail, or the machine asked isn't holding Direct3D 12's rules.
#   tools/win/gpucheck.sh SDL_INCLUDE_DIR SDL3.dll OUT       (on the Mac: MinGW-w64, as build.sh; on Windows: MSYS2's)
# Then, on Windows (a machine with no graphics card runs Direct3D 12 on WARP, Microsoft's software driver):
#   set SDL_GPU_DRIVER=direct3d12 & gpucheck.exe & set SDL_RENDER_DRIVER=gpu & crttest.exe
# .github/workflows/d3d12-warp.yml does all of it on GitHub's Windows machines.
set -e
INC=$(cd "${1:?the SDL include folder}" && pwd); DLL=$(cd "$(dirname "${2:?SDL3.dll}")" && pwd)/$(basename "$2"); OUT=${3:?the folder for the programs}
cd "$(dirname "$0")/../.."
mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd)
T=x86_64-w64-mingw32
N=$(sysctl -n hw.ncpu 2>/dev/null || nproc)
make -j$N CXX=$T-g++ OBJ=build/wingpu/obj BIN=build/wingpu/bin PROFDATA=none METAL=0 \
	LDLIBS="-static" SDL_CFLAGS="-I$INC" SDL_LIBS="$DLL" \
	build/wingpu/bin/gpucheck
cp build/wingpu/bin/gpucheck.exe "$DLL" "$OUT/"
# (crttest is one file and SDL: built here, the compiler's own libraries linked in, as the game's are)
$T-g++ -std=c++20 -O2 -I"$INC" tools/crttest.cpp "$DLL" -static -o "$OUT/crttest.exe"
if [ -n "$CANARY_REF" ]; then
	C=build/wingpu/canary; rm -rf $C; mkdir -p $C/tools $C/src/host
	cp tools/crttest.cpp $C/tools/
	git show "$CANARY_REF:src/host/crt_colours.h" > $C/src/host/crt_colours.h
	$T-g++ -std=c++20 -O2 -I"$INC" $C/tools/crttest.cpp "$DLL" -static -o "$OUT/crttest-canary.exe"
fi
ls -la "$OUT"
