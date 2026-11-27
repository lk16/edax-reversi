/* Tiny LD_PRELOAD sampling profiler.
 *
 * The sandbox has no perf, gdb or valgrind, and -pg would need an un-inlined
 * build whose profile no longer resembles the -O3 -flto binary we actually
 * ship.  So: ITIMER_PROF ticks, record the interrupted PC, dump
 * "offset-in-main-executable" samples at exit and symbolise them offline.
 *
 *   clang -shared -fPIC -O2 -o sampler.so sampler.c
 *   SAMPLES=/tmp/s.txt LD_PRELOAD=./sampler.so ./lEdax-... ...
 */
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>
#include <sys/time.h>
#include <link.h>

#define MAX_SAMPLES (1 << 22)

static unsigned long *samples;
static volatile size_t n_samples;
static unsigned long main_base;

static void on_prof(int sig, siginfo_t *si, void *uc)
{
	(void)sig; (void)si;
	unsigned long pc = (unsigned long)((ucontext_t *)uc)->uc_mcontext.gregs[REG_RIP];
	size_t i = n_samples;
	if (i < MAX_SAMPLES) {
		samples[i] = pc >= main_base ? pc - main_base : pc;
		n_samples = i + 1;
	}
}

/* The first entry dl_iterate_phdr reports is the main executable. */
static int first_object(struct dl_phdr_info *info, size_t size, void *data)
{
	(void)size;
	*(unsigned long *)data = (unsigned long)info->dlpi_addr;
	return 1;
}

__attribute__((constructor)) static void start_sampling(void)
{
	struct sigaction sa;
	struct itimerval it;

	samples = malloc(MAX_SAMPLES * sizeof *samples);
	if (!samples) return;
	dl_iterate_phdr(first_object, &main_base);

	memset(&sa, 0, sizeof sa);
	sa.sa_sigaction = on_prof;
	sa.sa_flags = SA_SIGINFO | SA_RESTART;
	sigaction(SIGPROF, &sa, NULL);

	it.it_interval.tv_sec = 0;
	it.it_interval.tv_usec = 1000;   /* 1 kHz of CPU time */
	it.it_value = it.it_interval;
	setitimer(ITIMER_PROF, &it, NULL);
}

__attribute__((destructor)) static void stop_sampling(void)
{
	struct itimerval off;
	const char *path = getenv("SAMPLES");
	FILE *f;
	size_t i, n = n_samples;

	memset(&off, 0, sizeof off);
	setitimer(ITIMER_PROF, &off, NULL);
	if (!path || !samples) return;
	f = fopen(path, "w");
	if (!f) return;
	for (i = 0; i < n; ++i) fprintf(f, "%lx\n", samples[i]);
	fclose(f);
}
