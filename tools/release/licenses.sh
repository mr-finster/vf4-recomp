#!/bin/sh
# Writes LICENSES.txt for a download: the notices of everything built into the program (as VF3 Recomp's).
#   tools/release/licenses.sh [out] [--windows]    (default build/package/LICENSES.txt; --windows adds zlib, built in
#   there, and the MinGW-w64 runtime and winpthreads the Windows build links in)
# SDL3's, FreeType's, zstd's and zlib's come from their release tarballs in build/deps (tools/mac/deps.sh). On a Mac
# and Linux zlib is the system's, so it isn't there.
set -e
cd "$(dirname "$0")/../.."
OUT=${1:-build/package/LICENSES.txt}
D=build/deps
[ -f $D/SDL3.tar.gz ] && [ -f $D/freetype.tar.xz ] && [ -f $D/zstd.tar.gz ] || tools/mac/deps.sh
mkdir -p "$(dirname "$OUT")"
sec() { printf '\n\n==============================================================================\n%s\n==============================================================================\n\n' "$1"; }
{
echo "Third-party software in Virtua Fighter 4 Recomp, and its licenses."
sec "MAME (BSD-3-Clause): the 315-5881 decryption, the X76F100, the M1 and M2 cart boards, the GD-ROM board's DES and file lookup"
cat <<'BSD'
From MAME (https://github.com/mamedev/mame):
  machine/x76f100.cpp (the X76F100 secure EEPROM): smf
  sega/315-5881_crypt.cpp (the 315-5881 decryption and decompression): Andreas Naive, Olivier Galibert,
    David Haywood
  sega/naomim1.cpp, sega/naomim2.cpp (the M1 cart's decompression, the M2 cart's mapping): Olivier Galibert
  sega/naomigd.cpp (the GD-ROM board's DES and its file lookup): Olivier Galibert

Copyright-holders: smf, Andreas Naive, Olivier Galibert, David Haywood, and the MAME team.

Redistribution and use in source and binary forms, with or without modification, are permitted
provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this list of conditions
   and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice, this list of
   conditions and the following disclaimer in the documentation and/or other materials provided
   with the distribution.
3. Neither the name of the copyright holder nor the names of its contributors may be used to
   endorse or promote products derived from this software without specific prior written
   permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR
IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND
FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR
CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER
IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT
OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
BSD
sec "SLJIT, Zoltan Herczeg (BSD-2-Clause): the native code the game is recompiled to"; cat third_party/sljit/LICENSE
sec "libchdr (BSD-3-Clause): the GD-ROM images (.chd)"; cat third_party/libchdr/LICENSE.txt
sec "dr_flac, David Reid (public domain or MIT No Attribution), in libchdr"
sed -n '/^This software is available as a choice of the following licenses/,/^SOFTWARE\.$/p' third_party/libchdr/include/dr_libs/dr_flac.h
sec "LZMA SDK, Igor Pavlov (public domain), in libchdr"; cat third_party/lzma/LICENSE; echo
sec "zstd (BSD-3-Clause; Meta Platforms, Inc. and affiliates), in libchdr"; tar xzf $D/zstd.tar.gz -O zstd-1.5.7/LICENSE
sec "RmlUi (MIT): the menus"; cat third_party/rmlui/LICENSE.txt
sec "robin_hood and itlib (MIT), built into RmlUi"; cat third_party/rmlui/Include/RmlUi/Core/Containers/LICENSE.txt
sec "SDL 3 (zlib)"; tar xzf $D/SDL3.tar.gz -O SDL3-3.4.18/LICENSE.txt
sec "FreeType (FreeType License)"
echo "Portions of this software are copyright (c) The FreeType Project (www.freetype.org). All rights reserved."
echo; tar xJf $D/freetype.tar.xz -O freetype-2.14.3/docs/FTL.TXT
sec "Barlow Condensed font (SIL Open Font License 1.1)"; cat assets/fonts/OFL.txt
sec "JetBrains Mono font (SIL Open Font License 1.1)"; cat assets/fonts/OFL-JetBrainsMono.txt
sec "Noto Sans KR, JP, SC and TC fonts (SIL Open Font License 1.1)"; cat assets/fonts/OFL-NotoSansCJK.txt
sec "Noto Sans font (SIL Open Font License 1.1)"; cat assets/fonts/OFL-NotoSans.txt
sec "flag-icons, Panayiotis Lipiridis (MIT): the countries' flags"; cat assets/ui/flags-LICENSE.txt
if [ "$2" = --windows ]; then
	sec "zlib, Jean-loup Gailly and Mark Adler (the Windows build links it in)"; tar xzf $D/zlib.tar.gz -O zlib-1.3.1/LICENSE
	sec "MinGW-w64 runtime (the Windows build links it in)"; cat tools/win/licenses/mingw-w64-runtime.txt
	sec "winpthreads, the MinGW-w64 project (the Windows build links it in)"; cat tools/win/licenses/winpthreads.txt
fi
} > "$OUT"
echo "$OUT: $(wc -l < "$OUT") lines"
