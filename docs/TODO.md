# Follow-ups

Open items from the optimisation work. See `docs/optimization-results.md` for
what was measured and `docs/arm-tuning.md` for the ARM-specific list.

Target workload throughout: one single-threaded edax per core (`-n 1`),
`-h 21`, `-d 32..39 -selectivity 0`, positions with 12-30 discs, six workers
per board, on a Rockchip RK3399 (2x Cortex-A72 + 4x Cortex-A53, ARMv8.0-A, no
LSE, 512 KB L2 on the A53 cluster, no L3).

That grid has two shapes (see the headline of `docs/optimization-results.md`).
In the unclamped *midgame corner* the pattern evaluator is ~74% of the work and
the endgame solver is never entered. In the 12 *clamped* cells
(`depth >= 64 - discs`) the endgame solver is 66% of all nodes. Those cells are
>90% of production CPU. Most of the profiling below was done on the midgame
corner, so read any "share of runtime" figure as a midgame-corner figure unless
it says otherwise.

## Next Rock session: race list

Everything below is sandbox-only evidence (`llvm-mca`, x86 proxy races) for
a change that needs the real hardware to settle. Shipped build for every
binary: `CC=gcc ARCH=armv8-a+crc` (generic tuning — confirmed on the Rock,
no `-mtune`/`-mcpu` choice helps), PGO via `bench/pgo-workload.sh` or
`bench/pgo-aarch64.sh`'s qemu-trained route so results reflect the build
that would actually ship, not a debug build's codegen. Each binary name
below needs `mv`-ing to that name right after its build — `DFLAGS` is not
part of the Makefile's `EXE`, so repeated builds overwrite each other (see
`docs/arm-tuning.md`'s `MOVE_GENERATOR` loop for the pattern). A72 has only
2 cores, so a baseline+challenger pair there can't also carry a duplicate
lane the way the 4 A53 cores can — run each A72 comparison twice with the
two binaries' core assignment swapped, per the rule below.

Rule for all of these, repeated from the brief: keep a baseline lane on
each cluster, compare A72 lanes only within the same race, and swap lanes
if an A72 result is under ~2%.

**1. `search_eval_1` independent-scratch revert** (task 1 —
`docs/optimization-results.md` "The minimal repro"). `llvm-mca` predicts a
small win, bigger on the A72; the only hard measurement so far (x86) says
it loses. Needs the Rock to settle which one applies to ARM.

```sh
# build (from src/, after `make clean` each time):
make pgo-build CC=gcc ARCH=armv8-a+crc && mv ../bin/lEdax-armv8-a+crc ../bin/lEdax-evalbase
make clean
make pgo-build CC=gcc ARCH=armv8-a+crc DFLAGS=-DSEARCH_EVAL_1_INDEPENDENT_SCRATCH=1 && mv ../bin/lEdax-armv8-a+crc ../bin/lEdax-evalindep
cp ../bin/lEdax-evalbase ../bin/lEdax-evalbase-dup
cp ../bin/lEdax-evalindep ../bin/lEdax-evalindep-dup

# A53 (4 cores), both workloads, a few minutes each:
bench/race.sh -d 22 -p problem/bench-midgame.obf -r 3 -c "0 1 2 3" lEdax-evalbase lEdax-evalbase-dup lEdax-evalindep lEdax-evalindep-dup
bench/race.sh -d 60 -p problem/fforum-40-59.obf  -r 3 -c "0 1 2 3" lEdax-evalbase lEdax-evalbase-dup lEdax-evalindep lEdax-evalindep-dup

# A72 (2 cores): run both orderings, both workloads
bench/race.sh -d 22 -p problem/bench-midgame.obf -r 3 -c "4 5" lEdax-evalbase lEdax-evalindep
bench/race.sh -d 22 -p problem/bench-midgame.obf -r 3 -c "4 5" lEdax-evalindep lEdax-evalbase
bench/race.sh -d 60 -p problem/fforum-40-59.obf  -r 3 -c "4 5" lEdax-evalbase lEdax-evalindep
bench/race.sh -d 60 -p problem/fforum-40-59.obf  -r 3 -c "4 5" lEdax-evalindep lEdax-evalbase
```

