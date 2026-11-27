#!/bin/bash
# Time one edax binary over the early-midgame benchmark set.
#
#   bench/run.sh <binary> [repeats] [problem-file]
#
# Mirrors the production workload as closely as a single process can: one
# thread, -h 21 hash table, depth 32 at 73% selectivity.  Prints per-repeat
# wall time plus the node count, which is deterministic for -n 1 and so acts
# as the "did this change what the search does" check.
set -u
BIN=${1:?usage: run.sh <binary> [repeats] [problem]}
REPEATS=${2:-3}
PROBLEM=${3:-problem/bench-midgame.obf}
cd "$(dirname "$0")/../bin" || exit 1

best=""
for i in $(seq "$REPEATS"); do
	out=$(./"$BIN" -solve "$PROBLEM" -d 32 -selectivity 0 -n 1 -h 21 -l 60 2>/dev/null)
	# Summary line: "<file>: <nodes> nodes in  <m>:<s.sss> (cpu = ...)"
	line=$(echo "$out" | grep -E 'nodes in' | tail -1)
	nodes=$(echo "$line" | sed -E 's/.*: *([0-9]+) nodes in.*/\1/')
	t=$(echo "$line" | sed -E 's/.*nodes in *([0-9]+):([0-9.]+).*/\1 \2/' \
		| awk '{printf "%.3f", $1*60+$2}')
	echo "run $i: ${t}s  ${nodes} nodes"
	if [ -z "$best" ] || awk "BEGIN{exit !($t < $best)}"; then best=$t; fi
	lastnodes=$nodes
done
echo "BEST ${best}s  NODES ${lastnodes}  BIN ${BIN}"
