/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief Threaded leaves: leaves whose work runs in a thread of their own.
 *
 * A plain leaf runs in the ticking thread and must return quickly. A threaded
 * leaf hands its work to a worker thread instead: the node starts the work on
 * its first tick, reports RUNNING while the thread works, and SUCCESS or
 * FAILURE with the result on the first tick after the thread finished.
 * The run gets the node's "arg" as it was when the run started (read from the
 * blackboard if bound), and can write the node's "out" entry with
 * orchard_worker_out_int().
 *
 * Each threaded leaf has one worker thread, created by orchard_init_leaves()
 * and parked until a node of that leaf starts. Nothing is allocated: the
 * application defines the worker (and on Zephyr its stack) with
 * ORCHARD_WORKER_DEFINE().
 *
 * @code{.c}
 * static enum orchard_status fade_run(void *user, int32_t arg, struct orchard_worker *w)
 * {
 *	for (int level = 0; level <= 100; level += 5) {
 *		led_set_level(arg, level);
 *		if (!orchard_worker_sleep(w, 20)) {
 *			led_set_level(arg, 0);  // halted: clean up and leave
 *			return ORCHARD_FAILURE;
 *		}
 *	}
 *	return ORCHARD_SUCCESS;
 * }
 *
 * ORCHARD_WORKER_DEFINE(fade_worker, 1024, 7);
 *
 * static const struct orchard_thread_def threaded[] = {
 *	{{"fade", NULL}, fade_run, fade_init, &fade_worker, 1},
 * };
 *
 * orchard_init(&tree, pool, ARRAY_SIZE(pool), leaves, ARRAY_SIZE(leaves), NULL,
 *	        orchard_port_now_ms);
 * orchard_init_leaves(&tree, threaded, ARRAY_SIZE(threaded));
 * orchard_load_json_file(&tree, ...);  // { "type": "threaded", "name": "fade", "arg": 4 }
 * @endcode
 *
 * Stopping: when the node is halted (a reactive parent moves to another
 * branch, orchard_halt(), or the tree is reloaded or cleared), the worker is
 * asked to stop. Stopping is cooperative: the thread is never killed, as that
 * would leave locks held and outputs in an unknown state. The run function
 * must check orchard_worker_stopping() or wait with orchard_worker_sleep(),
 * which returns early on a stop request. Halting does not wait for the thread:
 * the node reads IDLE at once, and if the same leaf is started again before
 * the old run returned, it reports RUNNING and starts once the thread is free.
 *
 * Runs at the same time: a leaf runs as many nodes at once as it has workers.
 * With one worker (ORCHARD_WORKER_DEFINE()), two nodes of the leaf that run
 * together, under a parallel node, take turns: the second one waits (RUNNING)
 * until the first finishes. Give the leaf a pool to run them side by side:
 *
 * @code{.c}
 * ORCHARD_WORKERS_DEFINE(fade_workers, 3, 1024, 7);   // three fades at once
 *
 * static const struct orchard_thread_def threaded[] = {
 *	{ORCHARD_LEAF("fade", NULL), fade_run, fade_init, fade_workers, 3},
 * };
 * @endcode
 *
 * A node takes a free worker when it starts; while none is free it waits.
 */

#ifndef ORCHARD_ORCHARD_WORKER_H_
#define ORCHARD_ORCHARD_WORKER_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <orchard/orchard.h>
#include <orchard/orchard_sync.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Worker thread of a threaded leaf. Define it with ORCHARD_WORKER_DEFINE(). */
struct orchard_worker {
	size_t stack_size; /**< Zephyr: stack size; POSIX: 0 for the default */
	int priority;      /**< Zephyr: thread priority; POSIX: unused */
#if defined(__ZEPHYR__)
	k_thread_stack_t *stack; /**< stack of the thread */
	struct k_thread thread;
#else
	pthread_t thread;
#endif
	struct orchard_sync sync;
	/* Set by orchard_init_leaves() */
	const struct orchard_thread_def *def;
	void *user;
	struct orchard_blackboard *bb; /**< the tree's blackboard, for outputs */
	bool ready; /**< thread running, init succeeded */
	/* Guarded by `sync` */
	uint32_t job;   /**< number of the current or last run, never 0 */
	int32_t arg;    /**< arg of the current run */
	int32_t params[ORCHARD_PARAMS_MAX]; /**< parameters of the current run's node */
	void *ctx;      /**< per-node context of the current run's node */
	uint8_t out;    /**< slot + 1 of the current run's "out" entry, 0 if none */
	uint8_t phase;  /**< idle, started, busy or done */
	uint8_t result; /**< result of a finished run */
	bool stop;      /**< the current run is asked to stop */
	bool exit;      /**< the thread is asked to exit */
	uint8_t index;  /**< position in the leaf's pool, part of every job number */
};

/** @brief Most workers of one threaded leaf */
#define ORCHARD_WORKERS_MAX 16

/**
 * @def ORCHARD_WORKER_DEFINE
 * @brief Define a worker at file scope: `name` (and on Zephyr its stack).
 *
 * @param name       Variable name of the struct orchard_worker.
 * @param stack_size Zephyr: stack size in bytes. POSIX: stack size, or 0 for
 *                   the system default.
 * @param prio       Zephyr thread priority. Ignored on POSIX, where workers
 *                   get the default scheduling policy.
 *
 * Uses designated initializers: in C++ before C++20, declare
 * `orchard_worker name{};` and set `stack_size` (and on Zephyr `stack`).
 */
