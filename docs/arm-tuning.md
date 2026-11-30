# Tuning edax for ARM (Rockchip RK3399 / Radxa Rock 4C+)

## Read this first: what is and is not measured

**Originally, nothing in this document was timed on ARM hardware** — it was
written in an x86-64 sandbox that could not execute aarch64 code at all. A
Rock session (2026-11-30, rock-30, the real RK3399) has since measured the
highest-priority items for real: ARCH/TUNE/gcc-vs-clang/PGO (section
"Priority 1-3" below and `docs/optimization-results.md`'s "Rock session
2026-11-30"). What follows that session's reach (the move-generator and
`count_last_flip` variant pre-screens, the search-altering hash
experiments) is still sandbox-only — `llvm-mca`/codegen/x86-proxy evidence,
same caveats as originally written. Every claim in this document is one of:

- **Rock-measured** — timed on the real hardware. The strongest evidence
  this document has; flagged explicitly where it applies.
- **Verified** — produced by a compiler command that was actually run, and
  quoted below so you can re-run it. These are claims about *what the compiler
  emits*, never about speed.
- **Expected, unmeasured** (now including **`llvm-mca`-modelled**, a step
  up from a bare codegen inspection but still a static model, not a
  measurement) — a performance prediction. Could be wrong.
- **Unknown** — explicitly flagged.

The ranking below exists so you spend your benchmarking time on the things most
likely to matter. The summary table at the bottom says, per item, which kind
of evidence it has.

### The workload this is ranked for

A sampling profile of the target workload (six single-threaded workers,
`-n 1 -h 21`) on x86-64:

| symbol                   | share |
|--------------------------|------:|
| `search_eval_1`          | 35.7% |
| `eval_accumulate`        | 21.6% |
| `search_eval_2`          | 14.6% |
| `NWS_shallow`            |  7.3% |
| `hash_get`               |  3.5% |
| `movelist_evaluate_fast` |  3.5% |
| `NWS_midgame`            |  3.2% |
| `movelist_sort`          |  1.4% |
| `solve_2`                |  1.0% |
| everything else          | < 1% each |

About **72% of the time is in the leaf evaluator**. The endgame solver and
`count_last_flip` are statistical noise in this workload. The profile is from
x86-64 and the balance will shift somewhat on ARM, but not enough to turn a
<1% function into a priority. That is why move-generator and `count_last_flip`
experiments are ranked *below* compiler flags here, even though they are the
knobs edax exposes most prominently.

### The hardware

RK3399: 2x Cortex-A72 (out-of-order, 3-wide) + 4x Cortex-A53 (in-order,
2-wide). One worker pinned per core, so **the four A53s carry two thirds of the
load**. Both clusters are **ARMv8.0-A**: NEON yes; no LSE, no dotprod, no
FP16 arithmetic, no SVE. The only optional ARMv8.0 extension that matters to
edax is **CRC32**.

---

## Step 0 — confirm the hardware really has CRC32

Everything in priority 1 depends on this. Run on the Rock:

```sh
grep -o crc32 /proc/cpuinfo | head -1       # expect: crc32
lscpu | grep -i flags                        # expect 'crc32' among the flags
```

`/proc/cpuinfo` lists features per core, so also check that **every** core
reports it, not just core 0 — on big.LITTLE the clusters are enumerated
separately:

```sh
grep -c crc32 /proc/cpuinfo                  # expect 6 on a Rock 4C+
```

If `crc32` is absent, stop: skip priority 1 and keep `ARCH=armv8-a`. A binary
built with `+crc` on a core without the extension dies with SIGILL
(`Illegal instruction`) the first time it hashes a board, which is
immediately.

---

## Priority 1 — hardware CRC32 (`ARCH=armv8-a+crc`)

**Highest expected payoff, and the best-evidenced item here.**

```sh
make build ARCH=armv8-a           # today's baseline -> bin/lEdax-armv8-a
make rk3399                       # new            -> bin/lEdax-armv8-a+crc
```

Compare the two binaries on your real workload. Expect the `+crc` build to be
faster; if it is not, something is wrong with the measurement.

### Why (verified)

`src/crc32c.c` selects a software CRC32C lookup table unless `__CRC32__`
(x86) or `__ARM_FEATURE_CRC32` is defined. `-march=armv8-a` defines neither,
so **today's ARM build uses the software table**. `board_get_hash_code()` in
`src/board.c` calls `crc32c_u64()` twice:

```c
uint64_t board_get_hash_code(const Board *board)
{
	const uint64_t crc = crc32c_u64(0, board->player);
	return (crc << 32) | crc32c_u64(crc, board->opponent);
}
```

and that runs at essentially every search node.

What `+crc` changes, verified with:

```sh
clang -target aarch64-linux-gnu -march=armv8-a+crc -dM -E -x c /dev/null \
  | grep __ARM_FEATURE
clang -target aarch64-linux-gnu -march=armv8-a+crc -### -x c /dev/null
```

Compared with plain `-march=armv8-a`, `+crc` adds **exactly one** predefined
macro, `__ARM_FEATURE_CRC32 1`, and **exactly one** target feature, `+crc`.
Nothing else moves. It is the narrowest possible change.

The effect on `board_get_hash_code` (from aarch64 assembly output):

| build | instructions | loads | CRC32C table emitted |
|---|---:|---:|---|
| `-march=armv8-a` | 57 | 18 | yes, 4096 bytes |
| `-march=armv8-a+crc` | **5** | 1 | no |

The `+crc` version is the whole function:

