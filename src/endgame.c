/**
 * @file endgame.c
 *
 * Search near the end of the game.
 *
 * @date 1998 - 2026
 * @author Richard Delorme
 * @author Toshihiko Okuhara
 * @version 4.7
 */


#include "search.h"

#include "bit.h"
#include "const.h"
#include "hash.h"
#include "settings.h"
#include "stats.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

#if COUNT_LAST_FLIP == COUNT_LAST_FLIP_KINDERGARTEN
	#include "count_last_flip_kindergarten.c"
#elif COUNT_LAST_FLIP == COUNT_LAST_FLIP_PLAIN
	#include "count_last_flip_plain.c"
#elif COUNT_LAST_FLIP == COUNT_LAST_FLIP_AVX512CD
	#include "count_last_flip_avx512cd.c"
#elif COUNT_LAST_FLIP == COUNT_LAST_FLIP_AVX_PPFILL
	#include "count_last_flip_avx_ppfill.c"
#elif COUNT_LAST_FLIP == COUNT_LAST_FLIP_BITSCAN
	#include "count_last_flip_bitscan.c"
#elif COUNT_LAST_FLIP == COUNT_LAST_FLIP_BMI2
	#include "count_last_flip_bmi2.c"
#elif COUNT_LAST_FLIP == COUNT_LAST_FLIP_BMI
	#include "count_last_flip_bmi.c"
#elif COUNT_LAST_FLIP == COUNT_LAST_FLIP_CARRY_64
	#include "count_last_flip_carry_64.c"
#elif COUNT_LAST_FLIP == COUNT_LAST_FLIP_LZCNT
	#include "count_last_flip_lzcnt.c"
#elif COUNT_LAST_FLIP == COUNT_LAST_FLIP_SSE
	#include "count_last_flip_sse.c"
#elif COUNT_LAST_FLIP == COUNT_LAST_FLIP_NEON
	#include "count_last_flip_neon.c"
#elif COUNT_LAST_FLIP == COUNT_LAST_FLIP_NEON_VADDVQ
	#include "count_last_flip_neon.c"
#elif COUNT_LAST_FLIP == COUNT_LAST_FLIP_SVE_LZCNT
	#include "count_last_flip_sve_lzcnt.c"
#else
	#error "You need to provide a file to compute which flipped discs to count"
#endif

/**
 * @brief Get the final score.
 *
 * Get the final score, when no move can be made.
 *
 * @param player player's discs.
 * @param n_empties Number of empty squares remaining on the board.
 * @return The final score, as a disc difference.
 */
static inline int solve(const uint64_t player, const int n_empties)
{
	int score = bit_count(player) * 2 - SCORE_MAX;	// score in case opponent wins, ie diff < 0 => score == diff - n_empies
	int diff = score + n_empties;		// => diff

	SEARCH_STATS(++statistics.n_solve);

	if (diff == 0) score = diff; // draw score == 0
	else if (diff > 0) score = diff + n_empties; // player wins.

	return score;
}

/**
 * @brief Get the final score.
 *
 * Get the final score, when no move can be made.
 *
 * @param search Search.
 * @return The final score, as a disc difference.
 */
int search_solve(const Search *search)
{
	return solve(search->board.player, search->n_empties);
}

/**
 * @brief Get the final score.
 *
 * Get the final score, when the board is full.
 *
 * @param board Board.
 * @return The final score, as a disc difference.
 */
static inline int solve_0(const uint64_t player)
{
	SEARCH_STATS(++statistics.n_solve_0);

	return 2 * bit_count(player) - SCORE_MAX;
}

/**
 * @brief Get the final score.
 *
 * Get the final score, when the board is full.
 *
 * @param search Search.
 * @return The final score, as a disc difference.
 */
int search_solve_0(const Search *search)
{
	return solve_0(search->board.player);
}

/**
 * @brief Get the final score.
 *
 * Get the final score, when a single empty square remains (max stage).
 *
 * @param player player's discs.
 * @param alpha  alpha bound (beta = alpha + 1).
 * @param x      Last empty square to play.
 * @return       The final opponent score, as a disc difference.
 */
static inline int solve_1(const uint64_t player, const int alpha, const int x)
{
	int n_flips = count_last_flip(x, player);
	int score = 2 * bit_count(player) - SCORE_MAX + 2 + n_flips;

	SEARCH_STATS(++statistics.n_solve_1);

	if (n_flips == 0) {
		if (score <= 0) {
			score -= 2;
			if (score > alpha) { // lazy cut-off
				n_flips = count_last_flip(x, ~player);
				score -= n_flips;
			}
		} else {
			if (score > alpha) { // lazy cut-off
				if ((n_flips = count_last_flip(x, ~player)) != 0) {
					score -= n_flips + 2;
				}
			}
		}
	}

	return score;
}

/**
 * @brief Get the final score.
 *
 * Get the final score, when 2 empty squares remain (min stage).
 *
 * @param .
 * @param alpha Alpha bound.
 * @param x1 First empty square coordinate.
 * @param x2 Second empty square coordinate.
 * @param search Search.
 * @return The final score, as a disc difference.
 */
