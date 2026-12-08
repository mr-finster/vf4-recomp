#!/bin/sh
# SDL3, FreeType and zstd for the Mac release, from their release tarballs (each checked against the SHA-256
# Homebrew uses), built static and universal (Apple silicon and Intel), macOS 11 and later, into build/deps/mac (as
# VF3 Recomp's tools/mac/deps.sh, with zstd for the GD-ROM images). Both: the SH-4's floating point is set up for
# ARM64 and x86-64 alike (src/sh4/sh4.cpp), checked the same against the reference (docs/step3-recompiler.md).
set -e
cd "$(dirname "$0")/../.."
MIN=${VF4_MACOS_MIN:-11.0}
mkdir -p build/deps && cd build/deps
fetch() { [ -f "$2" ] || curl -fsSL -o "$2" "$1"; echo "$3  $2" | shasum -a 256 -c -; }
fetch https://github.com/libsdl-org/SDL/releases/download/release-3.4.18/SDL3-3.4.18.tar.gz SDL3.tar.gz \
	9c75cf16330322c217dedd2e0609f1124f1b54b8633e763467b4684d0f4334a3
fetch https://downloads.sourceforge.net/project/freetype/freetype2/2.14.3/freetype-2.14.3.tar.xz freetype.tar.xz \
	36bc4f1cc413335368ee656c42afca65c5a3987e8768cc28cf11ba775e785a5f
fetch https://github.com/facebook/zstd/archive/refs/tags/v1.5.7.tar.gz zstd.tar.gz \
	37d7284556b20954e56e1ca85b80226768902e2edabd3b649e9e72c0c9012ee3
# (zlib: the Windows build's, which hasn't the system's; only its tarball here)
fetch https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz zlib.tar.gz \
	9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23
[ "$(uname)" = Darwin ] || exit 0   # (elsewhere only the tarballs: the Windows and Linux builds use them)
rm -rf SDL3-3.4.18 freetype-2.14.3 zstd-1.5.7 sdl-build ft-build zstd-build mac
tar xzf SDL3.tar.gz && tar xJf freetype.tar.xz && tar xzf zstd.tar.gz
P=$PWD/mac
COMMON="-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64 -DCMAKE_OSX_DEPLOYMENT_TARGET=$MIN -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$P"
cmake -S SDL3-3.4.18 -B sdl-build $COMMON -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF \
	-DSDL_EXAMPLES=OFF
cmake --build sdl-build -j10 && cmake --install sdl-build
cmake -S freetype-2.14.3 -B ft-build $COMMON -DBUILD_SHARED_LIBS=OFF \
	-DFT_DISABLE_ZLIB=ON -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_PNG=ON -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON
cmake --build ft-build -j10 && cmake --install ft-build
cmake -S zstd-1.5.7/build/cmake -B zstd-build $COMMON -DZSTD_BUILD_SHARED=OFF -DZSTD_BUILD_STATIC=ON \
	-DZSTD_BUILD_PROGRAMS=OFF -DZSTD_BUILD_TESTS=OFF -DZSTD_LEGACY_SUPPORT=OFF
cmake --build zstd-build -j10 && cmake --install zstd-build
ls -la "$P/lib"
for l in libSDL3.a libfreetype.a libzstd.a; do echo "$l: $(lipo -archs "$P/lib/$l")"; done
