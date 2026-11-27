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
