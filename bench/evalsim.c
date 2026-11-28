/* Trace-driven cache simulation of the leaf evaluator's weight-table accesses.
 *
 * Why this exists: the sampling profiler says eval_sum is ~22% of the run, but
 * it cannot say whether that is 47 cheap L1 hits or 47 DRAM round trips, and
 * timing experiments on this host are swamped by neighbour noise.  A trace is
 * immune to both problems: given the exact address stream, the miss counts are
 * arithmetic, not measurement.
 *
 * Input is a capture of real (ply, colour, 48 feature indices) records taken
 * from a live search (see the EDAX_CAPTURE instrument in the report), replayed
 * through the real EVAL_WEIGHT layout:
 *
 *     EVAL_WEIGHT[ply][player] = eval_weight + 1 + (2*ply+player)*(N+1)
 *     w0 = base, w1 = base+19683, w2 = base+78732, w3 = base+137781,
 *     w4 = base+196830            (WEIGHT_OFFSET in eval.c)
 *     f[0..3] -> w0, f[4..7] -> w1, f[8..11] -> w2, f[12..15] -> w3,
 *     f[16..46] -> w4
 *
 * Usage: evalsim CAPTURE [l3_mb] [probe_every] [max_records]
 *   l3_mb        L3 size to simulate (16 = whole chip, 4 = one core's share
 *                when all four cores run a worker, which is production)
 *   probe_every  inject one 50 MB hash-table probe (3 lines) every N evals,
 *                0 to disable.  The real search does 60.8M probes per 590M
 *                evals = one per 9.7.
 *
 * Build: clang -O2 -o bench/evalsim bench/evalsim.c
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define N_WEIGHT_PLUS1 226316u          /* EVAL_N_WEIGHT + 1 */
#define LINE 64
#define LINE_SHIFT 6

static const uint32_t WOFF[5] = {0, 19683, 78732, 137781, 196830};
static const int GROUP[47] = {
	0,0,0,0, 1,1,1,1, 2,2,2,2, 3,3,3,3,
	4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,
	4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4
};

/* A set-associative LRU cache over 64-byte lines. */
typedef struct {
	uint64_t *tag;      /* line address, ~0 = invalid */
	uint8_t *age;
	uint32_t sets, ways;
	uint64_t hits, misses;
	const char *name;
} Cache;

static void cache_init(Cache *c, const char *name, size_t bytes, uint32_t ways)
{
	c->name = name;
	c->ways = ways;
	c->sets = bytes / (LINE * ways);
	c->tag = malloc((size_t) c->sets * ways * sizeof *c->tag);
	c->age = calloc((size_t) c->sets * ways, 1);
	memset(c->tag, 0xff, (size_t) c->sets * ways * sizeof *c->tag);
	c->hits = c->misses = 0;
}

/* returns 1 on hit */
static inline int cache_access(Cache *c, uint64_t line)
{
	uint32_t set = (uint32_t) (line & (c->sets - 1));
	uint64_t *tag = c->tag + (size_t) set * c->ways;
	uint8_t *age = c->age + (size_t) set * c->ways;
	uint32_t i, victim = 0;
	uint8_t oldest = 0;

	for (i = 0; i < c->ways; ++i)
		if (tag[i] == line) {
			for (uint32_t j = 0; j < c->ways; ++j) if (age[j] < age[i]) ++age[j];
			age[i] = 0;
			++c->hits;
			return 1;
		}
	for (i = 0; i < c->ways; ++i)
		if (age[i] >= oldest) { oldest = age[i]; victim = i; }
	for (i = 0; i < c->ways; ++i) if (age[i] < 255) ++age[i];
	tag[victim] = line;
	age[victim] = 0;
	++c->misses;
	return 0;
}

static uint64_t rng = 88172645463325252ull;
static inline uint64_t xr(void)
{
	rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
	return rng;
}

