/**
 * @file settings.h
 *
 * Various macro / constants to control algorithm usage.
 *
 * @date 1998 - 2026
 * @author Richard Delorme
 * @version 4.7
 */


#ifndef EDAX_SETTINGS_H
#define EDAX_SETTINGS_H

#include <stdbool.h>

/**
 * @brief The list of move generators
 *
 * x86-64 code tested on an AMD Ryzen 9 5950x @ 4.0 Ghz using the command "-bench 20 -n 1 -q"
 * ARM code has been tested on a rpi 5 @ 2.7 Ghz
 */
// standard C only                         // x86-64-v3 | v2        |  ARM neon
#define MOVE_GENERATOR_KINDERGARTEN   1    // 56.8 Mnps | 53.9 Mnps | 33.9 Mnps
#define MOVE_GENERATOR_ROXANE         2    // 53.0 Mnps | 46.6      | 34.7 Mnps

// simd for X86-64
// need sse support                        // v3        | v2
#define MOVE_GENERATOR_CARRY_64       3    // 60.0 Mnps | 55.9*
#define MOVE_GENERATOR_BITSCAN        4    // 59.8 Mnps | 55.1
#define MOVE_GENERATOR_SSE            5    // 54.4 Mnps | 51.4
#define MOVE_GENERATOR_SSE_BITSCAN    6    // 57.4 Mnps | 41.7
// need avx2 support
#define MOVE_GENERATOR_AVX_ACEPCK     7    // 64.3 Mnps *
#define MOVE_GENERATOR_AVX_CVTPS      8    // 58.8 Mnps
#define MOVE_GENERATOR_AVX_LZCNT      9    // 63.0 Mnps
#define MOVE_GENERATOR_AVX_PPFILL    10    // 64.0 Mnps
#define MOVE_GENERATOR_AVX_PPSEQ     11    // 61.2 Mnps
// need fast bmi2 support
#define MOVE_GENERATOR_BMI2          12    // 62.4 Mnps
// need avx512 support
#define MOVE_GENERATOR_AVX512CD      13    // untested (unsupported on Zen 3 cpus)
// ARM64                                   // ARM neon
#define MOVE_GENERATOR_NEON_BITSCAN  14    // 37.7 Mnps *
#define MOVE_GENERATOR_NEON_LZCNT    15    // 32.8 Mnps
#define MOVE_GENERATOR_NEON_PPFILL   16    // 31.9 Mnps
#define MOVE_GENERATOR_NEON_RBIT     17    // 33.1 Mnps
#define MOVE_GENERATOR_SVE_LZCNT     19    // untested

// standard C                              // x86-64-v3 | v2      | ARM neon
#define COUNT_LAST_FLIP_KINDERGARTEN  1    // 61.8 Mnps | 52.7    | 37.7
#define COUNT_LAST_FLIP_CARRY_64      2    // 61.5 Mnps | 53.2    | 37.6
#define COUNT_LAST_FLIP_PLAIN         3    // 63.5 Mnps | 55.5    | 33.7
// simd for x86-64
// need sse
#define COUNT_LAST_FLIP_SSE           4    // 63.0 Mnps | 56.4 *
#define COUNT_LAST_FLIP_LZCNT         5    // 61.9 Mnps | 54.5
#define COUNT_LAST_FLIP_BITSCAN       6    // 61.6 Mnps | 53.30
// need avx2
#define COUNT_LAST_FLIP_AVX_PPFILL    7    // 61.7 Mnps
#define COUNT_LAST_FLIP_BMI2          8    // 64.1 Mnps *
#define COUNT_LAST_FLIP_BMI           9    // 60.8 Mnps
// need avx512
#define COUNT_LAST_FLIP_AVX512CD     10    // untested (unsupported on Zen 3 cpus)
// ARM64 neon
#define COUNT_LAST_FLIP_NEON         11    // 36.6
#define COUNT_LAST_FLIP_NEON_VADDVQ  12    // 36.7
#define COUNT_LAST_FLIP_SVE_LZCNT    13    // untested (unsupported on ARM-cortex-A76)

