#!/bin/bash
# Strictly serial, interleaved A/B timing — one process at a time.
#
#   bench/serial.sh -r REPEATS -a "ARGS" BIN1 BIN2 [BIN3 ...]
#   bench/serial.sh -r 10 -a "-solve problem/fforum-20-39.obf -n 1 -l 60" a b
#
# Why this exists alongside race.sh: racing binaries simultaneously works when
# the lanes perturb each other symmetrically, which held for the midgame
# benchmark (baseline-against-itself control: 0.31%).  It fails badly on the
# clamped/endgame-shaped workload, where four concurrent processes each hammer
# a 50 MB hash table and the bandwidth contention depends on how their phases
# happen to interleave — the same control came out 3.65% apart there, with
# single-binary spreads of 386-430 s.
#
# So for memory-bandwidth-bound workloads, run one at a time instead, and
# interleave the order round-robin so that any drift in the host's clock
# (measured here to swing between ~1.8 and 3.7 GHz) is shared equally rather
# than landing on whichever binary went last.
#
# Reports min, median and spread per binary; the spread is the honest error
# bar, and any difference smaller than it should not be believed.
set -eu
REPEATS=5
ARGS="-solve problem/bench-midgame.obf -d 32 -selectivity 0 -n 1 -h 21 -l 60"
while getopts "r:a:" o; do
	case $o in
		r) REPEATS=$OPTARG ;;
		a) ARGS=$OPTARG ;;
		*) exit 2 ;;
	esac
done
shift $((OPTIND - 1))
[ $# -ge 1 ] || { echo "usage: serial.sh [-r N] [-a ARGS] BIN..." >&2; exit 2; }

cd "$(dirname "$0")/../bin"
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT

for r in $(seq "$REPEATS"); do
	for b in "$@"; do
		out=$(./"$b" $ARGS 2>/dev/null | grep -E 'nodes in' | tail -1)
		n=$(echo "$out" | sed -E 's/.*: *([0-9]+) nodes in.*/\1/')
		t=$(echo "$out" | sed -E 's/.*cpu = *([0-9]+):([0-9.]+).*/\1 \2/' \
			| awk '{printf "%.3f", $1*60+$2}')
		echo "$t" >> "$tmp/$b.times"
		echo "$n"  >  "$tmp/$b.nodes"
		echo "  r$r $b: ${t}s cpu"
	done
done

echo
ref=$1
printf '%-24s %9s %8s %16s %10s %14s\n' binary min spread nodes ratio_vs_ref range
for b in "$@"; do
	read -r mn md sp <<<"$(sort -g "$tmp/$b.times" | awk '
		{v[NR]=$1} END{
			md = (NR%2) ? v[(NR+1)/2] : (v[NR/2]+v[NR/2+1])/2
			printf "%.3f %.3f %.2f", v[1], md, (v[NR]/v[1]-1)*100
		}')"
	# Paired ratio against the reference, repeat by repeat, then take the
	# median.  This is the statistic to trust: the host's core clock was
	# measured swinging between ~1.8 and 3.7 GHz, which makes absolute times
	# nearly meaningless on their own, but two runs in the same repeat sit
	# microseconds apart and so share whatever clock was in force.  Dividing
	# cancels it; min/median/spread of the absolute times are printed only to
	# show how bad the drift was.
	# Median of the paired ratios.  Sorting is done by sort(1) rather than
	# awk's asort(), which is a gawk extension and silently absent here.
	ratio=$(paste "$tmp/$ref.times" "$tmp/$b.times" \
		| awk '$1 > 0 {printf "%.6f\n", $2 / $1}' | sort -g \
		| awk '{v[NR]=$1} END{
			if (!NR) {printf "n/a"; exit}
			m = (NR%2) ? v[(NR+1)/2] : (v[NR/2] + v[NR/2+1]) / 2
			printf "%+.2f%%", (m - 1) * 100
		}')
	# Also show the full range, because with few repeats the median alone
	# hides how wide the paired estimates actually were.
	rrange=$(paste "$tmp/$ref.times" "$tmp/$b.times" \
		| awk '$1 > 0 {printf "%.6f\n", $2 / $1}' | sort -g \
		| awk '{v[NR]=$1} END{
			if (!NR) {printf "-"; exit}
			printf "%+.1f..%+.1f", (v[1]-1)*100, (v[NR]-1)*100
		}')
	printf '%-24s %9s %7s%% %16s %10s %14s\n' "$b" "$mn" "$sp" \
		"$(cat "$tmp/$b.nodes")" "$ratio" "$rrange"
done
