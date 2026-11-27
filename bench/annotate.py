#!/usr/bin/env python3
"""Instruction-level annotation of one function from sampler output.

Usage: annotate.py <binary> <samples-file> <symbol> [min-pct]
"""
import subprocess
import sys
from collections import Counter


def main():
    binary, samples_file, sym = sys.argv[1], sys.argv[2], sys.argv[3]
    min_pct = float(sys.argv[4]) if len(sys.argv) > 4 else 0.4

    nm = subprocess.run(['nm', '-S', '--defined-only', binary],
                        capture_output=True, text=True).stdout
    lo = size = None
    for line in nm.splitlines():
        p = line.split()
        if len(p) == 4 and p[3] == sym:
            lo, size = int(p[0], 16), int(p[1], 16)
    if lo is None:
        sys.exit('symbol %s not found' % sym)
    hi = lo + size

    hist = Counter()
    total = inside = 0
    with open(samples_file) as fh:
        for line in fh:
            pc = int(line.strip(), 16)
            total += 1
            if lo <= pc < hi:
                inside += 1
                hist[pc] += 1

    dis = subprocess.run(['objdump', '-d', '--no-show-raw-insn',
                          '--start-address=0x%x' % lo, '--stop-address=0x%x' % hi,
                          binary], capture_output=True, text=True).stdout

    print('%s: %d/%d samples = %.2f%% of total' %
          (sym, inside, total, 100.0 * inside / total))
    for line in dis.splitlines():
        if ':\t' not in line:
            continue
        addr_s = line.split(':')[0].strip()
        try:
            addr = int(addr_s, 16)
        except ValueError:
            continue
        c = hist.get(addr, 0)
        pct = 100.0 * c / inside if inside else 0
        mark = '%6.2f' % pct if pct >= min_pct else '      '
        print('%s  %s' % (mark, line.split(':\t', 1)[1]))


if __name__ == '__main__':
    main()