static inline int solve_2(const uint64_t player, const uint64_t opponent, const int alpha, const int x1, const int x2, int64_t *n_nodes)
{
	uint64_t flipped;
	int score, bestscore, nodes = 1;
	const int beta = alpha + 1;

	SEARCH_STATS(++statistics.n_solve_2);

	if ((NEIGHBOUR[x1] & opponent) && (flipped = flip(x1, player, opponent))) {
		nodes = 2;
		bestscore = solve_1(opponent ^ flipped, alpha, x2);
		if ((bestscore > alpha) && (NEIGHBOUR[x2] & opponent) && (flipped = flip(x2, player, opponent))) {
			nodes = 3;
			score = solve_1(opponent ^ flipped, alpha, x1);
			if (score < bestscore) bestscore = score;
		}
	} else if ((NEIGHBOUR[x2] & opponent) && (flipped = flip(x2, player, opponent))) {
			nodes = 2;
			bestscore = solve_1(opponent ^ flipped, alpha, x1);
	} else {
		if ((NEIGHBOUR[x1] & player) && (flipped = flip(x1, opponent, player))) {
			nodes = 2;
			bestscore = -solve_1(player ^ flipped, -beta, x2);
			if ((bestscore < beta) && (NEIGHBOUR[x2] & player) && (flipped = flip(x2, opponent, player))) {
				nodes = 3;
				score = -solve_1(player ^ flipped, -beta, x1);
				if (score > bestscore) bestscore = score;
			}
		} else if ((NEIGHBOUR[x2] & player) && (flipped = flip(x2, opponent, player))) {
			nodes = 2;
			bestscore = -solve_1(player ^ flipped, -beta, x1);
		} else bestscore = solve(opponent, 2);
	}

	#if (COUNT_NODES & 1)
		*n_nodes += nodes;
	#endif
 	assert(SCORE_MIN <= bestscore && bestscore <= SCORE_MAX);
 	assert((bestscore & 1) == 0);
	return bestscore;
}

/**
 * @brief Get the final score at 3 empties.
 *
 * Get the final score, when 3 empty squares remain  (max stage).
 *
 * @param search Search.
 * @param alpha Alpha bound.
 * @return The final score, as a disc difference.
 */
// solve_3..solve_6 (below) use `(UINT64_C(1) << xN)` instead of x_to_bit(xN)
// at their own recursive call sites. x_to_bit() stays a table lookup
// everywhere else, because X_TO_BIT[64..65] is a deliberate PASS/NOMOVE
// hack a shift cannot reproduce (docs/TODO.md). x1..x6 here are different:
// they come only from SquareList traversal with n_empties asserted equal to
// 3..6 (see the bit_count() asserts in solve_4/5/6), so they are always real
// squares in [0,63] -- the PASS sentinel never reaches this call chain.
static int solve_3(const uint64_t player, const uint64_t opponent, const int alpha, int x1, int x2, int x3, const int parity, int64_t *n_nodes)
{
	uint64_t flipped, next_player, next_opponent;
	int score, bestscore, tmp;
	const int beta = alpha + 1;


	SEARCH_STATS(++statistics.n_solve_3);
	SEARCH_UPDATE_INTERNAL_NODES(*n_nodes);

	// parity based move sorting
	if (!(parity & QUADRANT_ID[x1])) {
		if (parity & QUADRANT_ID[x2]) { // case 1(x2) 2(x1 x3)
				tmp = x1; x1 = x2;
			if (SQUARE_VALUE[x3] > SQUARE_VALUE[tmp]) {
				x2 = x3; x3 = tmp;
			} else {
				x2 = tmp;
			}
		} else { // case 1(x3) 2(x1 x2)
			tmp = x1; x1 = x3;
			if (SQUARE_VALUE[x2] > SQUARE_VALUE[tmp]) {
				x3 = tmp;
			} else {
				x3 = x2; x2 = tmp;
			}
		}
	} else {
		if (SQUARE_VALUE[x3] > SQUARE_VALUE[x2]) {
			tmp = x2; x2 = x3; x3 = tmp;
		}
		if (SQUARE_VALUE[x2] > SQUARE_VALUE[x1]) {
			tmp = x2; x2 = x3; x3 = tmp;
		}
	}

	// best move alphabeta search
	if ((NEIGHBOUR[x1] & opponent) && (flipped = flip(x1, player, opponent))) {
		next_player = opponent ^ flipped; next_opponent = player ^ (flipped | (UINT64_C(1) << x1));
		bestscore = solve_2(next_player, next_opponent, alpha, x2, x3, n_nodes);
		if (bestscore >= beta) return bestscore;
	} else bestscore = -SCORE_INF;

	if ((NEIGHBOUR[x2] & opponent) && (flipped = flip(x2, player, opponent))) {
		next_player = opponent ^ flipped; next_opponent = player ^ (flipped | (UINT64_C(1) << x2));
		score = solve_2(next_player, next_opponent, alpha, x1, x3, n_nodes);
		if (score >= beta) return score;
		else if (score > bestscore) bestscore = score;
	}

	if ((NEIGHBOUR[x3] & opponent) && (flipped = flip(x3, player, opponent))) {
		next_player = opponent ^ flipped; next_opponent = player ^ (flipped | (UINT64_C(1) << x3));
		score = solve_2(next_player, next_opponent, alpha, x1, x2, n_nodes);
		if (score > bestscore) bestscore = score;
	}

	if (bestscore == -SCORE_INF) {
		// pass
		if ((NEIGHBOUR[x1] & player) && (flipped = flip(x1, opponent, player))) {
			next_player = player ^ flipped; next_opponent = opponent ^ (flipped | (UINT64_C(1) << x1));
			bestscore = -solve_2(next_player, next_opponent, -beta, x2, x3, n_nodes);
			if (bestscore <= alpha) return bestscore;
		} else bestscore = SCORE_INF;

		if ((NEIGHBOUR[x2] & player) && (flipped = flip(x2, opponent, player))) {
			next_player = player ^ flipped; next_opponent = opponent ^ (flipped | (UINT64_C(1) << x2));
			score = -solve_2(next_player, next_opponent, -beta, x1, x3, n_nodes);
			if (score <= alpha) return score;
			else if (score < bestscore) bestscore = score;
		}

		if ((NEIGHBOUR[x3] & player) && (flipped = flip(x3, opponent, player))) {
			next_player = player ^ flipped; next_opponent = opponent ^ (flipped | (UINT64_C(1) << x3));
			score = -solve_2(next_player, next_opponent, -beta, x1, x2, n_nodes);
			if (score < bestscore) bestscore = score;
		}

		// gameover
		if (bestscore == SCORE_INF) bestscore = solve(player, 3);
	}

 	assert(SCORE_MIN <= bestscore && bestscore <= SCORE_MAX);
	return bestscore;
}

