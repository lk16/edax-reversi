/* Enable edax's built-in exact counters WITHOUT editing src/stats.h.
 *
 *   clang ... -include /path/to/bench/statson.h -I<srcdir> all.c
 *
 * -D cannot do this: stats.h unconditionally defines the switches to nothing,
 * and a later definition wins over a -D one (clang warns "macro redefined").
 * Pulling stats.h in first sets its include guard, so every later #include of
 * it is a no-op and these redefinitions survive.  It has to be the first
 * header seen, before hash.h/search.h expand HASH_STATS in their structs.
 */
#include "stats.h"
#undef SEARCH_STATS
#undef HASH_STATS
#undef CUTOFF_STATS
#undef PROBCUT_STATS
#undef SQUARE_STATS
#undef YBWC_STATS
#define SEARCH_STATS(x) x
#define HASH_STATS(x) x
#define CUTOFF_STATS(x) x
#define PROBCUT_STATS(x) x
#define SQUARE_STATS(x) x
#define YBWC_STATS(x) x
