#!/bin/bash
# The SDL GPU renderer's shaders (src/naomi2/shaders/*.vert, *.frag, GLSL 4.50), compiled to SPIR-V (Vulkan: Windows,
# Linux) and, through SPIRV-Cross, to MSL (SDL's Metal backend: a Mac) and to HLSL, which Microsoft's DXC compiles to
# DXIL (Direct3D 12: Windows), as VF1-VF3 Recomp's, into src/naomi2/sdlgpu_shaders.inc, which is kept in the
# repository so a build needs none of the tools.
#   brew install glslang spirv-cross ; tools/shaders/build.sh
# DXC: its Linux release (v1.9.2609, checksum checked), fetched into build/deps/dxc (not in the repository) and run in
# Docker (Debian's image); libdxil.so beside it signs the DXIL as Direct3D 12 wants it.
set -e
cd "$(dirname "$0")/../.."
S=src/naomi2/shaders
O=src/naomi2/sdlgpu_shaders.inc
DXC_URL=https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.9.2609/linux_dxc_2026_09_28.x86_x64.tar.gz
DXC_SHA256=96faadc7f5c282d2ffda49804beb4c3ee38127bc252b723234e3c5cdf7aa39a1
if [ ! -x build/deps/dxc/bin/dxc ]; then
	mkdir -p build/deps/dxc
	curl -sSLo build/deps/dxc.tar.gz "$DXC_URL"
	echo "$DXC_SHA256  build/deps/dxc.tar.gz" | shasum -a 256 -c
	tar xzf build/deps/dxc.tar.gz -C build/deps/dxc
fi
mkdir -p build
T=$(mktemp -d build/shaders.XXXXXX)
trap 'rm -rf "${T:?}"' EXIT
LIST="raster.vert raster.frag mv.vert mv.frag full.vert zero.frag resolve.frag upscale.frag"
for f in $LIST; do
	glslangValidator -V -o "$T/$f.spv" "$S/$f" > /dev/null
	spirv-cross --msl --msl-version 20100 --msl-decoration-binding --output "$T/$f.metal" "$T/$f.spv"
	# (SDL's Metal backend numbers a stage's storage buffers after its uniform buffers: raster.vert's light sets, at
	# set 0 binding 0 for Vulkan, are [[buffer(1)]] beside its one uniform buffer)
	if [ "$f" = raster.vert ]; then sed -i '' 's/\(const device LightSets& [_a-z0-9]* \[\[buffer(\)0)/\11)/' "$T/$f.metal"; grep -q 'LightSets& [_a-z0-9]* \[\[buffer(1)' "$T/$f.metal"; fi
	spirv-cross --hlsl --shader-model 60 --output "$T/$f.hlsl" "$T/$f.spv"
done
docker run --rm --platform linux/amd64 -v "$PWD":/w -w /w -e LIST="$LIST" -e T="$T" debian:trixie sh -c '
	set -e
	for f in $LIST; do
		case $f in *.vert) P=vs_6_0;; *) P=ps_6_0;; esac
		LD_LIBRARY_PATH=build/deps/dxc/lib build/deps/dxc/bin/dxc -T $P -E main -O3 -Fo "$T/$f.dxil" "$T/$f.hlsl" > /dev/null
	done'
{
	echo "// Made by tools/shaders/build.sh from src/naomi2/shaders: don't edit"
	for f in $LIST; do
		n=$(echo "$f" | tr . _)
		echo "static const unsigned char ${n}_spv[] = {"
		xxd -i < "$T/$f.spv"
		echo "};"
		echo "static const unsigned char ${n}_dxil[] = {"
		xxd -i < "$T/$f.dxil"
		echo "};"
		echo "static const char ${n}_msl[] = R\"MSL("
		cat "$T/$f.metal"
		echo ")MSL\";"
	done
} > "$O"
echo "wrote $O"