```asm
board_get_hash_code:
	ldp	x8, x9, [x0]
	crc32cx	w8, wzr, x8
	crc32cx	w9, w8, x9
	orr	x0, x9, x8, lsl #32
	ret
```

The software version is 16 *dependent* table loads against a 4 KB table. On a
Cortex-A53 with a 32 KB L1D that table is a persistent 12% of L1 competing
with the evaluation weight tables, and the dependent-load chain cannot be
hidden by an in-order core. This is the one place where the A53's
microarchitecture makes the change clearly *more* valuable than it would be on
x86.

Whole-translation-unit `.text` also shrinks, 393940 -> 381444 bytes.

### Do not add other `+` features

`-march=armv8-a+crc+lse` is **accepted silently by clang** and then emits
LSE atomics that do not exist on RK3399 — verified, 34 `swpa` and one
`ldaddal` appear in the generated assembly. Same hazard class for
`+dotprod`, `+fp16`, `armv8.1-a` and later baselines. `+crc` is the only
extension to add.

---

## Priority 2 — scheduling model (`TUNE=`)

```sh
make rk3399                       # generic scheduling  -> lEdax-armv8-a+crc
make rk3399-a72                   # -mtune=cortex-a72   -> lEdax-armv8-a+crc-cortex-a72
make rk3399-a53                   # -mtune=cortex-a53   -> lEdax-armv8-a+crc-cortex-a53
make rk3399-all                   # all three at once
```

All three have **identical ISA**; only the scheduling model differs, so all
three run on both clusters. Run your workload with each and compare. Note
which cluster you are measuring on (see "big.LITTLE" below) — the right answer
may differ per cluster, and that is the interesting result.

**Expected ranking: generic ≈ a72 > a53.** This is the opposite of the usual
big.LITTLE advice ("tune for the little core, the big core reorders anyway"),
and the reason is concrete.

### Why: `-mtune=cortex-a53` makes clang spill in the hottest function (verified)

With `-mtune=cortex-a53`, clang's A53 model hoists the 47 independent weight
loads in `eval_accumulate` (21.6% of runtime) so aggressively that it exhausts
the integer registers and spills. `eval_accumulate` goes from a **frameless
leaf function** to one that allocates a 112-byte frame and saves twelve
callee-saved registers:

```asm
; -march=armv8-a+crc -mtune=cortex-a53
eval_accumulate:
	sub	sp, sp, #112
	stp	x29, x30, [sp, #16]      // 16-byte Folded Spill
	stp	x28, x27, [sp, #32]      // 16-byte Folded Spill
	stp	x26, x25, [sp, #48]      // 16-byte Folded Spill
	stp	x24, x23, [sp, #64]      // 16-byte Folded Spill
	stp	x22, x21, [sp, #80]      // 16-byte Folded Spill
	stp	x20, x19, [sp, #96]      // 16-byte Folded Spill
	...
```

With generic or A72 tuning there is **no stack traffic at all** in that
function. Instruction counts for `eval_accumulate`: 167 (generic), 167 (a72),
**183** (a53).

That is 6 `stp` + 6 `ldp` of pure overhead per call, in the second-hottest
function, on the cluster where spills hurt *most* — the A53 is in-order and
2-wide, so it cannot hide the store/load latency the way the A72 can. The
scheduler is optimising for a latency problem and creating a throughput one.

Reproduced two independent ways:

```sh
# 1. whole translation unit (needs the glibc shim described at the end)
clang -target aarch64-linux-gnu -march=armv8-a+crc -mtune=cortex-a53 \
      ... -S -o - src/all.c | awk '/^eval_accumulate:/,/\.Lfunc_end/'

# 2. freestanding snippet, no sysroot needed (see "Verifying in the sandbox")
clang -target aarch64-linux-gnu -ffreestanding -std=c17 -O3 \
      -mtune=cortex-a53 -c sum.c -o sum.o
llvm-objdump -d --no-show-raw-insn sum.o
```

Freestanding results for the 47-weight sum in isolation:

| flag | instructions | stack accesses |
|---|---:|---:|
| `-march=armv8-a` | 165 | 0 |
| `-march=armv8-a+crc` | 165 | 0 |
| `-mcpu=cortex-a72` | 165 | 0 |
| `-march=armv8-a+crc -mtune=cortex-a72` | 165 | 0 |
| `-mcpu=cortex-a53` | **183** | **16** |
| `-march=armv8-a+crc -mtune=cortex-a53` | **183** | **16** |

The A53 spill is attributable purely to the **scheduling model**:
`-mcpu=cortex-a53` and `-march=armv8-a+crc -mtune=cortex-a53` produce the
same result, so it is not an ISA difference.

Whole-TU code size tells the same story — A53 tuning inflates the binary,
which also costs I-cache on the core with the smallest one:

| flags | `.text` bytes | instructions |
|---|---:|---:|
| `-march=armv8-a` | 393940 | 98701 |
| `-march=armv8-a+crc` | 381444 | 95577 |
| `-march=armv8-a+crc -mtune=cortex-a72` | 394748 | 98907 |
| `-march=armv8-a+crc -mtune=cortex-a53` | 411052 | 102987 |

**Still measure `rk3399-a53`.** The codegen is worse on paper, but "worse on
paper" is a prediction and the A53 is where two thirds of the work happens. If
it wins anyway, that is a genuinely useful finding.

### Why `ARCH=...+crc TUNE=...` and not `-mcpu=`

Verified: for this codebase `-mcpu=cortex-aXX+crc` and
`-march=armv8-a+crc -mtune=cortex-aXX` generate **byte-identical assembly**
(diff of the full `.s`, ignoring the `__TIME__` string in the version banner,
is empty for both A53 and A72). That is expected — A53 and A72 are ARMv8.0-A,
so `-mcpu` raises no ISA baseline.