/**
 * @brief Get the final score at 4 empties.
 *
 * Get the final score, when 4 empty squares remain (min stage).
 *
 * Takes the position and the empty squares by value, like solve_3 does, so
 * that a parent which already knows them in registers (solve_5) does not have
 * to publish them into the Search state and have them read back out of the
 * SquareList again.
 *
 * @param player    player's discs.
 * @param opponent  opponent's discs.
 * @param alpha     Alpha bound (beta = alpha + 1).
 * @param x1..x4    The four empty squares, in SquareList order.
 * @param parity    Hole parity of the position.
 * @param n_nodes   Node counter.
 * @return The final score, as a disc difference, from the opponent's side.
 */
static int solve_4(const uint64_t player, const uint64_t opponent, const int alpha,
	int x1, int x2, int x3, int x4, const int parity, int64_t *n_nodes)
{
	uint64_t flipped, next_player, next_opponent;
	int score, bestscore;
	const int beta = alpha + 1;

	assert(bit_count(~(player | opponent)) == 4);

	SEARCH_STATS(++statistics.n_search_solve_4);
	SEARCH_UPDATE_INTERNAL_NODES(*n_nodes);

	// stability cutoff (the value form of search_SC_NWS_4)
	if (USE_SC && alpha < -NWS_STABILITY_THRESHOLD[4]) {
		CUTOFF_STATS(++statistics.n_stability_try;)
		score = 2 * get_stability(opponent, player) - SCORE_MAX;
		if (score > alpha) {
			CUTOFF_STATS(++statistics.n_stability_low_cutoff;)
			return score;
		}
	}

	// parity based move sorting.
	// The following hole sizes are possible:
	//    4 - 1 3 - 2 2 - 1 1 2 - 1 1 1 1
	// Only the 1 1 2 case needs move sorting.
	// This is a *stable* partition into odd-parity-quadrant squares followed by
	// even ones, which is therefore idempotent: re-sorting an already sorted
	// x1..x4 is the identity.  That is what lets the pass below hand its own
	// (sorted) x1..x4 straight back in and still enumerate in the same order as
	// re-reading the unchanged SquareList would have done.
	if (!(parity & QUADRANT_ID[x1])) {
		if (parity & QUADRANT_ID[x2]) {
			if (parity & QUADRANT_ID[x3]) { // case 1(x2) 1(x3) 2(x1 x4)
				int tmp = x1; x1 = x2; x2 = x3; x3 = tmp;
			} else { // case 1(x2) 1(x4) 2(x1 x3)
				int tmp = x1; x1 = x2; x2 = x4; x4 = x3; x3 = tmp;
			}
		} else if (parity & QUADRANT_ID[x3]) { // case 1(x3) 1(x4) 2(x1 x2)
			int tmp = x1; x1 = x3; x3 = tmp; tmp = x2; x2 = x4; x4 = tmp;
		}
	} else {
		if (!(parity & QUADRANT_ID[x2])) {
			if (parity & QUADRANT_ID[x3]) { // case 1(x1) 1(x3) 2(x2 x4)
				int tmp = x2; x2 = x3; x3 = tmp;
			} else { // case 1(x1) 1(x4) 2(x2 x3)
				int tmp = x2; x2 = x4; x4 = x3; x3 = tmp;
			}
		}
	}

	// best move alphabeta search
	if ((NEIGHBOUR[x1] & opponent) && (flipped = flip(x1, player, opponent))) {
			next_player = opponent ^ flipped; next_opponent = player ^ (flipped | (UINT64_C(1) << x1));
			bestscore = solve_3(next_player, next_opponent, alpha, x2, x3, x4, parity ^ QUADRANT_ID[x1], n_nodes);
		if (bestscore <= alpha) return bestscore;
	} else bestscore = SCORE_INF;

	if ((NEIGHBOUR[x2] & opponent) && (flipped = flip(x2, player, opponent))) {
		next_player = opponent ^ flipped; next_opponent = player ^ (flipped | (UINT64_C(1) << x2));
			score = solve_3(next_player, next_opponent, alpha, x1, x3, x4, parity ^ QUADRANT_ID[x2], n_nodes);
		if (score <= alpha) return score;
		else if (score < bestscore) bestscore = score;
	}

	if ((NEIGHBOUR[x3] & opponent) && (flipped = flip(x3, player, opponent))) {
		next_player = opponent ^ flipped; next_opponent = player ^ (flipped | (UINT64_C(1) << x3));
			score = solve_3(next_player, next_opponent, alpha, x1, x2, x4, parity ^ QUADRANT_ID[x3], n_nodes);
		if (score <= alpha) return score;
		else if (score < bestscore) bestscore = score;
	}

	if ((NEIGHBOUR[x4] & opponent) && (flipped = flip(x4, player, opponent))) {
		next_player = opponent ^ flipped; next_opponent = player ^ (flipped | (UINT64_C(1) << x4));
			score = solve_3(next_player, next_opponent, alpha, x1, x2, x3, parity ^ QUADRANT_ID[x4], n_nodes);
		if (score < bestscore) bestscore = score;
	}

	// pass
	if (bestscore == SCORE_INF) {
		if (can_move(opponent, player)) { // pass ?
			bestscore = -solve_4(opponent, player, -beta, x1, x2, x3, x4, parity, n_nodes);
		} else { // gameover
			bestscore = solve(opponent, 4);
		}
	}

 	assert(SCORE_MIN <= bestscore && bestscore <= SCORE_MAX);
	return bestscore;
}

