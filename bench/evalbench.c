/* Standalone replay benchmark for the leaf evaluator's weight-table accesses,
 * plus the machine constants needed to interpret it.
 *
 * Purpose: decide how much of eval_sum's ~22% of the run is memory stall and
 * how much is load-port throughput, WITHOUT timing two different edax binaries
 * against each other (sequential A/B timing is unusable on this host).
 * Everything here is measured inside one process, with the variants
 * interleaved and the minimum taken over repeats, so neighbour noise inflates
 * individual samples but does not move the minimum much.
 *
 * The trick that isolates memory from work: the weight table is backed by a
 * memfd that is mapped over and over at <alias> KB granularity, so every
 * virtual address is distinct and every index, instruction and address
 * computation is bit-identical to the real run, while the *physical* footprint
 * is only <alias> KB.  alias=4 therefore measures the same eval_sum with its
 * table in L1, alias=0 measures it with the real 55 MB table.  The weight
 * values are garbage in the aliased variants: this program only times, it does
 * not evaluate anything.
 *
 *   evalbench WEIGHTS CAPTURE [n_records] [repeats] [probe_every]
 *
 * WEIGHTS/CAPTURE come from the EDAX_DUMP_WEIGHTS / EDAX_CAPTURE instruments.
 * probe_every injects one 3-line access to a 50 MB array every N evals to
 * emulate the hash-table traffic that the real search interleaves with the
 * evaluator (measured: 60.8M probes per 590M evals, i.e. one per 9.7).
 *
 * Build: clang -O3 -march=x86-64-v3 -o bench/evalbench bench/evalbench.c
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <x86intrin.h>

#define N_PLUS1 226316u
static const uint32_t WOFF[5] = {0, 19683, 78732, 137781, 196830};

/* ---------------- machine constants ---------------- */

static double tsc_hz;

