#!/bin/sh
# The Mac release's player: vf4play for Apple silicon and Intel (one universal program, each half built on its own and
# joined with lipo), macOS 11 and later, with SDL3, FreeType and zstd built in (static, from build/deps: see
# tools/mac/deps.sh), as VF3 Recomp's. No profile-guided optimization (it timed within 0.5 ms of a plain build:
# docs/sweep-2026-11.md), so a release never depends on a profile in build/.
#   tools/mac/build_release.sh      ->  build/rel/bin/vf4play
set -e
cd "$(dirname "$0")/../.."
MIN=${VF4_MACOS_MIN:-11.0}
DEPS=build/deps/mac
lipo $DEPS/lib/libSDL3.a -verify_arch arm64 x86_64 2>/dev/null && lipo $DEPS/lib/libzstd.a -verify_arch arm64 x86_64 2>/dev/null || tools/mac/deps.sh
FW="-Wl,-framework,CoreMedia -Wl,-framework,CoreVideo -Wl,-framework,Cocoa -Wl,-weak_framework,UniformTypeIdentifiers \
-Wl,-framework,IOKit -Wl,-framework,ForceFeedback -Wl,-framework,Carbon -Wl,-framework,CoreAudio -Wl,-framework,AudioToolbox \
-Wl,-framework,AVFoundation -Wl,-framework,Foundation -Wl,-framework,GameController -Wl,-framework,Metal \
-Wl,-framework,QuartzCore -Wl,-weak_framework,CoreHaptics"
for ARCH in arm64 x86_64; do
	make -s -j10 OBJ=build/rel/obj-$ARCH BIN=build/rel/bin-$ARCH PROFDATA=none \
		CXX="clang++ -arch $ARCH -mmacosx-version-min=$MIN" \
		SDL_CFLAGS="-I$DEPS/include" SDL_LIBS="$DEPS/lib/libSDL3.a $FW -liconv" \
		FT_CFLAGS="-I$DEPS/include/freetype2" FT_LIBS="$DEPS/lib/libfreetype.a" \
		ZSTD_CFLAGS="-I$DEPS/include" ZSTD_LIBS="$DEPS/lib/libzstd.a" \
		build/rel/bin-$ARCH/vf4play
	# (nothing from Homebrew: only the system's own libraries)
	if otool -L build/rel/bin-$ARCH/vf4play | grep -q -E '/opt/homebrew|/usr/local'; then
		otool -L build/rel/bin-$ARCH/vf4play
		echo "build/rel/bin-$ARCH/vf4play links a library outside macOS" >&2
		exit 1
	fi
done
mkdir -p build/rel/bin
lipo -create build/rel/bin-arm64/vf4play build/rel/bin-x86_64/vf4play -output build/rel/bin/vf4play
lipo -archs build/rel/bin/vf4play