/**
 * @brief aarch64: the ARM defaults above dispatch through function pointers.
 *
 * The Mnps figures in the two tables above were measured on a Raspberry Pi 5,
 * i.e. a Cortex-A76: 4-wide out-of-order, 64 KB L1I, with a real
 * indirect-branch target predictor.  Both ARM defaults that won there,
 * MOVE_GENERATOR_NEON_BITSCAN and COUNT_LAST_FLIP_KINDERGARTEN, are the
 * variants built out of 64 (resp. 65) per-square leaf functions reached through
 * a function-pointer table -- FLIP[x](P, O) and last_flip[x](P).  They win on a
 * core that predicts those indirect branches and has the I-cache to hold all
 * the leaves, because the per-square masks then cost nothing: they are
 * immediates in each leaf.
 *
 * Neither premise holds on a Cortex-A53 (in-order, 2-wide, 32 KB L1I, no
 * indirect-target predictor beyond the BTB), which is four of the six cores on
 * an RK3399.  There, every such call is a likely pipeline flush, and the
 * "immediates are free" argument is weaker on A64 anyway: materialising one
 * arbitrary 64-bit mask takes four instructions (mov + 3 movk), so a
 * KINDERGARTEN leaf such as count_last_flip_E4 is 34 instructions of which 12
 * are just building its three masks.
 *
 * Measured on the -O3 aarch64 object (-march=armv8-a+crc), counting indirect
 * calls in solve_2, which is the hottest function in an exact endgame solve:
 *
 *   COUNT_LAST_FLIP  MOVE_GENERATOR     .text   solve_2   blr in solve_2
 *   KINDERGARTEN     NEON_BITSCAN      395828      1300     24   <- defaults
 *   CARRY_64         NEON_BITSCAN      396104      1300     24
 *   NEON             NEON_BITSCAN      390012      2872      6
 *   NEON_VADDVQ      NEON_BITSCAN      389868      2728      6
 *   PLAIN            NEON_BITSCAN      388088       536      6
 *   KINDERGARTEN     NEON_PPFILL       392416      2476     18
 *   KINDERGARTEN     NEON_RBIT         382244      2192     18
 *   PLAIN            NEON_PPFILL       384676      1712      0
 *   PLAIN            NEON_RBIT         374508      1432      0
 *
 * and the table footprint each COUNT_LAST_FLIP variant puts in L1D, which is
 * also only 32 KB on an A53 and is shared with the hash table and the eval
 * weights:
 *
 *   variant        leaf code   tables   tables are
 *   KINDERGARTEN        7388     2568   COUNT_FLIP 2048 + last_flip 520 (.data!)
 *   CARRY_64            7664     1800   six tables 1280 + last_flip 520
 *   PLAIN                  0     3072   COUNT_FLIP 2048 + mask_d 1024
 *   NEON                   0     4096   COUNT_FLIP 2048 + mask_dvhd 2048
 *   NEON_VADDVQ            0     4096   COUNT_FLIP 2048 + mask_dvhd 2048
 *
 * So on an A53 the trade is the other way round from the A76: PLAIN has 1 KB
 * more table but no leaf code at all, no indirect call, and a solve_2 that is
 * 2.4x smaller.  Note also that last_flip[] and FLIP[] are *not* const, so they
 * live in writable .data and are relocated at load time.
 *
 * Raced on the RK3399 (2026-11-30, gcc 15 + qemu-trained PGO, armv8-a+crc,
 * fforum-40-59 -d 60): PLAIN is -1.0% on the A53 and ~-0.8% on the A72,
 * node counts identical, no effect on the midgame shape.  Real but far below
 * the llvm-mca prediction, so the ARM COUNT_LAST_FLIP default is now PLAIN.
 * MOVE_GENERATOR is still untested on the target; race it with -D, e.g.
 *
 *   DFLAGS=-DMOVE_GENERATOR=17 bench/pgo-aarch64.sh lEdax-mgrbit
 *
 * and bench/race.sh on an exact endgame workload (see the note on
 * DEPTH_MIDGAME_TO_ENDGAME below for why -d 32 is the wrong instrument).
 */

/**move generation. */
#ifndef MOVE_GENERATOR
	#ifdef __AVX512__
		#define MOVE_GENERATOR MOVE_GENERATOR_AVX512CD
	#elif defined __AVX2__
		#define MOVE_GENERATOR MOVE_GENERATOR_AVX_ACEPCK
	#elif defined __SSE2__
		#define MOVE_GENERATOR MOVE_GENERATOR_CARRY_64
	#elif defined __ARM_NEON
		#define MOVE_GENERATOR MOVE_GENERATOR_NEON_BITSCAN
	#else
		#define MOVE_GENERATOR MOVE_GENERATOR_KINDERGARTEN
	#endif
