#!/bin/bash
# Correctness / strength gate for a search-altering change.
#
#   bench/gate.sh BINARY [BINARY ...]
#
# Up to and including the 2026-12-01 session the gate was "node counts must be
# bit-identical", because every change was required to be a pure speedup.  From
# 2026-12-02 node counts are allowed to move (move ordering, transposition
# policy, thresholds, probcut), so an unchanged node count no longer proves
# anything and a changed one no longer condemns anything.  Two things still have
# to hold, and they are different things:
#
#   1. EXACT searches must stay exact.  `-solve FILE -n 1 -l 60` with no -d and
#      no -selectivity runs at depth 60 / selectivity 100%, i.e. a full solve,
#      and the .obf files carry the known score and best moves.  Zero
#      `Erroneous move` / `Erroneous score` lines is a hard pass/fail, at -n 1
#      and -n 4 (the latter also exercises the parallel search's correctness).
#
#   2. SELECTIVE searches must not get weaker.  Both race workloads
#      (`-d 60 -selectivity 0` on fforum-40-59, `-d 22 -selectivity 0` on
#      bench-midgame) are 73%-confidence searches -- `-selectivity 0` is the
#      *most* selective level, not "no selectivity" -- so they legitimately
#      return wrong scores on some positions even at HEAD (7 erroneous on
#      fforum-40-59: 5 scores + 2 moves).  A change that buys time by pruning
#      harder is not a speedup, it is a strength trade, so the erroneous count
#      on the solved set is reported here and must not rise above the baseline.
#      bench-midgame.obf has no known solutions, so for that one compare the
#      score column against the baseline binary's by hand (bench/compare.sh).
#
# Careful with `set -e` plus a grep used for its absence: `grep -c Erroneous`
# exits 1 when the count is 0, which is the *passing* case.  Hence `|| true`
# on every count below.  (docs/optimization-results.md records this trap
# biting an earlier session.)
set -u
cd "$(dirname "$0")/.."
BIN=bin
fail=0
# Erroneous count at HEAD for the selective workload: reported, not pass/fail.
SELECTIVE_BASELINE=7

run() { # run NAME HARD BINARY ARGS...   (HARD=1: erroneous>0 fails the gate)
	local name=$1 hard=$2 b=$3; shift 3
	local out err nodes
	out=$( (cd "$BIN" && ./"$b" "$@" 2>&1) )
	err=$(printf '%s\n' "$out" | grep -c 'Erroneous' || true)
	nodes=$(printf '%s\n' "$out" | grep -E 'nodes in' | tail -1 |
		sed -E 's/.*: *([0-9]+) nodes in.*/\1/')
	local verdict
	if [ "$hard" = 1 ]; then
		if [ "$err" -eq 0 ]; then verdict=PASS; else verdict=FAIL; fail=1; fi
	else
		if [ "$err" -le "$SELECTIVE_BASELINE" ]; then verdict="ok($err<=$SELECTIVE_BASELINE)"
		else verdict="WEAKER($err>$SELECTIVE_BASELINE)"; fail=1; fi
	fi
	printf '  %-30s %-20s nodes=%-12s erroneous=%s\n' "$name" "$verdict" "${nodes:-?}" "$err"
}

for b in "$@"; do
	echo "== $b"
	run "exact fforum-1-19 -n1"  1 "$b" -solve problem/fforum-1-19.obf  -n 1 -l 60
	run "exact fforum-1-19 -n4"  1 "$b" -solve problem/fforum-1-19.obf  -n 4 -l 60
	run "exact fforum-20-39 -n1" 1 "$b" -solve problem/fforum-20-39.obf -n 1 -l 60
	run "exact fforum-20-39 -n4" 1 "$b" -solve problem/fforum-20-39.obf -n 4 -l 60
	run "sel.  fforum-40-59 -d60" 0 "$b" -solve problem/fforum-40-59.obf -d 60 \
		-selectivity 0 -n 1 -h 21 -l 60
done

[ $fail -eq 0 ] && echo "gate: PASS" || echo "gate: FAIL"
exit $fail
