#!/bin/bash
# Every package to be released holds the online lobby's address (.lobby-url), in each program in it. Without it the game
# starts and plays, and its rooms, Quick match and watching only say there's no lobby: every Linux package until 16 Dec
# (rc5 and before), seen by no check, since each check names a staging lobby in settings.ini. The address is never shown.
#
#   tools/release/check-lobby.sh PACKAGE...      (a .zip or .tar.gz; "LOBBY ADDRESS PASSED" or no release)
set -u
cd "$(dirname "$0")/../.." || exit 1
A=$(tr -d ' \r\n' < .lobby-url 2>/dev/null); [ -n "$A" ] || { echo "LOBBY ADDRESS FAILED: no .lobby-url here"; exit 1; }
[ $# -gt 0 ] || { echo "LOBBY ADDRESS FAILED: no package named"; exit 1; }
T=$(mktemp -d); trap 'rm -rf "${T:?}"' EXIT; bad=0
for p in "$@"; do
  d=$(mktemp -d "$T/p.XXXXXX"); case $p in *.zip) unzip -q "$p" -d "$d";; *) tar -xzf "$p" -C "$d";; esac || { echo "FAIL  $(basename "$p"): didn't unpack"; bad=1; continue; }
  f=$(find "$d" -type f \( -name 'VirtuaFighter4' -o -name 'VirtuaFighter4.exe' -o -path '*Contents/MacOS/*' \) | head -1)
  [ -n "$f" ] || { echo "FAIL  $(basename "$p"): no program in it"; bad=1; continue; }
  # (the Mac's is two programs in one, Intel and Apple silicon: the address in both)
  want=1; file -b "$f" | grep -q 'universal binary with 2' && want=2
  n=$(LC_ALL=C grep -aoF "$A" "$f" | wc -l | tr -d ' ')
  if [ "$n" -ge $want ]; then echo "ok    $(basename "$p")"; else echo "FAIL  $(basename "$p"): the address $n time(s), $want wanted"; bad=1; fi
done
[ $bad = 0 ] && { echo "LOBBY ADDRESS PASSED"; exit 0; }; echo "LOBBY ADDRESS FAILED"; exit 1
