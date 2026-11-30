#!/bin/bash
# Build a static aarch64 edax with gcc, PGO-trained entirely in this
# sandbox under qemu-aarch64 -- no Rock time spent training.
#
#   bench/pgo-aarch64.sh [OUTPUT_NAME]
#
# Rock session 2026-11-30 found that a gcc 15 profile trained under qemu
# matches a profile trained natively on the Rock (same -3.1/-3.3% midgame,
# -7.0/-6.8% endgame, vs gcc 10 + native-trained PGO's -3.5/-3.2% and
# -6.3/-6.7%) -- see docs/optimization-results.md "Rock session 2026-11-30".
# This script turns that throwaway sequence (prompt.md's reference) into a
# reusable, verified build:
#
#   1. instrumented static aarch64-linux-gnu-gcc build
#      (-march=armv8-a+crc, the Makefile's gcc `optimize` flags)
#   2. trained under qemu-aarch64 on the same three runs as
#      bench/pgo-workload.sh (endgame shape first and heaviest, then midgame)
#   3. rebuilt with -fprofile-use -fprofile-correction
#
# then verifies the result under qemu before leaving it in bin/:
#   - zero erroneous moves/scores on fforum-1-19 and fforum-20-39 at -n 1 -l 60
#   - node counts equal to an x86 reference build on both files
#   - byte-identical stdout to the x86 build on bench-midgame.obf -d 14
#
# Does not deploy anything anywhere; it only leaves a binary in bin/ and
# prints its sha256. The deploy decision is the user's.
set -eu
OUT=${1:-lEdax-aarch64-pgo}
CC=${CC:-aarch64-linux-gnu-gcc}
# RUN= (empty) runs the binary directly: a native aarch64 build, e.g. the arm64
# stage of a multi-arch docker build, which is itself under emulation.
RUN=${RUN-qemu-aarch64}
ARCH=armv8-a+crc

cd "$(dirname "$0")/.."
SRC=$PWD/src
BIN=$PWD/bin
PROF=$(mktemp -d)
trap 'rm -rf "$PROF"' EXIT

# Same flags as the Makefile's gcc `optimize` build (src/Makefile's CC=gcc,
# BUILD=optimize block), plus -march=armv8-a+crc and -static so the binary
# needs nothing from the Rock's glibc.
CFLAGS="-std=c17 -pedantic -W -Wall -Wextra -pipe -D_GNU_SOURCE=1 -Ofast
	-fwhole-program -flto=auto -fomit-frame-pointer -DNDEBUG
	-march=$ARCH -static ${DFLAGS:-}"

echo "== instrumenting ($CC, $ARCH)"
(cd "$SRC" && $CC $CFLAGS -fprofile-generate="$PROF" -fprofile-update=single \
	all.c -o "$BIN/$OUT" -lm -lrt -lpthread)

# Same three runs as bench/pgo-workload.sh: the endgame shape (clamped
# cells, >90% of production CPU) first and weighted heaviest, then the
# midgame shape. Run under qemu-aarch64; the static binary needs no -L.
echo "== training under qemu-aarch64 on the endgame shape"
(cd "$BIN" && $RUN ./"$OUT" -solve problem/fforum-20-39.obf -n 1 -l 60 >/dev/null)
(cd "$BIN" && $RUN ./"$OUT" -solve problem/fforum-1-19.obf -n 1 -l 60 >/dev/null)
echo "== training under qemu-aarch64 on the midgame shape"
(cd "$BIN" && $RUN ./"$OUT" \
	-solve problem/bench-midgame.obf -d 22 -selectivity 0 -n 1 -h 21 -l 60 >/dev/null)

echo "== rebuilding with the profile"
(cd "$SRC" && $CC $CFLAGS -fprofile-use="$PROF" -fprofile-correction \
	-Wno-missing-profile all.c -o "$BIN/$OUT" -lm -lrt -lpthread)

echo "== built bin/$OUT"
sha256sum "$BIN/$OUT"

echo "== verifying under qemu-aarch64"
fail=0

for f in fforum-1-19 fforum-20-39; do
	out=$(cd "$BIN" && $RUN ./"$OUT" -solve problem/"$f".obf -n 1 -l 60 2>&1)
	# obftest.c's obf_test() only prints an "N erroneous move; N erroneous
	# score" line when n_bad_move + n_bad_score > 0 -- silence IS the zero
	# result (see docs/optimization-results.md's correctness gate table).
	line=$(echo "$out" | grep -E '[0-9]+ erroneous' || true)
	if [ -n "$line" ]; then
		echo "   FAIL: $f: $line"
		fail=1
	else
		echo "   $f: 0 erroneous moves/scores"
	fi
done

ref=${PGO_AARCH64_X86_REF:-$BIN/lEdax-x86-64-v3}
if [ -x "$ref" ]; then
	for f in fforum-1-19 fforum-20-39; do
		arm_n=$(cd "$BIN" && $RUN ./"$OUT" -solve problem/"$f".obf -n 1 -l 60 2>/dev/null \
			| grep -E 'nodes in' | tail -1 | sed -E 's/.*: *([0-9]+) nodes in.*/\1/')
		x86_n=$(cd "$BIN" && "$ref" -solve problem/"$f".obf -n 1 -l 60 2>/dev/null \
			| grep -E 'nodes in' | tail -1 | sed -E 's/.*: *([0-9]+) nodes in.*/\1/')
		echo "   $f nodes: aarch64=$arm_n x86=$x86_n"
		[ "$arm_n" = "$x86_n" ] || { echo "   FAIL: node count mismatch on $f"; fail=1; }
	done

	# Normalise away wall-clock time and nodes/s (field 4 and 6 of each
	# per-position line, plus the version banner's build timestamp):
	# qemu is ~70x slower than native x86, so those never match and were
	# never the point -- the move, score and node count on every line are.
	normalize() {
		awk '
			/^Edax version/ { next }
			/^ *[0-9]+\|/ { $4=""; $6=""; print; next }
			/ nodes in / { sub(/ nodes in .*/, " nodes in ..."); print; next }
			{ print }
		'
	}
	arm_out=$(cd "$BIN" && $RUN ./"$OUT" -solve problem/bench-midgame.obf -d 14 -n 1 -l 60 2>/dev/null | normalize)
	x86_out=$(cd "$BIN" && "$ref" -solve problem/bench-midgame.obf -d 14 -n 1 -l 60 2>/dev/null | normalize)
	if [ "$arm_out" = "$x86_out" ]; then
		echo "   bench-midgame.obf -d 14: moves/scores/node-counts identical to the x86 build"
	else
		echo "   FAIL: bench-midgame.obf -d 14 output differs from x86 build"
		diff <(echo "$arm_out") <(echo "$x86_out") || true
		fail=1
	fi
else
	echo "   SKIP cross-arch checks: no x86 reference build at $ref" \
		"(set PGO_AARCH64_X86_REF=/path/to/lEdax-x86-... or build one with" \
		"'make -C src build ARCH=x86-64-v3')"
fi

if [ "$fail" -ne 0 ]; then
	echo "== VERIFICATION FAILED -- see above"
	exit 1
fi
echo "== verification passed. Not deployed anywhere; that decision is yours."
