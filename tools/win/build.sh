#!/bin/bash
# The Windows release, cross-compiled on the Mac with MinGW-w64 (brew install mingw-w64), as VF1-VF3 Recomp's:
# build/win/VirtuaFighter4Recomp-windows.zip with VirtuaFighter4.exe, SDL3.dll, the assets, README and LICENSES.
# No ROMs or anything made from them: the player's own sets are found or chosen at the first launch. SDL3, FreeType,
# zlib and zstd come from the checked tarballs tools/mac/deps.sh fetches. The 3D is drawn through SDL's GPU API
# (Vulkan) where there is a Vulkan driver, else on the CPU; SDL shows the picture through Direct3D, Vulkan or OpenGL,
# as it finds.
#   tools/win/build.sh                 (VF4_VERSION=v0.1.0 for a release)
#   tools/win/build.sh vf4run          (also vf4run.exe and vf4frame.exe, for the reference checks under Wine)
#   tools/win/build-pgo.sh GAME.zip    (a release's: built with a profile of the game running, 13 Dec)
# WIN_EXTRA_CFLAGS, WIN_EXTRA_LD: added to the game's compile and link (build-pgo.sh's)
set -e
cd "$(dirname "$0")/../.."
SDL_VERSION=3.4.18
FT_VERSION=2.14.3
ZLIB_VERSION=1.3.1
ZSTD_VERSION=1.5.7
T=x86_64-w64-mingw32
D=$PWD/build/win
mkdir -p $D
[ -f build/deps/SDL3.tar.gz ] && [ -f build/deps/zlib.tar.gz ] && [ -f build/deps/zstd.tar.gz ] || tools/mac/deps.sh
N=$(sysctl -n hw.ncpu 2>/dev/null || nproc)

cat > $D/toolchain.cmake <<TC
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER $T-gcc)
set(CMAKE_CXX_COMPILER $T-g++)
set(CMAKE_RC_COMPILER $T-windres)
set(CMAKE_FIND_ROOT_PATH $(dirname $(dirname $(which $T-gcc)))/$T)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
TC

# SDL3 (SDL3.dll, shipped next to the game), built once
if [ ! -f $D/sdl/bin/SDL3.dll ]; then
	rm -rf $D/SDL-src $D/sdl-build
	tar xzf build/deps/SDL3.tar.gz -C $D && mv $D/SDL3-$SDL_VERSION $D/SDL-src
	cmake -S $D/SDL-src -B $D/sdl-build -G "Unix Makefiles" -DCMAKE_TOOLCHAIN_FILE=$D/toolchain.cmake -DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_INSTALL_PREFIX=$D/sdl -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_STATIC=OFF >/dev/null
	cmake --build $D/sdl-build -j$N >/dev/null
	cmake --install $D/sdl-build >/dev/null
fi
# FreeType (static), built once
if [ ! -f $D/ft/lib/libfreetype.a ]; then
	rm -rf $D/ft-src $D/ft-build
	tar xJf build/deps/freetype.tar.xz -C $D && mv $D/freetype-$FT_VERSION $D/ft-src
	cmake -S $D/ft-src -B $D/ft-build -G "Unix Makefiles" -DCMAKE_TOOLCHAIN_FILE=$D/toolchain.cmake -DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_INSTALL_PREFIX=$D/ft -DBUILD_SHARED_LIBS=OFF -DFT_DISABLE_ZLIB=ON -DFT_DISABLE_BZIP2=ON \
		-DFT_DISABLE_PNG=ON -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON >/dev/null
	cmake --build $D/ft-build -j$N >/dev/null
	cmake --install $D/ft-build >/dev/null
fi
# zlib (static), built once
if [ ! -f $D/zlib/lib/libz.a ]; then
	rm -rf $D/zlib-src && tar xzf build/deps/zlib.tar.gz -C $D && mv $D/zlib-$ZLIB_VERSION $D/zlib-src
	make -C $D/zlib-src -f win32/Makefile.gcc PREFIX=$T- libz.a >/dev/null
	mkdir -p $D/zlib/lib $D/zlib/include
	cp $D/zlib-src/libz.a $D/zlib/lib/ && cp $D/zlib-src/zlib.h $D/zlib-src/zconf.h $D/zlib/include/
fi
# zstd (static, the GD-ROM images), built once
if [ ! -f $D/zstd/lib/libzstd.a ]; then
	rm -rf $D/zstd-src $D/zstd-build
	tar xzf build/deps/zstd.tar.gz -C $D && mv $D/zstd-$ZSTD_VERSION $D/zstd-src
	cmake -S $D/zstd-src/build/cmake -B $D/zstd-build -G "Unix Makefiles" -DCMAKE_TOOLCHAIN_FILE=$D/toolchain.cmake \
		-DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$D/zstd -DZSTD_BUILD_SHARED=OFF -DZSTD_BUILD_STATIC=ON \
		-DZSTD_BUILD_PROGRAMS=OFF -DZSTD_BUILD_TESTS=OFF -DZSTD_LEGACY_SUPPORT=OFF -DZSTD_MULTITHREAD_SUPPORT=OFF >/dev/null
	cmake --build $D/zstd-build -j$N >/dev/null
	cmake --install $D/zstd-build >/dev/null
