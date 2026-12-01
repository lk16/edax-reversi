# Sandbox task: disassembly-driven pure speedups

Work on the `disassembly-optimizations` branch. Do not push, do not merge.

Make a breakthrough on the current edax build: a real, measured speedup from
modern (2026) techniques, found by reading the compiled code, that changes
**nothing** about what the search does. If performance converges and no more
major changes are feasible, wrap up; do not chase marginal gains.

## Background

Read `docs/optimization-results.md` (headline, "The clamped corner's own profile",
"Pinning down the clamped corner's low IPC", "Rock session 2026-11-30"),
`docs/TODO.md`, `docs/arm-tuning.md` and `bench/README.md` before starting.

Production: one single-threaded edax (`-n 1 -h 21`) per core, six per board, on an
RK3399 (4x Cortex-A53 + 2x Cortex-A72, ARMv8.0-A, no LSE/dotprod/SVE), gcc + PGO,
`ARCH=armv8-a+crc`. The clamped endgame cells are >90% of production CPU, so the
**endgame solver matters most**; the midgame (pattern evaluator) second. This box is
x86 (AMD EPYC, Zen2) and is a proxy only.

Settled, do not redo: upstream's `4bd04dc` regression (deliberate); `-mtune`/`-mcpu`,
clang, CRC32 choice; leaf-eval cache/layout work and weight-table re-folding (not
cache-bound); THP; the `search_eval_1` independent-scratch revert; the `foreach_empty`
fixed-order scan (`bench/README.md`); the hash bucket-alignment / Zobrist experiments;
the AVX2 gather in `eval_accumulate`. The open Rock races in `docs/TODO.md` stay open.

## The rules

1. **Behaviour must not change. The obf checks must pass** for every change, on x86
   and, for anything that touches code compiled on ARM, on aarch64 under qemu:
   * zero erroneous moves and scores on `problem/fforum-1-19.obf` and
     `problem/fforum-20-39.obf` at `-n 1 -l 60`;
   * node counts identical: 2230985 and 107413861 respectively;
   * identical node counts on both race workloads (below) and identical output on
     `bench-midgame.obf -d 14` (strip timing columns before diffing).
   Any change that moves a node count is rejected, not flagged. Beware `set -e`
   plus a `grep` used for its absence (see `docs/optimization-results.md`).
2. **Every library change must first be discovered and justified by disassembly** of
   the shipped build shape (gcc PGO, `-flto`): `objdump -d` / `aarch64-linux-gnu-objdump
   -d`, `llvm-mca` (`-mtriple=aarch64 -mcpu=cortex-a53`, `cortex-a72`, and x86
   `-mcpu=znver2`, using the lift-to-standalone-TU method from `docs/arm-tuning.md`
   "Verifying in the sandbox"), and callgrind for per-function/per-line attribution.
   Aim at fewer instructions emitted and fewer unnecessary branches on the hot paths
   (`solve_1`..`solve_6`, `flip()`, `count_last_flip()`, `board_get_moves`, hash
   probe/store, `search_eval_1`/`eval_sum`). State in each commit what the
   disassembly showed before and after, for both x86 and aarch64. A win that only
   exists on x86 codegen is worth little: check the A53 output too.
3. **Never hack the benchmarks.** Only change library code in `src/`. Do not touch
   `bench/`, `problem/`, the PGO training workload, the hash size or search options
   to get a number. Every race repeat is a fresh process; nothing may carry state
   between iterations (no persisted caches, no precomputed results keyed on the
   benchmark positions).
4. **Measure with `bench/race.sh` only** (simultaneous, pinned, with a duplicate
   baseline lane for the noise floor; sequential timing is useless here). Workloads:
   endgame `-p problem/fforum-40-59.obf -d 60` (primary) and midgame
   `-p problem/bench-midgame.obf -d 22`; `bench-high` only to confirm a final result.
   Race PGO builds (`make pgo-build`), since that is what ships. qemu timings mean
   nothing: under qemu, check correctness only.

## Step 1: the True Performance Baseline

Before any library change, build the current `HEAD` (x86 PGO, plus a plain non-PGO
build) and race it against a duplicate of itself on both workloads, `-r 5`. Report a
Markdown table: absolute time and nodes per workload, the noise floor between the two
duplicate lanes, and the rows you will compare against. Every later result is
reported as absolute and relative (%) to this baseline in the same table shape.

## Step 2: optimise

Target: **20% faster than the True Performance Baseline on both workloads**, ideally
more, with no significant regression on either. Every change keeps rule 1. Keep each
independent change in its own commit, with its disassembly justification and race
numbers in the message. If a change wins on x86 but its ARM effect cannot be shown in
the sandbox, gate it behind a `DFLAGS` switch where that makes sense and add it to the
Rock race list instead of making it the ARM default.

## Subagents

Spin up **3-7 independent subagents on Sonnet 5.5** (`model: "sonnet"`), each exploring
a distinct, feasible hypothesis for improving performance (and, secondarily, safety and
code quality) of the hot paths above. Give each the rules above, the relevant files and
what is already settled. Instruct them to be **very picky**, and:

* they must **not** run tests, races or benchmarks (they would compete for CPU and
  invalidate the measurements);
* they **may** build to scratch, disassemble, run `llvm-mca` and read compiled binaries;
* they return only their response (hypothesis, disassembly evidence, expected effect on
  x86 and A53/A72, risk to node counts); do not save their transcripts to files.

You run all builds, obf checks and races yourself. When done with your changes, before
handing off, spin the subagents up again to check your implementation against their
hypotheses and ask for further areas of improvement. Iterate until every subagent is
satisfied; a satisfied subagent need not be spun up again.

## Deliverables

* The baseline table and a final table (absolute and relative to baseline, both
  workloads, noise floor), plus `bench-high` confirmation of the final build.
* Commits with disassembly evidence and measurements in the messages; obf checks
  passing on x86 and under qemu for the final build.
* `docs/optimization-results.md` and `docs/TODO.md` updated with what won, what lost
  and why.
* A list of Rock races for the next Rock session, each an exact `bench/race.sh`
  command with the binaries it needs (`bench/pgo-aarch64.sh` builds), kept short
  (`-r 3`, a few minutes each). A Rock race must keep a baseline lane on each cluster,
  compare A72 lanes only within the same race, and swap lanes if an A72 result is
  under ~2%.