static void measure_tsc_hz(void)
{
	struct timespec t0, t1;
	unsigned aux;
	uint64_t c0 = __rdtscp(&aux), c1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	do { clock_gettime(CLOCK_MONOTONIC, &t1); }
	while ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec) < 2e8);
	c1 = __rdtscp(&aux);
	tsc_hz = (c1 - c0) / (((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / 1e9);
}

/* A dependent add chain runs at exactly 1 per core clock, so timing it with
 * the TSC gives the real core frequency (which is not the TSC frequency when
 * the part boosts or throttles). */
static double measure_core_hz(void)
{
	unsigned aux;
	uint64_t best = ~0ull, i, r;
	volatile uint64_t sink;
	const uint64_t n = 1000000;
	/* many short reps, minimum kept: on a loaded host a long rep is always
	 * interrupted, and the minimum of short reps is the uncontended rate */
	for (r = 0; r < 300; ++r) {
		uint64_t x = 1, c0 = __rdtscp(&aux), c1;
		/* one dependent 1-cycle ALU op per iteration; the loop counter is
		 * independent and dual-issues, so this runs at exactly 1 core clock
		 * per iteration */
		for (i = 0; i < n; ++i) __asm__ volatile("addq $1, %0" : "+r"(x));
		c1 = __rdtscp(&aux);
		sink = x;
		if (c1 - c0 < best) best = c1 - c0;
	}
	(void) sink;
	return tsc_hz * (double) n / best;
}

static double chase(size_t bytes, uint64_t steps)
{
	size_t n = bytes / 64, i;
	uint64_t *m = aligned_alloc(4096, n * 64);
	uint64_t best = ~0ull, r;
	size_t *perm = malloc(n * sizeof *perm);
	unsigned aux;

	for (i = 0; i < n; ++i) perm[i] = i;
	for (i = n - 1; i > 0; --i) { size_t j = rand() % (i + 1), t = perm[i]; perm[i] = perm[j]; perm[j] = t; }
	for (i = 0; i < n; ++i) m[perm[i] * 8] = (uint64_t) &m[perm[(i + 1) % n] * 8];

	for (r = 0; r < 5; ++r) {
		uint64_t *p = m, c0, c1, k;
		c0 = __rdtscp(&aux);
		for (k = 0; k < steps; ++k) p = (uint64_t *) *p;
		c1 = __rdtscp(&aux);
		if ((uintptr_t) p == 1) printf("never\n");
		if (c1 - c0 < best) best = c1 - c0;
	}
	free(perm); free(m);
	return (double) best / steps;      /* TSC ticks per dependent load */
}

/* ---------------- the evaluator under test ---------------- */

__attribute__((noinline))
static int eval_sum(const int16_t *w0, const int16_t *w1, const int16_t *w2,
	const int16_t *w3, const int16_t *w4, const uint16_t *f)
{
	return w0[f[ 0]] + w0[f[ 1]] + w0[f[ 2]] + w0[f[ 3]]
	     + w1[f[ 4]] + w1[f[ 5]] + w1[f[ 6]] + w1[f[ 7]]
	     + w2[f[ 8]] + w2[f[ 9]] + w2[f[10]] + w2[f[11]]
	     + w3[f[12]] + w3[f[13]] + w3[f[14]] + w3[f[15]]
	     + w4[f[16]] + w4[f[17]] + w4[f[18]] + w4[f[19]]
	     + w4[f[20]] + w4[f[21]] + w4[f[22]] + w4[f[23]]
	     + w4[f[24]] + w4[f[25]] + w4[f[26]] + w4[f[27]]
	     + w4[f[28]] + w4[f[29]]
	     + w4[f[30]] + w4[f[31]] + w4[f[32]] + w4[f[33]]
	     + w4[f[34]] + w4[f[35]] + w4[f[36]] + w4[f[37]]
	     + w4[f[38]] + w4[f[39]] + w4[f[40]] + w4[f[41]]
	     + w4[f[42]] + w4[f[43]] + w4[f[44]] + w4[f[45]]
	     + w4[f[46]];
}

#define EV_HUGE ((size_t) -1)      /* real size, but backed by 2 MB pages */

static int16_t *weights_alloc(size_t bytes, size_t win, const char *path)
{
	int16_t *p;
	FILE *f;
	if (win == EV_HUGE) {
		size_t len = (bytes + (2u << 20) - 1) / (2u << 20) * (2u << 20);
		p = mmap(NULL, len, PROT_READ | PROT_WRITE,
			 MAP_PRIVATE | MAP_ANONYMOUS | MAP_HUGETLB, -1, 0);
		if (p == MAP_FAILED) {
			fprintf(stderr, "MAP_HUGETLB failed: need e.g. "
				"sudo sysctl -w vm.nr_hugepages=64\n");
			return NULL;
		}
	} else if (win) {
		size_t off, len = (bytes + win - 1) / win * win;
		int fd = memfd_create("w", 0);
		char *base;
		if (fd < 0 || ftruncate(fd, win)) return NULL;
		base = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (base == MAP_FAILED) return NULL;
		for (off = 0; off < len; off += win)
			if (mmap(base + off, win, PROT_READ | PROT_WRITE,
				 MAP_SHARED | MAP_FIXED, fd, 0) == MAP_FAILED) return NULL;
		p = (int16_t *) base;
	} else {
		p = aligned_alloc(4096, bytes);
	}
	f = fopen(path, "rb");
	if (!f || fread(p, 1, bytes, f) != bytes) { perror(path); exit(1); }
	fclose(f);
	return p;
}

static volatile int sink;
static char *interf;
static uint64_t irng = 12345678901234567ull;

/* mode 0: read the 47 indices straight out of the record array.
 * mode 1: copy the record's 96 bytes to a fixed scratch buffer first and read
 *         the indices from there -- this is what the real search does, because
 *         eval_features_after() stores the child's features and eval_sum()
 *         immediately reloads them one 16-bit word at a time, so every index
 *         load is a store-to-load forward rather than a plain L1 hit.
 * mode 2: do the same copy but still read from the record array, so that the
 *         copy's own cost cancels when mode 2 is subtracted from mode 1. */
static uint16_t ev_scratch[64] __attribute__((aligned(64)));

static double replay(const int16_t *w, const uint16_t *rec, uint64_t n, int probe_every,
	int mode)
{
	uint64_t i, c0, c1;
	unsigned aux;
	int acc = 0;

	c0 = __rdtscp(&aux);
	for (i = 0; i < n; ++i) {
		const uint16_t *r = rec + i * 49;
		const int16_t *w0 = w + 1 + (uint64_t) r[0] * N_PLUS1;
		const uint16_t *fsrc = r + 1;
		if (mode) {
			memcpy(ev_scratch, r + 1, 96);
			if (mode == 1) fsrc = ev_scratch;
		}
		acc += eval_sum(w0, w0 + WOFF[1], w0 + WOFF[2], w0 + WOFF[3],
				w0 + WOFF[4], fsrc);
		if (probe_every && interf && i % (unsigned) probe_every == 0) {
			irng ^= irng << 13; irng ^= irng >> 7; irng ^= irng << 17;
			acc += *(volatile int *) (interf + (irng % (50u << 20) & ~63u));
			acc += *(volatile int *) (interf + ((irng + 64) % (50u << 20) & ~63u));
		}
	}
	c1 = __rdtscp(&aux);
	sink = acc;
	return (double) (c1 - c0) / n;        /* TSC ticks per eval */
}

int main(int argc, char **argv)
{
	const char *wpath = argc > 1 ? argv[1] : "weights.bin";
	const char *cpath = argc > 2 ? argv[2] : "feat.bin";
	uint64_t nrec = argc > 3 ? strtoull(argv[3], NULL, 10) : 100000;
	int repeats = argc > 4 ? atoi(argv[4]) : 7;
	int probe_every = argc > 5 ? atoi(argv[5]) : 0;
	const size_t wbytes = 2u * 61u * (226315u + 2u) * sizeof (int16_t);
	static const size_t alias[] = {4, 64, 512, 8192, 0, EV_HUGE};
	const int n_var = sizeof alias / sizeof *alias;
	int16_t *w[8] = {0};
	uint16_t *rec;
	double best[8], core_hz;
	FILE *f;
	int v, r;

	measure_tsc_hz();
	core_hz = measure_core_hz();
	printf("tsc = %.4f GHz, core = %.4f GHz (dependent add chain)\n",
	       tsc_hz / 1e9, core_hz / 1e9);
	printf("dependent-load latency, ns (core cycles): L1(16K) %.2f (%.1f)  "
	       "L2(256K) %.2f (%.1f)  L3(4M) %.2f (%.1f)  DRAM(256M) %.2f (%.1f)\n",
	       chase(16 << 10, 2000000) * 1e9 / tsc_hz, chase(16 << 10, 2000000) * core_hz / tsc_hz,
	       chase(256 << 10, 2000000) * 1e9 / tsc_hz, chase(256 << 10, 2000000) * core_hz / tsc_hz,
	       chase(4 << 20, 2000000) * 1e9 / tsc_hz, chase(4 << 20, 2000000) * core_hz / tsc_hz,
	       chase(256ull << 20, 500000) * 1e9 / tsc_hz, chase(256ull << 20, 500000) * core_hz / tsc_hz);

	rec = malloc(nrec * 49 * sizeof *rec);
	f = fopen(cpath, "rb");
	if (!f || fread(rec, 49 * sizeof *rec, nrec, f) != nrec) { perror(cpath); return 1; }
	fclose(f);
	if (probe_every) interf = aligned_alloc(4096, 50u << 20), memset(interf, 1, 50u << 20);

	for (v = 0; v < n_var; ++v) {
		w[v] = weights_alloc(wbytes, alias[v] == EV_HUGE ? EV_HUGE : alias[v] * 1024, wpath);
		best[v] = 1e30;
	}
	/* interleave the variants so that a slow patch of host time hits them all */
	for (v = n_var; v < n_var + 2; ++v) best[v] = 1e30;
	for (r = 0; r < repeats; ++r) {
		for (v = 0; v < n_var; ++v) {
			double t;
			if (!w[v]) continue;
			t = replay(w[v], rec, nrec, probe_every, 0);
			if (t < best[v]) best[v] = t;
		}
		/* same real table, features read from a just-stored scratch buffer */
		double t1 = replay(w[n_var - 2], rec, nrec, probe_every, 1);
		double t2 = replay(w[n_var - 2], rec, nrec, probe_every, 2);
		if (t1 < best[n_var]) best[n_var] = t1;
		if (t2 < best[n_var + 1]) best[n_var + 1] = t2;
	}

	printf("\n%llu records, %d repeats, probe every %d evals\n",
	       (unsigned long long) nrec, repeats, probe_every);
	printf("%-22s %10s %10s %10s\n", "weight table", "tsc/eval", "ns/eval", "core cyc");
	for (v = 0; v < n_var + 2; ++v) {
		if (best[v] > 1e29) continue;
		printf("%-22s %10.2f %10.2f %10.1f\n",
		       v == n_var ? "real, f from scratch" : v == n_var + 1 ? "real, copy but f from rec" :
		       alias[v] == EV_HUGE ? "real 55 MB, 2 MB pages" :
		       alias[v] ? (alias[v] >= 1024 ? "aliased 8 MB" :
				  (alias[v] == 4 ? "aliased 4 KB (L1)" :
				   alias[v] == 64 ? "aliased 64 KB (L2)" : "aliased 512 KB (L2)"))
				: "real 55 MB",
		       best[v], best[v] * 1e9 / tsc_hz, best[v] * core_hz / tsc_hz);
	}
	return 0;
}
