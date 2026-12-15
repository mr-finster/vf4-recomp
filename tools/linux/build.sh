#!/bin/sh
# The Linux download, built in Docker (as VF1-VF3 Recomp's tools/deck): x86-64 (the Steam Deck and other PCs) in
# Valve's Steam Runtime 3 "sniper" SDK, so it runs against the libraries every Steam install has; ARM64 (a Raspberry Pi
# 5 and the like) in Ubuntu 22.04 (vf-recomp-arm64-builder: gcc 12 and SDL's build dependencies). Either way
# build/linux-<arch>/VirtuaFighter4Recomp-linux-<arch>.tar.gz: the program, SDL3 beside it in lib/, the assets,
# README and LICENSES. No ROMs or anything made from them. The 3D is drawn through SDL's GPU API (Vulkan) where there
# is a Vulkan driver, else on the CPU; SDL shows the picture through Vulkan or OpenGL (ES), as it finds.
#   tools/linux/build.sh x86_64|arm64        (VF4_VERSION=v0.1.0 for a release; TOOLS=1: vf4frame and vf4shot too)
set -e
cd "$(dirname "$0")/../.."
ARCH=${1:-x86_64}
case $ARCH in
	x86_64) IMG=registry.gitlab.steamos.cloud/steamrt/sniper/sdk:latest; PLATFORM=linux/amd64; CC=gcc-14; CXX=g++-14 ;;
	arm64) IMG=vf-recomp-arm64-builder; PLATFORM=linux/arm64; CC=gcc-12; CXX=g++-12 ;;
	*) echo "x86_64 or arm64" >&2; exit 2 ;;
esac
[ -f build/deps/SDL3.tar.gz ] && [ -f build/deps/zstd.tar.gz ] || tools/mac/deps.sh
D=build/linux-$ARCH
mkdir -p $D
tools/release/licenses.sh $D/LICENSES.txt
# the menu's version and date, from git here (the container may have no git)
VF4_VERSION=${VF4_VERSION:-$(git describe --tags --always 2>/dev/null || echo dev)}
VF4_DATE=$(git log -1 --format=%cs 2>/dev/null)
VF4_COMMIT=$(git rev-parse --short HEAD 2>/dev/null)
# the lobby's address, read out here: .lobby-url is a link out of this folder, and the container sees only this folder. Until
# 16 Dec it read nothing there, and every Linux download (rc5 and before) was without rooms and quick matches, unsaid.
# (by name alone on docker's line: the address isn't shown)
[ -n "$VF_LOBBY_URL" ] || VF_LOBBY_URL=$(cat .lobby-url 2>/dev/null || true)
export VF_LOBBY_URL
case $VF4_VERSION in v*-*-g*) ;; v*) [ -n "$VF_LOBBY_URL" ] || { echo "no lobby's address (.lobby-url): a release without online rooms; VF_LOBBY_URL=none if that's meant" >&2; exit 2; } ;; esac
docker run --rm -i --platform $PLATFORM -e VF_LOBBY_URL -e ARCH=$ARCH -e TOOLS="$TOOLS" -e CC=$CC -e CXX=$CXX -e VF4_VERSION="$VF4_VERSION" \
	-e VF4_DATE="$VF4_DATE" -e VF4_COMMIT="$VF4_COMMIT" -v "$PWD":/src -w /src $IMG bash tools/linux/inside.sh
ls -la $D/VirtuaFighter4 $D/VirtuaFighter4Recomp-linux-$ARCH.tar.gz