/**
 * @brief Get the final score at 5 empties.
 *
 * Get the final score, when 5 empty squares remain (max stage).
 *
 * The generic path for 5 empties is NWS_shallow_endgame, which keeps the
 * position, the parity and the empty-square list in the Search structure and
 * therefore pays search_update_endgame / search_restore_endgame -- a parity
 * swap, a doubly linked list unlink/relink and a board update/restore, all
 * through memory -- for every move it tries, and then makes its 4-empty child
 * walk the SquareList again.  Here everything is carried in registers instead,
 * exactly as solve_3 / solve_4 already do below 4 empties.
 *
 * Move enumeration order is identical to NWS_shallow_endgame's: all squares in
 * odd-parity quadrants in SquareList order, then all squares in even-parity
 * quadrants in SquareList order.  (With 5 empty squares the number of
 * odd-parity quadrants is odd, so parity is never 0 nor 15 and
 * NWS_shallow_endgame always takes its odd-then-even branch.)  That makes this
 * function a pure speedup: it visits exactly the same nodes in exactly the
 * same order, and so returns identical scores with identical node counts.
 *
 * @param player    player's discs.
 * @param opponent  opponent's discs.
 * @param alpha     Alpha bound (beta = alpha + 1).
 * @param x1..x5    The five empty squares, in SquareList order.
 * @param parity    Hole parity of the position.
 * @param n_nodes   Node counter.
 * @return The final score, as a disc difference, from the player's side.
 */
static int solve_5(const uint64_t player, const uint64_t opponent, const int alpha,
	const int x1, const int x2, const int x3, const int x4, const int x5,
	const int parity, int64_t *n_nodes)
{
	uint64_t flipped;
	int score, bestscore;
	int pass;
	const int beta = alpha + 1;

	assert(bit_count(~(player | opponent)) == 5);
	assert(parity > 0 && parity < 15);

	SEARCH_STATS(++statistics.n_solve_5);
	SEARCH_UPDATE_INTERNAL_NODES(*n_nodes);

	// stability cutoff (the value form of search_SC_NWS at 5 empties)
	if (USE_SC && alpha >= NWS_STABILITY_THRESHOLD[5]) {
		CUTOFF_STATS(++statistics.n_stability_try;)
		score = SCORE_MAX - 2 * get_stability(opponent, player);
		if (score <= alpha) {
			CUTOFF_STATS(++statistics.n_stability_low_cutoff;)
			return score;
		}
	}

	bestscore = -SCORE_INF;

	// Two passes over the squares in SquareList order: odd-parity quadrants
	// first, then even ones.  `pass` is the value the parity test must match,
	// so this is foreach_odd_empty followed by foreach_even_empty.
	//
	// The child gets the remaining four squares in SquareList order, which is
	// what search_solve_4 would have read back out of the list.
	#define SOLVE_5_TRY(x, a, b, c, d) \
		if ((((parity & QUADRANT_ID[x]) != 0) == pass) \
		 && (NEIGHBOUR[x] & opponent) && (flipped = flip(x, player, opponent))) { \
			score = solve_4(opponent ^ flipped, player ^ (flipped | (UINT64_C(1) << x)), \
				alpha, a, b, c, d, parity ^ QUADRANT_ID[x], n_nodes); \
			if (score >= beta) return score; \
			else if (score > bestscore) bestscore = score; \
		}

	for (pass = 1; pass >= 0; --pass) {
		SOLVE_5_TRY(x1, x2, x3, x4, x5)
		SOLVE_5_TRY(x2, x1, x3, x4, x5)
		SOLVE_5_TRY(x3, x1, x2, x4, x5)
		SOLVE_5_TRY(x4, x1, x2, x3, x5)
		SOLVE_5_TRY(x5, x1, x2, x3, x4)
	}
	#undef SOLVE_5_TRY

	// no move
	if (bestscore == -SCORE_INF) {
		if (can_move(opponent, player)) { // pass
			bestscore = -solve_5(opponent, player, -beta, x1, x2, x3, x4, x5, parity, n_nodes);
		} else { // gameover
			bestscore = solve(player, 5);
		}
	}

 	assert(SCORE_MIN <= bestscore && bestscore <= SCORE_MAX);
	return bestscore;
}