But `-mcpu` is not *equivalent*, because it additionally asserts optional
extensions edax never uses:

```sh
clang -target aarch64-linux-gnu -mcpu=cortex-a72+crc -dM -E -x c /dev/null | grep __ARM_FEATURE
```

| flags | `-target-cpu` | `-tune-cpu` | target features |
|---|---|---|---|
| `-march=armv8-a` | generic | — | `+v8a +fp-armv8 +neon` |
| `-march=armv8-a+crc` | generic | — | `+v8a +crc +fp-armv8 +neon` |
| `-march=armv8-a+crc -mtune=cortex-a72` | generic | cortex-a72 | `+v8a +crc +fp-armv8 +neon` |
| `-mcpu=cortex-a72+crc` | cortex-a72 | — | `+v8a +aes +crc +fp-armv8 +neon +perfmon +sha2` |
| `-mcpu=cortex-a53+crc` | cortex-a53 | — | `+v8a +aes +crc +fp-armv8 +neon +perfmon +sha2` |

`-mcpu` defines `__ARM_FEATURE_AES`, `__ARM_FEATURE_CRYPTO` and
`__ARM_FEATURE_SHA2`. Harmless today — edax contains no crypto intrinsics, so
no AES/SHA instruction can be generated — but it is an untrue statement about
the target that some future `#ifdef` could act on. `-march` + `-mtune` says
exactly what is meant and nothing more. Hence the Makefile offers `TUNE=`.

Also verified: clang's default tuning for `-march=armv8-a` on
`aarch64-linux-gnu` is `generic` — `-mtune=generic` produces assembly
byte-identical to passing no `-mtune` at all.

### gcc

gcc has a dedicated big.LITTLE spelling that clang does not:

```sh
gcc -mcpu=cortex-a72.cortex-a53 ...       # gcc only
```

**clang rejects it**, verified in all three positions:

```
$ clang -target aarch64-linux-gnu -mcpu=cortex-a72.cortex-a53 -c -x c /dev/null -o /dev/null
clang: error: unsupported argument 'cortex-a72.cortex-a53' to option '-mcpu='
$ clang -target aarch64-linux-gnu -mtune=cortex-a72.cortex-a53 ...
clang: error: unsupported argument 'cortex-a72.cortex-a53' to option '-mtune='
```

The `.`-joined form means "ISA and cost model from the big core, scheduling
biased for the pair" and is gcc-only.

**Resolved — the sandbox now has a real `aarch64-linux-gnu-gcc` cross
toolchain** (gcc 15, static linking, real sysroot), closing the gap this
section used to describe. **Measured on the Rock, 2026-11-30** (rock-30,
`bench/race.sh -r 3`, A53 lanes vs `g-crc` = gcc 10 generic `armv8-a+crc`):
`TUNE=cortex-a72.cortex-a53` is **+0.8% / +0.7%** (midgame/endgame,
*slower*, not faster) — plain `TUNE=cortex-a72` and no `TUNE=` at all both
beat it too (see the summary table). So gcc's register allocator does
*not* dodge clang's A53-tuning problem by being a different compiler: on
this hardware, no `-mtune`/`-mcpu` choice helps on either compiler, and
generic tuning is the answer. **Not** still open, and not because tuning
stopped mattering — because gcc with *no* `-mtune` plus PGO is the actual
win (next section).

---

## Priority 3 — PGO

```sh
make clean
make pgo-build ARCH=armv8-a+crc
```

Ranked third because the profile is extremely concentrated (72% in three
functions) and heavily branch-driven, which is the shape PGO helps most, and
because it is cheap to try. Note `pgo-build` runs its own fixed training
workload (`-bench`, `-solve`, autoplay, `count`), which is **not** your
workload — the training set leans more on the endgame solver than your
profile does; `bench/pgo-workload.sh` trains on the real workload shape
instead (see below).

**Measured, and this is the single biggest win found anywhere in this
project.** Rock session 2026-11-30 (rock-30, `bench/race.sh -r 3`, vs
`g-crc` = gcc 10, generic `armv8-a+crc`, no PGO):

| build | A53 midgame | A53 endgame |
|---|---:|---:|
| gcc 10 + PGO, trained natively | -3.5 / -3.2% | -6.3 / -6.7% |
| gcc 15 + PGO, trained under qemu | -3.1 / -3.3% | **-7.0 / -6.8%** |
| clang 16 + PGO | +2.9% (slower) | -3.7% |

