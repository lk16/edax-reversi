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

## Upstream regression: `00f132f` (production) to `786421f` (`master`)

Production (`00f132f`, 2024-09-01) is 6% fewer nodes and faster per node than
current upstream `master` (`786421f`). Bisected on x86 (node counts are
ARM-identical) with gcc, using `bench-midgame.obf`. Older commits in the range
use the pre-4.6 Makefile (`COMP=gcc ARCH=x64`); `4bd04dc` onward uses the
current one (`CC=gcc ARCH=x86-64-v3`).

**Node count.** `-d 14`: 8326687 (production) vs 8431422 (master); `-d 18`:
25338342 vs 25533181; `-d 26`: 1038204395 vs 1100240321 (+6.0%, matches the
quoted "6% more nodes" exactly). Built and ran *every one* of the 101 commits
`00f132f..786421f` at `-d 14` — not just a bisect, a full enumeration, which
is strictly stronger evidence. Result: `4bd04dc` ("version 4.6") already
reports the full 8431422, and all 100 commits after it report exactly the
same value. `4bd04dc` has a single parent (`00f132f`) and no finer history
exists on any ref in this repository, so `git bisect` is already at its floor
resolution: **the entire node-count change is contained in one commit**, a
wholesale author rewrite of the search core (`endgame.c`, `hash.c/h`,
`midgame.c`, `move.c/h`, `root.c`, `search.c/h`, `settings.h`, `ybwc.c` —
2003 insertions / 2376 deletions in just those 11 files, plus a full
`unsigned char`/`vboard_flip`/`V2DI`-style API retype to `uint8_t`/
`board_get_move`/`Move` everywhere else). This is clearly deliberate upstream
work, not an accidental one-line slip — not reverting it, flagging it.

Enabled the normally-compiled-out `SEARCH_STATS` instrumentation
(`src/stats.h`: change `#define SEARCH_STATS(x)` to `#define SEARCH_STATS(x) x`)
in both `00f132f` and `4bd04dc` to see *where* the extra nodes are, since
`statistics_print()` already breaks nodes down by calling function:

| function | `-d 14` old → new | Δ | `-d 26` old → new | Δ |
|---|---:|---:|---:|---:|
| `PVS_root` | 214 → 214 | 0% | 534 → 524 | -1.9% |
| `PVS_midgame` | 29894 → 29942 | +0.16% | 116009 → 118703 | +2.32% |
| `NWS_midgame` | 266875 → 267053 | +0.07% | 28489703 → 14012783 | -50.8% |
| `PVS_shallow` | 0 → 0 | - | 51805 → 81481 | +57.3% |
| `NWS_shallow` | 0 → 0 | - | 3910391 → 16190058 | +313.9% |
| `search_eval_2` | 330240 → 334972 | +1.43% | 44710852 → 47763954 | +6.83% |
| `search_eval_1` | 1417241 → 1437042 | +1.40% | 194359849 → 206062062 | +6.02% |
| `search_eval_0` | 164354 → 164418 | +0.04% | 13053467 → 13862319 | +6.20% |
| `NWS_endgame` (+split) | 0 | - | 498672 → 44631 + 1109711 (`NWS_local_endgame`) + 2918026 (`NWS_shallow_endgame`) = 4072368 | +716.8% |

At `-d 14` (pure midgame, the endgame solver is never entered) the increase is
small and concentrated almost entirely in the depth-1/depth-2 leaf evaluator
(`search_eval_1`/`search_eval_2` in `midgame.c`, +1.4%) while the internal
midgame search (`PVS`/`NWS_midgame`) is nearly flat (+0.07-0.16%). At `-d 26`
the picture is dominated by a large reshuffling between `NWS_midgame` and
`NWS_shallow`/the split endgame-entry functions rather than a uniform
increase — `NWS_shallow`'s dispatch threshold (`depth <= 3`) is textually
unchanged between the two versions, so this is a structural effect of the
rewrite, not a simple threshold tweak, and was not fully re-derived within
budget. **Leading suspect, not proven:** `search_eval_1`'s own alpha/beta
handling changed from an explicit `alphathres` fail-low comparison against
`alpha` (pre-negation convention, used with the old independent-per-move
`Eval Ev` local copy) to a `bestscore >= beta` fail-high break (standard
negamax, used with the new in-place `eval_update`/`eval_accumulate`/
`eval_restore` on the shared `search->eval`). Whether these two cutoff
conventions are pruning-equivalent was not conclusively settled — the
proportional evidence above (leaf layer growing 10x faster than its caller at
`-d 14`) makes it the leading suspect, not a confirmed cause.

**Per-node speed on x86.** `race.sh -d 26 -r 3 -c "0 1 2 3"`, duplicate
baseline lane, pinned:

| binary | best (3 reps) | nodes | vs ref |
|---|---:|---:|---:|
| `lEdax-prod-A` (00f132f) | 55.511 s | 1038204395 | +0.00% |
| `lEdax-prod-B` (00f132f, dup) | 55.763 s | 1038204395 | +0.45% |
| `lEdax-v46` (4bd04dc) | 60.656 s | 1104506370 | +9.27% |
| `lEdax-master` (786421f) | 60.240 s | 1100240321 | +8.52% |

nodes/s: ~18.6-18.7 M (production) vs ~18.2-18.3 M (`4bd04dc`/`786421f`) — a
real ≈2.6-2.9% *per-node* slowdown that **does show up on x86**, not only on
the ARM background numbers, and it tracks `4bd04dc` exactly the same way the
node count does (`v46` and `master` are statistically indistinguishable from
each other here). So this portion of the "also slower per node" effect in the
background table is portable, not ARM-specific; whether there is an
*additional* ARM-specific component on top of it is open (the ARM numbers —
A72 +13.6% time for +6% nodes implies ≈+7% per-node; A53 +9.2% for +6% implies
≈+3% — bracket the x86 figure without pinning it down; A72 shows the larger
gap despite being the out-of-order core, which is not what a naive
register-pressure story would predict, so no ARM-specific explanation is
offered here beyond "measure it").

**Ruled out:** the disabled `#if 0 && USE_SIMD && defined(__AVX2__)` gather
path in `eval_accumulate` (`src/eval.c`) is not the explanation. It needed a
one-line `static const __m256i o[]` → `const __m256i o[]` fix to even compile
(the `_mm256_set_epi32` initialiser is "not a constant expression" under both
clang and gcc — same defect class already on file in `docs/TODO.md` under
`COUNT_LAST_FLIP=11`, just not previously reproduced under gcc). Re-enabled
and raced against the scalar path on this sandbox's host (AMD EPYC, cpu
family 23 = Zen/Zen2, not the Zen3 the author benchmarked on): the gather path
was **10.6% slower**, not faster, on this CPU too — generalising the
`eval_accumulate` comment ("the vectorised version is ~10% slower than the
standard version below on zen3, so I ... disabled it") beyond Zen3. Correctly
disabled; not a regression; reverted the local test.

**Likely locus for the per-node effect, not proven:** `perf stat -e
cycles,instructions,branches,branch-misses,L1-dcache-load-misses,L1-dcache-loads`
on production vs `master` at `-d 26`:

| | production | master | Δ |
|---|---:|---:|---:|
| cycles/node | 186.8 | 193.5 | +3.6% |
| instructions/node | 373.0 | 300.4 | -19.5% |
| IPC | 1.996 | 1.553 | -22.2% |
| L1-dcache-load-misses/node | 7.56 | 6.99 | -7.6% |
| branch-misses/node | 1.56 | 1.47 | -5.4% |

Master does *fewer* instructions, *fewer* L1 misses and *fewer* branch
mispredicts per node, yet ends up with *worse* IPC and more cycles/node — not
a cache or branch-prediction regression, something latency/dependency-chain
shaped. Did not construct a minimal repro to confirm within budget; the
candidate (same `search_eval_1` in-place-mutation-and-restore conversion noted
above, which turns what used to be independent per-move work into a serial
read-modify-restore chain on the shared `search->eval`) is recorded in
`docs/TODO.md` as the next thing to try, not as settled.

### The minimal repro: not the x86 cause, ARM still open

Built the repro the previous session deferred: `search_eval_1`'s move loop
patched to write each move's features into one stack-local `Feature`,
reused for every move of the node, instead of into `leaf.out` =
`eval->feature[n_empties-1]`, the slot that persists across the whole search
tree. This is exactly what the pre-4.6 code did — `00f132f`'s `src/midgame.c`
declares `Eval Ev;` outside the move loop too, so "independent per candidate
move" never meant a fresh address *per move*, only a fresh address *per
node*, reused across that node's moves. Gated behind
`DFLAGS=-DSEARCH_EVAL_1_INDEPENDENT_SCRATCH=1` (default 0, i.e. unchanged
behaviour byte-identical to the current build modulo the `__TIME__` banner —
24 bytes differ, all in the version string) so the experiment stays
reproducible without hand-editing `midgame.c` again.

**Node counts identical** on `fforum-1-19.obf` (2230985) and
`fforum-20-39.obf` (107413861) — a pure speedup/slowdown question, as
expected (only *where* a scratch buffer lives changed, not what is computed).

**x86, `bench/race.sh`, duplicate baseline lanes both sides** (this host has
4 cores, so 4 lanes: baseline, baseline-dup, experiment, experiment-dup):

| workload | noise floor (dup vs dup) | experiment vs baseline |
|---|---:|---:|
| midgame `bench-midgame.obf -d 22` (4 separate races, `-r 10` to `-r 15`) | 0.2-2.0% | **+1.5% to +4.3%, slower, every time** |
| endgame `fforum-40-59.obf -d 60` (`-r 8`) | ~0.3% | -0.7% to -0.2% (no effect, inside noise) |

So on x86 the independent-scratch version is **consistently slower**, not
faster, on the workload that actually exercises `search_eval_1` (the
endgame workload barely calls it, hence no measurable effect there either
way). This rules out "mutating `search->eval` in place" as *the* x86
per-node regression cause: reverting it does not recover speed on this host.
Plausible reason, not confirmed: the shared slot lives inside the
`eval->feature` array the compiler already has to reason about via `leaf.in`
(a different offset into the same array), while an isolated stack scratch
gives clang's x86 backend a genuinely separate object to schedule around —
if anything that should *help*, so the measured loss is counterintuitive and
not explained here.

**ARM, `llvm-mca`, freestanding NEON lift** (same technique as
`docs/arm-tuning.md` "Verifying in the sandbox" section 2 / `bench/
check-neon.py`: `eval_features_after`'s NEON branch plus `eval_sum`, lifted
into a standalone TU, 8 moves manually unrolled with no loop/branch so
`llvm-mca`'s own iteration replay models real cross-move overlap instead of
a backward branch it would have to ignore):

| cpu | shared (cy/unrolled-block, `-iterations=200`) | independent scratch | Δ |
|---|---:|---:|---:|
| cortex-a53 | 876.0 | 872.0 | **-0.46%** (independent faster) |
| cortex-a72 | 112.19 | 110.19 | **-1.78%** (independent faster) |

`llvm-mca` predicts the *opposite* sign from the x86 measurement — a small
win from the independent scratch, bigger on the out-of-order A72 than the
in-order A53. That direction matches the background numbers' asymmetry (A72
+13.6% time for +6% nodes implying ≈+7% per-node; A53 +9.2% for +6% implying
≈+3%), but the *magnitude* here (well under 2%) is far short of either
figure — this isolates only the one mechanism named in "likely locus", not
the whole `4bd04dc` effect (pruning-convention change, hash restructuring,
etc. are separate and untouched by this experiment).

**Verdict: not adopted.** The only hard measurement (x86 race) says this
change loses, and the ARM number that disagrees is a static model, not a
measurement. Left gated off by default. The Rock race that would settle it
(one baseline lane and one experiment lane per cluster, both binaries built
the same way — see `docs/TODO.md`'s session punch list for the exact
command) is the next thing to run, not this change itself.

## ARM code-path correctness (aarch64 cross + qemu, now possible)

The sandbox image now has a real `aarch64-linux-gnu-gcc` cross toolchain (real
sysroot, no glibc-header shim needed — see `docs/arm-tuning.md` for the shim
this superseded) and `qemu-aarch64`. This closes the gap that document left
open: every previously "compiles but unverified" ARM path is now
differentially tested — built for `armv8-a+crc`, run under
`qemu-aarch64 -L /usr/aarch64-linux-gnu`, and compared against the x86
reference on `fforum-1-19.obf` and `fforum-20-39.obf` (`-n 1 -l 60`, exact
solves, so node counts and the "erroneous move/score" self-check are both
meaningful).

| variant | values tested | result |
|---|---|---|
| `MOVE_GENERATOR` | 1 (KINDERGARTEN), 2 (ROXANE), 14 (NEON_BITSCAN, default), 15 (NEON_LZCNT), 16 (NEON_PPFILL), 17 (NEON_RBIT) | all 6: nodes identical to x86 (2230985 / 107413861), 0 erroneous moves/scores |
| `COUNT_LAST_FLIP` | 1 (KINDERGARTEN, default), 2 (CARRY_64), 3 (PLAIN), 11 (NEON), 12 (NEON_VADDVQ) | all 5: identical, 0 erroneous. Includes 11, previously broken on upstream (see the `count_last_flip_neon.c` fix below) and already fixed on this branch (`e61db23`) |
| NEON stability blocks, `board.c` | `get_stable_edge` (line ~1128) and `get_full_lines` (line ~1209), both `#elif 0 && USE_SIMD && defined(__ARM_NEON)` | both: identical, 0 erroneous |

