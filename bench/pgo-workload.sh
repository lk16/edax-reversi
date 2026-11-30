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
(cd "$SRC" && clang $CFLAGS -fprofile-instr-generate all.c -o "$BIN/$EXE" -lm -lrt -lpthread)

# Train on BOTH shapes the production grid contains, because they exercise
# almost disjoint code.
#
# root.c:808 clamps the search depth to n_empties once options.depth reaches
# it, so a cell of the -d 32..39 x 12-30 disc grid becomes an exact-shaped
# solve iff depth >= 64 - discs.  In the unclamped cells the endgame solver is
# entered *zero* times and the pattern evaluator is ~74% of the work; in the
# clamped ones the endgame solver is 66% of all nodes and the evaluator is
# largely bypassed.  The clamped cells are only 12 of 80 but ~100x more
# expensive each, so they dominate real CPU -- hence the endgame run is
# weighted first and heaviest here.
#
# fforum-20-39 is the cheap stand-in for the clamped corner: ~107 M nodes of
# genuine exact solving in a few seconds, against ~5.5 minutes for a single
# real 30-disc position at -d 39.  The endgame always runs at NO_SELECTIVITY
# regardless of -selectivity, so it is the same code either way.
echo "== training on the endgame shape (clamped cells: >90% of production CPU)"
(cd "$BIN" && LLVM_PROFILE_FILE=endgame.profraw ./"$EXE" \
	-solve problem/fforum-20-39.obf -n 1 -l 60 >/dev/null)
(cd "$BIN" && LLVM_PROFILE_FILE=endgame2.profraw ./"$EXE" \
	-solve problem/fforum-1-19.obf -n 1 -l 60 >/dev/null)

echo "== training on the midgame shape (unclamped cells)"
(cd "$BIN" && LLVM_PROFILE_FILE=midgame.profraw ./"$EXE" \
	-solve problem/bench-midgame.obf -d 22 -selectivity 0 -n 1 -h 21 -l 60 >/dev/null)

echo "== merging"
(cd "$SRC" && llvm-profdata merge -output=edax-workload.profdata "$BIN"/*.profraw)
rm -f "$BIN"/*.profraw

echo "== rebuilding with the profile"
(cd "$SRC" && clang $CFLAGS -fprofile-instr-use=edax-workload.profdata \
	all.c -o "$BIN/$EXE" -lm -lrt -lpthread)

if [ -n "$OUT" ]; then cp "$BIN/$EXE" "$BIN/$OUT"; echo "== wrote bin/$OUT"; fi
echo "== done"