/**
 * @brief Get the final score at 6 empties.
 *
 * Get the final score, when 6 empty squares remain (max stage).
 *
 * Same idea as solve_5: 6 empties is the top of the range that
 * NWS_shallow_endgame covers (DEPTH_TO_SHALLOW_SEARCH), i.e. the range with no
 * move list and no hash table, so there is nothing left in the generic path
 * that is worth keeping and the whole position fits in registers.  Above this,
 * at 7 empties, NWS_local_endgame does use a move list and a thread-local
 * transposition table, and specialising that would change the search rather
 * than just speed it up.
 *
 * Move enumeration order is identical to NWS_shallow_endgame's.  At 6 empties
 * parity may be 0 or 15, where NWS_shallow_endgame uses plain foreach_empty;
 * the two passes below reproduce that too, since parity == 0 makes every square
 * even (pass 1 matches nothing, pass 0 takes them all in list order) and
 * parity == 15 makes every square odd (pass 1 takes them all in list order).
 *
 * @param player    player's discs.
 * @param opponent  opponent's discs.
 * @param alpha     Alpha bound (beta = alpha + 1).
 * @param x1..x6    The six empty squares, in SquareList order.
 * @param parity    Hole parity of the position.
 * @param n_nodes   Node counter.
 * @return The final score, as a disc difference, from the player's side.
 */
static int solve_6(const uint64_t player, const uint64_t opponent, const int alpha,
	const int x1, const int x2, const int x3, const int x4, const int x5, const int x6,
	const int parity, int64_t *n_nodes)
{
	uint64_t flipped;
	int score, bestscore;
	int pass;
	const int beta = alpha + 1;

	assert(bit_count(~(player | opponent)) == 6);

	SEARCH_STATS(++statistics.n_solve_6);
	SEARCH_UPDATE_INTERNAL_NODES(*n_nodes);

	// stability cutoff (the value form of search_SC_NWS at 6 empties)
	if (USE_SC && alpha >= NWS_STABILITY_THRESHOLD[6]) {
		CUTOFF_STATS(++statistics.n_stability_try;)
		score = SCORE_MAX - 2 * get_stability(opponent, player);
		if (score <= alpha) {
			CUTOFF_STATS(++statistics.n_stability_low_cutoff;)
			return score;
		}
	}

	bestscore = -SCORE_INF;

	#define SOLVE_6_TRY(x, a, b, c, d, e) \
		if ((((parity & QUADRANT_ID[x]) != 0) == pass) \
		 && (NEIGHBOUR[x] & opponent) && (flipped = flip(x, player, opponent))) { \
			score = -solve_5(opponent ^ flipped, player ^ (flipped | (UINT64_C(1) << x)), \
				-beta, a, b, c, d, e, parity ^ QUADRANT_ID[x], n_nodes); \
			if (score >= beta) return score; \
			else if (score > bestscore) bestscore = score; \
		}

	for (pass = 1; pass >= 0; --pass) {
		SOLVE_6_TRY(x1, x2, x3, x4, x5, x6)
		SOLVE_6_TRY(x2, x1, x3, x4, x5, x6)
		SOLVE_6_TRY(x3, x1, x2, x4, x5, x6)
		SOLVE_6_TRY(x4, x1, x2, x3, x5, x6)
		SOLVE_6_TRY(x5, x1, x2, x3, x4, x6)
		SOLVE_6_TRY(x6, x1, x2, x3, x4, x5)
	}
	#undef SOLVE_6_TRY

	// no move
	if (bestscore == -SCORE_INF) {
		if (can_move(opponent, player)) { // pass
			bestscore = -solve_6(opponent, player, -beta, x1, x2, x3, x4, x5, x6, parity, n_nodes);
		} else { // gameover
			bestscore = solve(player, 6);
		}
	}

 	assert(SCORE_MIN <= bestscore && bestscore <= SCORE_MAX);
	return bestscore;
}

/**
 * @brief Get the final score, when 4 empty squares remain (min stage).
 *
 * @param search Search position.
 * @param alpha Upper score value.
 * @return The final score, as a disc difference.
 */
static int search_solve_4(Search *search, const int alpha)
{
	const SquareList *empties = search->empties;
	const int x1 = empties[NOMOVE].next;
	const int x2 = empties[x1].next;
	const int x3 = empties[x2].next;
	const int x4 = empties[x3].next;

	assert(search->n_empties == 4);

	return solve_4(search->board.player, search->board.opponent, alpha,
		x1, x2, x3, x4, search->parity, &search->n_nodes);
}

/**
 * @brief Get the final score, when 5 empty squares remain (max stage).
 *
 * @param search Search position.
 * @param alpha Alpha bound.
 * @return The final score, as a disc difference.
 */
