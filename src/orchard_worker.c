/*
 * SPDX-License-Identifier: MIT
 *
 * Threaded leaves. The OS-specific parts are in port_posix.c / port_zephyr.c / port_wasi.c.
 *
 * A worker goes through these phases, under its lock:
 *
 *   IDLE --tick--> START --thread--> BUSY --run returns--> DONE --tick--> IDLE
 *
 * The ticking thread starts a run and collects its result; the worker thread
 * moves START to BUSY and BUSY to DONE. Each run gets a job number, kept in
 * the node's `state`: a node only collects the result of its own run, so a
 * run that was halted, or belongs to a replaced tree, never reports into a
 * node. A halted run goes back to IDLE without a result.
 *
 * A leaf may have a pool of workers. A node starts on any idle one; the low
 * bits of the job number are the worker's index in the pool, so the node
 * finds its run again.
 */

#include <errno.h>

#include <orchard/orchard_port.h>
#include <orchard/orchard_worker.h>

#include "blackboard.h"
#include "port_worker.h"

enum {
	PHASE_IDLE,
	PHASE_START,
	PHASE_BUSY,
	PHASE_DONE,
};

/* Job numbers: a running count above the worker's index */
#define INDEX_BITS 4U
#define INDEX_MASK ((1U << INDEX_BITS) - 1U)

static const struct orchard_thread_def *def_of(const struct orchard_node *node)
{
	/* The leaf of a threaded node is the first member of its orchard_thread_def */
	return (const struct orchard_thread_def *)(const void *)node->leaf;
}

/* Workers of a leaf; 0 for a leaf orchard_init_leaves() refused (too many, or none) */
static size_t pool_size(const struct orchard_thread_def *def)
{
	size_t n = (def->num_workers == 0U) ? 1U : def->num_workers;

	return (def->worker == NULL || n > ORCHARD_WORKERS_MAX) ? 0U : n;
}

/* The worker that has (or had) the node's run, NULL if the node has none */
static struct orchard_worker *worker_of(const struct orchard_node *node)
{
	const struct orchard_thread_def *def = def_of(node);
	uint32_t index = node->state & INDEX_MASK;

	if (node->state == 0U || index >= pool_size(def)) {
		return NULL;
	}
	return &def->worker[index];
}

/* Start the node's run on `w` if it is idle; with its lock held */
static bool start_locked(struct orchard_worker *w, const struct orchard_tree *tree,
			 struct orchard_node *node, int32_t arg)
{
	uint32_t count = w->job >> INDEX_BITS;

	if (w->phase != PHASE_IDLE) {
		return false;
	}
	count = (count >= (UINT32_MAX >> INDEX_BITS)) ? 1U : count + 1U;
	w->job = (count << INDEX_BITS) | w->index;
	w->arg = arg;
	/* Read now, in the ticking thread, like the arg */
	for (size_t i = 0; i < ORCHARD_PARAMS_MAX; i++) {
		w->params[i] = orchard_node_param(tree, node, i);
	}
	w->ctx = node->ctx;
	w->out = node->slot;
	w->stop = false;
	w->phase = PHASE_START;
	node->state = w->job;
	orchard_port_sync_wake(&w->sync);
	return true;
}

void orchard_worker_main(struct orchard_worker *w)
{
	orchard_port_sync_lock(&w->sync);
	for (;;) {
		enum orchard_status s;

		while (w->phase != PHASE_START && !w->exit) {
			orchard_port_sync_wait(&w->sync, ORCHARD_PORT_FOREVER);
		}
		if (w->exit) {
			break;
		}
		w->phase = PHASE_BUSY;
		orchard_port_sync_unlock(&w->sync);

		s = w->def->run(w->user, w->arg, w);

		orchard_port_sync_lock(&w->sync);
		if (w->stop) {
			w->phase = PHASE_IDLE;
		} else {
			w->result = (uint8_t)((s == ORCHARD_SUCCESS) ? ORCHARD_SUCCESS : ORCHARD_FAILURE);
			w->phase = PHASE_DONE;
		}
		w->stop = false;
	}
	orchard_port_sync_unlock(&w->sync);
}

static enum orchard_status worker_tick(struct orchard_tree *tree, struct orchard_node *node,
				       int32_t arg)
{
	const struct orchard_thread_def *def = def_of(node);
	struct orchard_worker *w = worker_of(node);
	bool ready = false;

	if (w != NULL) {
		enum orchard_status s = ORCHARD_RUNNING;
		bool ours;

		orchard_port_sync_lock(&w->sync);
		ours = w->ready && node->state == w->job;
		if (ours && w->phase == PHASE_DONE) {
			/* Our run finished: collect the result */
			s = (enum orchard_status)w->result;
			w->phase = PHASE_IDLE;
		}
		orchard_port_sync_unlock(&w->sync);
		if (ours) {
			return s;
		}
	}

	/* Start on an idle worker; while none is, wait (a halted run may still be stopping) */
	for (size_t i = 0; i < pool_size(def); i++) {
		struct orchard_worker *c = &def->worker[i];
		bool started;

		if (!c->ready) {
			continue;
		}
		ready = true;
		orchard_port_sync_lock(&c->sync);
		started = start_locked(c, tree, node, arg);
		orchard_port_sync_unlock(&c->sync);
		if (started) {
			return ORCHARD_RUNNING;
		}
	}
	return ready ? ORCHARD_RUNNING : ORCHARD_FAILURE;
}

