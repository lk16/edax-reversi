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

**Tried and not yet working:** extracting `solve_2`'s own disassembly from a
`BUILD=profile` (`-O2 -fno-inline-functions`, no LTO) aarch64 object via
`aarch64-linux-gnu-objdump` and feeding it to `llvm-mca` directly. The
disassembly comes out fine, but its branch targets are raw hex addresses
(`b.eq 2eec4`), not reassemblable labels, so `llvm-mca` can't take it as-is.
Either patch the targets into local labels (`sed` can do it: the targets are
exactly the hex numbers that also appear as `<addr>:` lines in the same
listing) or — better — lift `solve_1`/`solve_2` into a standalone freestanding
TU the way `docs/arm-tuning.md`'s "Verifying in the sandbox" section 2 does
for the NEON flip generators, so the compiler controls real basic blocks
instead of us reverse-engineering them from a listing. Next session: do that
lift, then run `llvm-mca -mtriple=aarch64 -mcpu=cortex-a53` (and `-a72`) on it
and compare against an x86 Zen `-mcpu=` model of the same function to see
whether the clamped corner's low IPC (measured 1.47 on x86 Zen, against ~2.0
in the midgame corner — see "The clamped corner's own profile" in
`docs/optimization-results.md`) is a latency-chain property of
`flip()`/`count_last_flip()` that transfers to ARM, or an x86-specific
scheduling artifact.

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
* **Likely locus, not proven:** `perf stat` on production vs `786421f` at
  `-d 26` shows master doing ~19.5% *fewer* instructions per node but with
  IPC down ~22% and L1-dcache-misses and branch-misses both *flat or better*
  per node — i.e. not a cache or branch-prediction regression, but something
  latency/dependency-chain shaped. The leading suspect is `search_eval_1`'s
  conversion from building an independent local `Eval` copy per candidate
  move (old) to mutating-and-restoring the shared `search->eval` in place
  (`eval_update`/`eval_accumulate`/`eval_restore`, new), which serialises
  what used to be independent per-move work. Not confirmed with a minimal
  repro inside the time available — next session, construct one (patch just
  that loop to use an independent local copy again, keeping everything else
  on the new API, and re-race) before trusting this story further.

## PGO on the Rock

PGO is the largest single win measured and needs no code review. In the
midgame corner it is -4.9% on top of the source changes (-12.72% cumulative at
`-d 32`). In the clamped corner it brings the final build to -7.91% (range -5.8
to -9.6) at `-d 39`. `bench/pgo-workload.sh` trains on both shapes of the real
workload rather than on the Makefile's mix of `-bench`, an exact endgame solve
and book autoplay. Its endgame shape runs first and is weighted heaviest
(fforum-20-39 and fforum-1-19), followed by `bench-midgame.obf` at `-d 22`.

Two routes, and the cheap one probably suffices:

* **Native on the Rock.** Run `bench/pgo-workload.sh armv8-a+crc` there.
  Strictly the most accurate, because it profiles every function including the
  NEON-only ones. Slow: the training run is a search, and the Rock is perhaps
  5-8x slower than the dev box. The endgame runs are fixed-cost exact
  solves. If time is short, lower the midgame run's `-d 22`: it is set that low
  purely for speed, and it exercises the same code paths.
* **Train on x86, build on ARM — verified to work.** A clang profile records
  branch and call frequencies keyed by function, and this search is
  deterministic: node counts are bit-identical between the x86 and ARM builds,
  so the same positions take the same branches. Measured: feeding the
  x86-generated `.profdata` into an aarch64 compile reports only **6 of 833
  functions mismatched**, and **355 of 749** common text symbols change under
  it, including every hot search function (`search_eval_1`, `search_eval_2`,
  `NWS_shallow`, `NWS_midgame`, `hash_get`, `movelist_sort`, `hash_store`,
  `search_ETC_NWS`, `solve_3`).

      # on the dev box
      bench/pgo-workload.sh x86-64-v3          # leaves src/edax-workload.profdata
      # on the Rock, same source tree, same clang major version
      make build ARCH=armv8-a+crc \
           DFLAGS="-fprofile-instr-use=/path/to/edax-workload.profdata \
                   -Wno-profile-instr-out-of-date"

  What the 6 mismatches cost: they are exactly the functions with
  arch-divergent `#ifdef` bodies — `get_moves`, `eval_update` and
  `movelist_evaluate_fast` were measured as unchanged in size under the
  cross-arch profile, i.e. they keep correct code but lose layout tuning.
  `movelist_evaluate_fast` is 4.2% of runtime, the other two are small and
  mostly straight-line, so the loss is probably minor — but that is an
  estimate, not a measurement. Native training covers them; this route does
  not.

  Requires the same source tree and the same clang major version on both
  sides, or the mismatch count will climb.

* **Train on ARM under qemu, in the sandbox — now possible (`edax-sandbox:3`).**
  The image carries clang's aarch64 profile runtime, so
  `clang --target=aarch64-linux-gnu -fprofile-instr-generate` links and the
  instrumented binary trains under `qemu-aarch64` (verified: a short
  `fforum-1-19` run gives a mergeable `.profdata`). Profile counts are exact
  under emulation, so this should cover the 6 arch-divergent functions the x86
  profile misses, without spending Rock time on training. Same clang-major
  caveat when building with it on the Rock. For gcc (preferred on the Rock):
  the cross gcc 15 ships `libgcov` and a static `libc.a`, so
  `-fprofile-generate`/`-fprofile-use` plus `-static` gives a binary built and
  trained here that runs on the Rock regardless of its glibc. `.gcda` files are
  tied to the gcc version, so they can't be fed to the Rock's gcc 10.

  Caveat: the 6/833 and 355/749 figures were measured (`7f07d60`) before
  `bench/pgo-workload.sh` gained its endgame training runs (`001fc77`), and
  before solve_5/solve_6 existed. Re-measure them with the current script
  before relying on them.

## Deferred optimisations

Measured or analysed but not applied, with the reason.

* **Bucket-aligned hash indexing** (`hash_code & hash_mask & ~3ull`). A 4-way
  bucket is 96 bytes at an arbitrary multiple-of-24 offset, so it spans 3
  cache lines for 3 of the 8 possible alignments (2.375 on average). Aligning
  the bucket base makes it exactly 2 always, with no extra memory and only 2
  prefetches needed instead of 3. Changes the entry-to-bucket mapping, so node
  counts change: belongs with the search-altering experiments and must be
  measured for playing strength as well as speed.
* **`madvise(MADV_HUGEPAGE)` on the 52.7 MB weight table.** 47 random accesses
  across a 452 KB slice touch ~110 4 KB pages, far beyond any L1 TLB, so huge
  pages should help. Unmeasurable in this sandbox: `madvise(MADV_HUGEPAGE)`
  returns `EINVAL` and `/proc/meminfo` reports no `AnonHugePages`. On the Rock,
  try `echo always > /sys/kernel/mm/transparent_hugepage/enabled` first — it
  needs no code change at all.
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
* **Zobrist-style incrementally-updatable hash code.** `board_get_hash_code()`
  calls `crc32c_u64` twice per call at essentially every node; a Zobrist hash
  would make that nearly free. It changes which positions collide in the
  table, so node counts change — search-altering, needs a strength check.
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