#endif

#ifndef COUNT_LAST_FLIP
	#if defined(__BMI2__) && !defined(SLOW_BMI2)
		#define COUNT_LAST_FLIP COUNT_LAST_FLIP_BMI2
	#elif defined(__SSE__)
		#define COUNT_LAST_FLIP COUNT_LAST_FLIP_SSE
	#elif defined __ARM_NEON
		#define COUNT_LAST_FLIP COUNT_LAST_FLIP_PLAIN	// RK3399: -1.0% A53 / ~-0.8% A72 endgame vs KINDERGARTEN
	#else
		#define COUNT_LAST_FLIP COUNT_LAST_FLIP_PLAIN
	#endif
#endif

/** SIMD usage */
#ifndef USE_SIMD
	#define USE_SIMD true
#endif

/** CRC32c from hardware usage */
#ifndef USE_CRC32C
	#define USE_CRC32C true
#endif

/** aarch64: fuse get_moves() with get_potential_moves() (experimental).
 *
 * x86 has had a fused get_moves_and_potential() for years; ARM has not, so
 * move.c's movelist_evaluate_fast() masks the opponent bitboard for its
 * potential-mobility term and then calls get_moves(), whose NEON path
 * recomputes the identical AND on the identical register, with no sharing
 * because it is a real call rather than an inlined site.
 *
 * Off by default, and ARM-only: x86 is unaffected either way.  The *correctness*
 * question that blocked this for two sessions is settled -- fusing requires
 * get_moves's vertical and diagonal masks to be tightened to match
 * get_potential_moves's, and a 35,006,761-case differential test (exhaustive
 * single-bit, structured edge cases, 35 M random disjoint and non-disjoint
 * pairs) found zero mismatches against both the current formulation and x86's
 * AVX2 one.  The *performance* question is not: llvm-mca puts the fused caller
 * plus callee at 354 vs 395 cycles on a Cortex-A53 (-10%) and 222 vs 223 on a
 * Cortex-A72 (a wash), while the raw instruction count at the hottest call site
 * is an exact wash (164 vs 164), so the A53 upside rests entirely on the
 * model's ILP-packing claim being true of real silicon.  This project has three
 * logged cases of that kind of claim measuring as a regression, so it ships
 * gated and goes on the Rock race list instead of becoming the ARM default.
 */
#ifndef GET_MOVES_FUSE_NEON
	#define GET_MOVES_FUSE_NEON 0
#endif

/** aarch64: use the scalar SWAR popcount instead of the NEON round trip.
 *
 * bit_count() is called on essentially every mobility, stability and disc-count
 * computation (193 sites in the shipped ARM binary).  See the comment in
 * bit.c's bit_count_64() for the full evidence: ARMv8.0-A has no scalar
 * popcount, so __builtin_popcountll() becomes fmov/CNT/ADDV/fmov, and llvm-mca
 * puts the scalar SWAR sequence ahead on both RK3399 clusters (A53 14 vs 25
 * cycles, A72 18 vs 20) while shrinking .text by 752 bytes.  Off by default
 * because that is a static model's claim about real silicon; on the Rock race
 * list.  x86 is unaffected (the guard is aarch64-only).
 */
#ifndef BIT_COUNT_SWAR_AARCH64
	#define BIT_COUNT_SWAR_AARCH64 0
#endif

/** SOLID usage (off by default) */
#ifndef USE_SOLID
	#define USE_SOLID false
#endif

/** Depth to use Solid heuristics */
#ifndef SOLID_DEPTH
	#define SOLID_DEPTH 9
#endif

/** transposition cutoff usage. */
#ifndef USE_TC
	#define USE_TC true
#endif

/** stability cutoff usage. */
#ifndef USE_SC
	#define USE_SC true
#endif

/** enhanced transposition cutoff usage. */
#ifndef USE_ETC
	#define USE_ETC true
#endif