fi

# the icon, the manifest (UTF-8 file names) and the version (Properties > Details), as resources: an unsigned exe
# that says nothing about itself is what antivirus heuristics flag most. Between tags (or before the first) the
# version is a commit: its numbers are then 0.0.0.0, the strings carry the commit.
VER=${VF4_VERSION:-$(git describe --tags --always 2>/dev/null || echo v0.0.0)}
export VF4_VERSION=$VER
if echo "$VER" | grep -qE '^v?[0-9]+(\.[0-9]+)*(-(alpha|beta|rc)[0-9]*)?(-[0-9]+-g[0-9a-f]+)?$'; then
	V4=$(echo "$VER" | sed -E 's/^v//; s/-([0-9]+)-g[0-9a-f]+$/.\1/; s/-(alpha|beta|rc)[0-9]*//' | awk -F. '{ printf "%d,%d,%d,%d", $1, $2, $3, $4 }')
else
	V4=0,0,0,0
fi
cat > $D/vf4.rc <<RC
1 ICON "$PWD/assets/icon/VF4.ico"
1 24 "$PWD/tools/win/VirtuaFighter4.manifest"
1 VERSIONINFO
FILEVERSION $V4
PRODUCTVERSION $V4
FILEOS 0x40004
FILETYPE 0x1
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904b0"
    BEGIN
      VALUE "CompanyName", "Virtua Fighter 4 Recomp"
      VALUE "FileDescription", "Virtua Fighter 4 Recomp"
      VALUE "FileVersion", "$VER"
      VALUE "InternalName", "VirtuaFighter4"
      VALUE "LegalCopyright", "Unofficial fan-made port. Not affiliated with or endorsed by SEGA."
      VALUE "OriginalFilename", "VirtuaFighter4.exe"
      VALUE "ProductName", "Virtua Fighter 4 Recomp"
      VALUE "ProductVersion", "$VER"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
RC
$T-windres $D/vf4.rc -O coff -o $D/vf4_res.o

# the game: libgcc, libstdc++ and winpthreads linked in, so SDL3.dll is the only DLL it brings
TARGETS=build/win/bin/vf4play
[ "$1" = vf4run ] && TARGETS="$TARGETS build/win/bin/vf4run build/win/bin/vf4frame"
make -j$N CXX=${WIN_CXX:-$T-g++} OBJ=build/win/obj BIN=build/win/bin PROFDATA=none METAL=0 \
	EXTRA_CFLAGS="-I$D/zlib/include -ffile-prefix-map=$PWD=. $WIN_EXTRA_CFLAGS" \
	LDLIBS="$D/vf4_res.o -L$D/zlib/lib -lz -lws2_32 -liphlpapi -lwinhttp -mwindows -static -Wl,--stack,16777216 $WIN_EXTRA_LD" \
	SDL_CFLAGS="-I$D/sdl/include" SDL_LIBS="$D/sdl/lib/libSDL3.dll.a" \
	FT_CFLAGS="-I$D/ft/include/freetype2" FT_LIBS="$D/ft/lib/libfreetype.a" \
	ZSTD_CFLAGS="-I$D/zstd/include -I$D/zlib/include" ZSTD_LIBS="$D/zstd/lib/libzstd.a" \
	PLAY_LDLIBS="-Wl,--wrap=__mingw_vfprintf" $TARGETS

# the package
P=$D/VirtuaFighter4
rm -rf $P && mkdir -p $P/assets
cp build/win/bin/vf4play.exe $P/VirtuaFighter4.exe
# (its unstripped copy kept by commit: a crash report's addresses looked up in it, addr2line -f -C -e)
mkdir -p $D/syms && cp build/win/bin/vf4play.exe $D/syms/VirtuaFighter4-$(git rev-parse --short HEAD).exe
$T-strip $P/VirtuaFighter4.exe
cp $D/sdl/bin/SDL3.dll $P/
cp -R assets/ui assets/fonts $P/assets/
cp tools/win/README.txt $P/
tools/release/licenses.sh $P/LICENSES.txt --windows
rm -f $D/VirtuaFighter4Recomp-windows.zip
(cd $D && zip -qr VirtuaFighter4Recomp-windows.zip VirtuaFighter4)
ls -la $P $D/VirtuaFighter4Recomp-windows.zip
