/*
 * SPDX-License-Identifier: MIT
 *
 * Threaded leaves. The OS-specific parts are in port_posix.c / port_zephyr.c.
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

static struct orchard_worker *worker_of(const struct orchard_node *node)
{
	/* The leaf of a threaded node is the first member of its orchard_thread_def */
	return ((const struct orchard_thread_def *)(const void *)node->leaf)->worker;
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
	struct orchard_worker *w = worker_of(node);
	enum orchard_status s = ORCHARD_RUNNING;

	(void)tree;
	if (!w->ready) {
		return ORCHARD_FAILURE;
	}

	orchard_port_sync_lock(&w->sync);
	if (node->state != 0 && node->state == w->job) {
		/* Our run: collect the result once it is there */
		if (w->phase == PHASE_DONE) {
			s = (enum orchard_status)w->result;
			w->phase = PHASE_IDLE;
		}
	} else if (w->phase == PHASE_IDLE) {
		w->job = (w->job == UINT32_MAX) ? 1U : w->job + 1U;
		w->arg = arg;
		w->ctx = node->ctx;
		w->out = node->slot;
		w->stop = false;
		w->phase = PHASE_START;
		node->state = w->job;
		orchard_port_sync_wake(&w->sync);
	}
	/* Else a halted run is still stopping: start on a later tick */
	orchard_port_sync_unlock(&w->sync);
	return s;
}

static void worker_halt(struct orchard_node *node)
{
	struct orchard_worker *w = worker_of(node);

	if (!w->ready || node->state == 0) {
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
		struct orchard_worker *w = def->worker;
		int rc = 0;

		if (def->run == NULL || w == NULL) {
			rc = -EINVAL;
		} else {
			w->def = def;
			w->user = tree->user;
			w->bb = tree->bb;
			w->ready = false;
			w->job = 0;
			w->phase = PHASE_IDLE;
			w->stop = false;
			w->exit = false;
			if (def->init != NULL) {
				rc = def->init(tree->user);
			}
			if (rc == 0) {
				rc = orchard_port_worker_start(w);
			}
			w->ready = (rc == 0);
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
		struct orchard_worker *w = tree->threaded[i].worker;

		if (w == NULL || !w->ready) {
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
	tree->threads = NULL;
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