/** enhanced transposition cutoff inside NWS_local_endgame().
 *
 * USE_ETC above only reaches NWS_midgame(); the endgame node functions never
 * did ETC at all.  This one probes the thread-local table (2^10 entries,
 * 24 KB, L1-resident) for each child of a local-endgame node.
 *
 * MEASURED AND REJECTED 2026-12-02, kept here with its numbers so nobody
 * re-derives it: it does cut the tree (-1.91% nodes on fforum-40-59 -d 60,
 * -3.00%/-2.58% on the two exact gate files) but the probes cost more than the
 * nodes they save -- callgrind says +1.05% instructions executed -- and timing
 * came out inside the noise floor on x86 (+0.48%, serial paired ratio).  The
 * nodes it removes are the cheap ones at the bottom of the tree; what it adds
 * is a child-board build plus a CRC plus a probe at every move of every
 * local-endgame node.  An in-order A53 weights instruction count more heavily
 * than this box does, so the ARM verdict is, if anything, worse.  Against the
 * *main* table the same idea is worse still (-0.24% nodes for +18% probes into
 * a 200 MB table).  See docs/optimization-results.md.
 */
#ifndef USE_ETC_LOCAL_ENDGAME
	#define USE_ETC_LOCAL_ENDGAME 0
#endif

/** probcut usage. */
#ifndef USE_PROBCUT
	#define USE_PROBCUT true
#endif

/** Use recursive probcut */
#ifndef USE_RECURSIVE_PROBCUT
	#define USE_RECURSIVE_PROBCUT true
#endif

/** limit recursive probcut level */
#define LIMIT_RECURSIVE_PROBCUT(x) x

/** kogge-stone parallel prefix algorithm usage.
 *  0 -> none, 1 -> move generator, 2 -> stability, 3 -> both.
 */
#ifndef KOGGE_STONE
	#define KOGGE_STONE 2
#endif

/** 1 stage parallel prefix algorithm usage.
 *  0 -> none, 1 -> move generator, 2 -> stability, 3 -> both.
 */
#ifndef PARALLEL_PREFIX
	#define PARALLEL_PREFIX 1
#endif

#if (KOGGE_STONE & PARALLEL_PREFIX)
	#error "usage of 2 incompatible algorithms"
#endif

/** Internal Iterative Deepening.
 *
 * On since 2026-12-02.  At a PV node with no transposition-table entry,
 * PVS_midgame runs a reduced-depth search first and orders the move list from
 * its result.  Upstream ships this off; measured on the production-shaped
 * workload it is the largest single win found in the 2026-12-02 session:
 *
 *   endgame fforum-40-59 -d 60    nodes -2.84%   Ir -1.86%   time -2.52% (sem 0.90%)
 *   midgame bench-midgame -d 22   nodes +1.57%   Ir +1.60%   time +1.72% (sem 1.34%)
 *
 * (all against the same build with IID off, i.e. after SORT_ALPHA_DELTA=2).
 * It is a real trade, not a free win: the probe costs more than it saves when
 * the search is far from an exact solve, which is the midgame workload's
 * shape.  The clamped/exact-solve corner is >90% of production CPU, so the
 * production-weighted figure is about -2%, and that is why this is on.  Turn
 * it off with -DUSE_IID=false if a load is midgame-dominated.
 * Cache behaviour is close to neutral (cachegrind, A53 geometry: endgame D1
 * -0.1%, LLd -0.4% vs IID off), unlike the hash-boundary knobs measured in the
 * same session -- see docs/optimization-results.md.
 */
#ifndef USE_IID
	#define USE_IID true
#endif

/** Depth reduction of the IID probe at nodes where depth != n_empties.
 *
 * PVS_midgame's IID block uses `depth - ITERATIVE_MIN_EMPTIES` when
 * depth == n_empties (the final, full-depth pass) and `depth - this` otherwise
 * -- i.e. for every warm-up iteration of the iterative-deepening ladder, which
 * is where essentially all of IID's measured effect lives.  At 2 the probe is
 * nearly a full re-search; a larger reduction is cheaper per node but orders
 * less well.  Swept 2026-12-02 against IID-off, endgame/midgame instructions:
 * 1 -> -2.36%/+1.97%, 2 -> -1.86%/+1.60%, 3 and 4 lose the win entirely
 * (+0.47% and +0.11% nodes).  1 and 2 are too close to separate on this x86
 * proxy, so the default stays at upstream's hardcoded 2 and 1 is on the Rock
 * race list.
 */
#ifndef IID_DEPTH_REDUCTION
	#define IID_DEPTH_REDUCTION 2
#endif