**2. ~~`COUNT_LAST_FLIP=PLAIN` for the clamped corner~~ — DONE 2026-11-30:**
-1.0% A53 / ~-0.8% A72 endgame, now the ARM default. See
`docs/optimization-results.md` "Rock race: `COUNT_LAST_FLIP=PLAIN`". Note
for #1 and #3: the baseline is now PLAIN, and building with
`DFLAGS=... bench/pgo-aarch64.sh NAME` (qemu-trained, in `edax-sandbox:3`)
needs no Rock build time. Original entry (task 3 —
`docs/optimization-results.md` "Pinning down the clamped corner's low
IPC"). The ARM default (`KINDERGARTEN`) dispatches through a per-square
function-pointer table; `PLAIN` doesn't. `llvm-mca` predicts a large win on
the endgame shape specifically (negligible on the midgame shape, already
known). Node-count-preserving.

```sh
make pgo-build CC=gcc ARCH=armv8-a+crc && mv ../bin/lEdax-armv8-a+crc ../bin/lEdax-clfbase
make clean
make pgo-build CC=gcc ARCH=armv8-a+crc DFLAGS=-DCOUNT_LAST_FLIP=3 && mv ../bin/lEdax-armv8-a+crc ../bin/lEdax-clfplain
cp ../bin/lEdax-clfbase ../bin/lEdax-clfbase-dup
cp ../bin/lEdax-clfplain ../bin/lEdax-clfplain-dup

bench/race.sh -d 60 -p problem/fforum-40-59.obf  -r 3 -c "0 1 2 3" lEdax-clfbase lEdax-clfbase-dup lEdax-clfplain lEdax-clfplain-dup
bench/race.sh -d 22 -p problem/bench-midgame.obf -r 3 -c "0 1 2 3" lEdax-clfbase lEdax-clfbase-dup lEdax-clfplain lEdax-clfplain-dup

bench/race.sh -d 60 -p problem/fforum-40-59.obf -r 3 -c "4 5" lEdax-clfbase lEdax-clfplain
bench/race.sh -d 60 -p problem/fforum-40-59.obf -r 3 -c "4 5" lEdax-clfplain lEdax-clfbase
```

**3. `MOVE_GENERATOR` pre-screen** (task 4 —
`docs/arm-tuning.md` priority 4's "Pre-screened under `llvm-mca`"). Default
(`NEON_BITSCAN`, 14) vs the two `llvm-mca` challengers: `KINDERGARTEN` (1,
largest predicted upside on both clusters) and `NEON_RBIT` (17, best NEON
variant). Author's own A76 ranking put the default first; `llvm-mca` puts
it last among these three on both RK3399 clusters — this is the race that
actually decides it.

```sh
make pgo-build CC=gcc ARCH=armv8-a+crc && mv ../bin/lEdax-armv8-a+crc ../bin/lEdax-mgbase
make clean
make pgo-build CC=gcc ARCH=armv8-a+crc DFLAGS=-DMOVE_GENERATOR=1  && mv ../bin/lEdax-armv8-a+crc ../bin/lEdax-mgkinder
make clean
make pgo-build CC=gcc ARCH=armv8-a+crc DFLAGS=-DMOVE_GENERATOR=17 && mv ../bin/lEdax-armv8-a+crc ../bin/lEdax-mgrbit
cp ../bin/lEdax-mgbase ../bin/lEdax-mgbase-dup

# A53 (4 cores): default gets a duplicate for the noise floor; both challengers in the same race
bench/race.sh -d 60 -p problem/fforum-40-59.obf  -r 3 -c "0 1 2 3" lEdax-mgbase lEdax-mgbase-dup lEdax-mgkinder lEdax-mgrbit
bench/race.sh -d 22 -p problem/bench-midgame.obf -r 3 -c "0 1 2 3" lEdax-mgbase lEdax-mgbase-dup lEdax-mgkinder lEdax-mgrbit

# A72 (2 cores): pairwise, both orderings, both challengers
bench/race.sh -d 60 -p problem/fforum-40-59.obf -r 3 -c "4 5" lEdax-mgbase lEdax-mgkinder
bench/race.sh -d 60 -p problem/fforum-40-59.obf -r 3 -c "4 5" lEdax-mgkinder lEdax-mgbase
bench/race.sh -d 60 -p problem/fforum-40-59.obf -r 3 -c "4 5" lEdax-mgbase lEdax-mgrbit
bench/race.sh -d 60 -p problem/fforum-40-59.obf -r 3 -c "4 5" lEdax-mgrbit lEdax-mgbase
```

Not on this list: the two search-altering hash experiments (bucket-aligned
indexing, Zobrist hash code) are already conclusively settled on x86 —
bucket alignment is a net loss (more nodes, more time), and the Zobrist
implementation measured is deliberately not the fast version, so neither
has anything to gain from Rock time. See
`docs/optimization-results.md`'s "Search-altering hash experiments" if that
changes (e.g. a real incremental Zobrist gets built later).

## Sandbox tooling to add to `.box/Dockerfile`

Ranked by what each would actually unlock. All four are now baked into the
image (`edax-sandbox:2`, plus the aarch64 clang profile runtime in `:3`); the
apt mirrors return 403 inside the sandbox, so anything new has to go there too.

1. **`valgrind`** — the highest-value item, because cachegrind is a *simulator*:
   no privileges, no hardware counters, fully deterministic, and the cache
   geometry is configurable. That means the RK3399's cache hierarchy can be
   modelled directly from this x86 box:

       valgrind --tool=cachegrind --D1=32768,4,64 --LL=524288,16,64 \
                ./lEdax-x86-64-v3 -solve problem/bench-midgame.obf -d 20 ...

   **Demoted.** This was written believing the leaf evaluator was cache-bound.
   It is not: trace-driven simulation over 91.2 M real weight accesses shows
   44.8 of `eval_sum`'s 47 loads hit L1 and a 512 KB-resident table is within
   0.8 ns of an L1-resident one, so the RK3399's L2 is ample and the memory
   term is only ~3.5% of midgame-corner runtime, and the evaluator is largely
   bypassed in the clamped corner (see `docs/optimization-results.md`).
   Cachegrind would still be useful for confirming that on actual RK3399
   geometry and for any future layout work, but it is no longer the critical
   missing measurement. Caveat if used: cachegrind models no hardware
   prefetcher, so absolute miss counts are an upper bound; comparisons between
   variants are still sound.
2. **`linux-perf`** — real hardware counters on x86 (IPC, cache-misses,
   branch-misses, stalled cycles). `/proc/sys/kernel/perf_event_paranoid` is 2
   here, so user-space-only events work without extra capabilities. Needs a
   `linux-perf` build matching the running kernel. Would let the sampling
   profiler in `bench/` be checked against ground truth, and would settle the
   skid problem that made `bench/annotate.py` mislead us once already (see
   "Tried and rejected" in `docs/optimization-results.md`).
3. **`qemu-user-static` + an aarch64 sysroot** — **done, and the gap is closed.**
   The image now has a real `aarch64-linux-gnu-gcc` cross toolchain (with a real
   sysroot, no header shim needed) plus `qemu-aarch64`. Differential-tested
   every previously-unverified ARM path against the x86 reference
   (`fforum-1-19.obf`, `fforum-20-39.obf`, `-n 1 -l 60`, zero erroneous
   moves/scores required): `MOVE_GENERATOR` 1/2/14/15/16/17, `COUNT_LAST_FLIP`
   1/2/3/11/12, and both disabled NEON blocks in `board.c` (`get_stable_edge`,
   `get_full_lines`). **All of them produce node counts identical to x86**
   (2230985 and 107413861) **with zero erroneous moves or scores.** See
   `docs/optimization-results.md` for the full table. `bench/check-aarch64.sh`'s
   glibc-header shim is now redundant for this purpose (real link-and-run beats
   compile-to-object) but is left in place since it is still a valid lighter-weight
   check and nothing asked for its removal.
4. **`gdb`** — low priority for performance work, but worth having the moment a
   wrong-score bug appears, which is exactly when it is most annoying not to
   have it.

Already installed and under-used: **`llvm-mca`**, which models the Cortex-A53
and Cortex-A72 pipelines (`llvm-mca -mtriple=aarch64 -mcpu=cortex-a53`,
verified to report the correct dispatch width of 2 for the A53). This gives
static, cycle-level scheduling analysis of ARM code from this x86 box, which
is the best available substitute for running on the Rock. Worth pointing at
the endgame solver first (`solve_2` alone is 24-31% of clamped-corner samples,
and that corner is >90% of production CPU), then `eval_sum` and the
`search_eval_1` move loop for the midgame corner.

**Resolved.** Feeding raw `objdump` disassembly to `llvm-mca` directly
failed as described (raw hex branch targets, not reassemblable labels) —
the fix was both options named above: lift `solve_1`/`solve_2` into a
standalone freestanding TU (same technique as the NEON flip generators,
compiled through a real `-flto` link so the inlining shape matches the
real binary — verified via `nm`/`objdump` on `lEdax-x86-64-v3` itself), and
write the address-to-label rewrite for when `objdump` output is still what
you have. One wrinkle past what this note anticipated: AArch64 disassembly
uses `#` as the immediate prefix, not a comment marker — the x86-correct
"strip trailing `#...`" step corrupts every ARM immediate; comments there
are `//`. Full writeup, including whether the low IPC transfers to ARM:
`docs/optimization-results.md`, "Pinning down the clamped corner's low
IPC". Short answer: partially — `solve_2`'s own branches cost the same on
x86 and (by construction) ARM, but ARM's *default* `flip()`/
`count_last_flip()` variants add a real indirect-dispatch cost x86's
defaults don't pay at all, which is likely a bigger lever than the
dependency chain itself.

## Upstream's node-count and per-node regressions: both are one commit

Bisected the 101 commits `00f132f..786421f` (production vs current `master`)
on the node count of `bench-midgame.obf` at `-d 14` (expect 8326687 vs
8431422) and `-d 18` (25338342 vs 25533181), gcc, x86 (node counts are
ARM-identical, so this is checkable here). Full details, including the
per-function statistics breakdown and the per-node x86 timing, are in
`docs/optimization-results.md`. Headline:

* **The entire node-count change is in one commit**, `4bd04dc` ("version
  4.6"), Richard Delorme's own squashed 4.5->4.6 release — a single-parent,
  non-merge commit with no finer history available anywhere in this
  repository. All 100 commits after it (`4bd04dc..786421f` inclusive) report
  **exactly** 8431422 nodes at `-d 14` — confirmed by building and running
  *every one* of them, not just bisecting, so this is stronger than a bisect
  result. `git bisect` cannot subdivide `4bd04dc` any further; it is a
  wholesale rewrite of the entire search core (every `#if`-free line of
  `endgame.c`, `hash.c/h`, `midgame.c`, `move.c/h`, `root.c`, `search.c/h`,
  `settings.h`, `ybwc.c` changed), not an isolated bug — flagging it as
  deliberate upstream work, not reverting it.
* **The x86 per-node slowdown is real and also fully inside `4bd04dc`.**
  `race.sh -d 26 -r 3 -c "0 1 2 3"` with a duplicate baseline lane: production
  does ~18.6-18.7 Mnodes/s, `4bd04dc` and `786421f` both do ~18.2-18.3
  Mnodes/s (≈2.6-2.9% fewer nodes/s), and `4bd04dc` vs `786421f` are
  statistically indistinguishable from each other. So on x86 this is *not*
  purely an ARM artifact, though the ARM background numbers (A72 +13.6% time
  for +6% nodes ⇒ roughly +7% per-node; A53 +9.2% for +6% ⇒ roughly +3%)
  suggest there may still be an ARM-specific component on top of this
  portable one, particularly on the A72.
* **Ruled out:** the disabled `#if 0 && USE_AVX2` gather path in
  `eval_accumulate` is not the cause. Re-enabling it (it needs a one-line
  `static const` → `const` fix to even compile under gcc or clang, same
  "not a constant expression" issue noted elsewhere in this file) and racing
  it against the scalar path on this sandbox's host CPU (AMD EPYC, family
  23 = Zen/Zen2, *not* the Zen3 the author tested on) made it **10.6%
  slower**, not faster — confirming the author's own "slower on zen3" code
  comment generalises to this Zen generation too. Correctly disabled; not a
  regression.
* **Tested, not confirmed as the x86 cause.** Built the minimal repro this
  item called for: `search_eval_1`'s move loop patched to write into one
  stack-local `Feature` reused per node, exactly the pre-4.6 "independent
  `Eval Ev;`" shape, gated behind `-DSEARCH_EVAL_1_INDEPENDENT_SCRATCH=1`
  (default 0). Result is the opposite of the hypothesis on x86: the
  independent-scratch version is **consistently slower** (+1.5 to +4.3%
  on the midgame workload, well outside the ~0.2-2% noise floor), so it is
  not the x86 per-node regression's cause after all. `llvm-mca` on the
  NEON path predicts the *opposite* sign on ARM — a small win, bigger on
  the A72 — but far smaller than the background +7%/+3% figures, which
  bundle other effects this one change doesn't touch. Full writeup and the
  exact Rock race to settle the ARM question:
  `docs/optimization-results.md`, "The minimal repro: not the x86 cause,
  ARM still open".

## PGO on the Rock — settled, shipped build identified

**Resolved by the 2026-11-30 Rock session.** PGO is the single biggest win
measured anywhere in this project: gcc + PGO, generic `armv8-a+crc` tuning,
is ~-7% on the A53 endgame shape (>90% of production CPU) and ~-3% on the
midgame shape. clang stays out — it loses the midgame to plain, unPGO'd
gcc, even with clang's own PGO applied. Full numbers:
`docs/optimization-results.md`, "Rock session 2026-11-30".

**The training route to use: qemu, in this sandbox, no Rock time at all.**
`bench/pgo-aarch64.sh` scripts the whole thing — instrumented static
`aarch64-linux-gnu-gcc` build, trained under `qemu-aarch64` on
`bench/pgo-workload.sh`'s three runs (endgame shape weighted heaviest, then
midgame), rebuilt with the profile — and verifies the result under qemu
before handing you a binary (zero erroneous moves/scores, node counts and
move/score choices identical to an x86 build). Measured to match native
Rock training almost exactly (gcc 15 qemu-trained: -3.1/-3.3% midgame,
-7.0/-6.8% endgame; gcc 10 native-trained: -3.5/-3.2%, -6.3/-6.7%).

The clang-profile cross-arch route this section used to describe (train an
x86 clang profile, feed its `.profdata` into an aarch64 clang build) is
superseded by the above and not worth re-measuring: it only ever existed
because the sandbox had no aarch64 gcc, which is no longer true, and it
targets clang, which the Rock session ruled out as the shipping compiler
regardless of training route.

## Deferred optimisations

Measured or analysed but not applied, with the reason.

* **Bucket-aligned hash indexing and Zobrist-style hash code — both
  measured this session, both search-altering, neither adopted.** Bucket
  alignment (`hash_code & hash_mask & ~(HASH_N_WAY-1)`, gated
  `HASH_BUCKET_ALIGNED=1`) makes a probe span exactly 2 cache lines always
  instead of 2.375 on average, but on x86 it's a **net loss**: +2.8% nodes
  and correspondingly worse time on the endgame workload (the clamped
  corner isn't cache-miss bound per this doc's own earlier measurement, so
  there was no cache-miss problem for 2-vs-2.375 lines to fix), no change
  on the midgame workload. A from-scratch Zobrist hash (gated
  `HASH_CODE_ZOBRIST=1`) barely moves the collision pattern either way
  (node counts within 0.03%) — `crc32c_u64` was already distributing about
  as well — and is not the *incremental* version this item originally
  asked for (that needs threading an XOR update through every move-make/
  unmake path, out of scope this session; what's measured is deliberately
  a slower-by-construction from-scratch recompute, used only to answer the
  collision-pattern question). Strength check (erroneous move/score counts
  at a fixed *selective* depth, not an exact solve) found no detectable
  difference for either change, with explicit caveats on what a 39-position
  root-move-only check can and can't show. Full writeup:
  `docs/optimization-results.md`, "Search-altering hash experiments".
* **`madvise(MADV_HUGEPAGE)` / transparent huge pages on the 52.7 MB weight
  table — settled, nothing to do.** Unmeasurable in this sandbox
  (`madvise(MADV_HUGEPAGE)` returns `EINVAL`), and the 2026-11-30 Rock
  session confirmed rock-30's kernel has no
  `/sys/kernel/mm/transparent_hugepage` at all — not a sandbox limitation,
  the actual target has no THP to enable. Dead end on this hardware; drop
  it unless the Rock's kernel config changes.
* **Relaxing the per-node `_Atomic Stop` acquire load** when
  `allow_node_splitting` is false. On ARMv8.0-A that is an `LDAR` per node:
  cheaper than the per-node mutexes already removed, but not free. Needs a
  non-atomic mirror field to do safely.
* **Hoisting the duplicated `search_time(master)`** in
  `search_check_timeout()`. Almost certainly equivalent, but the second read
  happens after a possible `search_adjust_time()`, so reusing the first
  timestamp changes which value is compared against a freshly-raised
  `time.extra`. With ~97% of clock probes already gone the remaining gain is
  noise.
* **Re-folding the weight table to quarter its footprint** (the weights are
  unpacked 4x at load time, 13.3 MB on disk -> 52.7 MB resident, to avoid
  computing a symmetry-folded index). **Do not do this.** It was the obvious
  move while the leaf eval was assumed cache-bound; it is not. Re-folding adds
  a dependent load per feature to save memory that measurement says is not
  costing us — the wrong trade on any core, and especially on an in-order A53.
  Recorded here so nobody re-derives it from the flat profile.

## Known defects not fixed

* The disabled `#if 0 && USE_SIMD && defined(__AVX2__)` block in
  `eval_accumulate` (`src/eval.c`) **does not compile** even on pristine
  upstream: `static const __m256i o[] = { _mm256_set_epi32(...) }` is not a
  constant expression under clang. Pre-existing and unrelated to any change
  here; it just means the commented-out "vectorised version" cannot be
  re-enabled as written.
* `FLIP[]` in the flip generators is non-`const`.
* `x_to_bit(x)` could be a shift rather than a table load, but **not
  globally**: `X_TO_BIT[64..65]` is a deliberate PASS/NOMOVE hack and
  `move.c` takes the array's address. Any such change has to be scoped to call
  sites known to pass a real square.