All 11 `MOVE_GENERATOR`/`COUNT_LAST_FLIP` variants and both NEON stability
blocks are now **verified correct on real aarch64**, not just "compiles". Note
`get_stable_edge`'s NEON block carries the author's own in-code comment
("slower than standard version") — it was already not expected to be a speed
win, only unverified for correctness, which is now settled; `get_full_lines`'s
block carries no such caveat and remains an open speed question for the Rock
(qemu timings are meaningless, per `docs/arm-tuning.md`).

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
* **The leaf eval itself, in the midgame corner only.** Stale as written: it
  used to say this was ~74% of "the workload", but that is true only of the
  unclamped midgame corner (see the headline above) — in the clamped corner
  the endgame solver is 66% of nodes and the evaluator is largely bypassed, so
  this item is not where the clamped corner's further gains have to come from
  (see "The clamped corner's own profile" below for where those are). Within
  the midgame corner, `eval_sum`'s 47 loads are still irreducible without
  changing the evaluation function; the lever is the *footprint*. The weights
  are unpacked 4x at load time (13.3 MB on disk -> 52.7 MB resident) to avoid
  computing a symmetry-folded index. Re-folding would quarter the footprint
  but add a dependent load per feature, which is the wrong trade on an
  in-order A53 — unless the cache-miss saving outweighs it, which only a Rock
  can say.

## The clamped corner's own profile

Everything above was measured on the midgame corner. This is the first
profile of the *clamped* corner itself (`bench-high.obf`, one 30-disc
position, `-d 39`, current `box-config` build, `perf record`/`perf stat`,
x86). Sample share (`perf report`, 45 s capture, 180 K samples):

| symbol | share |
|---|---:|
| `search_eval_1` | 27.2% |
| `solve_2` | 24.3% |
| `solve_3` | 5.9% |
| `solve_5` | 4.4% |
| `solve_4` | 4.4% |
| `search_update_shallow` | 3.7% |
| `hash_get` | 3.0% |
| `NWS_local_endgame` | 3.0% |
| `search_get_movelist` | 3.0% |
| `get_moves_and_potential` | 3.0% |
| `NWS_shallow_endgame` | 2.8% |
| `search_eval_2` | 2.8% |
| `movelist_evaluate_fast` | 2.5% |
| `get_moves_avx2` | 2.5% |
| `get_stable_discs` | 1.7% |
| `NWS_shallow` | 1.6% |

Two things worth reading off this:

* **Confirms `solve_2` as the single hottest leaf** (24.3%, close to the
  31% figure this document's "Sandbox tooling" section quoted from an earlier
  estimate), matching `docs/TODO.md`'s prioritisation.
* **IPC is 1.47 here, against ~2.0 in the midgame corner** (measured on the
  same host). The endgame solver's divide-and-conquer (`solve_2`..`solve_6`)
  is branchier and more dependency-chained than the midgame leaf evaluator's
  wide independent-load pattern — expected, now measured.
* **Not more cache-bound.** `perf stat`: L1-dcache-load-miss rate 4.66%
  (2640076932 / 56643787213), essentially identical to the midgame corner's
  independently-measured ~4.7%. So the "not cache-bound" finding above
  extends to the endgame solver too — `NEIGHBOUR`/`QUADRANT_ID`/`SQUARE_VALUE`
  and the small endgame tables are evidently L1-resident in practice. This
  rules out hash-bucket-alignment-style cache work as a lever specific to
  *this* corner (it may still help via better tree-wide TT hit rates, which
  is a different mechanism).
* **Examined and rejected:** moving `search_get_movelist()` in
  `NWS_endgame`/`NWS_local_endgame` to after the transposition-cutoff check,
  to skip move generation on a TT hit. Invalid — the TT-cutoff attempt is
  itself gated on `movelist.n_moves > 1`, so the movelist has to be computed
  first to know whether to even attempt the cutoff. No safe reordering here.
* No source change was made from this profile within the time available: the
  low IPC looks like it is in the `flip()`/`count_last_flip()` dependency
  chain inside `solve_2`-`solve_6` themselves, which needs instruction-level
  (`llvm-mca`) or exact (`callgrind`) attribution to pin down safely — see
  `docs/TODO.md`'s "tried and not yet working" note on extracting `solve_2`
  cleanly for `llvm-mca`.

## Pinning down the clamped corner's low IPC (task 3)

The `llvm-mca` lift this needed (`solve_1`/`solve_2`, the NEON branch of
`count_last_flip`, etc.) the previous session couldn't do, now done — plus
exact `callgrind` attribution on the endgame workload itself.

### `callgrind`, exact instruction counts

`bench-high.obf -d 39` is one of the clamped cells itself (34 empties,
~5:28 CPU natively), so a direct `callgrind` run is off the table: a quick
calibration (`fforum-1-19.obf`, 0.07 s native) cost 6.7 s under `callgrind`
— **~95x**. At that rate `bench-high` would run for hours. Used
`fforum-40-59.obf -d 60` instead (the measurement rules' own validated
endgame stand-in, same reason it stands in for the Rock races): 11.5 s
native, ~18 minutes under `callgrind`, same code paths, same >90%-of-CPU
shape.

Function-level (`callgrind_annotate`, 58.5 G instructions total):

| function | share |
|---|---:|
| `search_eval_1` | 21.97% |
| `movelist_evaluate_fast` | 12.89% |
| `solve_2` | 11.99% |
| `solve_3` | 9.36% |
| `NWS_local_endgame` | 8.16% |
| `solve_4` | 7.19% |
| `solve_5` | 5.61% |
| `search_eval_2` | 5.02% |
| `solve_6` | 3.93% |

`solve_2`+`solve_3`+`solve_4`+`solve_5`+`solve_6` = **38.1%** of all
instructions on this stand-in (this workload still has some unclamped
positions at the start of each game, hence `search_eval_1` is not zero the
way it would be in a fully clamped cell — see the headline).

A second build with `-g` added (otherwise identical flags, so codegen is
unaffected — confirmed same 346205480-node result) gives *line-level*
attribution. `solve_2`'s own body, annotated:

```
  297,070,320 ( 0.51%)  {                                                    <- prologue
  526,902,136 ( 0.90%)  if ((NEIGHBOUR[x1] & opponent) && (flipped = flip(x1, player, opponent))) {
   34,097,046 ( 0.06%)      bestscore = solve_1(opponent ^ flipped, alpha, x2);
  156,814,011 ( 0.27%)      if ((bestscore > alpha) && (NEIGHBOUR[x2] & opponent) && (flipped = flip(x2, player, opponent))) {
  396,093,760 ( 0.68%)  return bestscore;                                    <- epilogue
```