/** Internal Iterative Deepening at null-window nodes as well.
 *
 * Upstream's IID (and USE_IID above) only fires in PVS_midgame, i.e. at PV
 * nodes, which are a vanishing fraction of the tree; NWS_midgame handles the
 * bulk of it and orders its move list from whatever the transposition table
 * happens to hold.  This gates a reduced-depth null-window probe there too,
 * for nodes with no stored move and depth >= IID_NWS_MIN_DEPTH.
 *
 * ON since 2026-12-02, and the largest win of that session by a wide margin
 * (endgame nodes -11.4%, instructions -6.5%; midgame nodes -4.7%,
 * instructions -4.7%; D1 misses -5.1% and LL data misses -4.8% on the midgame
 * shape).  Unlike USE_IID above it is a win on *both* workloads, and strength
 * is untouched: the selective endgame workload gets the same 7 positions wrong
 * as before, with the same scores -- only two PV tails differ.  The probe is
 * run at selectivity 0 and its
 * result is only used for ordering, so this is correctness-safe (the stored
 * entry records its own selectivity, so search_TC_NWS will not take a cutoff
 * from it that it is not entitled to) -- it just does not pay.
 */
#ifndef USE_IID_NWS
	#define USE_IID_NWS 1
#endif

/** Minimum depth for the null-window IID probe above. */
#ifndef IID_NWS_MIN_DEPTH
	#define IID_NWS_MIN_DEPTH 8
#endif

/** Use previous search result */
#ifndef USE_PREVIOUS_SEARCH
	#define USE_PREVIOUS_SEARCH true
#endif

/** Hash-n-way. */
#ifndef HASH_N_WAY
	#define HASH_N_WAY 4
#endif

/** PV extension (solve PV alone sooner) */
#ifndef USE_PV_EXTENSION
	#define USE_PV_EXTENSION true
#endif

/** Thread local hash table size */
#ifndef THREAD_LOCAL_HASH_SIZE
	#define THREAD_LOCAL_HASH_SIZE 10
#endif

/** Swith from endgame to shallow search (faster but less node efficient) at this depth. */
#ifndef DEPTH_TO_SHALLOW_SEARCH
	#define DEPTH_TO_SHALLOW_SEARCH 6
#endif

/** Switch from midgame to endgame search (faster but less node efficient) at this depth. */
#ifndef DEPTH_TO_LOCAL_ENDGAME
	#define DEPTH_TO_LOCAL_ENDGAME 10
#endif

/**
 * Switch from midgame to endgame search (faster but less node efficient) at
 * this depth.
 *
 * The condition at the one call site, midgame.c's NWS_midgame, is
 * `n_empties <= depth && depth < DEPTH_MIDGAME_TO_ENDGAME`, and every ply
 * decrements both n_empties and depth.  So whether a fixed-depth search ever
 * reaches endgame.c at all is decided at the root, by whether the requested
 * depth is at least n_empties:
 *
 *  * `options.depth >= n_empties`: root.c's iterative_deepening clamps
 *    `search->depth = end = search->n_empties`, so n_empties == depth holds at
 *    every ply and the whole sub-tree below 15 empties is the exact solver.
 *    Measured on one 30-disc position at `-d 39 -selectivity 0`: edax reports
 *    the search as 34@73%, and about half the samples land in endgame.c.
 *
 *  * `options.depth < n_empties`: the gap n_empties - depth never closes, so
 *    `n_empties <= depth` is never satisfied and the exact solver is reached
 *    only down the thin PV-extension spine (midgame.c's USE_PV_EXTENSION jump
 *    to `depth = n_empties`).  Measured on 12-16 disc positions at `-d 32`:
 *    endgame.c is entered exactly zero times.  On 26-30 disc positions at
 *    `-d 32` it is 0.34% of samples.
 *
 * This matters when benchmarking: a `-d 32` run over 12-30 disc positions does
 * not exercise the endgame solver, and a `-d 39` run over the same positions
 * exercises it heavily for the 26+ disc ones and not at all for the rest.
 */
#ifndef DEPTH_MIDGAME_TO_ENDGAME
	#define DEPTH_MIDGAME_TO_ENDGAME 15
#endif

/** Switch from midgame result (evaluated score) to endgame result (exact score) at this number of empties. */
#ifndef ITERATIVE_MIN_EMPTIES
	#define ITERATIVE_MIN_EMPTIES 10
#endif

/** Store bestmoves in the pv_hash up to this height. */
#ifndef PV_HASH_HEIGHT
	#define PV_HASH_HEIGHT 5
#endif

/** Try ETC down to this depth. */
#ifndef ETC_MIN_DEPTH
	#define ETC_MIN_DEPTH 5
#endif

