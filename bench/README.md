# Benchmark harness

Tuning target: one single-threaded edax process per core, `-h 21`, selective
midgame search `-d 32..39 -selectivity 0` (73%) from positions with 12-30
discs.  Nothing shipped in `bin/problem/` covers that range (the stock files
all sit at 34-58 discs, i.e. the endgame end), so the set is generated.

* `genbench.py OUT [SEED] [GAMES]` - play pseudo-random games from the start
  position and emit positions at disc counts 12,14,...,30.  The checked-in set
  is `bin/problem/bench-midgame.obf` (`genbench.py ... 20261127 20`).
* `run.sh BINARY [REPEATS] [PROBLEM]` - time the set at `-d 32 -selectivity 0
  -n 1 -h 21` and print the node count.  Node counts are deterministic at
  `-n 1`, so an unchanged node count is the proof that a change is a pure
  speedup rather than a change to what the search does.
* `sampler.c` + `symbolise.py` + `annotate.py` - a 1 kHz ITIMER_PROF sampling
  profiler usable via `LD_PRELOAD`, because this box has no perf, gdb or
  valgrind.  Build with
  `clang -shared -fPIC -O2 -o bench/sampler.so bench/sampler.c`, then
  `SAMPLES=s.txt LD_PRELOAD=bench/sampler.so ./lEdax-... -solve ...` and
  `python3 bench/symbolise.py bin/lEdax-... s.txt`.

## Measurement method, and why it is this one

Sequential A/B timing does not work on a shared host.  Six repeats of the
*same* binary over the same 1.1 G-node workload spread 10-18% (one binary ran
54.7 s and 64.6 s), which is wider than the differences being measured, and
the minimum kept moving as repeats were added -- so it had not converged.

`race.sh` therefore runs every binary *at the same time*, one per core, and
compares each one's own CPU time.  They share whatever the host is doing, so
the comparison stays valid even when the absolute numbers do not reproduce.
This also mirrors production, which is one single-threaded worker per core.

Always include the baseline twice under two names.  Two copies of the same
binary racing each other measure the protocol's noise floor directly: at
`-d 26` they came out 0.04% apart, which is what makes a 5% difference
elsewhere in the same table believable.

## Things that were tried and made it slower

* **Replacing the `foreach_empty` linked-list walk in `search_eval_1` /
  `search_eval_2` with a scan of the fixed square order testing the move
  bitboard.**  This is order-preserving and therefore pure (node counts were
  identical), and the instruction-level profile appeared to blame 12.7% of
  `search_eval_1` on the list walk and its mask test.  Measured: **4.8%
  slower**, consistently, in all five repeats.  The list only holds the empty
  squares while the fixed order has to be scanned to the last legal move, and
  the next-pointer load latency was already hidden behind the loop body
  (`board_get_move` plus a 47-weight eval).  The profile samples sitting on
  those instructions were skid, not stall cost.
