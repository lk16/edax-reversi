# Optimising edax for the selective-midgame worker load

Target workload: one single-threaded edax process per core (`-n 1`), hash
table `-h 21`, selective midgame search `-d 32..39 -selectivity 0` (73%) from
positions with 12-30 discs on the board, six workers per board.

Target hardware: Radxa Rock 4C+ / Rockchip RK3399 — 2x Cortex-A72 (1 MB
shared L2) + 4x Cortex-A53 (512 KB shared L2), no L3, ARMv8.0-A (NEON, **no**
LSE atomics, no dotprod, no SVE), 3.8 GB shared by the six workers.

Everything below was measured on an x86-64 host (AMD EPYC, AVX2/BMI2, no
AVX-512) as a proxy. **Nothing was timed on ARM.** Claims about the ARM target
are marked as such and listed in `docs/arm-tuning.md` for benchmarking on a
real Rock.

## Headline

**Read this first: the production grid has two very different shapes, and most
of the work below was measured on the minority one.**

`root.c:808` does `if (options.depth >= n_empties) search->depth = end =
n_empties`. So a cell of the `-d 32..39` x 12-30 disc grid becomes an
exact-shaped solve iff `depth >= 64 - discs` -- 12 of the 80 cells (26 discs
at d38-39, 28 at d36-39, 30 at d34-39). Measured share of runtime inside
`endgame.c`:

| discs | `-d 32` | `-d 39` |
|---|---|---|
| 12-16 | **0.00%** (solver entered zero times) | 0.15% |
| 26-30 | 0.29% | **61.81%** |

The clamped cells cost ~100x more each (9.7 G nodes / 5:28 CPU for one 30-disc
position at `-d 39`, against 70-114 M nodes / ~10 s for a 12-16 disc one at
`-d 32`), so they are **>90% of the grid's total CPU**, and there the endgame
solver is 66% of all nodes while the pattern evaluator is largely bypassed.

### Both corners, final build

| corner | share of production CPU | source stack | + PGO | nodes |
|---|---|---|---|---|
| midgame (`bench-midgame.obf -d 32`) | <10% | -8.43% | **-12.72%** | identical, 12953787913 |
| clamped (`bench-high.obf -d 39`) | >90% | - | **-7.91%** (range -5.8 to -9.6) | identical, 9979037208 |

Every number is a pure speedup: same search, same scores, same node counts.

What earns the clamped-corner 8% is **not** what earns the midgame 12.7%. The
leaf-evaluator work drives the midgame figure and contributes little where the
evaluator is bypassed. What transfers is the tree-wide infrastructure: the
hash spinlock removal, the ybwc per-node mutex removal, the clock-read
throttle, the bookkeeping removals, plus solve_5/solve_6 and PGO. The
"boring" fixes are the portable ones.

### Measurement protocol, and why it changed twice

| workload | protocol | control / spread | verdict |
|---|---|---|---|
| midgame `-d 32`, ~700 s lanes | simultaneous race | 0.31% | trustworthy |
| midgame `-d 26`, ~60 s lanes | simultaneous race | 0.47% | trustworthy |
| midgame `-d 26`, ~60 s lanes | sequential | 10-18% | unusable |
| clamped `-d 39`, ~390 s lanes | simultaneous race | 3.65% | unusable |
| `fforum-20-39`, 3.2 s runs | serial | 38-40% | unusable |

`bench/race.sh` runs binaries simultaneously, which equalises conditions only
when the lanes perturb each other *symmetrically*. That holds on the midgame
benchmark. It fails on the clamped corner, where four processes each hammering
a 50 MB hash table contend chaotically: the baseline raced against a copy of
itself came out 3.65% apart, one binary spanning 386-430 s.

Short runs fail on either protocol, because this host's core clock swings
between ~1.8 and 3.7 GHz.

`bench/serial.sh` is the answer for bandwidth-bound work: one process at a
time, interleaved, reporting the median *paired* ratio (two runs in the same
repeat share whatever clock was in force, so dividing cancels the drift) plus
the range of those paired estimates as a visible error bar.

Always include the baseline twice under two names. A control that races itself
is the only thing that tells you whether the rest of the table means anything.

### Correctness gate

`-solve ... -n 1 -l 60`, failures would print `Erroneous move`/`Erroneous
score`; all files report zero.

| file | result | nodes |
|---|---|---|
| `fforum-1-19.obf` `-n 1` | clean | 2230985 |
| `fforum-1-19.obf` `-n 4` | clean | 2700802 |
| `fforum-20-39.obf` `-n 1` | clean | 107413861 |
| `fforum-40-59.obf` `-n 1` | clean | 24674863584 |
| `fforum-60-79.obf` `-n 4` | clean | 783006190157 |
| `count games 8` / `count positions 8` | 455221 / 67245, unchanged | |

Also clean under the `-O0 -g -DDEBUG` build with asserts live, which is the
build that catches parity and node-accounting errors in `endgame.c` that the
optimised build swallows.

