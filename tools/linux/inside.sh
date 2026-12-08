#!/bin/bash
# Runs inside the build container (see build.sh): SDL3 (shared, shipped beside the game), FreeType and zstd (static),
# then the game and its package, all in build/linux-$ARCH.
set -e
D=build/linux-$ARCH
mkdir -p $D
N=$(nproc)
if [ ! -f $D/sdl/lib/libSDL3.so.0 ]; then
	rm -rf $D/SDL-src $D/sdl-build
	tar xzf build/deps/SDL3.tar.gz -C $D && mv $D/SDL3-3.4.18 $D/SDL-src
	cmake -S $D/SDL-src -B $D/sdl-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$PWD/$D/sdl \
		-DCMAKE_INSTALL_LIBDIR=lib -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_STATIC=OFF >/dev/null
	cmake --build $D/sdl-build >/dev/null
	cmake --install $D/sdl-build >/dev/null
fi
if [ ! -f $D/ft/lib/libfreetype.a ]; then
	rm -rf $D/ft-src $D/ft-build
	tar xJf build/deps/freetype.tar.xz -C $D && mv $D/freetype-2.14.3 $D/ft-src
	cmake -S $D/ft-src -B $D/ft-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$PWD/$D/ft \
		-DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DBUILD_SHARED_LIBS=OFF -DFT_DISABLE_ZLIB=ON \
		-DFT_DISABLE_BZIP2=ON -DFT_DISABLE_PNG=ON -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON >/dev/null
	cmake --build $D/ft-build >/dev/null
	cmake --install $D/ft-build >/dev/null
fi
if [ ! -f $D/zstd/lib/libzstd.a ]; then
	rm -rf $D/zstd-src $D/zstd-build
	tar xzf build/deps/zstd.tar.gz -C $D && mv $D/zstd-1.5.7 $D/zstd-src
	cmake -S $D/zstd-src/build/cmake -B $D/zstd-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$PWD/$D/zstd \
		-DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DZSTD_BUILD_SHARED=OFF -DZSTD_BUILD_STATIC=ON \
		-DZSTD_BUILD_PROGRAMS=OFF -DZSTD_BUILD_TESTS=OFF -DZSTD_LEGACY_SUPPORT=OFF >/dev/null
	cmake --build $D/zstd-build >/dev/null
	cmake --install $D/zstd-build >/dev/null
fi
# the game (zlib is the system's: every Steam install's and every Linux's libz.so.1); no link-time optimization (the
# Steam Runtime's gcc 14 stops in lto1 with an internal error on it)
make -j$N CXX=$CXX OBJ=$D/obj BIN=$D/bin PROFDATA=none METAL=0 EXTRA_CFLAGS=-fno-lto VF4_VERSION="$VF4_VERSION" VF4_DATE="$VF4_DATE" VF4_COMMIT="$VF4_COMMIT" \
	SDL_CFLAGS="-I$PWD/$D/sdl/include" SDL_LIBS="-L$PWD/$D/sdl/lib -lSDL3 -lpthread -ldl "'-Wl,-rpath,\$$ORIGIN/lib' \
	FT_CFLAGS="-I$PWD/$D/ft/include/freetype2" FT_LIBS="$PWD/$D/ft/lib/libfreetype.a" \
	ZSTD_CFLAGS="-I$PWD/$D/zstd/include" ZSTD_LIBS="$PWD/$D/zstd/lib/libzstd.a" \
	$D/bin/vf4play ${TOOLS:+$D/bin/vf4frame $D/bin/vf4shot}
# the package: everything in its folder (portable: the settings and saves beside the program)
P=$D/VirtuaFighter4
rm -rf $P && mkdir -p $P/lib $P/roms $P/assets
cp $D/bin/vf4play $P/VirtuaFighter4 && strip $P/VirtuaFighter4
cp -L $D/sdl/lib/libSDL3.so.0 $P/lib/
cp -R assets/ui assets/fonts $P/assets/
cp assets/icon/icon.png $P/icon.png
cp tools/linux/README.txt tools/linux/VirtuaFighter4.sh $D/LICENSES.txt $P/
chmod +x $P/VirtuaFighter4 $P/VirtuaFighter4.sh
tar czf $D/VirtuaFighter4Recomp-linux-$ARCH.tar.gz -C $D VirtuaFighter4
