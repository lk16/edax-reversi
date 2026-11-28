#!/usr/bin/env python3
"""Exact call/branch counts from an LLVM instrumented-profile run.

The sampling profiler in sampler.c tells you where time goes, but on an
out-of-order core it cannot tell you how often anything *happens*.  A
front-end instrumented build does, exactly:

    clang -std=c17 -O3 -flto -ffast-math -DNDEBUG -march=x86-64-v3 \
          -fprofile-instr-generate -fcoverage-mapping all.c -o edax-instr -lm -lrt
    LLVM_PROFILE_FILE=w.profraw ./edax-instr -solve problem/bench-midgame.obf \
          -d 26 -selectivity 0 -n 1 -h 21 -l 60
    llvm-profdata merge -output=w.profdata w.profraw
    llvm-cov export ./edax-instr -instr-profile=w.profdata > w.json
    bench/profcounts.py w.json                     # entry counts, hottest first
    bench/profcounts.py w.json midgame.c           # per-line region counts
    bench/profcounts.py w.json midgame.c:67        # branch counts for one line

The instrumented binary searches exactly the same tree as the optimised one
(same node count at -n 1), so these counts describe the real workload; only
the wall time is inflated (~16% at -d 26).
"""
import json
import sys
from collections import defaultdict


def load(path):
    with open(path) as fh:
        return json.load(fh)['data'][0]


def main():
    data = load(sys.argv[1])
    sel = sys.argv[2] if len(sys.argv) > 2 else None

    if sel is None:
        rows = sorted(((f['count'], f['name']) for f in data['functions']),
                      reverse=True)
        print('%16s  %s' % ('entries', 'function'))
        for c, n in rows:
            if c:
                print('%16d  %s' % (c, n))
        return

    fname, _, line = sel.partition(':')
    line = int(line) if line else None

    # region  = [lineStart, colStart, lineEnd, colEnd, count, fileID, ...]
    # branch  = [lineStart, colStart, lineEnd, colEnd, trueCount, falseCount,
    #            fileID, expandedFileID, kind]
    regions = defaultdict(list)
    branches = defaultdict(list)
    for f in data['functions']:
        files = f['filenames']
        for r in f.get('regions', []):
            if fname in files[r[5]]:
                regions[r[0]].append((r[1], r[2], r[3], r[4]))
        for b in f.get('branches', []):
            if fname in files[b[6]]:
                branches[b[0]].append((b[1], b[4], b[5]))

    lines = sorted(set(regions) | set(branches))
    for ln in lines:
        if line is not None and ln != line:
            continue
        for colstart, lineend, colend, count in sorted(regions[ln]):
            print('%6d:%-3d region count %14d   (to %d:%d)' %
                  (ln, colstart, count, lineend, colend))
        for colstart, t, fa in sorted(branches[ln]):
            tot = t + fa
            print('%6d:%-3d branch  true %14d  false %14d   (%.2f%% true of %d)' %
                  (ln, colstart, t, fa, 100.0 * t / tot if tot else 0, tot))


if __name__ == '__main__':
    main()