plus, attributed to `solve_2` but physically inlined from the included
variant files: `flip_avx_acepck.c` **4.30%** and `count_last_flip_bmi2.c`
**3.37%** (vs. `endgame.c`'s own control-flow logic at **4.09%**) — on x86,
the inlined `flip()`/`count_last_flip()` bodies cost about as much as
`solve_2`'s own branching, not more. The single hottest *line* in the whole
function is the first neighbour-and-flip test, unsurprising since it is
evaluated unconditionally on every call and short-circuits the rest.

### `llvm-mca`: the real difference is dispatch, not arithmetic

Lifted `solve_1`/`solve_2` verbatim from `endgame.c`, plus whichever
`flip()`/`count_last_flip()` the target actually uses, into a standalone TU
(same freestanding technique as `docs/arm-tuning.md` section 2). Two things
had to be gotten right that the previous session's attempt didn't reach:

* **Compiled through a real `-flto` link, not `-c`.** A bare `-O3 -c`
  compile leaves `solve_2` calling out to real `flip`/`solve_1`/
  `count_last_flip` symbols (multiple call sites in one small test function
  discourage clang's local inliner), which is *not* what the real binary
  does. Checked against `lEdax-x86-64-v3` itself (`nm`/`objdump`): the real
  build has **no `solve_1`, `flip`, or `count_last_flip` symbol anywhere** —
  both are fully inlined into every caller, and `solve_2` alone survives as
  a standalone symbol (many callers across `endgame.c`) with zero `call`
  instructions inside it. Reproducing that needed `solve_2` marked
  `noinline` (so a synthetic one-caller harness doesn't inline it away,
  which the real multi-caller binary never does) and a real `-flto` link
  against real `NEIGHBOUR`/`MASK_X` table data (an all-zero dummy table
  makes every neighbour check provably false, collapsing all of `solve_2`'s
  branches at compile time — caught this by checking the output disassembly
  was suspiciously tiny).
* **`llvm-objdump` output needs real reassembly, not text surgery.**
  `docs/TODO.md` flagged this and didn't resolve it: branch targets are raw
  addresses (`je 0x4019d7 <solve_2+0x1e7>`), not labels. Wrote the promised
  fix — a script that turns every instruction's own address into a local
  `.L` label and rewrites every internal branch/call operand referencing
  one of those addresses into the matching label, so the extract reassembles
  and `llvm-mca` can consume it directly. One more wrinkle past what
  `docs/TODO.md` anticipated: AArch64 disassembly uses `#` as the
  *immediate* prefix (`stp x29, x30, [sp, #-0x60]!`), not a comment marker
  the way x86 AT&T syntax does — stripping `#...` as a trailing comment
  (correct on x86) silently corrupts every ARM immediate. Comments on ARM
  are `//`; the strip has to be architecture-aware.

With that, `solve_2` lifted for all three models (x86's real defaults —
`AVX_ACEPCK` flip, `BMI2` count_last_flip — vs ARM's real defaults —
`NEON_BITSCAN` flip, `COUNT_LAST_FLIP_KINDERGARTEN`) shows a structural
difference `llvm-mca`'s crude call-latency model (100 cy flat, per
`docs/TODO.md`) doesn't fully capture but is real nonetheless:

* **x86's defaults are both branchless, direct computation.** `flip()`
  (`AVX_ACEPCK`) is pure AVX2 vector arithmetic; `count_last_flip()`
  (`BMI2`) is a `pext`-based bit trick. Neither dispatches through a
  function-pointer table, so once inlined, `solve_2` on x86 has **zero**
  indirect calls.
* **ARM's defaults are both per-square function-pointer dispatch.**
  `MOVE_GENERATOR_NEON_BITSCAN`'s `flip()` is `FLIP[x](P, O)` (confirmed
  already in task 4's writeup); it turns out
  `COUNT_LAST_FLIP_KINDERGARTEN`'s `count_last_flip()` has the *same*
  shape — `last_flip[x](P)` through a 66-entry function-pointer table
  (`count_last_flip_kindergarten.c`, like `CARRY_64`; only `PLAIN` computes
  directly). So on ARM, every `flip()` and every `count_last_flip()` call
  inside `solve_2`/`solve_1` is a real `blr` through a table, confirmed in
  the lifted disassembly and flagged by `llvm-mca` itself ("found a call ...
  call instructions are not correctly modeled").
* **Isolating just the `count_last_flip` half of this (holding `flip()` at
  the ARM default) is large and swaps direction between clusters once the
  indirect call is removed:** lifted `solve_1` (the only function that
  calls `count_last_flip`, not `flip`) with `KINDERGARTEN` vs `PLAIN`:

  | | `COUNT_LAST_FLIP_KINDERGARTEN` (default) | `COUNT_LAST_FLIP_PLAIN` |
  |---|---:|---:|
  | cortex-a53, cy/call (`-iterations 200`) | 372.0 (indirect call) | **100.0** |
  | cortex-a72, cy/call | 47.8 (indirect call) | **59.1** |

  `PLAIN` removes the `blr` entirely (no "found a call" warning) on both
  clusters. On the in-order A53 this is unambiguous — `llvm-mca` already
  flagged the call as unmodeled, but even crediting it nothing, 100 cy for
  ~104 real instructions is a plausible in-order floor, well under
  `KINDERGARTEN`'s model. The A72 number is noisier (an out-of-order core
  can speculate past a well-predicted indirect call, which is exactly what
  the crude 100 cy charge can't represent either way — so `59.1` could
  plausibly be an *overestimate* of `PLAIN`'s true cost relative to
  `KINDERGARTEN`'s, not an underestimate of the dispatch cost. Take the
  direction, not the magnitude, on the A72.
* **On x86, this is invisible** — raced the real binary (not the synthetic
  lift), `DFLAGS=-DCOUNT_LAST_FLIP=1` (`KINDERGARTEN`, forcing the
  ARM-default dispatch shape onto x86) vs `=3` (`PLAIN`), `fforum-40-59.obf
  -d 60`, duplicate baseline lanes: `-0.62%` to `+0.05%`, inside the ~1.4%
  noise floor. Expected, not a contradiction: an out-of-order core with a
  good indirect-branch predictor hides a well-predicted table dispatch that
  an in-order A53 cannot. This is exactly why it needs a Rock race, not an
  x86 one, to settle — x86 structurally cannot see this effect either way.
* **Side finding, unrelated to ARM:** both `KINDERGARTEN` and `PLAIN` beat
  the real x86 default (`BMI2`) by **~22%** on this host in that same race
  (`lEdax-clf-default-bmi2`: 3.09 s vs 2.41-2.42 s for 107413861 nodes of
  `fforum-20-39.obf`). This AMD EPYC is "cpu family 23 = Zen/Zen2" (already
  on file in this document, re the `eval_accumulate` AVX2-gather Zen3
  comment) — `pext`/`pdep` are implemented in slow microcode on Zen1/Zen2
  specifically (fixed from Zen3 on). Not a clamped-corner finding and not
  actioned here; flagging it because it is the kind of host-specific trap
  this whole document warns about elsewhere.

**Conclusion: the dependency chain is real but the bigger lever is
dispatch.** `solve_2`'s own branches and the inlined `flip()`/
`count_last_flip()` arithmetic cost roughly the same on x86 (confirmed by
`callgrind`'s line-level split above); on ARM, both of the *default*
variants for those two functions additionally pay an indirect-call tax that
x86's defaults don't, and that tax is specifically the kind of cost an
in-order core can't hide. `COUNT_LAST_FLIP_PLAIN` (3) is a pure
node-count-preserving speedup candidate (already verified bit-identical to
every other `COUNT_LAST_FLIP` variant in this document's ARM correctness
table) that `docs/arm-tuning.md`'s priority 5 dismissed on the strength of
the *midgame* corner's profile, where `count_last_flip` is under 1% of
runtime — that dismissal does not hold in the clamped corner, where
`solve_1`/`solve_2` are the majority of all nodes. Raced on the Rock: a
real ~1% endgame win, far smaller than predicted, now the ARM default — see
"Rock race: `COUNT_LAST_FLIP=PLAIN`" at the end.

## Search-altering hash experiments (task 5)

Both items from `docs/TODO.md`'s "Deferred optimisations" list, implemented
behind build flags (`HASH_BUCKET_ALIGNED`, `HASH_CODE_ZOBRIST`, default 0 =
unchanged). Both change which positions collide in the hash table, so —
unlike everything else in this document — node counts are *expected* to
change. Measured on x86 only, as instructed: total race time to finish the
same fixed-depth search, not speed per node, plus node counts, plus the
cheapest credible strength check available in this sandbox.

### Bucket-aligned indexing (`hash_code & hash_mask & ~3ull`)

`hash.c`'s eight call sites that compute a bucket's starting entry
(`hash_get`, the three `hash_update`/`hash_store` variants, `hash_prefetch`,
`hash_copy`'s probe, ...) now go through one `HASH_BUCKET_INDEX()` macro, so
switching the policy can't accidentally desync get/store/prefetch onto
different bucket boundaries.

| workload | node count: default → aligned | race time (duplicate-baseline noise floor) |
|---|---|---|
| midgame `bench-midgame.obf -d 22` | 126050117 → 126245484 (+0.16%) | +0.30% (noise ~1.2%) — **no detectable change** |
| endgame `fforum-40-59.obf -d 60` | 346205480 → 355975536 (**+2.82%**) | **+1.9 to +2.9% slower**, tracking the node increase |
| `fforum-1-19.obf` (small, exact) | 2230985 → 2480618 (+11.2%) | — (too short to race meaningfully) |

**Net loss on this host, on the workload that matters most.** The
remapping increases collisions enough to add nodes outright on the endgame
workload, and the extra time tracks that increase almost 1:1 — the
cache-line reduction (confirmed independently: this document's own
"clamped corner's own profile" section measured the L1-dcache-miss rate at
4.66%, essentially identical to the midgame corner's, i.e. not the
bottleneck here either) buys nothing because there is no cache-miss problem
to fix. `fforum-1-19.obf`'s +11.2% is the largest single swing measured in
this whole document for *any* change, deliberate warning that a tiny table
(the `-h 21` default against a run that barely touches the table) can make
a hash-policy change look arbitrarily large or small depending on how much
the table actually fills — treat that number as "this metric is unstable at
this table-fill level", not as a representative result.

Correctness and a strength proxy, both at `-n 1 -l 60` (exact solve, so
only node count can differ, never the answer) and at a **fixed selective
depth** (`-d 14 -selectivity 0` on `fforum-1-19.obf`, `-d 20 -selectivity 0`
on `fforum-20-39.obf` — i.e. actually selective, where a different hash
*could* change which move gets picked, unlike the exact solves): zero
erroneous moves/scores either way, and **identical** erroneous-move/score
counts between default and aligned (1 move / 2 score on the first file, 1 /
6 on the second, same mean absolute errors) — the 39 positions tested chose
the same move at the same selective depth regardless of hash policy.

**What this does and does not show.** It shows the top-level move choice is
unchanged for these 39 specific positions at these specific depths — a real
signal, but a narrow one: it is 39 positions, one depth each, and it only
checks the *root* move, not every node along the way. It says nothing about
positions not in these files, other depths, or whether the two hash
policies might disagree deeper inside a tree where neither error shows up
at the root. The honestly cheap version of a strength check, not a
rigorous one — this sandbox has no network, so no opening books beyond what
ships in `bin/`, no `cutechess`, and self-play between two binaries would
answer the same question this does (does a different hash change what gets
played) with more games but no more statistical power than the OBF files
already provide, since neither approach plays against external competition
or an engine of known strength. **Not adopted**: loses outright on the
workload it needs to help, with no offsetting evidence of a strength gain
to justify it.

### Zobrist-style hash code

`board_get_hash_code()` gets an alternative body (`HASH_CODE_ZOBRIST=1`):
XOR a fixed table of 128 random `uint64_t` constants (`src/zobrist.h`, one
pair per square, generated once with a fixed seed so node counts stay
reproducible) over every occupied square, instead of two `crc32c_u64`
calls.

**This is explicitly not the change `docs/TODO.md` describes.** The TODO
item is about making the hash *nearly free* by maintaining it incrementally
— XORing in/out only the squares a move actually flips, threaded through
every move-make/unmake path (`search_update_midgame`, `search_update_shallow`,
each of `solve_1`..`solve_6`'s own flip application, ...). That is a much
larger, correctness-sensitive change across most of the search core, well
outside this session's scope. What is implemented and measured here
recomputes the full hash from scratch every call — slower per call than
`crc32c_u64` on every realistic CPU, x86 or ARM, by design (64 table
lookups and XORs vs. two hardware CRC instructions). It exists only to
answer the question this task actually asked: **does changing the hash
*function* (while keeping the same table-indexing scheme) change which
positions collide, and by how much** — not to claim a performance win.

| workload | node count: default → zobrist | race time |
|---|---|---|
| midgame `bench-midgame.obf -d 22` | 126050117 → 126044546 (**-0.004%**) | +5.3 to +5.7% slower |
| endgame `fforum-40-59.obf -d 60` | 346205480 → 346194006 (**-0.003%**) | +9.9 to +10.1% slower |
| `fforum-1-19.obf` | 2230985 → 2230224 (-0.03%) | — |

**The collision pattern barely moved.** Node-count deltas two orders of
magnitude smaller than bucket alignment's, in both directions depending on
workload (slightly fewer nodes here, vs. always more for bucket alignment).
`crc32c_u64` was already distributing positions across the table about as
well as a from-scratch Zobrist XOR does — unsurprising, CRC32C is designed
to avalanche well, and 64 squares' worth of independent random XORs isn't
obviously better-distributed than that for this table size. The race times
are exactly what the "not the real change" caveat above predicts: slower,
by roughly the ratio of "64 table lookups" to "2 CRC instructions", and
tell us nothing about what an incrementally-maintained version would cost
(plausibly cheaper than CRC, per the TODO item's own framing — "nearly
free" — but that is a claim this session did not build or measure).

Same correctness/strength check as bucket alignment, same two depths: zero
erroneous moves/scores at `-n 1 -l 60`, and **identical** erroneous-move/
score counts to the default hash at the fixed selective depths. Same
caveats about what this does and doesn't show apply.

**Not adopted, and not because it measured badly** — the thing measured
(a from-scratch recompute) was never going to be fast, and the thing that
would be fast (an incremental version) was not built this session. What
*is* now settled: the collision-pattern question the TODO item flagged as
needing a strength check is answered for the hash-function axis
specifically (negligible effect, both directions, well under bucket
alignment's) — so if an incremental Zobrist is attempted later, the node-
count change it introduces is expected to look like *this* measurement, not
bucket alignment's.

## Rock session 2026-11-30: codegen and PGO on the RK3399

rock-30, cordoned, flippy workers removed. `bench/race.sh -r 3`, all six cores
pinned (lanes 0-3 = A53, 4-5 = A72), every lane on the same node count. Two
workloads, both a few minutes per run instead of the 85 min an A53 needs for
`bench-high -d 39`:

* **midgame**: `bench-midgame.obf -d 22` (126 M nodes, ~63 s on an A53).
* **endgame**: `fforum-40-59.obf -d 60` (exact solves at ~22 empties, 346 M
  nodes, ~86 s on an A53), standing in for the clamped corner. Validated on
  x86 first: PGO vs plain is -1.4% on it and -1.1 / -1.8% on `bench-high -d 39`
  (same race, duplicate lanes), i.e. it reproduces the clamped corner's
  response. It is not in the PGO training set.

Baseline `g-crc` = `box-config`, gcc 10.2 (the Rock's), `ARCH=armv8-a+crc`.

| A53, vs `g-crc` | midgame | endgame |
|---|---:|---|
| `ARCH=armv8-a` (no CRC) | +2.2% | +1.6% |
| `TUNE=cortex-a53` | +0.4% | +0.9% |
| `TUNE=cortex-a72.cortex-a53` | +0.8% | +0.7% |
| gcc 15 (cross, static), no PGO | -1.7% | -3.0% |
| gcc 10 + PGO, trained natively | -3.5 / -3.2% | -6.3 / -6.7% |
| gcc 15 + PGO, trained under qemu | -3.1 / -3.3% | -7.0 / -6.8% |
| clang 16 + PGO (`pgo-workload.sh`) | +2.9% | -3.7% |

A72: `TUNE=cortex-a72` +2.0% / +0.6%. gcc PGO is -2.0% and -2.4% on the
endgame (lanes swapped between the two runs); the midgame is unresolved, because
the same binary on CPU 4 and CPU 5 differs by up to 1.7% there, and PGO falls
inside that (+0.9%, -0.4%). The A72s are also ~3% faster when the A53s are
idle, so only compare A72 lanes from the same race.

Conclusions:

* **Ship gcc + PGO, `armv8-a+crc`, generic tuning.** About -7% on the A53
  endgame, which is most of production CPU. No `-mtune` helps on either
  cluster, so per-cluster binaries buy nothing.
* **qemu-trained gcc 15 PGO equals native gcc 10 PGO.** So the profile can be
  made in the sandbox (`edax-sandbox:3`) and shipped as a static binary, with no
  Rock time spent on training. gcc 15 alone is worth ~2-3% over gcc 10, but
  that gain disappears once PGO is applied.
* **clang stays out.** Even with PGO it loses the midgame to plain gcc.
* **CRC32** is worth ~2%, less than `docs/arm-tuning.md` hoped.
* **Transparent huge pages: not testable.** rock-30's kernel has no
  `/sys/kernel/mm/transparent_hugepage`.

Gotchas: on the Rock, processes started with `nohup`/`setsid` die when the ssh
session that started them ends, so keep the ssh session attached for the length
of a race. `bench/pgo-workload.sh` needed `-lpthread` for glibc 2.31.

## `bench/pgo-aarch64.sh`: the qemu-trained gcc 15 PGO build, scripted (task 2)

Turned the throwaway sequence above into a reusable, self-verifying script.
Same three steps: instrumented static `aarch64-linux-gnu-gcc` build
(`-march=armv8-a+crc -static`, the Makefile's gcc `optimize` flags),
trained under `qemu-aarch64` on the same three runs as
`bench/pgo-workload.sh` (endgame shape weighted heaviest, then midgame),
rebuilt with `-fprofile-use -fprofile-correction`.

Verified under qemu (`bin/lEdax-aarch64-pgo`, sha256
`b82b0fefdcaefa195b9dfd3397e82be5939c2b0228388fbf4638d93b1fa91ea0`):

* **Zero erroneous moves/scores** on `fforum-1-19.obf` and
  `fforum-20-39.obf` at `-n 1 -l 60` (recall from `obftest.c`: this line is
  only *printed* when the count is nonzero, so no output is the pass).
* **Node counts identical to the x86 build**: `fforum-1-19.obf` 2230985,
  `fforum-20-39.obf` 107413861, both sides.
* **Moves, scores and node counts identical to the x86 build** on
  `bench-midgame.obf -d 14` (20 positions) -- compared after stripping the
  version banner's build timestamp and each line's wall-time/nodes-per-second
  columns, which obviously differ (qemu is ~20-95x slower than native, see
  below) and were never the point.

Two bugs found and fixed while building this, both worth remembering for any
future script in this style:

* **`set -e` plus a `grep` used for its absence is a trap.** `obftest.c`
  prints the "N erroneous move/score" line only when there *are* errors, so
  the correct check is "grep found nothing" -- but `line=$(... | grep ...)`
  under `set -e` exits the whole script the instant grep's own exit code is
  1 (no match), silently, before anything after it runs. Needs
  `grep ... || true`.
* **Exact string comparison across architectures compares the wrong
  things.** `-d 14`'s output differed only in the build timestamp and the
  timing columns (qemu took 2:08 against the x86 build's 17.6s for the same
  419240986-node run) -- normalise those out before comparing, not after
  discovering the diff is full of noise.

Does not deploy anything; `bin/lEdax-aarch64-pgo` is left in `bin/` (git-
ignored) for the user to inspect or copy to the Rock themselves.

## Rock race: `COUNT_LAST_FLIP=PLAIN` (2026-11-30)

Race list item 2 from `docs/TODO.md`. Both binaries came from
`bench/pgo-aarch64.sh` (gcc 15, qemu-trained PGO, `armv8-a+crc`, static).
The script now passes `$DFLAGS` through, so the challenger was
`DFLAGS=-DCOUNT_LAST_FLIP=3 bench/pgo-aarch64.sh lEdax-clfplain`. Both passed
the script's qemu checks, with node counts identical to the x86 build.
sha256: base `a5dbb6e9…`, plain `241022b4…`. rock-30 was cordoned with its
workers deleted, `-r 3`, and node counts were identical in every run.

| race | PLAIN vs baseline | noise floor |
|---|---:|---|
| A53 endgame, `fforum-40-59 -d 60` (0-3) | **-1.00% / -0.95%** | duplicate baseline -0.08% |
| A53 midgame, `bench-midgame -d 22` (0-3) | -1.11% / -0.95% | duplicate baseline -0.96%, so no effect |
| A72 endgame, base on 4 / PLAIN on 5 | -0.60% | — |
| A72 endgame, PLAIN on 4 / base on 5 | -1.10% | — |

* **A53 endgame: a real ~1% win.** All 6 PLAIN runs (79.19–79.65 s) beat all 6
  baseline runs (79.93–80.41 s).
* **A72 endgame: ~-0.8%.** Both lane orders agree on the sign, but both results
  are under 2%.
* **Midgame: nothing**, as expected, since `count_last_flip` is under 1% there.
* `llvm-mca` predicted a large win; the measured result is a small one.
  Indirect-call dispatch is not the main reason the clamped corner has low IPC
  on the A53.

**Adopted:** `src/settings.h` now makes `COUNT_LAST_FLIP_PLAIN` the
`__ARM_NEON` default. The change keeps node counts identical, gains on the
endgame shape (>90% of production CPU) and loses nothing anywhere.

## Disassembly-driven pure-speedup session (2026-12-01)

### The True Performance Baseline (step 1)

Current `HEAD` (before this session's one shipped change), x86 PGO
(`CC=gcc ARCH=x86-64-v3`, the Makefile's `pgo-build`) and a plain
non-PGO build of the same source, `race.sh -r 5`, duplicate baseline
lane each side, pinned 4 cores:

| workload | binary | best (5 reps) | nodes | vs ref (= noise floor for the dup) |
|---|---|---:|---:|---:|
| endgame `fforum-40-59.obf -d 60` | `lEdax-pgo-A` (ref) | 11.659 s | 346205480 | +0.00% |
| | `lEdax-pgo-B` (dup) | 11.697 s | 346205480 | +0.33% |
| | `lEdax-plain-A` | 11.677 s | 346205480 | +0.15% |
| | `lEdax-plain-B` (dup) | 11.707 s | 346205480 | +0.41% |
| midgame `bench-midgame.obf -d 22` | `lEdax-pgo-A` (ref) | 5.933 s | 126050117 | +0.00% |
| | `lEdax-pgo-B` (dup) | 6.043 s | 126050117 | +1.85% |
| | `lEdax-plain-A` | 5.984 s | 126050117 | +0.86% |
| | `lEdax-plain-B` (dup) | 5.982 s | 126050117 | +0.83% |

Node counts identical across all four binaries on both workloads (a pure
speedup/slowdown question at `-n 1`). Noise floor on this host: ~0.3-0.4%
on the endgame workload, ~0.8-1.9% on the midgame one (wider, consistent
with `bench/README.md`'s note that shorter runs are noisier). Worth
noting explicitly: on *this x86 host*, gcc PGO barely beats plain gcc
(well inside the midgame noise floor, and only ~0.1-0.4% on endgame) --
unlike the Rock, where PGO is the single biggest win measured anywhere in
this project (~-7% A53 endgame). This is expected, not a contradiction:
the 2026-11-30 Rock session's own numbers already show PGO's edge comes
from fixing clang-class register-allocation/branch-layout problems that
gcc's x86 backend mostly doesn't have in the first place -- the host
that benefits from PGO here is the deployment target, not this proxy.

### Methodology: picky subagents first, implement only what measures

Per the brief, before writing any source code, 11 independent Sonnet 5.5
subagents were run across two waves against the exact hot paths named in
the rules (`solve_1`..`solve_6`, `flip()`/`count_last_flip()`, move
generation, `search_eval_1`/`eval_sum`, the stability cutoff, the generic
endgame bookkeeping, `movelist_sort`, `ybwc.c`'s `Node`/`Task` machinery,
the rest of `board.c`, and the hash store path), each building to scratch,
disassembling the real `-Ofast -flto -fwhole-program` shape on both
`x86-64-v3` and `aarch64 armv8-a+crc`, and reporting a hypothesis with
disassembly evidence -- never running `race.sh`/`.obf` files themselves,
to avoid contending with the main session's own measurements.

Of 11 reports: 7 found nothing credible (the hot paths were already tight
after the prior Rock session's work); 2 found real-but-ARM-only,
unmeasurable-in-this-sandbox effects (recorded for the Rock race list
below, not shipped); 2 proposed changes that were actually implemented
and measured. One of those two survived measurement and shipped (the
`ybwc.h` `Node` reorder below); the other (a `move.c` loop-invariant
hoist) looked clean in disassembly on both architectures but was a real,
reproducible regression when raced -- see "Tried and rejected" below. A
third change, found independently by the author of this session (not a
subagent) while reviewing `docs/TODO.md`'s deferred-optimisations list
(the per-node `_Atomic Stop` relaxation), was caught as unsafe by a
subagent's review *before* it was ever raced, and a fourth
(a `hash.c` store-merge, proposed by a subagent reviewing the hash write
path) measured net-neutral and was not adopted either. All four
non-shipped attempts, and the reasoning each subagent gave for why its
own clean-looking disassembly didn't survive measurement, are recorded
below -- this project's documentation culture already treats a
well-evidenced negative result as worth keeping on file (see "Tried and
rejected" elsewhere in this document), and this session adds to it rather
than hiding it.

Every subagent whose hypothesis reached an outcome (shipped, rejected,
regressed, or deferred to a Rock race) was given that outcome and asked
whether it was satisfied or had further leads; all confirmed convergence
with no further credible leads in their area, several adding useful
*why* explanations for the regressions (see below).

### `97f957a` Reorder `Node` so the `-n1` fast-path fields share one cache line

`node_init()`/`node_update()`/`node_first_move()`/`node_next_move()` run
on every move at every midgame/endgame node, including at `-n 1`
(`allow_node_splitting` false), where the Task-splitting payload inside
`Node` (`slave[]`, the embedded `Task help`, `mtx_t mutex`, `cnd_t
condition` -- 152+40+48 bytes) is never read or written. In the old
layout that payload sat physically between `search`/`move` and the
int/bool cluster these functions actually touch, so one `node_update()`
call spanned 3 distinct 64-byte cache lines. Moving the splitting-only
fields to the end of the struct packs the always-hot fields into 1-2
lines instead.

Found by a subagent reviewing `ybwc.c` for `-n1` fast-path overhead
(prompted by the rejected `_Atomic Stop` idea below sharing the same
area), independently re-verified: `grep` confirms every `Node` field
access across `ybwc.c`/`midgame.c` is by name (no positional
initializer, no `memcpy`/`memset` of a whole `Node`), so this is provably
a pure layout change, not a code change.

Disassembly, whole-program `-flto` build, `node_update` (the one `node_*`
function that survives as a standalone, non-inlined symbol on both
targets, so the comparison is exact), built fresh against a clean
(non-experiment) baseline to avoid the trap described below:

* x86 (`-march=x86-64-v3`): every instruction mnemonic and register is
  identical before/after; only displacement immediates changed (e.g.
  `cmpb $0x0,0x143(%rdi)` -> `cmpb $0x0,0x3b(%rdi)`), shrinking
  `node_update` from 97 to 91 instructions and the whole `.text` by 32
  bytes.
* aarch64 (`armv8-a+crc`): same instruction-for-instruction match, only
  load/store immediate offsets changed (e.g. `ldrb w0,[x0,#339]` ->
  `ldrb w0,[x0,#59]`), all staying within the LDR/STR unsigned-immediate
  range so no extra address-computation instruction is introduced;
  `node_update` holds at 86 instructions, whole `.text` shrinks 128
  bytes.

Correctness: node counts identical on `fforum-1-19.obf`/`fforum-20-39.obf`
at `-n 1 -l 60` (2230985 / 107413861, x86 native and aarch64 under qemu),
zero erroneous moves/scores at `-n 1` and `-n 4` on both,
`bench-midgame.obf -d 14` output identical to the x86 reference modulo
the version banner.

`race.sh` (gcc PGO, duplicate baseline lane both sides): no regression on
either workload across 3 separate races -- every result lands inside the
duplicate-baseline's own noise floor (endgame: dup +0.03%, change
-0.32%/+0.11%; midgame, 2 repeats: dup +0.00%/+0.47%, change
-0.15%/+0.62%, and dup (separate race) ~flat, change +0.03%/+0.77%). x86's
out-of-order core evidently hides the difference between 1 and 3 touched
cache lines on a struct this size -- plausible, since `Node` is a fresh
stack frame likely still L1-resident from `node_init()` moments earlier.
Since the change can only ever reduce the number of distinct cache lines
touched (never increase it) and is proven instruction-identical, there is
no plausible regression mechanism on ARM either; the in-order A53's
narrower memory pipeline is the actual target this change is aimed at,
and this sandbox cannot measure it. Added to the Rock race list.

### Tried and rejected this session

* **Relaxing the per-node `_Atomic Stop` load/store when
  `allow_node_splitting` is false** (`docs/TODO.md`'s own deferred-item,
  "Relaxing the per-node `_Atomic Stop` acquire load"). Verified in
  isolation that `search_get_state`/`search_set_state` compile to a plain
  `mov` on x86 regardless of memory order (so the idea is free on x86 and
  only ever a win on ARM, where it's a genuine `ldar`/`stlr` -> `ldr`/`str`
  swap when gated correctly in C -- confirmed the gate must be two
  separate `if`/`else` calls with *literal* `memory_order_acquire`/
  `_relaxed` constants, not a runtime ternary passed into one call, since
  gcc's `__atomic` builtins silently fall back to the strongest ordering
  when the memory-order argument isn't a compile-time constant). Before
  this was ever built into a PGO binary or raced, a subagent reviewing the
  same area for an independent hypothesis found the fatal flaw:
  `allow_node_splitting` only governs search-splitting *worker* threads,
  but `search->stop` also has writers that exist independently of
  `n_task` -- the UI input thread (`ui_event_init()`, spawned
  unconditionally by `main.c` in every interactive/`gtp`/`xboard`/
  `nboard`/`ggs` invocation, never in the batch `-solve` path `race.sh`
  itself uses) and the pondering control thread (`play_stop_pondering()`,
  `src/play.c`). Relaxing the ordering on that gate would be safe for the
  one invocation this session measures, but silently wrong -- a missed
  stop signal, i.e. a hang-class bug, not a wrong score -- the moment
  anyone runs plain interactive `edax` or uses pondering at `-n 1`, the
  *default*, most common way to use the engine. Reverted before building;
  a follow-up round with the same subagent explicitly discouraged chasing
  a "correctly scoped" replacement flag instead, since the audit surface
  (`main.c`, `play.c`, `cassio.c`, `xboard.c`, `ggs.c`, `ui.c`) is large
  relative to an unmeasured, ARM-only, already-small expected win, and the
  failure mode (silent hang) is worse than a wrong score.

* **Hoisting `best->next->score`/`best->next->cost` out of the
  selection-sort loop in `move.c`'s `move_next_best()`/
  `move_next_most_expensive()`.** A subagent found that both loops
  re-dereference `best->next->score` every iteration even though nothing
  in the loop mutates it, and that the value is exactly the
  `move->next->score` just compared moments earlier when `best` was last
  updated -- a provable, order-preserving loop-invariant hoist (verified:
  strict `>`, tie-break, and relinking logic byte-for-byte unchanged).
  Implemented exactly as proposed and independently verified: x86
  disassembly went from 2 memory loads per iteration to 1 (the `cmovg`
  that already updated the `best` pointer now also carries the cached
  score in a register instead of re-reading memory for the comparison);
  ARM went from 4 loads per iteration to 2 (removing the `best->next`
  pointer chase as well as the redundant score reload). Correctness
  verified (identical node counts, clean `-n1`/`-n4` on both
  architectures). **Raced with a PGO build and a duplicate-baseline lane,
  it was a real, reproducible 1.5-2.6% REGRESSION on the midgame workload
  (`bench-midgame.obf -d 22`), confirmed across two independent races with
  a near-zero (<0.1-0.5%) duplicate-baseline noise floor each time**; the
  endgame workload showed no clear effect either way (the sort is a
  smaller fraction of that workload's time). The subagent's own
  follow-up analysis, after being told the regression: `move_next_best()`
  is small enough to be inlined everywhere it's used, and
  `NWS_midgame`/`PVS_midgame` (unlike `NWS_endgame`/`NWS_local_endgame`)
  are deeply recursive functions already carrying many long-lived values
  across the move loop and the recursive call itself; adding one more
  value that must stay live across that same span can force a
  *different*, more frequently-touched value to spill, or push the
  function over a callee-saved-register threshold that then costs a
  save/restore on every one of that function's own enormous number of
  recursive calls -- a fixed per-call tax invisible to a `llvm-mca` model
  of the isolated loop, which has no model of the enclosing function's
  live ranges at all. Reverted. A caution worth restating for any future
  session: **disassembly evidence establishes mechanism, not outcome** --
  this project's prior "tried and rejected" entries already warned about
  trusting per-instruction sampler attribution (`bench/README.md`'s
  `foreach_empty` story) and static `llvm-mca` call-latency models
  (`docs/optimization-results.md`'s `COUNT_LAST_FLIP` section); this adds
  a third failure mode, register-pressure/scheduling effects at the
  *caller's* scope that a clean, isolated instruction count cannot see.

* **Merging `data_update()`'s `cost`/`date` byte writes (and
  `data_upgrade()`'s `depth_selectivity`/`cost`/`date` byte+word writes)
  in `hash.c` into one 16-bit/32-bit store via a local `HashDraft`,
  instead of 2-3 adjacent narrow stores.** A subagent reviewing the hash
  store path (deliberately not the already-checked `hash_get` read path)
  found the pattern and proposed the merge, flagging it as lower-risk
  than the `move.c` regression above (small leaf helper, short-lived
  local, no loop-carried state) while still recommending it be measured
  rather than trusted. Implemented exactly as proposed (extended slightly
  for `data_upgrade`: since `depth_selectivity` is also unconditionally
  overwritten there, all 4 draft bytes were merged into one `u4` store,
  not just the 2-byte `cost_date` pair). Disassembly confirmed the merge
  happened (3 separate stores -> 1 for the upgrade path) but at a net
  instruction-count *cost* (`hash_store` grew from 468 to 488 instructions
  on x86, 2 `shl`+2 `or` added to build the merged word) and a longer live
  range for the `depth_selectivity` value. Correctness verified (identical
  node counts, clean on both architectures). **Raced on both workloads
  (3 separate races): genuinely net-neutral, no consistent direction,
  results oscillating between roughly +1.6% and -0.5%, centered on the
  noise floor.** Not adopted -- no demonstrated benefit to justify the
  added complexity. The same subagent's own explanation once told the
  result: back-to-back narrow stores to the same/adjacent bytes already
  coalesce for free in the store buffer on an out-of-order core (Zen2,
  A53, A72 alike), so "3 stores -> 1" was never relieving a real
  bottleneck -- store-port pressure wasn't the constraint. What the merge
  *added* was real: two independent, short dependency chains (cost ready
  -> store cost; date ready -> store date, each retiring on its own) became
  one longer chain that can't issue until every input is ready and
  combined -- a milder version of the exact same trap as the `move.c`
  regression above, this time on the critical path rather than the
  register allocator.

### Final table

Current `HEAD` (x86 PGO and plain, including the one shipped change
above), `race.sh -r 5`, duplicate baseline lane each side, same host and
protocol as the True Performance Baseline:

| workload | binary | best (5 reps) | nodes | vs same-race ref | vs True Baseline |
|---|---|---:|---:|---:|---:|
| endgame `fforum-40-59.obf -d 60` | `lEdax-final-A` (PGO, ref) | 11.668 s | 346205480 | +0.00% | +0.08% |
| | `lEdax-final-B` (PGO, dup) | 11.753 s | 346205480 | +0.73% | +0.48%* |
| | `lEdax-final-plain-A` | 11.834 s | 346205480 | +1.42% | +1.34%† |
| | `lEdax-final-plain-B` (dup) | 11.827 s | 346205480 | +1.36% | +1.03%† |
| midgame `bench-midgame.obf -d 22` | `lEdax-final-A` (PGO, ref) | 5.961 s | 126050117 | +0.00% | +0.47% |
| | `lEdax-final-B` (PGO, dup) | 5.996 s | 126050117 | +0.59% | -0.78%* |
| | `lEdax-final-plain-A` | 6.042 s | 126050117 | +1.36% | +0.97%† |
| | `lEdax-final-plain-B` (dup) | 5.955 s | 126050117 | -0.10% | -0.45%† |

\* against the baseline's own duplicate lane (`lEdax-pgo-B`), not the ref
lane, since both are "the PGO dup". † against the baseline's `lEdax-plain-A`/`-B`.
Node counts identical to the True Performance Baseline on both workloads
(a pure speedup/slowdown question, as expected -- no source change this
session altered what gets computed). Every "vs True Baseline" figure is
inside or barely outside that baseline's own measured noise floor
(0.3-0.4% endgame, 0.8-1.9% midgame) -- **this session's shipped change
(the `Node` reorder) is not measurably faster or slower than the True
Performance Baseline on this x86 proxy**, which is the expected outcome
documented above: the change can only help on the in-order A53's narrower
memory pipeline, which this sandbox cannot exercise, and provably cannot
regress anywhere since it is instruction-identical to the baseline.

`bench-high.obf -d 39` confirmation (3 positions in the file, `-r 1`,
PGO vs PGO-dup and plain vs plain-dup -- this workload was not part of the
True Performance Baseline, which only covers the two primary workloads
per the brief; `bench-high` is "only to confirm a final result"):

| binary | time | nodes | vs ref |
|---|---:|---:|---:|
| `lEdax-final-A` (PGO, ref) | 357.246 s | 10665417614 | +0.00% |
| `lEdax-final-B` (PGO, dup) | 355.497 s | 10665417614 | -0.49% |
| `lEdax-final-plain-A` | 355.655 s | 10665417614 | -0.45% |
| `lEdax-final-plain-B` (dup) | 358.125 s | 10665417614 | +0.25% |

All four node counts identical (10665417614 across all 3 positions),
confirming correctness on the full headline workload too. Times all fall
within ~1% of each other -- noise-floor-level, no regression, consistent
with the two primary-workload races above.

### Verdict: converged, not 20%

This session did not reach the 20%-faster target. After 11 independent
subagent investigations covering every hot path the brief names, plus 4
of the author's own implementation attempts (one shipped, three reverted
after failing measurement or safety review), the surviving net effect on
this x86 proxy is inside the measurement noise floor -- consistent with
the prior Rock session's own finding that this codebase's remaining
*portable* (non-ARM-specific) low-hanging fruit was mostly exhausted by
the earlier hash-spinlock/clock-throttle/PGO-training work, and that what
remains (the `flip()`/`count_last_flip()` indirect-dispatch tax, the
`get_moves`/`get_potential_moves` NEON fusion) is real but ARM-only and
needs a Rock race, not another sandbox session, to settle. Per the
brief's own instruction ("If performance converges and no more major
changes are feasible, wrap up; do not chase marginal gains"), this
session stops here rather than manufacturing further changes with no
demonstrated benefit.

## Search-altering session (2026-12-02): node counts may move

New constraint set, different from every prior session: **node counts are
allowed to change**. Speed is the only figure of merit; correctness must be
preserved. That reopens the entire search-policy space (move ordering,
transposition-table policy, cutoff placement, threshold constants, probcut)
which every previous session had to leave alone, and it changes what counts as
proof.

### What the gate is now, and a correction worth recording

The old proof — "node counts identical at `-n 1`, therefore pure speedup" — is
gone, so correctness has to be checked directly. `bench/gate.sh` encodes it,
and writing it surfaced a fact every earlier session's documentation had
glossed over:

**`-selectivity 0` is the *most* selective level (73% confidence), not "no
selectivity".** Both race workloads (`fforum-40-59.obf -d 60 -selectivity 0`
and `bench-midgame.obf -d 22 -selectivity 0`) are therefore **selective**
searches, not exact solves: at `HEAD` the endgame workload reports
**7 erroneous results** out of 20 positions (5 wrong scores, 2 wrong best
moves) and always has. The exact solves in this project's correctness gate are
the ones run *without* `-d`/`-selectivity` (`-solve FILE -n 1 -l 60`, i.e.
depth 60 at 100%), which is why those have always come back clean.

So the gate has two independent halves:

1. **Exact searches must stay exact** (hard pass/fail): zero `Erroneous
   move`/`Erroneous score` on `fforum-1-19.obf` and `fforum-20-39.obf` at
   `-n 1` *and* `-n 4`, `-l 60`.
2. **Selective searches must not get weaker**: the erroneous count on
   `fforum-40-59.obf -d 60 -selectivity 0` must not rise above 7. Buying time
   by pruning harder is a strength trade, not a speedup. `bench-midgame.obf`
   carries no known solutions, so for that workload `bench/scores.sh` dumps the
   per-position score/PV with the timing and node columns stripped, for a
   direct diff against the baseline binary.

`bench/scores.sh` exists because "diff the node counts" is no longer available
as a quick check that a change did what was intended: the useful question is
now *which positions changed and how*.

### The True Performance Baseline (step 1)

`HEAD` = `926b85b`, x86 PGO (`PATH=.:$PATH make pgo-build CC=gcc
ARCH=x86-64-v3`), four copies of the same binary raced against each other so
all four lanes are the noise floor, `race.sh -r 5`, pinned to cores 0-3:

| workload | lane | best (5 reps) | nodes | vs ref |
|---|---|---:|---:|---:|
| endgame `fforum-40-59.obf -d 60` | `base-A` (ref) | 11.821 s | 346205480 | +0.00% |
| | `base-B` | 11.856 s | 346205480 | +0.30% |
| | `base-C` | 11.760 s | 346205480 | -0.52% |
| | `base-D` | 11.780 s | 346205480 | -0.35% |
| midgame `bench-midgame.obf -d 22` | `base-A` (ref) | 6.053 s | 126050117 | +0.00% |
| | `base-B` | 6.038 s | 126050117 | -0.25% |
| | `base-C` | 6.018 s | 126050117 | -0.58% |
| | `base-D` | 6.033 s | 126050117 | -0.33% |

Noise floor: **0.82% peak-to-peak on the endgame workload** (11.760-11.856 s),
**0.58% on the midgame one** (6.018-6.053 s) — tighter than the previous
session's figures on the midgame side. Reference rows for everything below:
endgame **11.821 s**, midgame **6.053 s**, both at 346205480 / 126050117 nodes.
Gate at baseline: all four exact checks clean, 7 erroneous on the selective
endgame workload.

### Wave 1: the knob sweep (node counts only, no timing yet)

Now that node counts may move, the 25 search-policy constants in `settings.h`
are the cheapest part of the space to explore, so they were swept first. Every
row is a full `make pgo-build CC=gcc ARCH=x86-64-v3 DFLAGS=...` build screened
on the *deterministic* outputs only (node counts and the selective workload's
erroneous count); no timing was taken at this stage, and nothing was raced
until the whole sweep was in. Node counts are architecture-independent, so this
table is as true of the RK3399 as of this box.

| variant | endgame nodes | Δ | midgame nodes | Δ | err |
|---|---:|---:|---:|---:|---:|
| HEAD | 346205480 | — | 126050117 | — | 7 |
| `USE_IID=true` | 335979013 | **-2.95%** | 127242564 | +0.95% | 7 |
| `DEPTH_TO_LOCAL_ENDGAME=8` | 339810478 | -1.85% | 125989695 | -0.05% | 7 |
| `THREAD_LOCAL_HASH_SIZE=13` | 339829284 | -1.84% | 125967523 | -0.07% | 7 |
| `THREAD_LOCAL_HASH_SIZE=12` | 341230179 | -1.44% | 125978636 | -0.06% | 7 |
| `DTLE=8` + `TLH=13` | 337303016 | -2.57% | 125954334 | -0.08% | 7 |
| `USE_IID` + `DTLE=8` + `TLH=13` | 327384420 | **-5.44%** | 127178597 | +0.90% | 7 |
| `SORT_ALPHA_DELTA=2` | 342967047 | -0.94% | 124797843 | **-0.99%** | 7 |
| `SORT_ALPHA_DELTA=4` | 344376985 | -0.53% | 124680560 | **-1.09%** | 7 |
| `USE_SOLID=true` | 346179217 | -0.01% | 126050117 | +0.00% | 7 |
| `DEPTH_TO_SHALLOW_SEARCH=7` | 367576121 | +6.17% | 126486236 | +0.35% | 7 |
| `DEPTH_TO_SHALLOW_SEARCH=8` | 410230245 | +18.49% | 127129987 | +0.86% | 7 |
| `DEPTH_TO_LOCAL_ENDGAME=12` | 359037495 | +3.71% | 126132935 | +0.07% | 7 |
| `DEPTH_MIDGAME_TO_ENDGAME=17` | 614870834 | +77.60% | 126050117 | +0.00% | 7 |
| `DEPTH_MIDGAME_TO_ENDGAME=21` | 4642248447 | +1240.89% | 126050117 | +0.00% | 5 |

Read-offs:

* **`USE_SOLID` is a no-op on these workloads** (-0.01% nodes, byte-identical
  midgame count). It only merges transpositions once whole lines are full,
  which on 20-24-empty FFO positions essentially never happens before the
  solver is already past `SOLID_DEPTH`. Nothing to gain; leave it off.
* **The two `DEPTH_TO_*` thresholds are on the correct side of their trade
  already, and the gradient is steep in the wrong direction.** Pushing the
  register-only shallow solver one level deeper (`DTSS=7`) costs +6.2% nodes
  and two levels costs +18.5%: losing `NWS_local_endgame`'s transposition
  cutoffs at 7 empties is far more expensive than the movelist and hash-probe
  machinery it saves, and the cost compounds because every extra 7-empty node
  replays a whole 6..1-empty subtree.
* **`DEPTH_MIDGAME_TO_ENDGAME` in the other direction is a node-count trap in
  the opposite sense** — raising it makes the *endgame* solver take over nodes
  the midgame search was handling and explodes the count (+78%, +1241%);
  lowering it to 13 (measured by a subagent, not raced) *reduces* the count
  40.6% while moving that work onto `NWS_midgame`, which is 2.8x the static
  code size and additionally calls `movelist_evaluate`, two `hash_get`s and
  `search_probcut` per node. Neither direction is a speed lever; this constant
  encodes a per-node-cost asymmetry that node counts alone cannot price.
* The four candidates worth a race slot: `USE_IID=true`, `SORT_ALPHA_DELTA`
  (2 and 4), the thread-local-hash/boundary pair, and their combination.

### Why this session changed instruments, and what that fixed

The first candidate (ETC in the local endgame, -1.91% nodes) could not be
settled by `race.sh` at all:

| race | lanes 0,2 | lanes 1,3 | verdict |
|---|---|---|---|
| 1 | baseline 11.977 / 12.081 | ETC 11.779 / 11.856 | ETC **-1.76%** |
| 2 (lanes swapped) | ETC 11.897 / 11.979 | baseline 11.851 / 11.832 | ETC **+0.80%** |

Same binaries, minutes apart: the sign follows the *core assignment*, not the
change. `race.sh` pins binary A to one core and B to another for the whole
race, so core-to-core asymmetry is charged to the binaries. `serial.sh`'s
paired ratio gave +0.48% with a baseline-against-baseline control of ±1% — also
unable to resolve 1-2%.

Three instruments were added, and together they are what made this session
converge:

1. **`bench/paired.sh`** — both binaries run simultaneously, half the cores
   each, mirroring the assignment every repeat, so a repeat *pair* measures
   each binary once on every core inside a ~25 s window with all cores busy.
   Noise floor with two copies of the same binary: sd 1.18% per pair, sem
   0.59% at `-r 8`. A fourth design (sweep A on all cores, then sweep B) was
   tried first and discarded: pairing 12 s apart gave a per-pair sd of 3.3%.
2. **callgrind instruction counts** — `valgrind --tool=callgrind` on the race
   workload itself takes ~3 minutes and is *exactly* reproducible
   (58,758,812,096 Ir at the baseline). Since several lanes can run at once
   without corrupting the result, a whole candidate set can be screened in
   parallel.
3. **cachegrind with the RK3399's geometry** — `--D1=32768,4,64
   --LL=524288,16,64 --I1=32768,2,64` models the A53 cluster (its 512 KB L2 is
   the last level; the chip has no L3). Also deterministic. This is the first
   instrument in this project that prices *ARM* memory behaviour from the
   sandbox.

The three together decided every verdict below, and they disagree with node
counts in both directions — which is the main methodological lesson of the
session:

| candidate | nodes (endgame) | Ir | D1 misses | LL misses | verdict |
|---|---:|---:|---:|---:|---|
| `SORT_ALPHA_DELTA=2` | -0.94% | **-0.96%** | **-1.51%** | **-0.40%** | shipped |
| `USE_IID=true` | -2.95% | **-2.29%** | -0.34% | -0.10% | shipped |
| ETC in `NWS_local_endgame` | **-1.91%** | **+1.05%** | +0.3% | -0.1% | rejected |
| `THREAD_LOCAL_HASH_SIZE=13` | -1.84% | -0.83% | +1.74% | **+10.7%** | deferred to Rock |
| `DEPTH_TO_LOCAL_ENDGAME=8` | -1.85% | -0.55% | +1.67% | **+14.4%** | deferred to Rock |
| `DEPTH_TO_SHALLOW_SEARCH=7` | +6.17% | +2.11% | — | — | rejected |

### ETC in the endgame: a real gap, measured, rejected

`search_ETC_NWS()` is only ever called from `NWS_midgame()` (one call site,
`midgame.c:552`) despite `NWS_endgame()`'s doc-comment claiming ETC is used
there. So neither endgame node function does ETC at all — a genuine gap, and
the most promising-looking lead of wave 1.

Implemented against `search->thread_table` (2^10 × 24 B = 24 KB, L1-resident on
every target, unlike the `-h 21` main table's 50 MB) and measured:

| file | nodes | Δ |
|---|---:|---:|
| `fforum-40-59.obf -d 60` | 339591918 | -1.91% |
| `fforum-1-19.obf -l 60` | 2164112 | -3.00% |
| `fforum-20-39.obf -l 60` | 104639595 | -2.58% |

and **+1.05% instructions executed** (58,758,812,096 → 59,373,442,527), timing
inside the noise floor. The nodes ETC removes here are the cheapest in the tree
(a handful of empties, no movelist, no hash probe of their own); what it adds is
a child-board construction plus a CRC plus a probe for *every move* of *every*
local-endgame node, cutoff or not. Against the main table the same idea is
worse again: -0.24% nodes for +18% more probes into a table that is nowhere
near cache-resident. Kept behind `USE_ETC_LOCAL_ENDGAME` (default 0) with the
numbers in `settings.h`.

### The two hash-boundary knobs: an instruction/miss trade, deferred to the Rock

`DEPTH_TO_LOCAL_ENDGAME=8` (nodes with 9-10 empties move from the 24 KB
thread-local table to the 50 MB main table) and `THREAD_LOCAL_HASH_SIZE=13`
(the thread-local table grows 24 KB → 197 KB) each cut nodes ~1.85% and
instructions 0.55-0.83%, and together with `SORT_ALPHA_DELTA=2` they measured
-1.27% (sem 0.95%) endgame / -1.31% (sem 0.89%) midgame on this box. They are
**not** shipped, because cachegrind says what they cost:

| variant | D1 misses | Δ | LL data misses | Δ |
|---|---:|---:|---:|---:|
| HEAD (before this session) | 308,334,325 | — | 44,941,722 | — |
| `DEPTH_TO_LOCAL_ENDGAME=8` | 313,470,664 | +1.67% | 51,398,411 | **+14.4%** |
| `THREAD_LOCAL_HASH_SIZE=13` | 313,706,141 | +1.74% | 49,743,675 | **+10.7%** |
| both + `SORT_ALPHA_DELTA=2` | 313,172,538 | +1.57% | 55,844,612 | **+24.3%** |

This x86 host has a large L3 that absorbs that; the RK3399 has **no L3**, and
its A53 cluster's 512 KB L2 is *shared by four workers*, so a 197 KB
thread-local table per worker is 790 KB of working set in 512 KB of L2 before
the main table is even considered. 11 M extra DRAM accesses at RK3399 latencies
is of the same order as the ~1.3 G instructions saved. That is a question only
the Rock can answer; both are on the race list in `docs/TODO.md`.

## Wave 2 (2026-12-02): five more areas, one large win, six quantified rejections

Note on absolute numbers below: subagents built with the plain
`-Ofast -flto -fwhole-program` shape, not `make pgo-build`, so their absolute
instruction counts read ~4-6% above this document's PGO reference (e.g. 59.5 G
vs 57.1 G Ir on the endgame workload) while node counts match exactly. Their
*deltas* are self-consistent (same box, same compiler, baseline vs variant
built identically) and are what is quoted.

### Shipped: IID at null-window nodes (`USE_IID_NWS`)

Found by the lead session, prompted by a wave-1 agent's observation that IID
only ever fires at PV nodes. See commit `6e462e2`: endgame nodes -11.42% /
Ir -6.50%, midgame nodes -4.74% / Ir -4.69%, midgame D1 -5.05% and LL data
-4.79%, strength identical (same 7 positions wrong, same scores, two PV tails
differ).

The endgame cachegrind run landed just after the session closed, and it answers
the question that actually mattered for the RK3399: D1 misses 303,701,418 ->
308,447,302 (**+1.56%**), LL data misses 44,658,652 -> 44,630,856 (**-0.06%**,
flat). So the 6.5% instruction saving is **not** paid for in DRAM traffic,
unlike the two hash-boundary knobs deferred above for exactly that reason
(+14-24% LL misses). The small D1 rise is consistent with the probe touching
more distinct transposition entries per node while the tree it walks is 11%
smaller.

**Remaining gap: no timing race.** The box was saturated by the subagents' own
valgrind jobs and the session ended before `bench/paired.sh` could be run on
this change; it shipped on the deterministic instruments alone (node counts,
instruction counts and miss counts, all of which agree in direction and
magnitude on both workloads). Listed in `docs/TODO.md`.

### MEASURE, not yet shipped: the move-ordering effort knobs

The strongest unshipped lead, found by the agent costing out move ordering. Two
one-line changes, measured together and separately:

```c
// src/options.c         {0,-2,-3}  ->  {0,-1,-2}   // inc_sort_depth
// src/move.c            sort_depth > 6 ? 6         ->  > 1 ? 1
```

`movelist_evaluate`'s `sort_depth >= 3` case runs `PVS_shallow` — a real 3-6
ply alpha-beta sub-search — purely to score one move for ordering. Clamping it
away is a *node-count* win, not just a cost win:

| variant | endgame nodes | endgame Ir | midgame nodes |
|---|---:|---:|---:|
| `inc_sort_depth={0,-1,-2}` | -5.89% | **-5.76%** | +0.30% |
| clamp 6 -> 2 | -3.81% | -4.27% | -0.21% |
| clamp 6 -> 1 | -6.87% | **-7.12%** | +0.42% |
| clamp 6 -> 0 | -4.34% | not measured | +0.80% |
| **both (`{0,-1,-2}` + clamp 1)** | **-7.58%** | **-7.75%** | +0.41% |

`bench/gate.sh` passes on the combined build (exact gates zero erroneous at
`-n 1` and `-n 4`; `fforum-1-19` at `-n 1` is bit-identical at 2243787 nodes;
selective workload 307975278 nodes, still exactly 7 erroneous). Node and
instruction deltas tracked each other within 0.2-0.4 points across all five
measured variants, so this is not the "cheap nodes removed" trap.

**Not shipped because it was measured by a subagent and the lead session ran out
of budget to reproduce it independently, and because no cachegrind data exists
for any of these variants** (only the baseline run completed). It is first on
the next session's list: re-measure, get cachegrind, then race. Also unmeasured:
whether it composes with `USE_IID_NWS`, which reshapes the same part of the
tree.

### MEASURE, but with the same ARM risk as the hash-boundary knobs: ETC before probcut

`NWS_midgame` orders its cutoff attempts SC -> movelist -> TC -> probcut -> sort
-> ETC. ETC is bound-correct (it only trusts a child's entry when
`etc.draft.u1.selectivity >= selectivity`, the same safety class as TC) and
costs a cheap per-move probe; probcut is a *heuristic* test whose pre-check can
balloon into a full reduced-depth recursive `NWS_midgame`. Every node currently
pays for probcut's machinery before getting a chance at the cheaper,
always-safe cutoff. Probcut is worth taking seriously here: instrumented, its
high probe alone cuts **50.5% of all `NWS_midgame` nodes** on the endgame
workload.

Moving ETC ahead of probcut (leaving the sort where it is -- ETC does not need
a sorted list):

| | endgame | midgame |
|---|---:|---:|
| nodes | **-3.02%** | +5.04% |
| Ir | **-3.03%** | +2.15% |
| D1 misses | +1.36% | +6.55% |
| **LL data misses** | **+15.0%** | **+27.2%** |

So ~-2.5% weighted instructions, well clear of the noise floor -- but bought
with a 15-27% increase in last-level misses under A53 geometry. That is
structurally the *same trade* wave 1 deferred for `DEPTH_TO_LOCAL_ENDGAME=8`
and `THREAD_LOCAL_HASH_SIZE=13`: fine on this host's large L3, unknown-to-bad
on an RK3399 with no L3 at all. Not shipped for that reason.

Two caveats from the agent that found it, both worth keeping: `bench/gate.sh`
passes and `bench/scores.sh` is bit-identical on all 20 positions of the
primary endgame workload, **but one of 20 midgame positions returns a different
score and PV** (#10: `+30` -> `+28`). ETC being bound-correct does not make the
reorder result-preserving in general, because it changes *which* nodes the
fallible probcut heuristic is applied to -- which is exactly why
`-selectivity 0` has a 7-erroneous floor in the first place. In scope under
this session's rules, but not "obviously safe".

### Instrumentation worth keeping

* **Stability-cutoff attempt/hit rates per `n_empties`** (added shadow counters
  at all 7 call sites). Traffic is concentrated entirely at `n_empties` 4-11 and
  the hit rate there is non-monotonic (endgame: ne7 10.96%, ne8 1.44%, ne9
  3.27%), so `threshold[8]` looks locally mis-set. Indices 0-3 get **zero**
  tries in both workloads: `solve_0..solve_3` have no stability check at all,
  and the only path that would consult them (`NWS_shallow_endgame`'s direct
  entry) runs 11,928 times out of 108 M nodes.
* **One stability attempt costs ~125 x86 instructions** (251,797,094 Ir over
  2,011,042 calls); `get_stable_discs` is *not* inlined at any of its 13 call
  sites. `llvm-mca`: 57.5 cy znver2, **84.0 cy cortex-a53**, 51.5 cy
  cortex-a72. Compare `solve_4` at ~187 instructions per call.
* **Probcut is the dominant pruning mechanism at `NWS_midgame`**: its high probe
  alone cuts 48.6% of endgame and 67% of midgame `NWS_midgame` nodes (TC
  cutoff rate 74.7%/62.9%, SC 10.6%/4.3%).
* **LL-miss attribution, finally done** (and the naive view is wrong): per-file
  `cg_annotate` credits `hash.c` only ~3.8% of LL misses, an artifact of LTO
  inlining `hash_get` into every caller and `board_equal` into `hash_get`. The
  correct cross-file per-function aggregate gives, of 24.6 M LL read misses:
  `search_eval_1` 41.9%, **`hash_get` 35.1%**, `eval_accumulate` 10.9%,
  `hash_store` 2.6%. And `hash_get`'s D1-miss-to-LL-miss conversion rate is
  **76.7%** against `search_eval_1`'s 5.9% — once a probe misses L1 it almost
  always misses the 512 KB last level too, since the table is 100x its size.
  So the hash probe is the #2 source of memory stalls, not a minor one.
* **Call-frequency reality check for move ordering**: `movelist_evaluate`'s
  slow path runs at only 1.0%/1.4% of nodes; `movelist_evaluate_fast` plus its
  `get_moves_and_potential` callee is **13.3% of endgame instructions**, which
  is where the ordering cost actually is.

### Rejected in wave 2, with the numbers that killed each

* **Retuning `NWS_STABILITY_THRESHOLD`** (whose own comment says "TODO: better
  values may exist"). Shifting the whole ramp -2 (fire more often): endgame
  nodes -0.419% but **Ir +0.581%**, midgame nodes bit-identical and **Ir
  +0.109%** — i.e. on the midgame workload every extra attempt was a miss, pure
  overhead. Shifting +2 (fire less): worse on both metrics. Enabling indices 0-3:
  < 0.002% effect, dead path. Same shape as wave 1's ETC result — the pruned
  nodes are `solve_4/5/6` bodies at ~187-250 instructions, cheaper than the
  ~125-instruction stability call needed to find each extra cutoff. The table is
  tighter than its comment suggests. A *non-uniform* single-index retune
  (`threshold[8]`) is untested and remains the only live thread here.
* **`HASH_SHORT_KEY`: replacing the 16-byte `Board` in a hash entry with the
  64-bit hash code**, shrinking `Hash` 24 -> 16 B so a 4-way bucket is 64 B and a
  probe spans 1.75 lines instead of 2.375, and cutting table memory ~50 -> 33 MB.
  Fully implemented; node counts bit-identical (it does not change bucket
  membership, unlike the already-rejected `HASH_BUCKET_ALIGNED`); gate passes.
  **Measured wrong on both instruments**: Ir **+0.871%** (the `hash_code`
  parameter threaded through `hash_update`/`hash_replace`/`hash_reset`/...), and
  cachegrind went the wrong way overall — reads improved as predicted (D1 rd
  -2.8%, LL rd -12.4%) but writes exploded (D1 wr **+50.6%**, LL wr **+93.1%**),
  netting D1 +3.08% and **LL data misses +34.7%**. No confirmed mechanism for the
  write-side blow-up (suspected set-conflict/aliasing from the 16-byte stride
  against the simulated 512-set 16-way LL); node counts are identical so the
  store sequence is unchanged. Worth recording in full because the *correctness*
  analysis is sound and reusable: once `HASH_BUCKET_INDEX` has matched the low 21
  bits, a 64-bit key only discriminates on the remaining ~43 bits, giving a
  per-same-bucket-pair false-match probability of ~2^-43, i.e. ~1 wrong score
  per ~46 CPU-days of continuous solving per core — negligible for one engine,
  not for a fleet. Measured 0 collisions in 23.4 M probes under the *current*
  full-board scheme.
* **Hash replacement ranking by depth instead of cost.** `HashDraft`'s field
  order makes `draft.u4`'s byte significance `date > cost > selectivity > depth`
  on little-endian, so the entry chosen for eviction is decided by **cost**, not
  depth, contradicting the file's own "tries to keep the deepest records"
  comment — and the tie matters: 80.05% of new-slot stores to the main table
  replace a *same-date* entry (8,769,714 of 10,954,566). Reordering the key to
  `(date, depth, cost, selectivity)`: node counts unchanged (+0.000016%), **Ir
  +0.160%**. Cost and depth are evidently correlated enough in the real node
  population that the tiebreak almost never changes the victim. Rejected, but
  the field-significance finding is worth keeping.
* **Hoisting the duplicated `eval_sigma(n_empties, depth, probcut_depth)` call**
  in `search_probcut` (`midgame.c:243,247` — two identical calls with an
  intervening `search_eval_0()`; gcc does *not* CSE it, confirmed on both ISAs).
  Node-count-preserving, gate clean, and **Ir +0.514% endgame / +0.226%
  midgame**: keeping the extra double live across the intervening call costs
  more in register pressure than the ~6-7 saved FMA instructions. The same trap
  as last session's `move_next_best` hoist.
* **`ETC_MIN_DEPTH` retune.** 3 -> +0.66% endgame / +3.00% midgame nodes;
  4 -> +0.16%/+2.43%; 7 -> -0.02%/+0.73%; 9 -> -0.27%/+0.59% nodes with midgame
  **Ir +1.388%**. Lowering loses on both axes; raising trades a tiny endgame node
  win for a confirmed midgame instruction loss. Endgame Ir unmeasured.
* **Replacing the `SquareList` empty-square linked list** with on-demand
  bitboard extraction at the `n_empties <= 6` boundary, where the list is
  provably dead (its only readers above `empty_remove`/`empty_restore` are
  `search_solve_4/5/6`). Implemented, gate-clean, and a **regression**: endgame
  nodes +3.52%, exact `fforum-20-39` nodes +2.46%, **Ir +2.44%**. The reason is
  worth remembering: `search_setup()` populates the list in `presorted_x[]`
  order — a hand-tuned square-type priority (corners, then E, D, A, B, G, F, C,
  X-squares, centre) — so **the list's order is itself a move-ordering
  heuristic**, not just a traversal mechanism, and losing it costs more than the
  0.625% of instructions the maintenance costs (`empty_remove` 56.2 M Ir +
  `empty_restore` 58.4 M Ir of 18.3 G). This is a different failure mode from
  the settled `foreach_empty` scan rejection, which kept the order.
* **Dropping `W_CORNER_STABILITY` from `movelist_evaluate_fast`** — wave 1
  guessed the term never flips an ordering decision; wave 2 disproved it:
  removing it costs +3.35% endgame nodes, +6.44% on `fforum-20-39`. Keep it.
* **Approximating real mobility in the fast ordering path** (dropping the
  `W_MOBILITY` term, i.e. the flip-fill inside `get_moves_and_potential`, which
  is 13.3% of endgame instructions): endgame nodes **+75.8%**, `fforum-20-39`
  **+139%**. Emphatically keep it.
* **The `sort_depth == 0` full-evaluator call for ordering only** (wave 1's
  lead): quantified at **0.038% of endgame and 0.072% of midgame instructions** —
  the slow path runs at 1% of nodes, so there is nothing there. Rejected on
  frequency, not mechanism.

### Dead code and stale comments found along the way

* `search_SC_NWS_4` (`search.c`) is defined and never called (`solve_4` has its
  own inline copy of the same check).
* `hash_copy`/`search_share` are only reachable from `ggs.c`; never from
  `-solve`.
* `settings.h`'s `KOGGE_STONE`/`PARALLEL_PREFIX` comments claim bit 2 selects a
  stability algorithm; `& 2` is never tested anywhere in `src/`. The stability
  code is unconditional scalar on both ISAs.
* `search_probcut`'s `depth >= options.probcut_d` compares an int depth (always
  >= 4 at its only call site) against a double bounded to [0.05, 0.45]: always
  true, vestigial. ~0.005% of instructions, not worth touching.
* `USE_SOLID` is dead as wired, not merely off: `SOLID_DEPTH` (9) <
  `DEPTH_TO_LOCAL_ENDGAME` (10), and `NWS_endgame` — the only call site
  implementing the disc transfer — only runs above 10 empties.
* The ETC stability pre-check indexes `NWS_STABILITY_THRESHOLD` by the
  *parent's* `n_empties` rather than the child's whose stability is being
  bounded. Sound either way (the bound is correct regardless), just
  conservative; the try volume is a few thousand, so a fix is worth nothing.

## Disassembly-driven pure-speedup session (2026-12-04)

Per the sandbox brief: pure speedups only (node counts, scores, PVs bit-
identical), justified by disassembly on both x86 and aarch64, measured with
`bench/race.sh` and (new this session, for when the host gets too noisy for
that) `bench/paired.sh`, `valgrind --tool=callgrind` and `--tool=cachegrind`.
5-7 independent Sonnet subagents per wave, two full waves run.

### The True Performance Baseline (step 1)

`HEAD` = `baae5ea` (before this session's changes), x86 PGO (`PATH=.:$PATH
make pgo-build CC=gcc ARCH=x86-64-v3`) and plain (`make build`), `race.sh -r
5`, duplicate baseline lane each side, pinned 4 cores:

| workload | binary | best (5 reps) | nodes | vs ref |
|---|---|---:|---:|---:|
| endgame `fforum-40-59.obf -d 60` | `lEdax-pgo-A` (ref) | 10.652 s | 306676946 | +0.00% |
| | `lEdax-pgo-B` (dup) | 10.638 s | 306676946 | -0.13% |
| | `lEdax-plain-A` | 10.548 s | 306676946 | -0.98% |
| | `lEdax-plain-B` (dup) | 10.532 s | 306676946 | -1.13% |
| midgame `bench-midgame.obf -d 22` | `lEdax-pgo-A` (ref) | 5.766 s | 120074368 | +0.00% |
| | `lEdax-pgo-B` (dup) | 5.785 s | 120074368 | +0.33% |
| | `lEdax-plain-A` | 5.774 s | 120074368 | +0.14% |
| | `lEdax-plain-B` (dup) | 5.677 s | 120074368 | -1.54% |

Node counts here (306676946 / 120074368) already reflect the 2026-12-02
search-altering session's shipped changes (`USE_IID_NWS`, `SORT_ALPHA_DELTA`,
etc.) — this session's own gate is therefore these counts and the exact-solve
counts below, not the older pre-search-altering baseline quoted in this
document's earlier sessions. Noise floor at session start: ~0.1-1.1%
endgame, ~0.3-1.5% midgame.

**Exact-solve gate used for every change below:** `fforum-1-19.obf -n 1 -l 60`
→ **2243787** nodes; `fforum-20-39.obf -n 1 -l 60` → **109689796** nodes; zero
erroneous moves/scores on both, at `-n 1` and `-n 4`. Checked on x86 native
and on aarch64 under `qemu-aarch64` for every commit below.

### Methodology note: two mechanistically-identical-looking hoists, opposite outcomes

This session's defining finding is not a specific change, it's a replicated
warning the project had already filed once (`move_next_best`, 2026-12-01) and
now filed twice more. Four board-reload hoists were attempted, following the
exact same recipe (hoist `P = board->player, O = board->opponent` once before
a per-move loop, call `flip(x, P, O)` instead of `board_get_move`/
`board_flip`): in `search_get_movelist`, `search_eval_1`, `search_eval_2`
(all shipped, see below) and `NWS_shallow_endgame` (measured and **rejected**:
callgrind Ir **+0.077%**, a real regression, on a function whose loop shape,
recursive self-call, and update/restore symmetry looked identical to
`search_eval_2`'s to a subagent review that explicitly checked for the known
register-pressure trap and concluded it didn't apply). A fifth, structurally
similar hoist in `search_ETC_NWS` (also inlines into a huge recursive
function, flagged by its own finder as carrying the same risk) was measured
*before* shipping specifically because of this track record, and came out a
genuine (if small) win on both corners. **Disassembly establishes mechanism,
never outcome; every hoist in this document was measured, not just reasoned
about, before a ship/reject decision was made.**

### The five shipped changes

| commit | change | endgame Ir | midgame Ir |
|---|---|---:|---:|
| `ef10b78` | `data_merge` → `NOINLINE` (stop hash_store's 4-way unroll cloning it) | -0.02% | -0.01% |
| `d24d64c` | hoist `board->player/opponent` in `search_get_movelist`/`search_eval_1`/`search_eval_2` | -0.67% | -0.90% |
| `8b60870` | hoist `hash_data->move[0/1]` in `movelist_evaluate{,_fast}` | -0.33% | +0.02% (noise) |
| `2f96ac5` | `x_to_bit()` → shift in `solve_3..solve_6`'s own recursive calls | -0.19% | +0.01% (noise, code unreachable) |
| `38364ee` | hoist `search->board.player/opponent` in `search_ETC_NWS` | -0.0016% | -0.0014% |
| **cumulative** | | **-1.20%** | **-0.89%**† |

†Hand-summed from the per-commit deltas above (same callgrind instrument,
built on top of each other); not independently re-measured as one number on
the midgame instrument.

Each commit's own message has the full disassembly evidence (instruction
sequences on both x86 and aarch64, static code-size deltas, which workload
exercises the code and why) and the exact `callgrind`/correctness numbers;
not duplicated here. One correction surfaced by this session's review wave,
recorded here rather than by editing the original commit: `2f96ac5`'s commit
message claims the `x_to_bit`→shift change is a no-op on ARM ("GCC's aarch64
backend already strength-reduces `X_TO_BIT[x]` into a shift in the
unmodified baseline"). **That claim is wrong.** Independently re-verified
with the project's own documented shipped toolchain (`CC=gcc
ARCH=armv8-a+crc`, GCC 15.2.0): the baseline emits a real indexed load
(`ldr x0, [x0, w27, sxtw #3]`, an 8-byte-scaled table load matching
`X_TO_BIT`'s `uint64_t[]`) in `solve_3`/`solve_4`/`solve_5`, not a shift —
confirmed independently by this session's author via `objdump` on a fresh
`aarch64-linux-gnu-gcc` build. Patched, these become `lsl`/`orr` with no
memory access, same as x86. Measured instruction-count deltas on ARM:
`solve_3` 294→278 (-16), `solve_4` 256→248 (-8), `solve_5` 332→320 (-12) — a
real win on ARM too, not the claimed no-op. This doesn't change the decision
(the change isn't gated behind a build flag either way, since it was never
going to regress ARM even under the wrong belief that it was a no-op there)
but the commit message's ARM narrative should be read as superseded by this
paragraph.

### Deterministic instruments, full endgame workload

`valgrind --tool=cachegrind --cache-sim=yes --D1=32768,4,64 --LL=524288,16,64
--I1=32768,2,64` (RK3399 A53-cluster geometry), plain non-PGO builds, on
**the actual race workload** (`fforum-40-59.obf -d 60 -n 1 -h 21`, all 20
positions, ~22 minutes per run under cachegrind):

| build | Ir | vs base |
|---|---:|---:|
| base (`baae5ea`) | 433,437,404,344 | +0.00% |
| final (4 of the 5 changes; the 5th, `38364ee`, lands after this run started) | 428,555,864,379 | **-1.126%** |

Node counts identical (2279782505 across all 20 positions both builds; "1
erroneous move, 1 erroneous score" on the selective-search half of the gate,
unchanged from `HEAD`). This full-workload number (-1.126%) corroborates the
`fforum-20-39.obf` proxy workload's cheaper, faster-to-rerun figure (-1.20%,
which also includes the 5th change) to within 0.07 points — the proxy is a
trustworthy stand-in for the real race workload, as this project's own
`bench/README.md` already claims for other reasons.

D1/LL miss rates on the proxy workload (`fforum-20-39.obf`, `--cache-sim=yes`
added — this valgrind's default is `--cache-sim=no`, caught after the first,
Ir-only full-workload run above had already spent 22 minutes; not worth
re-running at that cost just to add cache columns):

| | base | final (4 changes) | Δ |
|---|---:|---:|---:|
| D1 read misses | 43,291,135 | 43,269,470 | -0.05% |
| LL read misses | 5,938,164 | 5,931,027 | -0.12% |
| D1 write misses | 41,525,706 | 41,540,030 | +0.03% |
| LL write misses | 38,105,606 | 38,105,529 | -0.0002% |

Same pattern already established for `USE_IID_NWS`: the instruction saving
is not paid for in cache traffic, in either direction — exactly the
A53-relevant question, since that core has no L3 at all.

### Wall-clock races, and the host noise that showed up partway through

The 4-change combination (everything except `38364ee`) raced cleanly early
in the session, noise floor tight:

| workload | race | noise floor (dup vs ref) | vs True Baseline |
|---|---|---:|---:|
| endgame `fforum-40-59.obf -d 60` | `-r8` | +0.19% | **-1.20% / -1.56%** |
| endgame `fforum-40-59.obf -d 60` | `-r6` | +0.21% | **-1.43% / -2.14%** |
| midgame `bench-midgame.obf -d 22` | `-r8` | -0.40% | **-1.42% / -2.05%** |
| midgame `bench-midgame.obf -d 22` | `-r6` | +0.42% | **-0.90% / -1.06%** |

After the 5th commit (`38364ee`) was added and a fresh PGO binary built, the
host's own background load climbed (`uptime` load average rose from ~1-2 to
~4 on this 4-core box over the course of the session — nothing under this
session's control, the sandbox is a shared host) and **the endgame workload
specifically stopped resolving**: four separate `race.sh` attempts (`-r8` to
`-r10`) gave results ranging -0.56% to +0.15%, with the duplicate-baseline
noise floor itself swinging -1.18% to +1.05% — wider than the effect being
measured. `bench/paired.sh` (built in the 2026-12-02 session for exactly this
situation) didn't resolve it either: `-r12` gave mean -0.29% (sem 0.58%,
inside 1 sem of zero); a repeat at `-r20` came back *worse* (sd 2.44%, mean
+0.10%), confirming the host had gotten noisier, not that more repeats would
fix it. **The midgame workload kept resolving cleanly throughout** (`-r10`,
noise floor -0.47%, effect -1.49%/-1.67%, i.e. consistent with the earlier
clean-window midgame numbers) — this is a real, present effect that this
host's wall-clock instruments simply could not resolve on the endgame
workload once contention rose, not a sign the change stopped working. The
deterministic instruments above, run on the same binaries, are unaffected by
host load and are the number to trust for the endgame magnitude.

`bench-high.obf -d 39` confirmation: see the line appended below once that
race (launched in the background, ~15-20 minutes for 3 positions) completes.

### Tried and rejected this session

* **Board-reload hoist in `NWS_shallow_endgame`** (`src/endgame.c`), the
  fourth instance of the `P = board->player, O = board->opponent` /
  `flip(x, P, O)` pattern this session shipped three other times. Looked
  identical in shape to the shipped `search_eval_2` case (a per-move loop
  with a recursive self-call and an exact update/restore pair around it) —
  a subagent review explicitly checked for the known register-pressure trap
  and found none (XMM/YMM are caller-saved regardless under SysV ABI, so no
  register could be "kept live" across the call the way `move_next_best`'s
  scalar was). **Measured anyway, because of this session's own track
  record: callgrind Ir +0.077% on the endgame instrument — a real
  regression.** Reverted before committing. No confirmed mechanism; this is
  recorded as a warning, not a solved puzzle — four nearly-identical hoists,
  three real wins and one real loss, and the author could not tell which
  from disassembly alone in any of the four cases beforehand.
* **`get_edge_stability`'s scalar branch rewritten to sum four byte-popcounts
  instead of unpacking into a full board and popcounting once** (`src/
  board.c`), mirroring a technique the project's own ARM NEON branch of the
  same function already uses for the identical algebraic reason (the four
  byte-groups are disjoint by construction, confirmed from `get_stable_edge`'s
  own masking). Isolated disassembly looked like a clean win (23 → 17
  instructions, two multiplies and three 64-bit immediate loads removed).
  **Measured: callgrind Ir +5.93% on `movelist_evaluate.isra.0` itself**
  (the only caller), net +0.0031% over the whole program — tiny in aggregate
  (this path is ~1% of nodes, already documented) but the wrong sign. Likely
  mechanism: the old version's result collapses onto one dependency chain
  ending in a single `popcnt`; the new version is four independent
  popcount-and-add chains competing for registers inside
  `movelist_evaluate`'s already-dense basic block (hash lookups, square-type
  and parity bookkeeping, corner stability and mobility terms all live
  there), and the scheduler/allocator made globally worse choices once that
  pressure changed. Not committed; x86/generic-scalar branch only, the real
  ARM NEON code path (which already does this) is untouched either way.

### Flagged, not implemented: `NWS_midgame` recomputes the board hash on its own no-move recursive calls

`search_probcut()` (two call sites) and `NWS_midgame`'s own IID block (one
call site) each recurse into `NWS_midgame` without playing a move first —
`search_update_probcut` only touches `node_type[]`/`probcut_level`, never
`search->board` — yet `NWS_midgame`'s own entry unconditionally recomputes
`board_get_hash_code()` plus three `hash_prefetch()` hints on every call,
including these three same-board recursive entries. Confirmed in disassembly
on both ISAs (x86: `crc32`/`crc32` pair + 3 prefetches; aarch64:
`crc32cx`/`crc32cx` + 3 `prfm`). `llvm-mca`: ~4.3 cy/occurrence on znver2,
~14 cy on cortex-a72, **~25 cy on cortex-a53** (the in-order core can't hide
the crc→combine→address-chain dependency).

Not implemented: there is no low-blast-radius fix. Threading a precomputed
hash through every `NWS_midgame` call site (self-recursion in the main move
loop, `PVS_midgame`, ...) is a far larger surface than anything else shipped
this session. A "precomputed hash valid" sentinel flag is the other option,
but `NWS_midgame` has early-return dispatches to `NWS_shallow`/
`NWS_endgame`/`search_solve_0` *before* reaching the hash computation, and a
probcut/IID reduced-depth target can legitimately land on any of those
paths — a flag not consumed there leaks into a later, unrelated
`NWS_midgame` call and silently feeds it a stale hash code, a wrong-score
bug class this codebase does not currently have. Given this session's two
measured regressions from mechanistically-plausible-looking hoists, a change
whose failure mode is silent wrong scores (not merely a slowdown) needs a
dedicated session to prototype and differentially test, not a report-driven
implementation. Left for a future session; not added to the Rock race list
since it was never built.

### Closed dead end: `eval_sum` reduction splitting

Re-examined from the 2026-12-01 session's finding (splitting `eval_sum`'s
47-term serial add-chain into independent partial sums: `llvm-mca` predicted
a real A53 win, 2.4-7.7% across split factors, but a real A72 *loss*,
2.1-6.2%, worse at every split factor tried). Re-tested against the actual
current `eval_leaf_score`/`search_eval_1` inlined loop body (post this
session's four other changes), not the earlier isolated microbenchmark: the
magnitudes got *larger* in both directions, not smaller, and no stack spills
were found in the hot loop of any variant — the real mechanism is that the
A72 is already at its load-port floor (`Total Cycles` ≈ `Block RThroughput`
in `llvm-mca`'s own model) regardless of add-chain latency, so splitting
can only add register-shuffling cost there, never recover anything. Since
the Rock ships one generic `armv8-a+crc` binary for both clusters (no
per-`TUNE` build exists in production, confirmed in the 2026-11-30 Rock
session), there is no buildable variant that wins on one cluster without
losing on the other. **Closed, not to be re-opened without a different
build-time binary-selection mechanism than exists today.**

## Picking up the 2026-12-02 session's biggest unfinished lead (2026-12-04)

Mid-session, redirected from the pure-speedup track above to finish the
highest-value item on `docs/TODO.md`'s punch list: the move-ordering effort
knobs (`inc_sort_depth`, `movelist_evaluate`'s `sort_depth` clamp), measured
2026-12-02 but not shipped because that session ran out of budget to
reproduce the result or get cachegrind on it. Shipped as commit `5b05595`.
**This is search-altering** (`bench/gate.sh`'s node-count-permissive rules,
not the exact-count gate the rest of this session's commits use).

### The composition question, answered

2026-12-02's own writeup explicitly flagged this as open: "unmeasured:
whether it composes with `USE_IID_NWS`, which reshapes the same part of the
tree." It does compose, but not additively:

| | 2026-12-02 standalone (pre-`USE_IID_NWS` baseline) | 2026-12-04 composed (current HEAD, has `USE_IID_NWS` etc.) |
|---|---:|---:|
| endgame nodes | **-7.58%** | **-3.72%** |
| midgame nodes | +0.41% (a cost) | **-2.18%** (a win) |

Roughly half the endgame win survives composition, and the midgame figure
flips sign entirely, from a small cost to a real win. `USE_IID_NWS` and this
change both prune the same kind of over-deep ordering search, so some of
each one's win is the *other* one's win measured a second time -- expected
once stated this way, not a contradiction.

### Correctness

Both architectures, both gate halves:

* Exact solves (`fforum-1-19.obf`/`fforum-20-39.obf`, `-n 1` and `-n 4`,
  `-l 60`): zero erroneous moves/scores, x86 native and aarch64 under qemu.
  Node counts on these are allowed to move under this gate and did move
  slightly (`fforum-20-39.obf`: 109689796 -> 110619350) -- only the
  score/move correctness is the pass/fail bar here.
* Selective workload (`fforum-40-59.obf -d 60 -selectivity 0`): erroneous
  count unchanged at 2 moves / 7 scores, `bench/gate.sh`'s own documented
  baseline.
* `bench/scores.sh` diff against HEAD on both race workloads at selective
  depth: every per-position score and PV is bit-identical to HEAD on all 20
  positions of each file. This change finds the *same* answers with fewer
  nodes -- not weaker, not stronger, just cheaper.

### Wall-clock, and a cachegrind dead end worth recording

`bench/race.sh`, duplicate-baseline lane both sides, 3 independent sessions
per workload after the host's load average had settled back down (it had
climbed to ~4 earlier in this same session, see the pure-speedup section
above):

| workload | noise floor | effect |
|---|---:|---:|
| endgame `fforum-40-59.obf -d 60`, session 1 | -0.86% | -2.99% / -4.46% |
| endgame, session 2 | -0.49% | -3.62% / -2.82% |
| midgame `bench-midgame.obf -d 22`, session 1 | +0.56% | -2.52% / -1.74% |
| midgame, session 2 | -2.81% | -4.21% / -3.38% |

Consistently beats noise, same direction, both workloads, matching the
node-count deltas above.

### Deterministic instruction counts, and a correction

`valgrind --tool=cachegrind --cache-sim=no`, plain builds of `38364ee`
(before) and `5b05595` (after), `-n 1 -h 21 -selectivity 0`. Midgame run
twice per build; repeats differ by under 100 instructions.

| workload | Ir before | Ir after | Ir | nodes |
|---|---:|---:|---:|---:|
| `bench-midgame -d 22` | 33,034,875,381 | 32,336,064,836 | **-2.12%** | -2.18% |
| `fforum-40-59 -d 60` | 55,268,469,978 | 52,998,307,844 | **-4.11%** | -3.72% |

**Correction: commit `5b05595`'s message (and an earlier version of this
section) reports a 35x run-to-run cachegrind instability. There is none.**
The ~900 M readings passed `-solve ../problem/bench-midgame.obf` from `bin/`,
a file that did not exist at the time, so those runs only loaded the eval
weights, with output redirected to `/dev/null`. The "+8% Ir" reading came
from one of them, and a later PGO-baseline-vs-plain-build comparison was not
like for like either. Lesson: check the solver's node-count line before
reading any valgrind total.

Per-knob split (midgame, same flags): `inc_sort_depth` alone gives about all
of the win (32.32 B); `SORT_DEPTH_MAX=1` alone is flat (33.08 B).

## Wave 3 (2026-12-04): four areas, nothing shipped

Unless marked "verified", numbers are as reported by the investigating agent
and were not reproduced.

* **Lazy / partial move scoring.** No useful safe bound exists
  (`W_MOBILITY` swamps the cheap terms), and cheap-score rank predicts the
  full rank poorly (Spearman 0.32-0.38; true best outside the cheap top 3 in
  28-56% of sampled nodes). Not built.
* **Cheaper approximate ordering terms** (nodes, endgame / midgame):
  truncated mobility fill +13.0% / +0.5%; unweighted real mobility +6.4% /
  +1.9%; corner-only stability +2.3% / +1.3%; unweighted potential mobility
  -0.008% / +0.06% (under 0.1% instructions). A meaningless tie-break
  control moved nodes +1.9% / -0.2%. All rejected.
* **Multi-cut in `NWS_midgame`** (gated on `selectivity < NO_SELECTIVITY`).
  Verified with `M=3, C=2, R=3, MIN_DEPTH=9`: `fforum-40-59 -d 60`
  295,258,637 -> 13,260,429,637 nodes (45x), erroneous scores 7 -> 10;
  exact `fforum-20-39` nodes doubled. Rejected. The agent reported -39% nodes
  for `M=3, C=2` without naming `R`/`MIN_DEPTH` or leaving a log; not
  reproduced, do not rely on it. Prototype not committed.
* **Eval layout and arithmetic.** Merging the small diagonal features into
  pair tables saves 4-8 loads (`llvm-mca` -2% to -8%) but raises A53-geometry
  D1 misses 9-19% and LL misses 7-31%. Wide index loads plus lane extraction
  are no faster on znver2; branchless `eval_scale` is a wash. All rejected.

## Wave 4 and the final build (2026-12-04)

### Wave 4

* **Skipping the hash recompute on `NWS_midgame`'s no-move recursions** (safe
  wrapper/body split, no flag): node-identical, but the best variant is still
  +0.003% Ir on midgame and the ceiling is about 0.01%. Closed. (Agent
  measurement.)
* **Retuning move-ordering weights:** only `W_LOW_PARITY` 8 -> 256 held up
  (shipped, `e4737ba`): -0.5% nodes on endgame sets, answers unchanged. Larger
  combinations that won on the two race workloads lost 2.5-4% on held-out
  midgame positions. A meaningless tie-break control moves node counts by up
  to a few percent, so treat smaller single-workload wins as noise.
* **Compiler flags:** no Makefile change. `-fno-pie -no-pie` gives about -4% Ir
  on x86 but -1.3% / -0.2% on aarch64 with no identified mechanism;
  `-fno-stack-protector` gives -0.2 to -0.8% on both at a hardening cost;
  `-fno-plt`, `-funroll-loops`, `-fipa-pta`, inline limits: nothing on ARM.
  (Agent measurement.)

### `bench-high` caught a regression the race workloads missed

`5b05595` (move-ordering knobs) passed the gate and sped up both race
workloads, but on `bench-high -d 39` the build containing it searched 20% more
nodes and ran 18% slower than the session start. Isolated (table in the
revert's commit message): `inc_sort_depth={0,-1,-2}` is the cause and is
reverted; `SORT_DEPTH_MAX=1` is kept and is a win there. The `5b05595` figures
earlier in this document describe both knobs together and are superseded.
**Check any search-altering change on `bench-high` before shipping it.**

### Final table

x86 gcc PGO, `race.sh`, two lanes each of the session start (`baae5ea`) and
the final build:

| workload | start, best | final, best | time | start nodes | final nodes | noise (start dup) |
|---|---:|---:|---:|---:|---:|---:|
| `fforum-40-59 -d 60`, `-r 8` | 10.555 s | 9.998 / 9.955 s | **-5.3 / -5.7%** | 306676946 | 294702609 | -0.09% |
| `bench-midgame -d 22`, `-r 8` | 5.716 s | 5.626 / 5.647 s | **-1.6 / -1.2%** | 120074368 | 120225684 | +0.16% |
| `bench-high -d 39`, `-r 1` | 280.5 s | 257.6 / 254.1 s | **-8.2 / -9.4%** | 8382146574 | 7753439776 | -0.34% |

The 20% target was not reached. Gate for future work: `fforum-1-19 -n 1 -l 60`
2226972 nodes, `fforum-20-39` 109503399, x86 and aarch64. Per-position scores
and PVs match the session start on the first two workloads; on `bench-high`
they were not compared.
