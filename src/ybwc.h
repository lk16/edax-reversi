/**
 * @file ybwc.h
 *
 * @brief Parallel search header.
 *
 * @date 1998 - 2026
 * @author Richard Delorme
 * @version 4.7
 */

#ifndef EDAX_YBWC_H
#define EDAX_YBWC_H

#include "util.h"
#include "const.h"
#include "settings.h"

#include <stdatomic.h>
#include <stdbool.h>

struct Search;
struct Move;
struct MoveList;
struct Task;

/**
 * A Task is a parallel search thread.
 */
typedef struct Task {
	struct Search *search;       /**< search data */
	struct Node *node;           /**< node splitted */
	struct Move *move;           /**< move to search */
	struct TaskStack *container; /**< link to its container */
	uint64_t n_calls;            /**< call counter */
	uint64_t n_nodes;            /**< nodes counter */
	thrd_t thread;               /**< thread */
	mtx_t mutex;                 /**< mutex (thread lock) */
	cnd_t condition;             /**< condition variable */
	bool loop;                   /**< loop flag */
	bool run;                    /**< run flag */
} Task;

/**
 * A Node is a position in the search tree, containing information shared with
 * parallel threads.
 */
typedef struct Node {
	// Fields below are touched on every node, including at -n 1 where no
	// slave task ever attaches (node_init()/node_update()/node_first_move()/
	// node_next_move()'s common path). Keeping them first packs them into one
	// or two cache lines instead of the three spanned by the old layout,
	// where this cluster sat on both sides of the splitting-only payload
	// below. Pure layout change: every access is by field name (checked),
	// so this cannot change what gets computed.
	struct Search *search;                  /**< master search structure */
	struct Node *parent;                    /**< master node */
	struct Move *move;                      /**< move to search */
	int bestmove;       /**< bestmove */
	int bestscore;      /**< bestscore */
	int alpha;          /**< alpha lower bound */
	int beta;           /**< beta upper bound (is constant after initialisation) */
	int n_slave;	    /**< number of slaves splitted flag */
	int depth;          /**< depth */
	int n_moves_done;   /**< moves searched so far */
	int n_moves_total;  /**< moves to search in total; "todo" is total - done */
	bool stop_point;    /**< stop point flag */
	bool is_helping;    /**< waiting flag */
	bool is_waiting;	/**< waiting flag */
	bool is_shared;     /**< node may be shared with a slave task: mutex/condition are live */
	// Splitting-only payload below: read/written only when is_shared is
	// true, i.e. never at -n 1 (search->allow_node_splitting false).
	struct Search *slave[SPLIT_MAX_SLAVES]; /**< slave search structure */
	Task help;          /**< helper task */
	mtx_t mutex;        /**< mutex */
	cnd_t condition;    /**< condition variable */
} Node;

/* node function declaration */
void node_init(Node*, struct Search*, const int, const int, const int, const int, Node*);
void node_free(Node*);
bool node_split(Node*, struct Move*);
void node_stop_slaves(Node*);
void node_wait_slaves(Node*);
void node_update(Node*, struct Move*);
struct Move * node_first_move(Node*, struct MoveList*);
struct Move * node_next_move(Node*);

/* task function declaration */
int task_loop(void*);
int task_help(void*);
void task_set(Task*, Node*, struct Move*);
void task_init(Task*);
void task_free(Task*);
void task_update(Task*);
void task_search(Task *task);

/** @struct TaskStack
 *
 * A FILO of tasks
 */
typedef struct TaskStack {
	Task **stack;                /**< stack of tasks */
	Task *task;                  /**< set of tasks */
	mtx_t mutex;                 /**< mutex */
	int n;                       /**< maximal number of idle tasks */
	int n_idle;                  /**< number of idle tasks */
} TaskStack;

/* task stack function declaration */
void task_stack_init(TaskStack*, const int);
void task_stack_free(TaskStack*);
void task_stack_resize(TaskStack*, const int);
void task_stack_stop(TaskStack*, const Stop);
Task* task_stack_get_idle_task(TaskStack*);
void task_stack_put_idle_task(TaskStack*, Task*);
void task_stack_clear(TaskStack*);
uint64_t task_stack_count_nodes(TaskStack*);

#endif
