/**
 * @file eval.h
 *
 * Evaluation function's header.
 *
 * @date 1998 - 2026
 * @author Richard Delorme
 * @version 4.7
 */

#ifndef EDAX_EVAL_H
#define EDAX_EVAL_H

#include "simd.h"

/**
 * struct Feature
 * @brief evaluation pattern
 */
typedef union Feature {
	uint16_t v1[48];
	uint64_t v4[12];
#ifdef __ARM_NEON
	int16x8_t v8[6];
#elif defined(__SSE2__)
	__m128i	v8[6];
#endif
#ifdef __AVX2__
	__m256i	v16[3];
#endif
} Feature;

/**
 * struct Eval
 * @brief evaluation function
 */
typedef struct Eval {
	Feature *feature;         /**!< discs' features */
	int player;
	int ply;
} Eval;

/**
 * struct EvalLeaf
 * @brief everything a depth-1 leaf loop needs, hoisted out of the loop.
 *
 * At a depth-1 node every child is evaluated at the same ply and for the same
 * colour, so the weight base pointers and the feature slots are loop
 * invariants.  Computing them once and passing them to eval_leaf_score()
 * keeps them in registers instead of re-deriving them from eval->ply and
 * eval->player for every move.
 */
typedef struct EvalLeaf {
	const int16_t *w0, *w1, *w2, *w3, *w4;  /**!< child's weight bases */
	const union Feature *in;                /**!< this node's features */
	union Feature *out;                     /**!< scratch for the child's */
	int player;                             /**!< this node's colour */
} EvalLeaf;

struct Board;
struct Move;

/* function declaration */
void eval_init(Eval*);
void eval_free(Eval*);
void eval_open(const char*);
void eval_close(void);
void eval_set(Eval*, const struct Board*);
void eval_update(Eval*, const struct Move*);
void eval_restore(Eval*);
void eval_pass(Eval*);
int eval_accumulate(const Eval*);
void eval_leaf_begin(const Eval*, EvalLeaf*);
int eval_leaf_score(const EvalLeaf*, const struct Move*);
double eval_sigma(const int, const int, const int);

#endif