## Where the time goes

**In the midgame corner only** -- see the headline: in the clamped corner the
endgame solver is 66% of nodes and this table does not describe it.

Sampling profile (`bench/sampler.c`), share of total samples. Note the
sampler's `ITIMER_PROF` actually fires at 250-258 Hz on this kernel, not the
1 kHz requested; `bench/sampler-hr.c` uses a `CLOCK_MONOTONIC` POSIX timer
instead and reaches 5-20 kHz, agreeing with these figures within 0.8 points.

| symbol | baseline | after |
|---|---|---|
| `search_eval_1` | 35.7% | 37.2% |
| `eval_accumulate` -> `eval_sum` | 21.6% | 21.9% |
| `search_eval_2` | 14.6% | 15.0% |
| `NWS_shallow` | 7.3% | 8.2% |
| *unattributed (vDSO `clock_gettime`)* | 4.1% | 0% |
| `movelist_evaluate_fast` | 3.5% | 4.2% |
| `hash_get` | 3.5% | 3.7% |
| `NWS_midgame` | 3.2% | 3.9% |
| `movelist_sort` | 1.4% | 1.5% |
| `search_check_timeout` | 0.6% | — |
| `solve_2` | 1.0% | 0.9% |

Two things worth reading off this:

* **~72-74% of the *midgame corner* is the leaf evaluator**, whose tree is
  dominated by its bottom three plies. This is what made the endgame solver
  and `count_last_flip` look like rounding error -- a conclusion that holds
  only in this corner and is flatly wrong in the clamped one, where the
  solver is 66% of nodes and `solve_2` alone is 31% of samples.
* Shares are of a *smaller* total afterwards, so the eval's share rising means
  everything around it shrank.

`eval_sum` is 47 scattered 2-byte loads into `EVAL_WEIGHT[ply][player]`, a
452 KB region per ply per colour (52.7 MB over all 61 plies and both colours,
unpacked at load time from the 13.3 MB `eval.dat`).

**It is not cache-bound, which was the opposite of my initial assumption.**
Three instruments agree. Trace-driven simulation over 91.2 M real weight
accesses captured from a live search: **44.8 of the 47 loads hit L1**, 1.9 hit
L2, 0.04-0.33 reach DRAM per evaluation, and L3 size is irrelevant (4 MB is
indistinguishable from 16 MB). A replay microbenchmark with the table aliased
over one memfd window, so the instruction and address stream is bit-identical:
real minus L1-resident is 4.0-6.0 ns/eval, and **a 512 KB-resident table is
within 0.8 ns of an L1-resident one** -- so the A53's 512 KB L2 is ample, not
the problem. 2 MB huge pages make no difference. A paired in-situ probe inside
the real search gives a median 3.44 ns/call.

So **1-6 ns of `eval_sum`'s 22.6 ns is memory**, central estimate ~3.5% of
total runtime. The rest is load-port throughput: 141 instructions of which 94
are loads, a 47-cycle floor at Zen's 2 loads/cycle against ~84 cycles
measured. **The lever is removing loads, not shrinking the table** -- and it
matters more on an A53, which issues one load per cycle, making the same work
a 94-cycle floor. The reason the 47 index loads are cheap is sibling reuse:
~2.8 evaluations per `search_eval_1` call hit mostly the same weights.

## The changes

### `50b6d52` Hoist the loop invariants out of the depth-1 leaf evaluator

`search_eval_1` looped over the moves calling `eval_update()`;
`eval_accumulate()`; `eval_restore()`. Every child of a depth-1 node is
evaluated at the same ply and for the same colour, but `eval_update()` stores
`eval->ply`/`eval->player` and `eval_accumulate()` reads them straight back,
so the weight base pointer `EVAL_WEIGHT[ply][player]` — a store-to-load
forward feeding a dependent load — plus its four derived offsets were
recomputed once per move, and `eval_accumulate()` stayed an out-of-line call
nothing could be hoisted across.

Split into `eval_features_after()` (the feature update) and `eval_sum()` (the
47-weight sum), then `eval_leaf_begin()` computes the invariants once per node
and `eval_leaf_score()` does update-and-sum without touching `eval->ply` or
`eval->player` at all.

### `wt-hash` Drop the hash spinlock when single-threaded, fix the probe prefetch

`hash_store`/`hash_update`/`hash_get` took an `atomic_exchange` acquire plus
an `atomic_store` release on every call even at `-n 1`, where no other thread
can touch the table. Now gated on a `lockless` flag set at init from
`options.n_task`; the multithreaded path is unchanged but for one
well-predicted branch.

Separately, a 4-way bucket is 96 bytes at an arbitrary multiple-of-24 offset,
so bucket start offsets cycle through `{0,8,16,24,32,40,48,56}` mod 64 and the
probe spans **3** cache lines for `{40,48,56}` and 2 for the rest — 2.375 on
average. `hash_prefetch` only hinted the first and last way, missing exactly
one line in each 3-line case. Now three hints, the minimum that provably
covers any span.

