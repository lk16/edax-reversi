#!/bin/bash
# Mirrored simultaneous A/B timing: the two binaries always run at the same
# time (so they share whatever the host's clock is doing), and swap cores every
# repeat (so core-to-core asymmetry cancels).
#
#   bench/paired.sh [-d DEPTH] [-p PROBLEM] [-r REPEATS] [-c "0 1 2 3"] BIN_A BIN_B
#
# Why this exists alongside race.sh and serial.sh.  Both of those failed to
# resolve a ~1-2% effect on 2026-12-02:
#
#  * race.sh assigns binary A to one core and B to another for the whole run.
#    That charges core-to-core asymmetry to the binaries: the same change came
#    out -1.76% with A on cores 1,3 and +0.80% with A on cores 0,2.
#  * serial.sh pairs A and B in time but runs them one at a time, i.e. on a
#    machine with three idle cores and no bandwidth contention - not the
#    production shape, and its own baseline-vs-baseline control was +-1%.
#  * A "sweep A on all cores, then sweep B on all cores" design (tried first
#    here) pairs the two sweeps ~12 s apart, and this host's clock drifts so
#    fast that the per-pair standard deviation was 3.3%.
#
# So: in every repeat, half the cores run A and half run B, simultaneously;
# the assignment is mirrored on the next repeat.  A repeat *pair* therefore
# measures each binary once on every core, inside a ~25 s window, with all
# cores busy throughout (production's shape).  The statistic is the per-pair
# ratio sum(B)/sum(A); the script reports its mean, median and standard error.
# Compare an effect against the sem, and run the same command with the two
# binaries swapped as a sanity check if it matters.
#
# Node counts are printed, not required to match: from 2026-12-02 a change is
# allowed to move them (see bench/gate.sh).
set -eu
DEPTH=60
PROBLEM=problem/fforum-40-59.obf
REPEATS=12
CPUS="0 1 2 3"
while getopts "d:p:r:c:" o; do
	case $o in
		d) DEPTH=$OPTARG ;;
		p) PROBLEM=$OPTARG ;;
		r) REPEATS=$OPTARG ;;
		c) CPUS=$OPTARG ;;
		*) exit 2 ;;
	esac
done
shift $((OPTIND - 1))
[ $# -eq 2 ] || { echo "usage: paired.sh [-d DEPTH] [-p PROBLEM] [-r REPEATS] [-c CPUS] BIN_A BIN_B" >&2; exit 2; }
A=$1; B=$2
read -r -a cpu <<< "$CPUS"
n_cpu=${#cpu[@]}

cd "$(dirname "$0")/../bin"
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT

for r in $(seq "$REPEATS"); do
	i=0
	for c in "${cpu[@]}"; do
		# Mirror the assignment every repeat: lane i runs A when
		# (i + r) is even, B otherwise.  With 4 cores that is A,B,A,B
		# then B,A,B,A.
		if [ $(((i + r) % 2)) -eq 0 ]; then b=$A; tag=a; else b=$B; tag=b; fi
		taskset -c "$c" ./"$b" -solve "$PROBLEM" -d "$DEPTH" -selectivity 0 \
			-n 1 -h 21 -l 60 > "$tmp/$r.$i.$tag.out" 2>/dev/null &
		i=$((i + 1))
	done
	wait
	ta=0; tb=0
	for i in $(seq 0 $((n_cpu - 1))); do
		for tag in a b; do
			f="$tmp/$r.$i.$tag.out"; [ -f "$f" ] || continue
			read -r t n <<<"$(sed -nE 's/.*: *([0-9]+) nodes in *([0-9]+):([0-9.]+).*/\2 \3 \1/p' "$f" |
				tail -1 | awk '{printf "%.3f %s", $1*60+$2, $3}')"
			echo "$n" > "$tmp/$tag.nodes"
			if [ "$tag" = a ]; then ta=$(awk "BEGIN{print $ta + $t}")
			else tb=$(awk "BEGIN{print $tb + $t}"); fi
		done
	done
	echo "$ta $tb" >> "$tmp/half"
	printf '  r%-3s %s total %ss   %s total %ss\n' "$r" "$A" "$ta" "$B" "$tb"
done

# Combine consecutive repeats into mirrored pairs before taking a ratio, so
# each ratio has seen each binary on each core exactly once.
awk 'NR%2==1 {a=$1; b=$2; next} {print (a+$1), (b+$2)}' "$tmp/half" > "$tmp/pairs"

echo
awk '{r[NR] = $2/$1; s += r[NR]; ta += $1; tb += $2}
     END {
       n = NR; if (!n) {print "no complete pairs"; exit 1}
       mean = s/n
       for (i = 1; i <= n; i++) { d = r[i] - mean; var += d*d }
       sd = (n > 1) ? sqrt(var/(n-1)) : 0
       for (i = 2; i <= n; i++) { v = r[i]; j = i-1
         while (j >= 1 && r[j] > v) { r[j+1] = r[j]; j-- } r[j+1] = v }
       med = (n%2) ? r[(n+1)/2] : (r[n/2]+r[n/2+1])/2
       printf "mirrored pairs=%d\n", n
       printf "B vs A: mean %+.2f%%  median %+.2f%%  sd %.2f%%  sem %.2f%%  (range %+.2f..%+.2f)\n",
              (mean-1)*100, (med-1)*100, sd*100, sd*100/sqrt(n), (r[1]-1)*100, (r[n]-1)*100
     }' "$tmp/pairs"
printf 'nodes: %s=%s  %s=%s\n' "$A" "$(cat "$tmp/a.nodes")" "$B" "$(cat "$tmp/b.nodes")"
