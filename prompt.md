# Sandbox task: the per-node slowdown, a deployable ARM build, and the endgame solver

Work on a new branch from `box-config`. Do not push, do not merge.

## Background

Production (flippy workers) runs edax `00f132f` (2024-09-01), gcc 12, `ARCH=arm`: one
single-threaded edax (`-n 1 -h 21`) per core, six per board, on an RK3399 (4x
Cortex-A53 @1008 MHz + 2x Cortex-A72 @1512 MHz). The work is `-d 32..39
-selectivity 0` from 12-30 disc positions. The *clamped* cells (`depth >= 64 -
discs`) are exact solves and >90% of production CPU, so the **endgame solver
matters most**. Read `docs/optimization-results.md` (headline, the upstream
regression, "The clamped corner's own profile" and "Rock session 2026-11-30") and
`docs/TODO.md` before starting.

What is settled, do not redo:

* Upstream's +6% nodes and its x86 per-node slowdown (~2.7%) are both entirely inside
  one squashed commit, `4bd04dc` ("version 4.6"). Deliberate; not to be reverted.
* Every ARM code path is verified correct under qemu.
* On the Rock (2026-11-30): gcc + PGO is the build to ship (~-7% A53 endgame, ~-3%
  midgame). No `-mtune` helps; CRC32 is ~2%; clang loses even with PGO. A **gcc 15
  profile trained under qemu matches native PGO**, so ARM PGO builds can be made
  entirely here.
* Leaf-eval layout/cache work is a dead end (not cache-bound). Re-measuring the 6/833
  cross-arch PGO mismatch and the gcc `-mcpu` spill check are obsolete.

Measurement rules: `bench/race.sh` only (simultaneous, pinned, with a duplicate
baseline lane for the noise floor; sequential timing is useless here, see
`bench/README.md`). Short workloads: endgame `-p problem/fforum-40-59.obf -d 60`
(stand-in for `bench-high -d 39`, validated: same PGO response) and midgame
`bench-midgame.obf -d 22`; use `bench-high` only to confirm a final result. qemu
timings mean nothing: under qemu, check correctness only. Node counts are identical
on x86 and ARM. Every change keeps node counts identical unless flagged
search-altering.

## Task 1: is the per-node slowdown the in-place eval in `search_eval_1`? (sandbox)

`4bd04dc` switched `search_eval_1` from building an independent local `Eval` copy
per candidate move to mutating and restoring the shared `search->eval` in place
(`eval_update`/`eval_accumulate`/`eval_restore`). `perf stat` showed fewer
instructions per node but ~22% lower IPC, with flat cache and branch misses, i.e.
dependency-chain shaped. Test it: patch just that loop back to an independent copy
per move, keeping the rest of the new API; check node counts are unchanged; race
against the current build on both workloads. If it wins, keep it. Either way, use
`llvm-mca -mcpu=cortex-a53` / `cortex-a72` on both versions of the loop, to predict
whether the effect is larger on ARM (the Rock suggested ~+7% per node on the A72
vs ~+3% on the A53). Produce the exact Rock race command that would confirm it.

## Task 2: a deployable ARM build (sandbox)

Turn the gcc 15 static PGO build into a script, e.g. `bench/pgo-aarch64.sh`: build
instrumented with `aarch64-linux-gnu-gcc` (same flags as the Makefile's gcc
`optimize` build, `-march=armv8-a+crc`, `-static`, `-fprofile-generate=DIR
-fprofile-update=single`), train under `qemu-aarch64` on the same three runs as
`bench/pgo-workload.sh`, rebuild with `-fprofile-use=DIR -fprofile-correction`. The
throwaway version of this is reproduced at the end of this file. Then verify the
result under qemu: zero erroneous moves or scores on `fforum-1-19` and
`fforum-20-39` at `-n 1 -l 60`, node counts equal to the x86 build, and identical
output to the x86 build on `bench-midgame.obf -d 14`. Record its sha256. Do not
deploy anything; the deploy decision is the user's.

## Task 3: why the clamped corner has low IPC (sandbox)

