#!/bin/bash
# A/B (or A/B/C/...) timing of several edax binaries on the midgame benchmark.
#
#   bench/compare.sh [-d DEPTH] [-r REPEATS] [-p PROBLEM] BIN1 BIN2 [BIN3 ...]
#
# Runs one binary at a time -- the workload is single-threaded and we want the
# per-process speed, not aggregate throughput -- but cycles through the
# binaries in round-robin order so that any thermal or scheduling drift over
# the measurement window is shared equally rather than landing on whichever
# binary happened to go last.
#
# Reports the minimum wall time per binary (the least noise-contaminated
# sample) and the node count, which is deterministic at -n 1: equal node
# counts mean the change is a pure speedup, different node counts mean it
# changed what the search does and the score column must be checked too.
set -eu
DEPTH=32
REPEATS=3
PROBLEM=problem/bench-midgame.obf
while getopts "d:r:p:" o; do
	case $o in
		d) DEPTH=$OPTARG ;;
		r) REPEATS=$OPTARG ;;
		p) PROBLEM=$OPTARG ;;
		*) exit 2 ;;
	esac
done
shift $((OPTIND - 1))
[ $# -ge 1 ] || { echo "usage: compare.sh [-d DEPTH] [-r REPEATS] [-p PROBLEM] BIN..." >&2; exit 2; }

cd "$(dirname "$0")/../bin"
declare -A best nodes
for b in "$@"; do best[$b]=; nodes[$b]=; done

for r in $(seq "$REPEATS"); do
	for b in "$@"; do
		out=$(./"$b" -solve "$PROBLEM" -d "$DEPTH" -selectivity 0 -n 1 -h 21 -l 60 2>/dev/null)
		line=$(echo "$out" | grep -E 'nodes in' | tail -1)
		n=$(echo "$line" | sed -E 's/.*: *([0-9]+) nodes in.*/\1/')
		t=$(echo "$line" | sed -E 's/.*nodes in *([0-9]+):([0-9.]+).*/\1 \2/' \
			| awk '{printf "%.3f", $1*60+$2}')
		echo "  r$r $b: ${t}s $n nodes"
		nodes[$b]=$n
		if [ -z "${best[$b]}" ] || awk "BEGIN{exit !($t < ${best[$b]})}"; then best[$b]=$t; fi
	done
done

echo
ref=$1
printf '%-26s %10s %16s %9s\n' binary best_s nodes vs_ref
for b in "$@"; do
	printf '%-26s %10s %16s %8s%%\n' "$b" "${best[$b]}" "${nodes[$b]}" \
		"$(awk "BEGIN{printf \"%+.2f\", (${best[$b]}/${best[$ref]} - 1) * 100}")"
done
