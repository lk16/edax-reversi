# Sandbox task: find what upstream cost us on ARM, then optimise further

Work on a new branch from `box-config`. Do not push, do not merge.

## Background (measured 2026-11-28 on a real Rock, rock-30)

Production (flippy workers) runs edax `00f132f` (2024-09-01), built with gcc 12,
`ARCH=arm`. Each worker is one single-threaded edax process (`-n 1 -h 21`) on one
core, six per board. RK3399 = 4x Cortex-A53 @1008 MHz + 2x Cortex-A72 @1512 MHz.

`bench/race.sh -d 26 -r 3 -c "0 1 2 3 4 5"` on `bench-midgame.obf`, gcc 10 builds:

| step | A53 | A72 |
|---|---|---|
| production `00f132f` | 581 s | 245.5 s |
| current `master` `786421f` (= origin/master) | 634 s (+9.2%) | 279 s (+13.6%) |
| `box-config` (our changes on master) | 555 s (-12.5% vs master) | 245 s (-12.1%) |
| net vs production | -3.9% | ~0% |

Two separate upstream effects in the 101 commits `00f132f..786421f`:
1. **Master searches 6% more nodes** (1,100,240,321 vs 1,038,204,395 at `-d 26`).
2. **Master is also slower per node** on ARM.

Our changes recover about 12% on ARM, but upstream's 9-14% loss eats nearly all of
it. Also: clang-16 was ~7% slower than gcc on the A53s, so judge with gcc builds.
ARM node counts equal x86 exactly, so node counts can be checked on x86.

## Task 1: bisect the node-count change (exact, deterministic)

`git bisect` over `00f132f..786421f` on the node count of
`bin/problem/bench-midgame.obf` at a shallow depth (e.g. `-d 14`, where production
gives 8,326,687 and master 8,431,422; confirm at `-d 18` too). Expect more than one
change; bisect each step. Older commits use a different Makefile (`COMP=gcc
ARCH=x64`). For every node-changing commit, report: hash, message, what it changes in
the search, and whether it looks like a deliberate strength trade or an accident.
Do not revert anything that looks deliberate; flag it.

## Task 2: find the per-node slowdown

Compare nodes/s per upstream commit range on x86 (gcc, pinned `taskset`, the
simultaneous `race.sh` protocol, a duplicate baseline lane for the noise floor;
read `bench/README.md` first: sequential timing is useless here). If a range is
slower per node on x86 too, narrow it. If x86 shows nothing, say the slowdown is
likely ARM-specific and list candidate commits for the next Rock session, and use
`llvm-mca -mtriple=aarch64 -mcpu=cortex-a53` on the suspect hot functions.

## Task 3: verify the ARM code paths (now possible)

The image now has an aarch64 cross toolchain and qemu. Build with
`aarch64-linux-gnu-gcc ... -march=armv8-a+crc` and run with
`qemu-aarch64 -L /usr/aarch64-linux-gnu ./bin`. Differential-test node counts and
scores against x86 for `MOVE_GENERATOR` 14-17, `COUNT_LAST_FLIP` 11/12 and the two
disabled NEON blocks in `board.c` (`#elif 0 && ... __ARM_NEON`). qemu timings mean
nothing; correctness only.

## Task 4: further optimisation, profiler-driven

Use the tools now in the image for any new optimisation, not guesswork:
`valgrind --tool=cachegrind` / `callgrind` (deterministic; RK3399 geometry:
`--D1=32768,4,64 --LL=524288,16,64`), `perf` (hardware counters may be blocked in
the VM: check `perf stat -e cycles true`; fall back to `bench/sampler-hr.c`),
`llvm-mca` for A53/A72 scheduling, `gdb`. Prioritise the **endgame solver**: in
the clamped cells (`depth >= 64 - discs`, `bin/problem/bench-high.obf`) it is 66%
of nodes, and those cells are >90% of production CPU. Every change must keep node
counts identical unless explicitly flagged as search-altering.

## Deliverables

Commits with measurements in the messages; update `docs/TODO.md` and
`docs/optimization-results.md` (its "Not done" leaf-eval item at the end is
stale). End with a short list of what needs the next Rock session to measure.