#if defined(__ZEPHYR__)
#define ORCHARD_WORKER_DEFINE(name, stack_sz, prio)                                         \
	K_THREAD_STACK_DEFINE(name##_stack, stack_sz);                                     \
	struct orchard_worker name = {                                                     \
		.stack_size = K_THREAD_STACK_SIZEOF(name##_stack),                         \
		.priority = (prio),                                                        \
		.stack = name##_stack,                                                     \
	}
#else
#define ORCHARD_WORKER_DEFINE(name, stack_sz, prio)                                         \
	struct orchard_worker name = {.stack_size = (stack_sz), .priority = (prio)}
#endif

/**
 * @def ORCHARD_WORKERS_DEFINE
 * @brief Define a pool of `n` workers at file scope: the array `name` (and on
 * Zephyr their stacks). Give it to a threaded leaf with `num_workers` = `n`.
 *
 * @param name       Variable name of the array of struct orchard_worker.
 * @param n          Number of workers, an integer literal (Zephyr's LISTIFY()).
 * @param stack_size Stack size of each, as for ORCHARD_WORKER_DEFINE().
 * @param prio       Thread priority of each, as for ORCHARD_WORKER_DEFINE().
 */
#if defined(__ZEPHYR__)
#define ORCHARD_WORKERS_DEFINE(name, n, stack_sz, prio)                                     \
	K_THREAD_STACK_ARRAY_DEFINE(name##_stacks, n, stack_sz);                           \
	struct orchard_worker name[n] = {LISTIFY(n, Z_ORCHARD_WORKER_INIT, (,), name, prio)}
#define Z_ORCHARD_WORKER_INIT(i, name, prio)                                                \
	{                                                                                  \
		.stack_size = K_THREAD_STACK_SIZEOF(name##_stacks[i]),                     \
		.priority = (prio),                                                        \
		.stack = name##_stacks[i],                                                 \
	}
#else
/* The others take the first one's stack size when the pool is started */
#define ORCHARD_WORKERS_DEFINE(name, n, stack_sz, prio)                                     \
	struct orchard_worker name[n] = {{.stack_size = (stack_sz), .priority = (prio)}}
#endif

/**
 * @brief Run the init callbacks of the threaded leaves and start their threads.
 *
 * Call once after orchard_init() and before loading a tree that uses the
 * leaves: the loader resolves "threaded" nodes in `defs`. For each entry, the
 * init callback runs first (in the calling thread), then the worker thread
 * is started. An entry whose init or thread fails is still known to the
 * loader, but its nodes fail when ticked.
 *
 * @param tree     Tree set up with orchard_init().
 * @param defs     Threaded leaves. Must outlive the tree.
 * @param num_defs Entries in `defs`.
 * @return 0, or the first error: the init callback's negative value,
 *         -EINVAL for an entry without `run` or `worker`, or with more than
 *         #ORCHARD_WORKERS_MAX workers, -EALREADY if the
 *         tree's leaves were already initialized, or the thread creation's
 *         negative errno value.
 */
int orchard_init_leaves(struct orchard_tree *tree, const struct orchard_thread_def *defs,
			size_t num_defs);

/**
 * @brief Halt the tree, stop the worker threads and wait for them to exit.
 *
 * For a clean shutdown, mainly on POSIX. The tree must not be ticked from
 * another thread meanwhile. Afterwards threaded nodes fail when ticked, and
 * orchard_init_leaves() may be called again.
 */
void orchard_deinit_leaves(struct orchard_tree *tree);

/**
 * @brief Per-node context of the node that started the current run (its
 * leaf's init hook may have set it). Call from the run function.
 */
void *orchard_worker_ctx(struct orchard_worker *worker);

/**
 * @brief Parameter `i` of the node that started the current run, as
 * orchard_node_param() read it when the run started. Call from the run function.
 *
 * @return The value, 0 if the leaf has no parameter `i`.
 */
int32_t orchard_worker_param(const struct orchard_worker *worker, size_t i);

/**
 * @brief Whether the current run is asked to stop. Call from the run function.
 */
bool orchard_worker_stopping(struct orchard_worker *worker);

/**
 * @brief Sleep for `ms` milliseconds, or less if the run is asked to stop.
 *
 * Call from the run function.
 *
 * @return true after a full sleep, false if the run is asked to stop.
 */
bool orchard_worker_sleep(struct orchard_worker *worker, uint32_t ms);

/**
 * @name Output of the current run
 * Write the blackboard entry bound to the node's "out". Call from the run
 * function. Once the run is asked to stop, writes are dropped, so a halted
 * run cannot overwrite what the tree did since.
 * @return 0, -ENOENT if the node has no "out", -ECANCELED if the run is stopping.
 * @{
 */
int orchard_worker_out_int(struct orchard_worker *worker, int32_t v);
int orchard_worker_out_float(struct orchard_worker *worker, float v);
int orchard_worker_out_bool(struct orchard_worker *worker, bool v);
/** @} */

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_WORKER_H_ */