int main(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : "feat.bin";
	double l3_mb = argc > 2 ? atof(argv[2]) : 16.0;
	int probe_every = argc > 3 ? atoi(argv[3]) : 0;
	uint64_t max_rec = argc > 4 ? strtoull(argv[4], NULL, 10) : 0;
	/* The capture is made of windows of <window> consecutive evals taken every
	 * 300th window, so ~6M real evals separate one window from the next.  Those
	 * would have recycled the caches completely, so invalidate at each window
	 * boundary rather than crediting the trace with reuse that cannot happen.
	 * Pass 0 to keep the caches warm across windows (optimistic bound). */
	uint64_t window = argc > 5 ? strtoull(argv[5], NULL, 10) : 20000;
	Cache l1, l2, l3;
	FILE *f = fopen(path, "rb");
	uint16_t rec[49];
	uint64_t n = 0, acc = 0;
	uint64_t hash_lines = 0;
	/* st[class][level]: 0 = weight stream, 1 = hash stream; level 0/1/2 = hit
	 * in L1/L2/L3, level 3 = all the way to DRAM. */
	uint64_t st[2][4] = {{0}};
	uint64_t sg[5][4] = {{0}};   /* same, split by weight block w0..w4 */
	const uint64_t hash_bytes = 50ull << 20;

	if (!f) { perror(path); return 1; }
	cache_init(&l1, "L1", 32 << 10, 8);
	cache_init(&l2, "L2", 512 << 10, 8);
	cache_init(&l3, "L3", (size_t) (l3_mb * (1 << 20)), 16);

	while (fread(rec, sizeof rec, 1, f) == 1) {
		uint64_t base = 1 + (uint64_t) rec[0] * N_WEIGHT_PLUS1;
		for (int i = 0; i < 47; ++i) {
			uint64_t idx = base + WOFF[GROUP[i]] + rec[1 + i];
			uint64_t line = (idx * 2) >> LINE_SHIFT;
			++acc;
			int g = GROUP[i];
			if (cache_access(&l1, line)) { ++st[0][0]; ++sg[g][0]; continue; }
			if (cache_access(&l2, line)) { ++st[0][1]; ++sg[g][1]; continue; }
			if (cache_access(&l3, line)) { ++st[0][2]; ++sg[g][2]; }
			else { ++st[0][3]; ++sg[g][3]; }
		}
		++n;
		if (window && n % window == 0) {
			memset(l1.tag, 0xff, (size_t) l1.sets * l1.ways * sizeof *l1.tag);
			memset(l2.tag, 0xff, (size_t) l2.sets * l2.ways * sizeof *l2.tag);
			memset(l3.tag, 0xff, (size_t) l3.sets * l3.ways * sizeof *l3.tag);
		}
		if (probe_every && n % (unsigned) probe_every == 0) {
			/* a hash probe: 3 consecutive lines somewhere in 50 MB, plus the
			 * write-back of the stored entry.  Tagged into the same caches so
			 * that it evicts weight lines exactly as the real one does. */
			uint64_t off = (xr() % hash_bytes) >> LINE_SHIFT;
			for (int k = 0; k < 3; ++k) {
				uint64_t line = (1ull << 40) + off + k;   /* disjoint region */
				++hash_lines;
				if (cache_access(&l1, line)) { ++st[1][0]; continue; }
				if (cache_access(&l2, line)) { ++st[1][1]; continue; }
				if (cache_access(&l3, line)) ++st[1][2]; else ++st[1][3];
			}
		}
		if (max_rec && n >= max_rec) break;
	}
	fclose(f);

	printf("records            = %llu   (weight accesses = %llu, hash lines = %llu)\n",
	       (unsigned long long) n, (unsigned long long) acc,
	       (unsigned long long) hash_lines);
	printf("L3 simulated       = %.1f MB   hash probe every %d evals   flush every %llu\n",
	       l3_mb, probe_every, (unsigned long long) window);
	printf("per eval, weight stream (47 loads):\n");
	printf("  L1 hit           = %7.3f\n", (double) st[0][0] / n);
	printf("  L2 hit           = %7.3f\n", (double) st[0][1] / n);
	printf("  L3 hit           = %7.3f\n", (double) st[0][2] / n);
	printf("  DRAM             = %7.3f\n", (double) st[0][3] / n);
	if (hash_lines) {
		printf("hash stream (%.3f lines per eval): L1 %.3f L2 %.3f L3 %.3f DRAM %.3f\n",
		       (double) hash_lines / n, (double) st[1][0] / n, (double) st[1][1] / n,
		       (double) st[1][2] / n, (double) st[1][3] / n);
	}
	printf("per eval by weight block (loads/eval, then misses/eval):\n");
	for (int g = 0; g < 5; ++g) {
		static const char *desc[5] = {"w0 19683w  38KB x4 loads",
			"w1 59049w 115KB x4 loads", "w2 59049w 115KB x4 loads",
			"w3 59049w 115KB x4 loads", "w4 29485w  58KB x31 loads"};
		double tot = (double) (sg[g][0] + sg[g][1] + sg[g][2] + sg[g][3]) / n;
		printf("  %s: %5.2f loads  L1miss %6.4f  L2miss %6.4f  DRAM %6.4f\n",
		       desc[g], tot, (double) (sg[g][1] + sg[g][2] + sg[g][3]) / n,
		       (double) (sg[g][2] + sg[g][3]) / n, (double) sg[g][3] / n);
	}
	(void) l1; (void) l2; (void) l3;
	return 0;
}
