/* Higher-resolution variant of sampler.c.
 *
 * sampler.c asks ITIMER_PROF for 1 kHz but this kernel only delivers CPU-time
 * timer signals on the scheduler tick: measured 250-258 Hz, i.e. a quarter of
 * the sample budget you think you are getting (15 100 samples over 59 s of CPU
 * at -d 26, not 59 000).  A POSIX timer on CLOCK_MONOTONIC is backed by an
 * hrtimer and does deliver: measured 5 319 Hz at 200 us and 20 424 Hz at 50 us
 * on this box.  For a CPU-bound process that is nearly the same thing as
 * CPU-time sampling -- a signal is only handled while the process runs, and a
 * backlog is coalesced into one delivery rather than being misattributed --
 * so this is a strictly better profile for the same run, with error bars
 * sqrt(20) times tighter.
 *
 *   clang -shared -fPIC -O2 -o bench/sampler-hr.so bench/sampler-hr.c -lrt
 *   SAMPLES=/tmp/s.txt SAMPLE_US=200 LD_PRELOAD=bench/sampler-hr.so ./lEdax-...
 *
 * Symbolise with the same bench/symbolise.py / bench/annotate.py.
 */
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>
#include <time.h>
#include <link.h>

#define MAX_SAMPLES (1 << 24)

static unsigned long *samples;
static volatile size_t n_samples;
static unsigned long main_base;

static void on_tick(int sig, siginfo_t *si, void *uc)
{
	(void)sig; (void)si;
	unsigned long pc = (unsigned long)((ucontext_t *)uc)->uc_mcontext.gregs[REG_RIP];
	size_t i = n_samples;
	if (i < MAX_SAMPLES) {
		samples[i] = pc >= main_base ? pc - main_base : pc;
		n_samples = i + 1;
	}
}

static int first_object(struct dl_phdr_info *info, size_t size, void *data)
{
	(void)size;
	*(unsigned long *)data = (unsigned long)info->dlpi_addr;
	return 1;
}

__attribute__((constructor)) static void start_sampling(void)
{
	struct sigaction sa;
	struct sigevent se;
	struct itimerspec it;
	timer_t timer;
	const char *us_env = getenv("SAMPLE_US");
	long us = us_env ? atol(us_env) : 200;

	samples = malloc((size_t)MAX_SAMPLES * sizeof *samples);
	if (!samples) return;
	dl_iterate_phdr(first_object, &main_base);

	memset(&sa, 0, sizeof sa);
	sa.sa_sigaction = on_tick;
	sa.sa_flags = SA_SIGINFO | SA_RESTART;
	sigaction(SIGRTMIN, &sa, NULL);

	memset(&se, 0, sizeof se);
	se.sigev_notify = SIGEV_SIGNAL;
	se.sigev_signo = SIGRTMIN;
	if (timer_create(CLOCK_MONOTONIC, &se, &timer)) return;

	it.it_interval.tv_sec = 0;
	it.it_interval.tv_nsec = us * 1000;
	it.it_value = it.it_interval;
	timer_settime(timer, 0, &it, NULL);
}

__attribute__((destructor)) static void stop_sampling(void)
{
	const char *path = getenv("SAMPLES");
	FILE *f;
	size_t i, n = n_samples;

	if (!path || !samples) return;
	f = fopen(path, "w");
	if (!f) return;
	for (i = 0; i < n; ++i) fprintf(f, "%lx\n", samples[i]);
	fclose(f);
}