The endgame solver runs at IPC 1.47 vs ~2.0 in the midgame (x86); `solve_2` alone is
~24% of clamped-corner samples.

* **callgrind** on `bench-high.obf` (or one position of it) for exact
  per-function and per-line attribution of `solve_2`..`solve_6`, `flip()` and
  `count_last_flip()`.
* **llvm-mca**: lift `solve_1`/`solve_2` (and `count_last_flip`) into a standalone
  freestanding C file the way `docs/arm-tuning.md` "Verifying in the sandbox"
  section 2 does for the NEON flip generators, then run `llvm-mca
  -mtriple=aarch64 -mcpu=cortex-a53`, `-mcpu=cortex-a72` and an x86
  `-mcpu=znver2` model on it. (Feeding objdump output to llvm-mca failed: its
  branch targets are raw addresses.) Find the critical dependency chain and say
  whether it carries over to ARM.
* If that points at a change that keeps node counts identical, implement it and
  race it on the endgame workload (x86), then add it to the Rock list.

## Task 4: pre-screen `MOVE_GENERATOR` variants for the A53 (partial: Rock ranks)

All six ARM variants are verified correct. Only the Rock can rank them, so here just
narrow the field: `llvm-mca` on each variant's `flip()` for cortex-a53 and
cortex-a72, and pick at most three for one Rock race (the current default as
baseline). Note that the author's ranking was measured on an A76.

## Task 5: the two search-altering hash changes (partial)

* Bucket-aligned hash indexing (`hash_code & hash_mask & ~3ull`, so a 4-way bucket
  spans 2 cache lines, not 2.375 on average).
* A Zobrist-style incrementally updated hash code instead of two `crc32c_u64` per
  call to `board_get_hash_code()`.

Both change which positions collide in the table, so node counts change. Measure
here: node counts and race time on both workloads (x86). Speed per node is not the
metric: total time to finish the same search is. Strength: there is no network,
so no cutechess or opening books from outside. Propose and run the cheapest
credible check you can do with the sandbox's own tools (e.g. erroneous move and
score counts on the `fforum` sets at fixed selective depth, or edax self-play if
it can be driven between two binaries), and say how much it can and cannot show.
Keep these on a separate commit, clearly flagged search-altering.

## Task 6: clean up the docs (sandbox)

`docs/arm-tuning.md` is stale: it says there is no aarch64 gcc and that tuning, PGO
and gcc are unmeasured; its summary table should now say what the Rock showed.
Prune `docs/TODO.md` of settled items (huge pages: rock-30's kernel has no THP;
cross-arch PGO mismatch; the `-mcpu` spill) and fold in this session's results.

## Deliverables

Commits with measurements in the messages. End with the list of Rock races the
next Rock session should run, each as an exact `bench/race.sh` command with the
binaries it needs, kept short (the workloads above, `-r 3`, a few minutes each).
A Rock race must keep a baseline lane on each cluster, compare A72 lanes only
within the same race, and swap lanes if an A72 result is under ~2%.

### Reference: the throwaway gcc 15 PGO build (run inside the sandbox image)

    cd src
    CC=aarch64-linux-gnu-gcc
    F="-std=c17 -W -Wall -Wextra -pipe -D_GNU_SOURCE=1 -Ofast -fwhole-program -flto=auto
       -fomit-frame-pointer -DNDEBUG -march=armv8-a+crc -static"
    $CC $F -fprofile-generate=/tmp/pgo15 -fprofile-update=single all.c -o ../bin/a64 -lm -lrt -lpthread
    cd ../bin
    for a in "problem/fforum-20-39.obf" "problem/fforum-1-19.obf" \
             "problem/bench-midgame.obf -d 22 -selectivity 0 -h 21"; do
        qemu-aarch64 ./a64 -solve $a -n 1 -l 60 >/dev/null
    done
    cd ../src
    $CC $F -fprofile-use=/tmp/pgo15 -fprofile-correction -Wno-missing-profile all.c \
        -o ../bin/a64 -lm -lrt -lpthread