static int search_solve_5(Search *search, const int alpha)
{
	const SquareList *empties = search->empties;
	const int x1 = empties[NOMOVE].next;
	const int x2 = empties[x1].next;
	const int x3 = empties[x2].next;
	const int x4 = empties[x3].next;
	const int x5 = empties[x4].next;

	assert(search->n_empties == 5);

	return solve_5(search->board.player, search->board.opponent, alpha,
		x1, x2, x3, x4, x5, search->parity, &search->n_nodes);
}

/**
 * @brief Get the final score, when 6 empty squares remain (max stage).
 *
 * @param search Search position.
 * @param alpha Alpha bound.
 * @return The final score, as a disc difference.
 */
static int search_solve_6(Search *search, const int alpha)
{
	const SquareList *empties = search->empties;
	const int x1 = empties[NOMOVE].next;
	const int x2 = empties[x1].next;
	const int x3 = empties[x2].next;
	const int x4 = empties[x3].next;
	const int x5 = empties[x4].next;
	const int x6 = empties[x5].next;

	assert(search->n_empties == 6);

	return solve_6(search->board.player, search->board.opponent, alpha,
		x1, x2, x3, x4, x5, x6, search->parity, &search->n_nodes);
}

/**
 * @brief  Evaluate a position using a shallow NWS.
 *
 * This function is used when there are few empty squares on the board. Here,
 * optimizations are in favour of speed instead of efficiency.
 * Move ordering is constricted to the hole parity and the type of squares.
 * No hashtable are used and anticipated cut-off is limited to stability cut-off.
 *
 * @param search Search.
 * @param alpha Alpha bound.
 * @return The final score, as a disc difference.
 */
static int NWS_shallow_endgame(Search *search, const int alpha)
{
	Board *board = &search->board;
	int x;
	Move move;
	int score, bestscore = -SCORE_INF;
	const int beta = alpha + 1;

	assert(SCORE_MIN <= alpha && alpha <= SCORE_MAX);
	assert(0 <= search->n_empties && search->n_empties <= DEPTH_TO_SHALLOW_SEARCH);

	// 5 and 6 empties have their own register-only solvers; everything this
	// function is still reached with is 4 or fewer empties, from the rare
	// direct entry at the very end of the iterative deepening loop.
	if (search->n_empties == 6) return search_solve_6(search, alpha);
	if (search->n_empties == 5) return search_solve_5(search, alpha);

	SEARCH_STATS(++statistics.n_NWS_shallow_endgame);
	SEARCH_UPDATE_INTERNAL_NODES(search->n_nodes);

	// stability cutoff
	if (search_SC_NWS(search, alpha, &score)) return score;

	if (search->parity > 0 && search->parity < 15) {

		foreach_odd_empty (x, search->empties, search->parity) {
			if ((NEIGHBOUR[x] & board->opponent) && board_get_move(board, x, &move)) {
				search_update_endgame(search, &move);
					if (search->n_empties == 4) score = search_solve_4(search, alpha);
					else score = -NWS_shallow_endgame(search, -beta);
				search_restore_endgame(search, &move);
				if (score >= beta) return score;
				else if (score > bestscore) bestscore = score;
			}
		}

		foreach_even_empty (x, search->empties, search->parity) {
			if ((NEIGHBOUR[x] & board->opponent) && board_get_move(board, x, &move)) {
				search_update_endgame(search, &move);
					if (search->n_empties == 4) score = search_solve_4(search, alpha);
					else score = -NWS_shallow_endgame(search, -beta);
				search_restore_endgame(search, &move);
				if (score >= beta) return score;
				else if (score > bestscore) bestscore = score;
			}
		}
	} else 	{
		foreach_empty (x, search->empties) {
			if ((NEIGHBOUR[x] & board->opponent) && board_get_move(board, x, &move)) {
				search_update_endgame(search, &move);
					if (search->n_empties == 4) score = search_solve_4(search, alpha);
					else score = -NWS_shallow_endgame(search, -beta);
				search_restore_endgame(search, &move);
				if (score >= beta) return score;
				else if (score > bestscore) bestscore = score;
			}
		}
	}

	// no move
	if (bestscore == -SCORE_INF) {
		if (can_move(board->opponent, board->player)) { // pass
			search_pass_endgame(search);
				bestscore = -NWS_shallow_endgame(search, -beta);
			search_pass_endgame(search);
		} else { // gameover
			bestscore = search_solve(search);
		}
	}

 	assert(SCORE_MIN <= bestscore && bestscore <= SCORE_MAX);
	return bestscore;
}

/**
 * @brief Enhanced Transposition Cutoff against the thread-local table.
 *
 * `search_ETC_NWS()` (search.c) is only ever called from `NWS_midgame()`:
 * despite `NWS_endgame()`'s doc-comment claiming otherwise, neither endgame
 * node function does ETC.  Adding it against the *main* table measures badly
 * (-0.24% nodes for +18% probes into a 200 MB table that is nowhere near
 * cache-resident, and worse on the RK3399, which has no L3), but
 * `NWS_local_endgame()` probes `search->thread_table` instead -- 2^10 entries,
 * 24 KB, L1-resident on every target we care about -- so there the extra probe
 * per move is cheap enough for the node reduction to be worth having.
 *
 * Same structure as `search_ETC_NWS()`: for each move, build the child board,
 * try a stability cutoff, then a transposition cutoff on the child's stored
 * upper bound; on a cutoff, store the result for this node and return.  Depth
 * is `n_empties` and selectivity is always `NO_SELECTIVITY` in this subtree,
 * so the draft comparison reduces to the child's stored depth.  The
 * `selectivity >= NO_SELECTIVITY` test is kept (it is an invariant today,
 * since every thread-table store in this file uses `NO_SELECTIVITY`, but it is
 * what keeps the cutoff sound if that ever stops being true).
 *
 * Unlike `search_ETC_NWS()` this does not accumulate ETC nodes into the node
 * counter: the moves were already counted when the movelist was built.
 */