### `wt-st` Skip the per-node mutex, and stop reading the clock every node

`node_init()` called real `pthread_mutex_init`/`pthread_cond_init` on *every*
`NWS_midgame`/`PVS_midgame` node and `node_free()` destroyed them again, with
`node_update`/`node_first_move`/`node_next_move` locking per move — all of it
at `-n 1`, where `search->allow_node_splitting` is already false. A `Node`
only becomes visible to another thread via `task_set()`, reachable only from
`node_split()`, which already short-circuits on that flag, and the flag is
constant across a search tree.

`search_check_timeout()` was called at the top of every midgame node and read
the clock **twice** per call on the common path. Instrumented at `-d 24`:
12496525 calls -> 325614 clock probes after gating, a 38x reduction, i.e. ~69
`clock_gettime` per 1000 nodes down to ~1.8. Only the clock read is gated; the
`search->stop` checks are untouched. This is the change that erased the 4.1%
of unattributable profile samples.

### `bench/pgo-workload.sh` Train PGO on this workload

The Makefile's `pgo-build` trains on `-bench`, an exact endgame solve of
fforum-20-39, book autoplay and the game counters — none of which resembles a
selective midgame search from 12-30 discs. Training on the benchmark set
instead is worth **-4.9% on top of the source changes** (-7.81% -> -12.72%),
for 24 s of build time. This is a compiler feature, not an ISA one, so it
should transfer to ARM directly; it is the single highest-value item in this
whole document and needs no code review.

### `e61db23` Fix a comment spliced into a mask constant

Unrelated to performance, found while surveying the ARM paths.
`count_last_flip_neon.c` square 46's horizontal mask read
`0x0000fflipped disc count * 2.f0000000000` — a phrase from a doc comment
further down the same file, inside a hex literal, introduced in `c9442dc`.
`COUNT_LAST_FLIP=11` therefore did not compile at all. With the mask repaired
to `0x0000ff0000000000`, all 64 rows of the table agree with the derived masks
(`0xff << 8*(sq/8)` horizontal, `0x0101010101010101 << sq%8` vertical), zero
mismatches.

## Tried and rejected

* **Order-preserving scan instead of the `foreach_empty` linked list** in the
  leaf evaluators: **4.8% slower**, in all five repeats. See
  `bench/README.md`. The instruction-level profile appeared to blame 12.7% of
  `search_eval_1` on the list walk; those samples were skid, not stall cost.
  A caution about trusting per-instruction attribution from a 1 kHz sampler on
  an out-of-order core.
* **Padding `Hash` to 32 bytes** so a bucket is 128 bytes: a bucket starts at
  an arbitrary *entry* index, not a bucket boundary, so offsets become
  `{0,32}` and a 128-byte span from 32 still covers 3 lines — 2.5 lines
  average, *worse* than the 2.375 we have, for +33% memory and bandwidth.
  Implemented behind `HASH_PADDED_ENTRY` for the record, left off.
* **`madvise(MADV_HUGEPAGE)` on the 52.7 MB weight table.** 47 random accesses
  across 452 KB touch ~110 4 KB pages, far past any L1 TLB, so huge pages
  should help — but `madvise(MADV_HUGEPAGE)` returns `EINVAL` in this sandbox
  and `/proc/meminfo` reports no `AnonHugePages`, so it cannot be measured
  here at all. Not committed. On the Rock, try
  `echo always > /sys/kernel/mm/transparent_hugepage/enabled` first — it needs
  no code change. See `docs/arm-tuning.md`.

## Not done, worth considering

* **Bucket-aligned hash indexing** (`hash_code & hash_mask & ~3ull`): makes a
  probe span exactly 2 cache lines always, no extra memory, 2 prefetches
  instead of 3. It changes the entry-to-bucket mapping, so node counts change
  — it belongs with the search-altering experiments and must be measured for
  strength as well as speed.
* **Relaxing the per-node `_Atomic Stop` acquire load** when
  `allow_node_splitting` is false. On ARMv8.0-A that is an `LDAR` per node:
  cheaper than the mutexes just removed, but not free. Needs a non-atomic
  mirror field.
* **Hoisting the duplicated `search_time(master)`** inside
  `search_check_timeout`. Almost certainly equivalent, but the second read
  happens after a possible `search_adjust_time()`, so reusing the first
  timestamp changes which value is compared against a freshly-raised
  `time.extra`. With 97% of probes already gone the remaining gain is noise.
* **The leaf eval itself**, which is still ~74% of the workload and where any
  further large win has to come from. `eval_sum`'s 47 loads are irreducible
  without changing the evaluation function; the lever is the *footprint*. The
  weights are unpacked 4x at load time (13.3 MB on disk -> 52.7 MB resident)
  to avoid computing a symmetry-folded index. Re-folding would quarter the
  footprint but add a dependent load per feature, which is the wrong trade on
  an in-order A53 — unless the cache-miss saving outweighs it, which only a
  Rock can say.