static void worker_halt(struct orchard_node *node)
{
	struct orchard_worker *w = worker_of(node);

	if (w == NULL || !w->ready) {
		return;
	}

	orchard_port_sync_lock(&w->sync);
	if (node->state == w->job) {
		switch (w->phase) {
		case PHASE_START:
		case PHASE_DONE:
			w->phase = PHASE_IDLE;
			break;
		case PHASE_BUSY:
			w->stop = true;
			/* Ends an orchard_worker_sleep() early */
			orchard_port_sync_wake(&w->sync);
			break;
		default:
			break;
		}
	}
	orchard_port_sync_unlock(&w->sync);
}

static const struct orchard_thread_ops thread_ops = {
	.tick = worker_tick,
	.halt = worker_halt,
};

int orchard_init_leaves(struct orchard_tree *tree, const struct orchard_thread_def *defs,
			size_t num_defs)
{
	int first = 0;

	if (tree->threads != NULL) {
		return -EALREADY;
	}

	for (size_t i = 0; i < num_defs; i++) {
		const struct orchard_thread_def *def = &defs[i];
		size_t n = pool_size(def);
		int rc = 0;

		if (def->run == NULL || n == 0U) {
			rc = -EINVAL;
		} else if (def->init != NULL) {
			rc = def->init(tree->user);
		}
		for (size_t k = 0; k < n; k++) {
			struct orchard_worker *w = &def->worker[k];
			int wrc = rc;

			w->def = def;
			w->user = tree->user;
			w->bb = tree->bb;
			w->ready = false;
			w->index = (uint8_t)k;
			w->job = k; /* count 0: no node has this job */
			w->phase = PHASE_IDLE;
			w->stop = false;
			w->exit = false;
			if (k > 0U && w->stack_size == 0U) {
				w->stack_size = def->worker[0].stack_size; /* POSIX pools */
			}
			if (wrc == 0) {
				wrc = orchard_port_worker_start(w);
			}
			w->ready = (wrc == 0);
			if (rc == 0) {
				rc = wrc;
			}
		}
		if (first == 0 && rc < 0) {
			first = rc;
		}
	}

	tree->threaded = defs;
	tree->num_threaded = num_defs;
	tree->threads = &thread_ops;
	return first;
}

void orchard_deinit_leaves(struct orchard_tree *tree)
{
	if (tree->threads == NULL) {
		return;
	}
	orchard_halt(tree);

	for (size_t i = 0; i < tree->num_threaded; i++) {
		const struct orchard_thread_def *def = &tree->threaded[i];

		for (size_t k = 0; k < pool_size(def); k++) {
			struct orchard_worker *w = &def->worker[k];

			if (!w->ready) {
				continue;
			}
			orchard_port_sync_lock(&w->sync);
			w->exit = true;
			if (w->phase == PHASE_BUSY) {
				w->stop = true;
			}
			orchard_port_sync_wake(&w->sync);
			orchard_port_sync_unlock(&w->sync);
			orchard_port_worker_join(w);
			w->ready = false;
		}
	}
	tree->threads = NULL;
}

int32_t orchard_worker_param(const struct orchard_worker *worker, size_t i)
{
	/* Written before the run started, constant while it runs */
	return (i < ORCHARD_PARAMS_MAX) ? worker->params[i] : 0;
}

void *orchard_worker_ctx(struct orchard_worker *worker)
{
	void *ctx;

	orchard_port_sync_lock(&worker->sync);
	ctx = worker->ctx;
	orchard_port_sync_unlock(&worker->sync);
	return ctx;
}

bool orchard_worker_stopping(struct orchard_worker *worker)
{
	bool stop;

	orchard_port_sync_lock(&worker->sync);
	stop = worker->stop;
	orchard_port_sync_unlock(&worker->sync);
	return stop;
}

bool orchard_worker_sleep(struct orchard_worker *worker, uint32_t ms)
{
	orchard_time_t start = orchard_port_now_ms();
	bool stop;

	orchard_port_sync_lock(&worker->sync);
	while (!worker->stop) {
		/* Unsigned, right across the wrap of a 32-bit clock */
		orchard_time_t elapsed = (orchard_time_t)(orchard_port_now_ms() - start);

		if (elapsed >= ms) {
			break;
		}
		orchard_port_sync_wait(&worker->sync, (uint32_t)(ms - elapsed));
	}
	stop = worker->stop;
	orchard_port_sync_unlock(&worker->sync);
	return !stop;
}

static int worker_out(struct orchard_worker *w, struct orchard_bb_typed t)
{
	int rc = 0;

	orchard_port_sync_lock(&w->sync);
	if (w->out == 0 || w->bb == NULL) {
		rc = -ENOENT;
	} else if (w->stop) {
		/* A halted run must not overwrite what the tree did since */
		rc = -ECANCELED;
	} else {
#if ORCHARD_BLACKBOARD
		orchard_bb_store(w->bb, (int)w->out - 1, t);
#else
		/* Without the blackboard no node has an "out" */
		(void)t;
#endif
	}
	orchard_port_sync_unlock(&w->sync);
	return rc;
}

int orchard_worker_out_int(struct orchard_worker *worker, int32_t v)
{
	struct orchard_bb_typed t = {ORCHARD_BB_TYPE_INT, {.i = v}};

	return worker_out(worker, t);
}

int orchard_worker_out_float(struct orchard_worker *worker, float v)
{
	struct orchard_bb_typed t = {ORCHARD_BB_TYPE_FLOAT, {.f = v}};

	return worker_out(worker, t);
}

int orchard_worker_out_bool(struct orchard_worker *worker, bool v)
{
	struct orchard_bb_typed t = {ORCHARD_BB_TYPE_BOOL, {.b = v}};

	return worker_out(worker, t);
}
