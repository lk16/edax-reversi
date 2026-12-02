#!/bin/bash
# Dump a binary's per-position results for a workload, with every
# non-deterministic column (time, nodes/s) stripped, so two binaries' search
# *results* can be diffed even when their node counts differ.
#
#   bench/scores.sh BINARY [-d DEPTH] [-p PROBLEM] [-s SELECTIVITY]
#
# From 2026-12-02 a change is allowed to move node counts, so the old proof
# ("node counts identical") no longer applies and the search's output has to be
# compared directly instead.  obftest prints one line per position:
#
#   13|27@73%  +02   0:00.322  8483706  26346913  E1 f1 F2 d8 C2 b1 A7 ...
#
# Keep the position index, the depth@selectivity, the score and the move list;
# drop the timing and node columns.  A diff of two of these tells you exactly
# which positions the change affected and how, and the `Erroneous` suffixes
# (present when the .obf carries a known solution) come along for free.
set -eu
cd "$(dirname "$0")/.."
BIN=$1; shift
DEPTH=60
PROBLEM=problem/fforum-40-59.obf
SEL=0
while getopts "d:p:s:" o; do
	case $o in
		d) DEPTH=$OPTARG ;;
		p) PROBLEM=$OPTARG ;;
		s) SEL=$OPTARG ;;
		*) exit 2 ;;
	esac
done
cd bin
./"$BIN" -solve "$PROBLEM" -d "$DEPTH" -selectivity "$SEL" -n 1 -h 21 -l 60 2>&1 |
	sed -E 's/^( *[0-9]+\|[0-9]+@[0-9]+%  *[-+][0-9]+) +[0-9]+:[0-9.]+ +[0-9]+ +[0-9]+ +/\1  /'