static bool search_ETC_NWS_local(Search *search, MoveList *movelist, HashTable *hash_table, const uint64_t hash_code, const int alpha, int *score)
{
	Move *move;
	Board next;
	HashData etc;
	HashStore store;
	const int depth = search->n_empties;
	const int etc_depth = depth - 1;
	const int beta = alpha + 1;

	CUTOFF_STATS(++statistics.n_etc_try;)
	foreach_move (move, movelist) {
		next.opponent = search->board.player ^ (move->flipped | x_to_bit(move->x));
		next.player = search->board.opponent ^ move->flipped;

		if (USE_SC && alpha <= -NWS_STABILITY_THRESHOLD[depth]) {
			*score = 2 * get_stability(next.opponent, next.player) - SCORE_MAX;
			if (*score > alpha) {
				draft_set(&store.draft, depth, NO_SELECTIVITY, 0, search->hash_table.date);
				store_set(&store, alpha, beta, *score, move->x);
				hash_store_thread_local(hash_table, &search->board, hash_code, &store);
				CUTOFF_STATS(++statistics.n_esc_high_cutoff;)
				return true;
			}
		}

		if (USE_TC && hash_get_thread_local(hash_table, &next, board_get_hash_code(&next), &etc)
		 && etc.draft.u1.selectivity >= NO_SELECTIVITY && etc.draft.u1.depth >= etc_depth) {
			*score = -etc.upper;
			if (*score > alpha) {
				draft_set(&store.draft, depth, NO_SELECTIVITY, 0, search->hash_table.date);
				store_set(&store, alpha, beta, *score, move->x);
				hash_store_thread_local(hash_table, &search->board, hash_code, &store);
				CUTOFF_STATS(++statistics.n_etc_high_cutoff;)
				return true;
			}
		}
	}
	return false;
}

int NWS_local_endgame(Search *search, const int alpha)
{
	HashTable *hash_table = &search->thread_table;
	HashData hash_data;
	HashStore store;
	uint64_t hash_code;
	const int beta = alpha + 1;
	Board *board = &search->board;
	MoveList movelist;
	Move *move;
	int score, bestscore, bestmove;
	uint64_t cost;

	if (search_get_state(search) != RUNNING) return alpha;

	if (search->n_empties <= DEPTH_TO_SHALLOW_SEARCH) return NWS_shallow_endgame(search, alpha);

	assert(search->n_empties == bit_count(~(search->board.player | search->board.opponent)));
	assert(SCORE_MIN <= alpha && alpha <= SCORE_MAX);

	SEARCH_STATS(++statistics.n_NWS_local_endgame);
	SEARCH_UPDATE_INTERNAL_NODES(search->n_nodes);

	hash_code = board_get_hash_code(board);
	hash_prefetch(hash_table, hash_code);

	// stability cutoff
	if (search_SC_NWS(search, alpha, &score)) return score;

	search_get_movelist(search, &movelist);

	if (movelist.n_moves > 1) {
		// transposition cutoff
		if (hash_get_thread_local(hash_table, board, hash_code, &hash_data) && search_TC_NWS(&hash_data, search->n_empties, NO_SELECTIVITY, alpha, &score)) return score;

		cost = -search->n_nodes;
		movelist_evaluate_fast(&movelist, search, &hash_data);

		// enhanced transposition cutoff, against the thread-local table only
		if (USE_ETC_LOCAL_ENDGAME && search_ETC_NWS_local(search, &movelist, hash_table, hash_code, alpha, &score)) return score;

		bestscore = -SCORE_INF;

		// loop over all moves
		foreach_best_move(move, &movelist) {
			search_update_endgame(search, move);
				score = -NWS_local_endgame(search, -beta);
			search_restore_endgame(search, move);
			if (score > bestscore) {
				bestmove = move->x;
				bestscore = score;
				if (bestscore >= beta) break;
			}
		}
		if (search_get_state(search) == RUNNING) {
			cost += search->n_nodes;
			draft_set(&store.draft, search->n_empties, NO_SELECTIVITY, last_bit(cost), search->hash_table.date);
			store_set(&store, alpha, beta, bestscore, bestmove);
			hash_store_thread_local(hash_table, board, hash_code, &store);
		}
	} else if (movelist.n_moves == 1) {
		move = movelist_first(&movelist);
		search_update_endgame(search, move);
			bestscore = -NWS_local_endgame(search, -beta);
		search_restore_endgame(search, move);
	} else {
		if (can_move(board->opponent, board->player)) { // pass
			search_pass_endgame(search);
				bestscore = -NWS_local_endgame(search, -beta);
			search_pass_endgame(search);
		} else  { // game over
			bestscore = search_solve(search);
		}
	}

	if (SQUARE_STATS(1) + 0) {
		foreach_move(move, &movelist)
			++statistics.n_played_square[search->n_empties][SQUARE_TYPE[move->x]];
		if (bestscore > alpha && movelist.n_moves > 1) ++statistics.n_good_square[search->n_empties][SQUARE_TYPE[bestmove]];
	}
 	assert(SCORE_MIN <= bestscore && bestscore <= SCORE_MAX);
	return bestscore;
}

