#!/bin/bash
# Simultaneous A/B timing of several edax binaries.
#
#   bench/race.sh [-d DEPTH] [-r REPEATS] [-p PROBLEM] [-c CPUS] BIN1 BIN2 [BIN3 ...]
#
# -c "0 1 2 3" pins lane i to CPU i with taskset (one CPU per binary, same
# order).  Needed on big.LITTLE boards, where an unpinned lane may land on
# either core type.  When pinned, each lane owns an otherwise idle core, so
# the search's wall time is reported instead of its CPU time: older edax
# builds print no "cpu =" figure at all.
#
# Sequential timing turned out to be unusable on this host: repeats of the
# *same* binary over the same 1.1 G-node workload spread from 53.8 s to 67.3 s,
# which is wider than the differences we are trying to resolve.  That is a
# shared-machine frequency/neighbour effect, and no number of sequential
# repeats fixes it, because each run samples a different few minutes of the
# host's behaviour.
#
# So run every binary at the same time, one per core.  They then share
# whatever the host is doing, and the comparison between them is apples to
# apples even when the absolute numbers are not reproducible.  This also
# happens to mirror the production setup, which is one single-threaded worker
# per core, six per board.
#
# Reports each binary's own CPU time (edax prints it), minimum over repeats.
# Node counts are deterministic at -n 1, so equal counts mean a pure speedup.
set -eu
DEPTH=32
REPEATS=5
PROBLEM=problem/bench-midgame.obf
CPUS=
while getopts "d:r:p:c:" o; do
	case $o in
		d) DEPTH=$OPTARG ;;
		r) REPEATS=$OPTARG ;;
		p) PROBLEM=$OPTARG ;;
		c) CPUS=$OPTARG ;;
		*) exit 2 ;;
	esac
done
shift $((OPTIND - 1))
[ $# -ge 1 ] || { echo "usage: race.sh [-d DEPTH] [-r REPEATS] [-p PROBLEM] [-c CPUS] BIN..." >&2; exit 2; }
read -r -a cpu <<< "$CPUS"
[ -z "$CPUS" ] || [ ${#cpu[@]} -eq $# ] || { echo "race.sh: -c needs one CPU per binary" >&2; exit 2; }

cd "$(dirname "$0")/../bin"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
declare -A best nodes
for b in "$@"; do best[$b]=; nodes[$b]=; done

for r in $(seq "$REPEATS"); do
	i=0
	for b in "$@"; do
		pin=; [ -z "$CPUS" ] || pin="taskset -c ${cpu[$i]}"; i=$((i + 1))
		$pin ./"$b" -solve "$PROBLEM" -d "$DEPTH" -selectivity 0 -n 1 -h 21 -l 60 \
			> "$tmp/$b.out" 2>/dev/null &
	done
	wait
	for b in "$@"; do
		line=$(grep -E 'nodes in' "$tmp/$b.out" | tail -1)
		n=$(echo "$line" | sed -E 's/.*: *([0-9]+) nodes in.*/\1/')
		# "... nodes in  M:SS.sss (cpu =  M:SS.sss) ..." - unpinned, take the
		# cpu figure, which excludes time the process spent off-core; pinned,
		# take the wall figure (see -c above).
		if [ -z "$CPUS" ]; then
			t=$(echo "$line" | sed -E 's/.*cpu = *([0-9]+):([0-9.]+).*/\1 \2/'); kind=cpu
		else
			t=$(echo "$line" | sed -E 's/.*nodes in *([0-9]+):([0-9.]+).*/\1 \2/'); kind=wall
		fi
		t=$(echo "$t" | awk '{printf "%.3f", $1*60+$2}')
		echo "  r$r $b: ${t}s $kind, $n nodes"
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
