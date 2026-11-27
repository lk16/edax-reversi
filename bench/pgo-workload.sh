#!/bin/bash
# Build edax with PGO trained on *our* workload.
#
#   bench/pgo-workload.sh ARCH [OUTPUT_NAME]
#
# The Makefile's own `pgo-build` target trains on a mixture of -bench, an exact
# endgame solve of fforum-20-39, book autoplay and the game counters.  None of
# that resembles what these workers actually do, which is a selective midgame
# search (-d 32..39 -selectivity 0) from positions with 12-30 discs.  Training
# on the real shape of the work is the whole point of PGO, so train on the
# benchmark set instead.
#
# Training uses a shallower depth than the production search purely so the
# training run finishes quickly; the code paths exercised are the same ones
# (PVS_midgame -> NWS_midgame -> NWS_shallow -> search_eval_2/1 -> eval_sum),
# and the branch and call frequencies are what the optimiser needs.
set -eu
ARCH=${1:?usage: pgo-workload.sh ARCH [OUTPUT_NAME]}
OUT=${2:-}
cd "$(dirname "$0")/.."
BIN=$PWD/bin
SRC=$PWD/src
EXE=lEdax-$ARCH

CFLAGS="-std=c17 -pedantic -W -Wall -Wextra -D_GNU_SOURCE=1 -O3 -flto -ffast-math
	-fomit-frame-pointer -DNDEBUG -march=$ARCH"

rm -f "$BIN"/*.profraw "$SRC"/edax-workload.profdata

echo "== instrumenting"
(cd "$SRC" && clang $CFLAGS -fprofile-instr-generate all.c -o "$BIN/$EXE" -lm -lrt)

echo "== training on the midgame benchmark set"
(cd "$BIN" && LLVM_PROFILE_FILE=midgame.profraw ./"$EXE" \
	-solve problem/bench-midgame.obf -d 22 -selectivity 0 -n 1 -h 21 -l 60 >/dev/null)
# A little endgame too: the production search does drop into the exact solver
# near the end of its depth window, so do not let those paths go cold.
(cd "$BIN" && LLVM_PROFILE_FILE=endgame.profraw ./"$EXE" \
	-solve problem/fforum-1-19.obf -n 1 -l 60 >/dev/null)

echo "== merging"
(cd "$SRC" && llvm-profdata merge -output=edax-workload.profdata "$BIN"/*.profraw)
rm -f "$BIN"/*.profraw

echo "== rebuilding with the profile"
(cd "$SRC" && clang $CFLAGS -fprofile-instr-use=edax-workload.profdata \
	all.c -o "$BIN/$EXE" -lm -lrt)

if [ -n "$OUT" ]; then cp "$BIN/$EXE" "$BIN/$OUT"; echo "== wrote bin/$OUT"; fi
echo "== done"