/**
 * @brief Evaluate an endgame position with a Null Window Search algorithm.
 *
 * This function is used when there are still many empty squares on the board. Move
 * ordering, hash table cutoff, enhanced transposition cutoff, etc. are used in
 * order to diminish the size of the tree to analyse, but at the expense of a
 * slower speed.
 *
 * @param search Search.
 * @param alpha Alpha bound.
 * @return The final score, as a disc difference.
 */
int NWS_endgame(Search *search, const int alpha)
{
	HashTable *hash_table = &search->hash_table;
	HashData hash_data;
	HashStore store;
	uint64_t hash_code;
	const int beta = alpha + 1;
	Board *board = &search->board;
	MoveList movelist;
	Move *move;
	int score, bestscore, bestmove;
	uint64_t cost;

	if (search->n_empties <= DEPTH_TO_LOCAL_ENDGAME) return NWS_local_endgame(search, alpha);

	if (search_get_state(search) != RUNNING) return alpha;

	assert(search->n_empties == bit_count(~(search->board.player | search->board.opponent)));
	assert(SCORE_MIN <= alpha && alpha <= SCORE_MAX);

	SEARCH_STATS(++statistics.n_NWS_endgame);
	SEARCH_UPDATE_INTERNAL_NODES(search->n_nodes);

#if USE_SOLID
	// discs on all lines full do not participate to the game anymore,
	// so we transfer them to the player side.
	Board solid;
	int solid_delta;
	uint64_t full = 0;

	// stability cutoff
	if (search_SC_NWS_full(search, alpha, &score, &full)) return score;
	solid = *board;
	solid_delta = 0;
	if (search->n_empties <= SOLID_DEPTH) {
		full &= solid.opponent;
		solid.opponent ^= full;
		solid.player ^=full;
		solid_delta = 2 * bit_count(full);
	}
	// transposition prefetch
	hash_code = board_get_hash_code(&solid);
	hash_prefetch(hash_table, hash_code);
#else
	hash_code = board_get_hash_code(board);
	hash_prefetch(hash_table, hash_code);

	// stability cutoff
	if (search_SC_NWS(search, alpha, &score)) return score;
#endif

	search_get_movelist(search, &movelist);

	if (movelist.n_moves > 1) {
		// transposition cutoff
#if USE_SOLID
		if (hash_get(hash_table, &solid, hash_code, &hash_data)) {
			hash_data.lower -= solid_delta;
			hash_data.upper -= solid_delta;
			if (search_TC_NWS(&hash_data, search->n_empties, NO_SELECTIVITY, alpha, &score)) return score;
		}
#else
		if (hash_get(hash_table, board, hash_code, &hash_data) && search_TC_NWS(&hash_data, search->n_empties, NO_SELECTIVITY, alpha, &score)) return score;
#endif
		cost = -search->n_nodes;
		movelist_evaluate_fast(&movelist, search, &hash_data);
		bestscore = -SCORE_INF;

		// loop over all moves
		foreach_best_move(move, &movelist) {
			search_update_endgame(search, move);
				score = -NWS_endgame(search, -beta);
			search_restore_endgame(search, move);
			if (score > bestscore) {
				bestmove = move->x;
				bestscore = score;
				if (bestscore >= beta) break;
			}
		}
		if (search_get_state(search) == RUNNING) {
			cost += search->n_nodes;
			draft_set(&store.draft, search->n_empties, NO_SELECTIVITY, last_bit(cost), search->hash_table.date);
#if USE_SOLID
			store_set(&store, alpha + solid_delta, beta + solid_delta, bestscore + solid_delta, bestmove);
			hash_store(hash_table, &solid, hash_code, &store);
#else
			store_set(&store, alpha, beta, bestscore, bestmove);
			hash_store(hash_table, board, hash_code, &store);
#endif
		}
	} else if (movelist.n_moves == 1) {
		move = movelist_first(&movelist);
		search_update_endgame(search, move);
			bestscore = -NWS_endgame(search, -beta);
		search_restore_endgame(search, move);
	} else {
		if (can_move(board->opponent, board->player)) { // pass
			search_pass_endgame(search);
				bestscore = -NWS_endgame(search, -beta);
			search_pass_endgame(search);
		} else  { // game over
			bestscore = search_solve(search);
		}
	}

	if (SQUARE_STATS(1) + 0) {
		foreach_move(move, &movelist)
			++statistics.n_played_square[search->n_empties][SQUARE_TYPE[move->x]];
		if (bestscore > alpha && movelist.n_moves > 1) ++statistics.n_good_square[search->n_empties][SQUARE_TYPE[bestmove]];
	}
 	assert(SCORE_MIN <= bestscore && bestscore <= SCORE_MAX);
	return bestscore;
}