/** bound for usefull move sorting.
 *
 * move.c's movelist_evaluate() orders moves with a shallow sub-search
 * (search_eval_1/2, PVS_shallow) run at `MAX(SCORE_MIN, alpha - this)`.  The
 * delta buys ordering information about moves that are a little worse than
 * alpha, at the cost of a wider -- hence more expensive, and less
 * discriminating -- probe window.
 *
 * Swept 2026-12-02 (0/2/4/6/8/16/32) on both benchmark workloads: monotone in
 * the large, below 8 better and above 8 worse on *both* workloads
 * independently, with the minimum at 2-4.  At 2: -0.94% nodes on the endgame
 * workload and -0.99% on the midgame one, -0.96%/-0.91% instructions
 * (callgrind), -1.5% D1 and -0.4% LL misses (cachegrind, A53 geometry), and
 * -1.63%/-0.50% wall time (bench/paired.sh -r 12, sem 0.89%/1.22%).  Strictly
 * better on every instrument measured; see docs/optimization-results.md.
 *
 * sort_alpha only ever feeds a move-ordering bonus, never a real alpha/beta
 * bound, so this cannot make an exact search inexact.
 */
#ifndef SORT_ALPHA_DELTA
	#define SORT_ALPHA_DELTA 2
#endif

/*
 * movelist_evaluate()'s move-ordering effort clamp. sort_depth>=3 runs a real
 * PVS_shallow() alpha-beta sub-search purely to score one move for ordering;
 * clamping it away is a node-count win, not just a cost win, because deeper
 * ordering search is itself nodes spent. Swept 2026-12-02: 6 (upstream) -> 2
 * is endgame nodes -3.81%/Ir -4.27%, midgame -0.21%; -> 1 is endgame
 * -6.87%/Ir -7.12%, midgame +0.42%; -> 0 is endgame -4.34%, midgame +0.80%.
 * 1 is the sweep's own choice -- the best endgame number with a midgame cost
 * still an order of magnitude under the endgame win, and composed with the
 * `inc_sort_depth` change above (SORT_DEPTH_MAX 1 + inc_sort_depth
 * {0,-1,-2}) the combination measured endgame nodes -7.58%/Ir -7.75% versus
 * either alone. bench/gate.sh clean (fforum-1-19 bit-identical at 2243787
 * nodes exact; selective workload still exactly 7 erroneous). See
 * docs/optimization-results.md, "move-ordering effort knobs", reproduced and
 * shipped 2026-12-04 (the 2026-12-02 session measured but ran out of budget
 * to ship it, pending reproduction and cachegrind data).
 */
#ifndef SORT_DEPTH_MAX
	#define SORT_DEPTH_MAX 1
#endif

/** Try Node splitting (for parallel search) down to that depth. */
#ifndef SPLIT_MIN_DEPTH
	#define SPLIT_MIN_DEPTH 8
#endif

/** Stop Node splitting (for parallel search) when few move remains.  */
#ifndef SPLIT_MIN_MOVES_TODO
	#define SPLIT_MIN_MOVES_TODO 4
#endif

/** Stop Node splitting (for parallel search) after a few splitting.  */
#ifndef SPLIT_MAX_SLAVES
	#define SPLIT_MAX_SLAVES 3
#endif

/** Number of searched nodes between two clock probes in search_check_timeout().
 *
 * search_check_timeout() runs at the top of every NWS_midgame()/PVS_midgame()
 * call; reading the clock there (clock_gettime) costs much more than the rest
 * of the check. real_clock() only has a 1 ms resolution and the allotted times
 * it is compared against are expressed in ms (with a 10 ms safety margin in
 * search_adjust_time()), so probing it once every few hundred microseconds of
 * search is plenty. 1024 nodes is ~50 us at 20 Mnps and ~200 us at 5 Mnps,
 * i.e. well below the existing timing granularity (which is already much
 * coarser than that, since no check at all happens inside an endgame subtree).
 * Must be > 0.
 */
#ifndef TIME_CHECK_NODES
	#define TIME_CHECK_NODES 1024
#endif

/** Branching factor (to adjust alloted time). */
#define BRANCHING_FACTOR 2.0

/** Parallelisable work. */
#define SMP_W 49.0

/** Critical time. */
#define SMP_C 1.0

/** Fast perft */
#define  FAST_PERFT true

/** multi_pv depth */
#ifndef MULTIPV_DEPTH
	#define MULTIPV_DEPTH 10
#endif

#endif /* EDAX_SETTINGS_H */
