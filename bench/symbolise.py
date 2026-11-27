#!/usr/bin/env python3
"""Turn bench/sampler.c output into a flat profile.

Usage: symbolise.py <binary> <samples-file> [top-n]

Reads the binary's symbol table with `nm -S`, then bins each sample PC offset
into the enclosing symbol.  Because the measured binary is -O3 -flto, inlined
callees are attributed to the function they were inlined into; that is exactly
the granularity we want for deciding what to optimise.
"""
import bisect
import subprocess
import sys
from collections import Counter


def symbols(binary):
    out = subprocess.run(['nm', '-S', '--defined-only', binary],
                         capture_output=True, text=True).stdout
    syms = []
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 4 and parts[2].lower() in ('t', 'w'):
            addr, size, name = int(parts[0], 16), int(parts[1], 16), parts[3]
            syms.append((addr, size, name))
    syms.sort()
    return syms


def main():
    binary, samples_file = sys.argv[1], sys.argv[2]
    top = int(sys.argv[3]) if len(sys.argv) > 3 else 30

    syms = symbols(binary)
    starts = [s[0] for s in syms]
    hist = Counter()
    total = 0
    with open(samples_file) as fh:
        for line in fh:
            pc = int(line.strip(), 16)
            total += 1
            i = bisect.bisect_right(starts, pc) - 1
            if i >= 0 and pc < syms[i][0] + syms[i][1]:
                hist[syms[i][2]] += 1
            else:
                hist['[outside text: %s]' % ('plt/libc' if i < 0 else 'gap')] += 1

    print('%d samples' % total)
    print('%7s  %6s  %s' % ('pct', 'count', 'symbol'))
    for name, c in hist.most_common(top):
        print('%6.2f%%  %6d  %s' % (100.0 * c / total, c, name))


if __name__ == '__main__':
    main()