**Ship gcc + PGO, generic tuning.** ~-7% on the endgame shape, which is
>90% of production CPU (see `docs/optimization-results.md`'s headline).
**clang stays out** — it loses the midgame to plain, unPGO'd gcc, even with
its own PGO applied. And critically: **the profile does not need Rock
time at all**. A gcc 15 profile trained entirely under `qemu-aarch64` in
this sandbox matches native gcc 10 training (-3.1/-3.3% vs -3.5/-3.2%
midgame, -7.0/-6.8% vs -6.3/-6.7% endgame) — see `bench/pgo-aarch64.sh`,
which scripts exactly this and verifies the result under qemu before
handing you a binary (zero erroneous moves/scores, node counts and
move/score choices identical to an x86 build). `pgo-build` works with
`TUNE=` too, but per the gcc section above there is no `TUNE=` worth
using — ship generic.

---

## Priority 4 — move generator variant

`src/settings.h` picks `MOVE_GENERATOR_NEON_BITSCAN` (14) for `__ARM_NEON`.
Override via `DFLAGS`, which the `build` target passes through:

```sh
make build ARCH=armv8-a+crc DFLAGS=-DMOVE_GENERATOR=1    # KINDERGARTEN
make build ARCH=armv8-a+crc DFLAGS=-DMOVE_GENERATOR=2    # ROXANE
make build ARCH=armv8-a+crc DFLAGS=-DMOVE_GENERATOR=14   # NEON_BITSCAN (default)
make build ARCH=armv8-a+crc DFLAGS=-DMOVE_GENERATOR=15   # NEON_LZCNT
make build ARCH=armv8-a+crc DFLAGS=-DMOVE_GENERATOR=16   # NEON_PPFILL
make build ARCH=armv8-a+crc DFLAGS=-DMOVE_GENERATOR=17   # NEON_RBIT
```

**These all overwrite the same binary name** (`DFLAGS` is not part of `EXE`),
so rename or move each build before the next:

```sh
for n in 1 2 14 15 16 17; do
  make build ARCH=armv8-a+crc DFLAGS=-DMOVE_GENERATOR=$n
  mv ../bin/lEdax-armv8-a+crc ../bin/lEdax-mg$n
done
```

Ranked fourth, not first, despite being the knob edax advertises: move
generation is inside `search_eval_1`/`NWS_shallow` rather than a separate
profile entry, so it does matter here — but the default is already the
author's measured ARM optimum, so the expected gain from switching is small.

### Why it is still worth measuring

The ARM numbers in `src/settings.h` were measured on a **Raspberry Pi 5**,
per the file's own comment (`src/settings.h:21`):

```
 * ARM code has been tested on a rpi 5 @ 2.7 Ghz
```

That is a **Cortex-A76** — out-of-order, ARMv8.2-A, far wider than an A53 and
different from an A72. The author's ranking (NEON_BITSCAN 37.7 Mnps, best;
ROXANE 34.7; KINDERGARTEN 33.9; NEON_RBIT 33.1; NEON_LZCNT 32.8;
NEON_PPFILL 31.9) is an A76 ranking. **How it transfers to an in-order A53 is
unknown.** Scalar `KINDERGARTEN`/`ROXANE` in particular deserve a look on the
A53: NEON on A53 has long issue latencies and a narrow vector unit, and the
A53 penalty for NEON-to-general-register moves is severe. The A76-measured
5-point gap between NEON_BITSCAN and the scalar paths is not guaranteed to
survive.

Since the A53 and A72 answers may differ and the workers are separate
processes, you can legitimately run different `MOVE_GENERATOR` builds per
cluster.

### Pre-screened under `llvm-mca` (task 4, sandbox-only -- narrows the field, does not rank)

