#!/bin/sh
# build_recbench.sh SRC OUT [extra flags]: recbench against the tree at SRC (the repo or a prototype's worktree),
# compiled as the Linux release is (g++ -O3, no LTO)
set -e
SRC=$1; OUT=$2; shift 2
B=$(dirname "$0")
O=$OUT.obj; mkdir -p $O
CXX=${CXX:-g++}
FLAGS="-std=c++20 -O3 -g -Wall -Wno-unused-function $*"
[ -f $O/sljit.o ] || $CXX -x c -O2 -w -DSLJIT_CONFIG_AUTO=1 -c $SRC/third_party/sljit/sljitLir.c -o $O/sljit.o
$CXX $FLAGS -ffp-contract=off -c $SRC/src/sh4/sh4.cpp -o $O/sh4.o &
$CXX $FLAGS -ffp-contract=off -c $SRC/src/sh4/sh4_decode.cpp -o $O/sh4_decode.o &
$CXX $FLAGS -DSLJIT_CONFIG_AUTO=1 -c $SRC/src/rec/sh4_rec.cpp -o $O/sh4_rec.o &
$CXX $FLAGS -I$SRC -c $B/recbench.cpp -o $O/recbench.o &
wait
$CXX $FLAGS $O/*.o -o $OUT
