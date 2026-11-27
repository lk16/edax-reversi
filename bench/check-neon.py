#!/usr/bin/env python3
"""Compile-check the NEON branches of eval.c for aarch64.

This sandbox is x86-64 and has no aarch64 sysroot, so `clang -target
aarch64-linux-gnu -c src/all.c` dies in <stdint.h>.  What does work is a
*freestanding* compile of a translation unit that includes only clang's own
<arm_neon.h> and <stdint.h>.  So: lift the `__ARM_NEON` branch straight out of
eval.c into such a unit and compile it.  This catches type and
const-correctness mistakes in the one code path we cannot otherwise build.

Usage: check-neon.py [path-to-eval.c]
"""
import re
import subprocess
import sys
import tempfile
import os

PROLOGUE = r'''
#include <arm_neon.h>
#include <stdint.h>

/* The parts of eval.h / move.h / board.h the lifted code needs. */
typedef union Feature {
	uint16_t v1[48];
	uint64_t v4[12];
	int16x8_t v8[6];
} Feature;

typedef struct Move { uint64_t flipped; int x; int score; struct Move *next; } Move;

enum { WHITE = 1, BLACK = 0 };
#define assert(x) ((void)0)
#define USE_SIMD 1

extern const Feature EVAL_FEATURE[65];
extern const int16_t *WEIGHTS[5];

static inline int first_bit(uint64_t b) { return __builtin_ctzll(b); }
static inline int next_bit(uint64_t *b) { *b &= *b - 1; return first_bit(*b); }
#define foreach_bit(i, b) for (i = first_bit(b); b; i = next_bit(&b))

static inline void eval_features_after(Feature *out, const Feature *in,
	const int player, const Move *move)
{
	int x = move->x;
	uint64_t flip = move->flipped;
'''

EPILOGUE = r'''
}

/* Force the function to be emitted so codegen actually runs. */
void probe(Feature *out, const Feature *in, int player, const Move *move);
void probe(Feature *out, const Feature *in, int player, const Move *move)
{
	eval_features_after(out, in, player, move);
}
'''


def extract_neon_branch(src):
    """Pull out the `#elif USE_SIMD && defined(__ARM_NEON)` body."""
    start = src.index('#elif USE_SIMD && defined(__ARM_NEON)')
    body_start = src.index('\n', start) + 1
    # The branch ends at the next top-level #else of the same #if chain.
    end = src.index('\n#else', body_start)
    return src[body_start:end]


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), '..', 'src', 'eval.c')
    src = open(path).read()
    branch = extract_neon_branch(src)
    if 'vsubq_s16' not in branch:
        sys.exit('extracted branch does not look like the NEON eval_update')

    with tempfile.TemporaryDirectory() as d:
        c = os.path.join(d, 'neon.c')
        with open(c, 'w') as fh:
            fh.write(PROLOGUE + branch + EPILOGUE)
        cmd = ['clang', '-target', 'aarch64-linux-gnu', '-ffreestanding',
               '-std=c17', '-W', '-Wall', '-Wextra', '-O3', '-march=armv8-a',
               '-c', c, '-o', os.path.join(d, 'neon.o')]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            print(' '.join(cmd))
            print(r.stdout + r.stderr)
            sys.exit('FAIL: NEON branch of eval_features_after does not compile for aarch64')
        dis = subprocess.run(['llvm-objdump', '-d', os.path.join(d, 'neon.o')],
                             capture_output=True, text=True).stdout
        n = len(re.findall(r'\b(?:add|sub)\s+v\d+\.8h', dis))
        print('OK: NEON branch compiles for aarch64 (%d 16x8 add/sub instructions emitted)' % n)
        if n == 0:
            sys.exit('FAIL: no NEON 8x16-bit arithmetic emitted')


if __name__ == '__main__':
    main()