All six variants' `flip()` lifted into standalone aarch64 TUs the way
`flip_neon_*.c` already was for correctness (see "Verifying this in the
sandbox" below) -- `flip_kindergarten.c`, `flip_roxane.c` and
`flip_neon_bitscan.c` dispatch through a per-square `FLIP[x]` table, so the
representative function compared is one square's own `flip_XX`
(`flip_D3`, an interior square with all 8 directions, cross-checked against
`flip_A1`, a corner); `flip_neon_lzcnt/ppfill/rbit.c` instead export one
generic `mm_flip(OP, pos)` for every square, which is what was measured for
those three. `llvm-mca -mtriple=aarch64 -mcpu=cortex-a53`/`-mcpu=cortex-a72`
on each (`llvm-objdump`'s raw-address branch targets make `all.c`'s real
object file unusable here, same obstacle `docs/TODO.md` hit for `solve_2` --
lifting to a clean TU sidesteps it the same way):

| variant | cortex-a53, `flip_D3` | cortex-a72, `flip_D3` | cortex-a53, `flip_A1` | cortex-a72, `flip_A1` |
|---|---:|---:|---:|---:|
| KINDERGARTEN (1) | 53.0 cy | 28.6 cy | 40.0 cy | 22.0 cy |
| ROXANE (2) | 63.0 cy | 34.0 cy | **31.0 cy** | **20.5 cy** |
| NEON_BITSCAN (14, default) | 154.0 cy | 60.1 cy | 64.0 cy | 32.0 cy |
| NEON_LZCNT (15) | 112.0 cy | 53.0 cy | - | - |
| NEON_PPFILL (16) | 112.0 cy | 57.0 cy | - | - |
| NEON_RBIT (17) | 100.0 cy | 48.0 cy | - | - |

(`mm_flip` takes `pos` as a runtime argument and branches on it internally,
so it is one function covering every square already -- hence no separate
A1 column for 15/16/17.)

Three findings, all the same direction on both squares and both clusters:

* **Both scalar paths beat every NEON path, by a wide margin** -- on
  `flip_D3`, KINDERGARTEN is 65% of NEON_BITSCAN's cycle count on the A53
  and 48% on the A72. This is the opposite of the author's A76 ranking
  (NEON_BITSCAN fastest) and confirms this document's own prediction above:
  "the A53 penalty for NEON-to-general-register moves is severe" -- `llvm-mca`
  says it is severe enough to erase the NEON advantage entirely on *both*
  Rock clusters, not just the in-order A53.
* **The current default, NEON_BITSCAN, is the slowest of the four NEON
  variants on both clusters** on `flip_D3` (154/60.1 cy vs 100-112/48-57 cy
  for LZCNT/PPFILL/RBIT), with NEON_RBIT consistently the fastest NEON
  variant.
* **KINDERGARTEN vs ROXANE has no consistent winner** -- KINDERGARTEN wins
  on the interior square, ROXANE on the corner. Expected: the two algorithms
  shape their per-square code differently depending on how many directions
  a square has, so this needs real squares in real search trees, which only
  a Rock race (with real move distributions) can give.
* First-pass caveat worth restating from "Read this first": this is one
  function in isolation, not the dispatch overhead, the branch predictor's
  view of `FLIP[x]`, or interaction with the rest of `search_eval_1`'s
  per-move work (the task 1 experiment above touches the same call site).
  It narrows the field; it does not replace a Rock race.

**Narrowed to three for the Rock** (the task 4 brief: "pick at most three
... the current default as baseline"): `NEON_BITSCAN` (unchanged default,
baseline), `KINDERGARTEN` (largest predicted upside on both clusters),
`NEON_RBIT` (best NEON variant, hedges against the scalar-vs-NEON gap not
fully materialising on real silicon the way it does in the static model).
`ROXANE` was the next candidate dropped only for the "at most three" cap --
revisit it if `KINDERGARTEN`'s corner-square weakness shows up in a real
race.

---

## Priority 5 — `count_last_flip` variant

**Settled on the Rock (2026-11-30): PLAIN is now the ARM default**, -1.0% A53 /
~-0.8% A72 on the endgame shape, nothing on the midgame. See
`docs/optimization-results.md`, "Rock race: `COUNT_LAST_FLIP=PLAIN`".

```sh
make build ARCH=armv8-a+crc DFLAGS=-DCOUNT_LAST_FLIP=1    # KINDERGARTEN (old default)
make build ARCH=armv8-a+crc DFLAGS=-DCOUNT_LAST_FLIP=2    # CARRY_64
make build ARCH=armv8-a+crc DFLAGS=-DCOUNT_LAST_FLIP=3    # PLAIN (default)
make build ARCH=armv8-a+crc DFLAGS=-DCOUNT_LAST_FLIP=12   # NEON_VADDVQ
```

**This workload barely touches `count_last_flip`.** The deepest endgame entry
in the profile is `solve_2` at 1.0%, and `count_last_flip` is below the 1%
reporting floor entirely. Do not expect a measurable difference, and do not
let a noisy result here convince you otherwise — if you measure a 2% swing
from a function that occupies well under 1% of the time, you have measured
noise, not the change. Run it only for completeness, and only with enough
repetitions to resolve a sub-1% effect.

`COUNT_LAST_FLIP=11` (`COUNT_LAST_FLIP_NEON`) **does not compile.** There is a
corrupted hex constant in `src/count_last_flip_neon.c` line 230: the doc
comment phrase `flipped disc count * 2.` from line 256 of the same file has
been spliced into the middle of a table entry.

```
$ clang -target aarch64-linux-gnu -march=armv8-a+crc -DCOUNT_LAST_FLIP=11 -c src/all.c
./count_last_flip_neon.c:230:33: error: invalid suffix 'lipped' on integer constant
```

The line currently reads:

```c
{{ 0x1020408000000000, 0x0000fflipped disc count * 2.f0000000000 }, { 0x4040404040404040, 0x0080402010080402 }},
```

and should read:

```c
{{ 0x1020408000000000, 0x0000ff0000000000 }, { 0x4040404040404040, 0x0080402010080402 }},
```

`0x0000ff0000000000` is unambiguous: it is the rank-6 horizontal mask, and the
seven sibling rows of that rank all carry exactly that value. With that
one-line fix applied, `COUNT_LAST_FLIP=11` compiles cleanly for aarch64
(verified). The corruption was introduced upstream in commit `c9442dc`
("Update Date to 2026. Cleaner code and comments...") — a botched bulk comment
edit. It is latent on x86 because only variant 11 selects that table.

This is an upstream bug worth reporting regardless of whether variant 11 turns
out to be fast.

---

## Priority 6 — the disabled NEON stability paths

`src/board.c` has two NEON blocks switched off with a literal `0`:

- line 1128, in `get_stable_edge()`
- line 1209, in `get_full_lines()`

```c
#elif 0 && USE_SIMD && defined(__ARM_NEON)
```

The comment on the sibling AVX2 block in `eval_accumulate` explains the
pattern: the author found the vectorised version slower on their machine and
disabled it rather than deleting it.

To try them, change both lines to drop the `0 && `:

```c
#elif USE_SIMD && defined(__ARM_NEON)
```

**Verified: both blocks compile cleanly for aarch64** with zero errors and
zero warnings, and the x86-64 build is unaffected. `.text` grows 381444 ->
384280 bytes. So this is a real, buildable experiment, not dead code.

**Ranked last, and do not expect anything.** `get_stable_edge()` and
`get_full_lines()` serve the endgame stability cutoff. In this workload the
entire endgame solver is around 1%, so even making these functions free would
be invisible. Listed only so you know the option exists and that it builds —
it would matter for a `-solve`-style endgame workload, not this one.

---

## big.LITTLE: one binary, two microarchitectures

Six workers, four on A53 and two on A72. Two separate questions.

### Pinning

The kernel's scheduler will migrate a long-running CPU-bound worker between
clusters, which means a worker's throughput depends on where it happens to be
and your measurements get a bimodal distribution. Pin them. On the Rock the A53s
are normally CPU 0-3 and the A72s CPU 4-5 — **verify, do not assume**:

```sh
lscpu -e                                      # CPU / CORE / MAXMHZ per cpu
cat /sys/devices/system/cpu/cpu*/cpufreq/cpuinfo_max_freq
```

The A72s report the higher max frequency. Then:

```sh
taskset -c 0 ./lEdax-armv8-a+crc -n 1 -h 21 ...   # A53 worker
taskset -c 4 ./lEdax-armv8-a+crc -n 1 -h 21 ...   # A72 worker
```

or with cgroups v2, for a persistent arrangement:

```sh
sudo mkdir -p /sys/fs/cgroup/edax-little /sys/fs/cgroup/edax-big
echo 0-3 | sudo tee /sys/fs/cgroup/edax-little/cpuset.cpus
echo 4-5 | sudo tee /sys/fs/cgroup/edax-big/cpuset.cpus
# then move each worker's pid into the matching cgroup.procs
```

Pinning is worth doing **before** any of the experiments above, because
without it you cannot tell a codegen effect from a migration artifact. It may
also be a speedup in its own right (no migration, warm per-core caches), but
that is **expected, unmeasured**.

### Per-cluster binaries

The six workers are **separate processes**, each `-n 1`. Nothing requires them
to be the same executable. So the "one binary must serve both cores" problem
is avoidable entirely:

```sh
make rk3399-all
taskset -c 0 ./lEdax-armv8-a+crc-cortex-a53 -n 1 -h 21 ...   # x4, A53 cluster
taskset -c 4 ./lEdax-armv8-a+crc-cortex-a72 -n 1 -h 21 ...   # x2, A72 cluster
```

The `-mtune` suffix in the binary name exists for exactly this: all three
builds coexist in `bin/` instead of overwriting each other. Since `-mtune`
never changes the ISA, each binary still runs correctly on either cluster —
only the scheduling is specialised, so a mistake here costs speed, not
correctness.

Whether per-cluster binaries beat a single generic one is **unknown**. Given
the verified A53 spill, the plausible outcome is that *generic or A72 tuning
wins on both clusters* and the whole per-cluster split is unnecessary. Measure
the single-binary options (priority 2) first and only split if the per-cluster
winners actually differ.

Either way, note that `-h 21` allocates a hash table **per process**, so six
workers hold six independent tables. Check the total against the Rock's RAM
before concluding that a configuration is slow for codegen reasons when it is
actually swapping.

---

## Compile matrix

Every row below was produced by a command that was actually run. The
**how verified** column says which method, because they are not equally
strong — see "Verifying in the sandbox" for what each one does and does not
prove.

Common flags: `-std=c17 -pedantic -W -Wall -Wextra -O3 -ffast-math
-fomit-frame-pointer -DNDEBUG -D_GNU_SOURCE=1`. Compile-to-object only; the
sandbox has no aarch64 libc to link against.

### `MOVE_GENERATOR` (`-march=armv8-a+crc`)

| value | name | result | warnings | aarch64 `.o` bytes | how verified |
|---|---|---|---|---|---|
| 1 | KINDERGARTEN | **OK** | 0 | 1059872 | aarch64 TU (glibc shim) + x86 host build |
| 2 | ROXANE | **OK** | 0 | 1016240 | aarch64 TU (glibc shim) + x86 host build |
| 14 | NEON_BITSCAN *(ARM default)* | **OK** | 0 | 1015248 | aarch64 TU (glibc shim) + freestanding snippet |
| 15 | NEON_LZCNT | **OK** | 0 | 979704 | aarch64 TU (glibc shim) + freestanding snippet |
| 16 | NEON_PPFILL | **OK** | 0 | 1020536 | aarch64 TU (glibc shim) + freestanding snippet |
| 17 | NEON_RBIT | **OK** | 0 | 977384 | aarch64 TU (glibc shim) + freestanding snippet |

### `COUNT_LAST_FLIP` (`-march=armv8-a+crc`)

| value | name | result | warnings | aarch64 `.o` bytes | how verified |
|---|---|---|---|---|---|
| 1 | KINDERGARTEN *(ARM default until 2026-11-30)* | **OK** | 0 | 1015248 | aarch64 TU (glibc shim) + x86 host build |
| 2 | CARRY_64 | **OK** | 0 | 1017632 | aarch64 TU (glibc shim) + x86 host build |
| 3 | PLAIN | **OK** | 0 | 997976 | aarch64 TU (glibc shim) + x86 host build |
| 11 | NEON | **FAIL** | — | — | aarch64 TU (glibc shim) + freestanding snippet, both fail identically |
| 12 | NEON_VADDVQ | **OK** | 0 | 1001208 | aarch64 TU (glibc shim) + freestanding snippet |

Value 11 fails on the corrupted constant documented under priority 5. With the
one-line fix applied it compiles (1001352 bytes) — also verified, then
reverted, since that file is not owned by this change.

### These are not no-ops

Checked, so that nothing above is a silently ignored `-D`:

- All 11 aarch64 objects have **distinct** content (11 distinct MD5s).
- `-DMOVE_GENERATOR=14` and `-DCOUNT_LAST_FLIP=1` differ from the
  no-`DFLAGS` build in **exactly 4 bytes** — the `__TIME__` string in the
  version banner. That confirms both that 14 and 1 really are the ARM
  defaults, and that `DFLAGS` reaches the compiler. A genuinely different
  variant (`-DMOVE_GENERATOR=15`) differs in 671017 bytes.
- The NEON-only values correctly *fail* on x86
  (`unknown type name 'uint64x2_t'`), confirming `src/board.c` and
  `src/endgame.c` really do switch `#include` on these macros.
- `make -n build ARCH=armv8-a+crc DFLAGS=-DMOVE_GENERATOR=15` shows
  `-DMOVE_GENERATOR=15` on the command line.

---

## Verifying this in the sandbox

**Superseded, mostly: the sandbox now has a real `aarch64-linux-gnu-gcc`
cross toolchain (gcc 15, real sysroot, static linking) and `qemu-aarch64`.**
`docs/optimization-results.md`'s "ARM code-path correctness" section
differentially tests every `MOVE_GENERATOR`/`COUNT_LAST_FLIP` variant and
both disabled NEON stability blocks against the x86 reference under qemu —
real linking and running, not just compiling, and `bench/pgo-aarch64.sh`
builds, trains (under qemu), and verifies a deployable static PGO binary
entirely in-sandbox. The three techniques below are kept for the record and
because technique 2 (freestanding lift) is still the right tool for a
*specific function* in isolation (used again for `solve_1`/`solve_2` and
each `MOVE_GENERATOR` variant's `flip()` under `llvm-mca` — see
`docs/optimization-results.md`) — not because the sandbox is still limited
the way this section originally described.

The historical limitation, for context: the sandbox is x86-64 and could not
**run** aarch64 code, and had **no aarch64 sysroot**: no
`/usr/include/aarch64-linux-gnu`, no `/usr/aarch64-linux-gnu`, no aarch64
gcc, and no way to install one (the Debian/Docker apt repositories return
403 under the network policy). So a plain `clang -target aarch64-linux-gnu
-c src/all.c` failed on `bits/libc-header-start.h`.

Three techniques were used instead, in increasing order of caveat.

**1. Macro and driver inspection — no caveats.** Needs no headers at all and
is authoritative about what the compiler accepts and what it defines:

```sh
clang -target aarch64-linux-gnu -march=armv8-a+crc -dM -E -x c /dev/null | grep __ARM_FEATURE
clang -target aarch64-linux-gnu -mcpu=cortex-a72 -### -x c /dev/null
```

Everything in this document about `__ARM_FEATURE_*` macros, target features,
`-target-cpu`/`-tune-cpu`, and which flag spellings clang accepts or rejects
rests on this, and is solid.

**2. Freestanding snippets — no sysroot, real aarch64 codegen.** Lift the code
of interest into a TU that includes only clang's own freestanding headers:

```sh
clang -target aarch64-linux-gnu -ffreestanding -std=c17 -O3 -march=armv8-a -c snippet.c
llvm-objdump -d --no-show-raw-insn snippet.o      # /usr/bin/llvm-objdump
```

Use `llvm-objdump`, not the host binutils `objdump`, which cannot disassemble
aarch64. Two wrinkles found in practice: `src/board.h` pulls in `<stdio.h>`
(only for two `FILE*` declarations, so a four-line stub header suffices), and
`flip_neon_bitscan.c` needs `bit.h` for `bit_rotate_left_8`. With those, all
four `flip_neon_*.c` files compile standalone into four distinct objects and
emit real NEON (`and`, `dup`, `ext`, `uqsub`, `neg`, `movi`, ...), and
`count_last_flip_neon.c` compiles for `COUNT_LAST_FLIP=12` while failing for
`=11` on the corrupted constant — the same split technique 3 reports. This is
how the ARM-only paths and the `eval_accumulate` spill were verified
independently of the glibc shim.

If `bench/check-neon.py` lands (a reusable version of this lift for the
`__ARM_NEON` branch of `eval.c`), prefer it over hand-rolled wrappers.

**3. Whole-TU build against a glibc header shim — works, with a caveat.**
The x86-64 glibc headers are usable for aarch64 after overriding the three
genuinely x86-specific ones. Both targets are LP64 little-endian Linux glibc,
so the rest applies unchanged:

```sh
mkdir -p shim/gnu shim/bits
: > shim/gnu/stubs.h                    # x86 multilib stubs-32.h/-64.h
cat > shim/bits/wordsize.h <<'EOF'
/* The x86 header keys this off __x86_64__, which is undefined when the
   target is aarch64, so it would otherwise say 32 and make uint64_t
   'unsigned long long' -- mismatching arm_neon.h's 'unsigned long'. */
#define __WORDSIZE 64
#define __WORDSIZE_TIME64_COMPAT32 0
#define __SYSCALL_WORDSIZE 64
EOF
cat > shim/bits/floatn.h <<'EOF'
/* aarch64 has no __float128; mirrors glibc's real aarch64 bits/floatn.h */
#ifndef _BITS_FLOATN_H
#define _BITS_FLOATN_H
#include <features.h>
#define __HAVE_FLOAT128 0
#define __HAVE_DISTINCT_FLOAT128 0
#define __HAVE_FLOAT64X 0
#define __HAVE_FLOAT64X_LONG_DOUBLE 0
#include <bits/floatn-common.h>
#endif
EOF

clang -target aarch64-linux-gnu -march=armv8-a+crc \
      -isystem shim -isystem /usr/include/x86_64-linux-gnu \
      -std=c17 -pedantic -W -Wall -Wextra -O3 -ffast-math \
      -fomit-frame-pointer -DNDEBUG -D_GNU_SOURCE=1 -c src/all.c -o all.o
```

Run from the repository root. The flags after `-isystem` are exactly the ones
`make build` uses minus `-flto`, so the sizes quoted in this document
reproduce: `llvm-size -A all.o` reports `.text = 381444`.

This produces a genuine AArch64 ELF object (`readelf -h` reports
`Machine: AArch64`) with zero warnings, and is what the compile matrix and the
whole-TU code-size numbers come from.

**Caveat, stated plainly:** this proves the *edax sources* compile for
aarch64. It does **not** prove they compile against a real aarch64 glibc,
because three headers were substituted. Any divergence would be in libc
declarations, not in edax's own code or its NEON intrinsics — and the
freestanding technique independently confirms the ARM-specific paths without
the shim. Still, treat the matrix as "the project's own code is aarch64-clean"
rather than "a real aarch64 build succeeds". Note also that `-flto` was
omitted for codegen inspection: with `-flto` the output is LLVM bitcode, not
aarch64 machine code, so `-S`/`llvm-objdump` show nothing useful.

### What a real aarch64 environment would add — done

Everything this section used to list as a wishlist happened:
`aarch64-linux-gnu-gcc` (real sysroot, static linking) plus `qemu-aarch64`
landed in the sandbox image, and `docs/optimization-results.md`'s "ARM
code-path correctness" section worked through the list — real `make build`
links (not `-c`), every `MOVE_GENERATOR` (1/2/14/15/16/17) and
`COUNT_LAST_FLIP` (1/2/3/11/12) variant differentially tested under qemu
against the x86 reference (node counts identical, zero erroneous moves or
scores), and both disabled NEON stability blocks in `board.c` likewise. The
one item not separately re-verified here is `__crc32cd` producing identical
hashes to the software table bit-for-bit — implied by the node-count
equality above (a hash mismatch would show up as different transposition
behaviour, hence different node counts) but not isolated as its own check.

What qemu-user would **not** give you is timings. It does not model the A53's
in-order pipeline, the A72's reorder buffer, cache sizes, or memory latency,
so it cannot rank anything in this document. Every performance question here
still has to be answered on the Rock.

---

## Summary table

Updated with the Rock session (2026-11-30, rock-30, RK3399) and the
sandbox follow-up work it enabled. "Evidence status" now distinguishes
**Rock-measured** (real timing on the real hardware) from everything
still resting on `llvm-mca`/codegen/sandbox-only evidence.

| # | Change | Effect | Evidence status |
|---|---|---|---|
| 0 | confirm `crc32` in `/proc/cpuinfo` | prerequisite | done — rock-30 has it |
| 1 | `make rk3399` (`ARCH=armv8-a+crc`) | **~+2% A53** (midgame and endgame) over `ARCH=armv8-a`, less than hoped | **Rock-measured** |
| 2 | pin workers with `taskset` | done as part of every Rock race since; no isolated number | **Rock-measured** (folded into every race's methodology) |
| 3 | `TUNE=cortex-a72` vs none vs `cortex-a53` vs gcc's `cortex-a72.cortex-a53` | **none of them help** — generic tuning wins on both clusters | **Rock-measured**: all four `TUNE=`/`-mcpu=` choices tested, all `>= 0%` (slower or flat) vs generic |
| 4 | gcc + PGO (`bench/pgo-workload.sh` shape), generic tuning | **ship this** — ~-7% A53 endgame, ~-3% midgame | **Rock-measured**, both gcc 10 native-trained and gcc 15 qemu-trained; see `bench/pgo-aarch64.sh` for the no-Rock-time build |
| 4a | clang + PGO | loses to plain (unPGO'd) gcc on the midgame | **Rock-measured** — ruled out |
| 5 | `DFLAGS=-DMOVE_GENERATOR=...` | pre-screened: default (`NEON_BITSCAN`) is **not** the A53/A72 `llvm-mca` winner — both scalar paths (`KINDERGARTEN`, `ROXANE`) beat every NEON variant on both clusters in the static model | `llvm-mca` on `flip_D3`/`flip_A1`, both clusters (sandbox); **not yet Rock-measured** — narrowed to 3 for one race: `NEON_BITSCAN` (baseline), `KINDERGARTEN`, `NEON_RBIT` |
| 6 | `CC=gcc`, incl. `-mcpu=cortex-a72.cortex-a53` | **resolved — gcc is the shipped compiler**, and the big.LITTLE spelling specifically does not help (+0.8%/+0.7%, i.e. slower, vs generic) | **Rock-measured** |
| 7 | per-cluster binaries (`make rk3399-all`) | **not needed** — #3 found no cluster-specific tuning winner to split on | **Rock-measured** (indirectly, via #3's result) |
| 8 | `DFLAGS=-DCOUNT_LAST_FLIP=...` | revised: **negligible in the midgame corner** (confirmed, <1% of runtime there) but **a real lever in the clamped corner** — ARM's default (`KINDERGARTEN`) dispatches through a per-square function-pointer table (an indirect `blr`) that `PLAIN` (3) removes entirely; `llvm-mca` on `solve_1`: cortex-a53 372→100 cy/call, cortex-a72 47.8→59.1 cy/call (direction only trusted on the A72, see caveat in `docs/optimization-results.md`) | `llvm-mca`, both clusters (sandbox); x86 race shows no difference (expected — OOO hides it); **not yet Rock-measured** |
| 9 | re-enable NEON blocks in `board.c` | **verified correct**, still expect nothing (endgame-only, ~1% total) | compiles + runs correctly under qemu (node counts identical, 0 erroneous); speed still unmeasured anywhere |
| 10 | bucket-aligned hash indexing (search-altering) | **x86: net loss** — +2.8% nodes and worse time on the endgame workload, no change on midgame | **x86-measured**, not ARM; gated `HASH_BUCKET_ALIGNED=1`; not recommended for the Rock list on this evidence |
| 11 | Zobrist-style hash code (search-altering) | **x86: collision pattern barely changes** (node counts within 0.03% either way); the implementation measured is a from-scratch recompute, not the incremental version that would actually be fast | **x86-measured**, not ARM; gated `HASH_CODE_ZOBRIST=1`; incremental version not built this session |
