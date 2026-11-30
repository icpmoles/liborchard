/*
 * SPDX-License-Identifier: MIT
 */

#include <string.h>

#include <orchard/orchard.h>

#include <orchard/orchard_demand.h>
#include <orchard/orchard_trace.h>

#include "blackboard.h"
#include "node_types.h"

void orchard_init(struct orchard_tree *tree, struct orchard_node *pool, size_t pool_size,
		  const struct orchard_leaf_def *leaves, size_t num_leaves, void *user,
		  orchard_time_t (*now_ms)(void))
{
	memset(tree, 0, sizeof(*tree));
	tree->pool = pool;
	tree->pool_size = pool_size;
	tree->leaves = leaves;
	tree->num_leaves = num_leaves;
	tree->user = user;
	tree->now_ms = now_ms;
	orchard_seed(tree, 0);
}

/* The time of the next tick: the clock, or the fixed step times the tick number */
static orchard_time_t clock_now(const struct orchard_tree *tree)
{
	if (tree->step_ms != 0U) {
		return (orchard_time_t)tree->ticks * tree->step_ms;
	}
	return (tree->now_ms != NULL) ? tree->now_ms() : 0;
}

void orchard_set_fixed_step(struct orchard_tree *tree, uint32_t step_ms)
{
	tree->step_ms = step_ms;
	tree->now = clock_now(tree);
}

/* splitmix32: expands the seed into the generator's state */
static uint32_t splitmix32(uint32_t *x)
{
	uint32_t z = (*x += 0x9E3779B9U);

	z = (z ^ (z >> 16)) * 0x85EBCA6BU;
	z = (z ^ (z >> 13)) * 0xC2B2AE35U;
	return z ^ (z >> 16);
}

static void reseed(struct orchard_tree *tree)
{
	uint32_t x = tree->seed;

	for (size_t i = 0; i < 4U; i++) {
		tree->rng[i] = splitmix32(&x);
	}
	/* xoshiro's only bad state; splitmix32 never gives four zeros, but cheap to be sure */
	if ((tree->rng[0] | tree->rng[1] | tree->rng[2] | tree->rng[3]) == 0U) {
		tree->rng[0] = 1U;
	}
}

void orchard_seed(struct orchard_tree *tree, uint32_t seed)
{
	tree->seed = seed;
	reseed(tree);
}

static uint32_t rotl(uint32_t x, unsigned int k)
{
	return (x << k) | (x >> (32U - k));
}

/* xoshiro128** 1.1 (Blackman, Vigna) */
uint32_t orchard_rand(struct orchard_tree *tree)
{
	uint32_t *s = tree->rng;
	uint32_t result;
	uint32_t t;

	/* A tree not set up by orchard_init() (orchard.hpp's constexpr Tree) */
	if ((s[0] | s[1] | s[2] | s[3]) == 0U) {
		reseed(tree);
	}
	result = rotl(s[1] * 5U, 7) * 9U;
	t = s[1] << 9;

	s[2] ^= s[0];
	s[3] ^= s[1];
	s[1] ^= s[2];
	s[0] ^= s[3];
	s[2] ^= t;
	s[3] = rotl(s[3], 11);
	return result;
}

/* Lemire's multiply-and-reject: no bias, no division in the common case */
uint32_t orchard_rand_below(struct orchard_tree *tree, uint32_t n)
{
	uint64_t m;

	if (n == 0U) {
		return 0;
	}
	m = (uint64_t)orchard_rand(tree) * n;
	if ((uint32_t)m < n) {
		uint32_t floor = (uint32_t)(-n) % n;

		while ((uint32_t)m < floor) {
			m = (uint64_t)orchard_rand(tree) * n;
		}
	}
	return (uint32_t)(m >> 32);
}

float orchard_rand_float(struct orchard_tree *tree)
{
	return (float)(orchard_rand(tree) >> 8) * (1.0f / 16777216.0f);
}

/* Nearest int32 to `f`, halves away from zero, saturated; NaN is 0 */
static int32_t float_to_int(float f)
{
	if (f != f) {
		return 0;
	}
	if (f >= 2147483520.0f) {
		return INT32_MAX;
	}
	if (f <= -2147483648.0f) {
		return INT32_MIN;
	}
	return (int32_t)((f < 0.0f) ? f - 0.5f : f + 0.5f);
}

/* The real value `v` in fixed point with `q` (<= 30) fraction bits, saturated */
static int32_t int_to_fixed(int32_t v, unsigned int q)
{
	int64_t r = (int64_t)v * ((int64_t)1 << q);

	if (r > INT32_MAX) {
		return INT32_MAX;
	}
	if (r < INT32_MIN) {
		return INT32_MIN;
	}
	return (int32_t)r;
}

static int32_t float_to_fixed(float f, unsigned int q)
{
	return float_to_int(f * (float)((uint32_t)1 << q));
}

#if ORCHARD_PVEC
void orchard_set_pvec(struct orchard_tree *tree, struct orchard_pv *pv, size_t n)
{
	tree->pvec = pv;
	tree->pvec_size = (pv != NULL) ? n : 0U;
}

int orchard_pvec_set_int(struct orchard_tree *tree, size_t i, int32_t v)
{
	if (i >= tree->pvec_size) {
		return -1;
	}
	tree->pvec[i].v.i = v;
	tree->pvec[i].type = ORCHARD_PV_INT;
	return 0;
}

int orchard_pvec_set_float(struct orchard_tree *tree, size_t i, float v)
{
	if (i >= tree->pvec_size) {
		return -1;
	}
	tree->pvec[i].v.f = v;
	tree->pvec[i].type = ORCHARD_PV_FLOAT;
	return 0;
}

int32_t orchard_pvec_int(const struct orchard_tree *tree, size_t i)
{
	const struct orchard_pv *pv;

	if (i >= tree->pvec_size) {
		return 0;
	}
	pv = &tree->pvec[i];
	return (pv->type == ORCHARD_PV_FLOAT) ? float_to_int(pv->v.f) : pv->v.i;
}

float orchard_pvec_float(const struct orchard_tree *tree, size_t i)
{
	const struct orchard_pv *pv;

	if (i >= tree->pvec_size) {
		return 0.0f;
	}
	pv = &tree->pvec[i];
	return (pv->type == ORCHARD_PV_FLOAT) ? pv->v.f : (float)pv->v.i;
}
#endif

int32_t orchard_node_arg(const struct orchard_tree *tree, const struct orchard_node *node)
{
#if ORCHARD_PVEC
	if ((node->flags & ORCHARD_FLAG_ARG_PV) != 0U) {
		return orchard_pvec_int(tree, (size_t)node->arg);
	}
#endif
#if ORCHARD_BLACKBOARD
	if ((node->flags & ORCHARD_FLAG_ARG_BB) != 0U && tree->bb != NULL) {
		return orchard_bb_get_int(tree->bb, node->arg);
	}
#endif
	(void)tree;
	return node->arg;
}

int32_t orchard_fixed_from_int(int32_t v, unsigned int q)
{
	return (q == 0U) ? v : int_to_fixed(v, q);
}

int32_t orchard_fixed_from_float(float f, unsigned int q)
{
	return float_to_fixed(f, q);
}

void orchard_set_params(struct orchard_tree *tree, struct orchard_param *params, size_t n)
{
	tree->params = params;
	tree->params_size = (params != NULL) ? n : 0U;
	tree->num_params = 0;
}

/* Position of (node, index) in the sorted storage, or where it would go */
static size_t param_pos(const struct orchard_tree *tree, uint16_t node, uint8_t index, bool *found)
{
	uint32_t key = ((uint32_t)node << 8) | index;
	size_t lo = 0;
	size_t hi = tree->num_params;

	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2U;
		const struct orchard_param *p = &tree->params[mid];
		uint32_t k = ((uint32_t)p->node << 8) | p->index;

		if (k == key) {
			*found = true;
			return mid;
		}
		if (k < key) {
			lo = mid + 1U;
		} else {
			hi = mid;
		}
	}
	*found = false;
	return lo;
}

int orchard_param_put(struct orchard_tree *tree, const struct orchard_node *node, size_t i,
		      int32_t value, uint8_t src)
{
	size_t idx = (size_t)(node - tree->pool);
	struct orchard_param *p;
	bool found;
	size_t pos;

	if (i >= node->leaf->num_params || idx > UINT16_MAX) {
		return -1;
	}
	pos = param_pos(tree, (uint16_t)idx, (uint8_t)i, &found);
	if (!found) {
		if (tree->num_params >= tree->params_size) {
			return -1;
		}
		memmove(&tree->params[pos + 1U], &tree->params[pos],
			(tree->num_params - pos) * sizeof(tree->params[0]));
		tree->num_params++;
	}
	p = &tree->params[pos];
	p->value = value;
	p->node = (uint16_t)idx;
	p->index = (uint8_t)i;
	p->src = src;
	return 0;
}

const struct orchard_param *orchard_param_get(const struct orchard_tree *tree,
					      const struct orchard_node *node, size_t i)
{
	size_t idx = (size_t)(node - tree->pool);
	bool found;
	size_t pos;

	if (tree->num_params == 0U || idx > UINT16_MAX || i > UINT8_MAX) {
		return NULL;
	}
	pos = param_pos(tree, (uint16_t)idx, (uint8_t)i, &found);
	return found ? &tree->params[pos] : NULL;
}

int32_t orchard_node_param(const struct orchard_tree *tree, const struct orchard_node *node,
			   size_t i)
{
	const struct orchard_param *p;
	unsigned int q;

	if (node == NULL || !orchard_type_is_leaf(node->type) || i >= node->leaf->num_params ||
	    i >= ORCHARD_PARAMS_MAX) {
		return 0;
	}
	p = orchard_param_get(tree, node, i);
	if (p == NULL) {
		return node->leaf->params[i].def;
	}
	q = node->leaf->params[i].frac_bits;
	switch (p->src) {
#if ORCHARD_BLACKBOARD
	case ORCHARD_PARAM_ENTRY:
		if (tree->bb == NULL) {
			return 0;
		}
		if (q == 0U) {
			return orchard_bb_get_int(tree->bb, p->value);
		} else {
			struct orchard_bb_typed t = orchard_bb_load(tree->bb, p->value);

			if (t.type == ORCHARD_BB_TYPE_FLOAT) {
				return float_to_fixed(t.v.f, q);
			}
			return int_to_fixed((t.type == ORCHARD_BB_TYPE_BOOL) ? (int32_t)t.v.b : t.v.i, q);
		}
#endif
#if ORCHARD_PVEC
	case ORCHARD_PARAM_PVEC:
		if ((size_t)p->value >= tree->pvec_size) {
			return 0;
		}
		if (tree->pvec[p->value].type == ORCHARD_PV_FLOAT) {
			return float_to_fixed(tree->pvec[p->value].v.f, q);
		}
		return orchard_fixed_from_int(tree->pvec[p->value].v.i, q);
#endif
	default:
		return p->value;
	}
}

float orchard_node_param_float(const struct orchard_tree *tree, const struct orchard_node *node,
			       size_t i)
{
	int32_t v = orchard_node_param(tree, node, i);
	unsigned int q = 0;

	if (node != NULL && orchard_type_is_leaf(node->type) && i < node->leaf->num_params) {
		q = node->leaf->params[i].frac_bits;
	}
	return (float)v / (float)((uint32_t)1 << q);
}

int32_t orchard_leaf_param(const struct orchard_tree *tree, size_t i)
{
	return orchard_node_param(tree, tree->leaf_node, i);
}

float orchard_leaf_param_float(const struct orchard_tree *tree, size_t i)
{
	return orchard_node_param_float(tree, tree->leaf_node, i);
}

static void deinit_nodes(struct orchard_tree *tree, size_t end)
{
	/* Reverse order, as a rollback undoes what succeeded */
	while (end-- > 0) {
		struct orchard_node *node = &tree->pool[end];

		/* The bit means something else on other nodes (math: ORCHARD_FLAG_FLOAT) */
		if (orchard_type_is_leaf(node->type) && (node->flags & ORCHARD_FLAG_INIT) != 0U) {
			if (node->leaf->deinit != NULL) {
				node->leaf->deinit(tree->user, node->ctx);
			}
			node->flags &= (uint8_t)~ORCHARD_FLAG_INIT;
			node->ctx = NULL;
		}
	}
}

int orchard_init_nodes(struct orchard_tree *tree, const char **err_name)
{
#if ORCHARD_NODE_IDS
	orchard_ids_fill(tree);
#endif
	tree->now = clock_now(tree);
	for (size_t i = 0; i < tree->used; i++) {
		struct orchard_node *node = &tree->pool[i];
		int rc;

		if (!orchard_type_is_leaf(node->type) || node->leaf->init == NULL) {
			continue;
		}
		node->ctx = NULL;
		tree->leaf_node = node;
		rc = node->leaf->init(tree->user, orchard_node_arg(tree, node), &node->ctx);
		tree->leaf_node = NULL;
		if (rc != 0) {
			deinit_nodes(tree, i);
			if (err_name != NULL) {
				*err_name = node->leaf->name;
			}
			return rc;
		}
		node->flags |= ORCHARD_FLAG_INIT;
	}
	return 0;
}

void orchard_clear(struct orchard_tree *tree)
{
	/* Running threaded leaves must not report into the next tree */
	orchard_halt(tree);
	deinit_nodes(tree, tree->used);
	tree->used = 0;
	tree->num_params = 0;
	tree->root = NULL;
	tree->ticks = 0;
	tree->gen++;
#if ORCHARD_PVEC
	tree->pvec_need = 0;
#endif
	reseed(tree);
	tree->now = clock_now(tree);
#if ORCHARD_TRACE || ORCHARD_STATS || ORCHARD_NODE_IDS
	orchard_observe_reset(tree);
#endif
}

#if ORCHARD_DEMAND
/* The demand in a scope or renew node's "resource" entry */
static struct orchard_demand *demand_of(const struct orchard_tree *tree,
					const struct orchard_node *node)
{
	return (struct orchard_demand *)orchard_bb_load(tree->bb, orchard_node_slot(node)).v.p;
}
#endif

/* Reset a node that was RUNNING and is not going to be ticked to completion */
static void halt_node(struct orchard_tree *tree, struct orchard_node *node)
{
	if (node->status != ORCHARD_RUNNING) {
		return;
	}
	for (struct orchard_node *c = node->child; c != NULL; c = c->next) {
		halt_node(tree, c);
	}
	if (node->type == ORCHARD_THREADED && tree->threads != NULL) {
		tree->threads->halt(node);
	}
#if ORCHARD_DEMAND
	if (node->type == ORCHARD_SCOPE) {
		orchard_demand_release(demand_of(tree, node));
	}
#endif
#if ORCHARD_TRACE || ORCHARD_STATS
	orchard_observe_halt(tree, node);
#endif
	node->status = ORCHARD_IDLE;
	node->cur = NULL;
	node->state = 0;
}

static enum orchard_status tick_node(struct orchard_tree *tree, struct orchard_node *node);

/* Start time of wait, timeout and delay: state, plus state_hi with a 64-bit clock */
static void set_wait_start(struct orchard_node *node, orchard_time_t t)
{
	node->state = (uint32_t)t;
#if ORCHARD_TIME_64BIT
	node->state_hi = (uint32_t)(t >> 32);
#endif
}

static orchard_time_t wait_start(const struct orchard_node *node)
{
#if ORCHARD_TIME_64BIT
	return ((orchard_time_t)node->state_hi << 32) | node->state;
#else
	return node->state;
#endif
}

/* Whether the node's "ms" passed since it started; starts the clock on the first tick */
static bool time_is_up(const struct orchard_tree *tree, struct orchard_node *node)
{
	int32_t ms = orchard_node_arg(tree, node);

	if (node->status != ORCHARD_RUNNING) {
		set_wait_start(node, tree->now);
	}
	/* Unsigned: with a 32-bit clock the difference is right across the wrap */
	return ms <= 0 || (orchard_time_t)(tree->now - wait_start(node)) >= (orchard_time_t)ms;
}

#if ORCHARD_BLACKBOARD
/* The typed value of a set or check node's "value": literal int, or its entry */
static struct orchard_bb_typed node_value(const struct orchard_tree *tree,
					  const struct orchard_node *node)
{
	struct orchard_bb_typed t = {ORCHARD_BB_TYPE_INT, {.i = node->arg}};

	if ((node->flags & ORCHARD_FLAG_ARG_BB) != 0U) {
		t = orchard_bb_load(tree->bb, node->arg);
	}
#if ORCHARD_PVEC
	if ((node->flags & ORCHARD_FLAG_ARG_PV) != 0U) {
		if ((size_t)node->arg < tree->pvec_size &&
		    tree->pvec[node->arg].type == ORCHARD_PV_FLOAT) {
			t.type = ORCHARD_BB_TYPE_FLOAT;
			t.v.f = tree->pvec[node->arg].v.f;
		} else {
			t.v.i = orchard_pvec_int(tree, (size_t)node->arg);
		}
	}
#endif
	return t;
}

static enum orchard_status tick_set(const struct orchard_tree *tree, const struct orchard_node *node)
{
	if (tree->bb == NULL) {
		return ORCHARD_FAILURE;
	}
	orchard_bb_store(tree->bb, orchard_node_slot(node), node_value(tree, node));
	return ORCHARD_SUCCESS;
}

static bool compare(int64_t a, int64_t b, unsigned int op)
{
	switch (op) {
	case ORCHARD_OP_NE:
		return a != b;
	case ORCHARD_OP_LT:
		return a < b;
	case ORCHARD_OP_LE:
		return a <= b;
	case ORCHARD_OP_GT:
		return a > b;
	case ORCHARD_OP_GE:
		return a >= b;
	default:
		return a == b;
	}
}

static bool comparef(float a, float b, unsigned int op)
{
	/* Same table as compare(): <, ==, > on floats are what is needed */
	return compare((a > b) - (a < b), 0, op);
}

static int64_t as_int(struct orchard_bb_typed t)
{
	return (t.type == ORCHARD_BB_TYPE_BOOL) ? (int64_t)t.v.b : (int64_t)t.v.i;
}

static float as_float(struct orchard_bb_typed t)
{
	return (t.type == ORCHARD_BB_TYPE_FLOAT) ? t.v.f : (float)as_int(t);
}

static enum orchard_status tick_check(const struct orchard_tree *tree,
				      const struct orchard_node *node)
{
	struct orchard_bb_typed a, b;
	unsigned int op = (node->flags & ORCHARD_FLAG_OP_MASK) >> ORCHARD_FLAG_OP_SHIFT;
	bool ok;

	if (tree->bb == NULL) {
		return ORCHARD_FAILURE;
	}
	a = orchard_bb_load(tree->bb, orchard_node_slot(node));
	b = node_value(tree, node);
	if (a.type == ORCHARD_BB_TYPE_FLOAT || b.type == ORCHARD_BB_TYPE_FLOAT) {
		ok = comparef(as_float(a), as_float(b), op);
	} else {
		ok = compare(as_int(a), as_int(b), op);
	}
	return ok ? ORCHARD_SUCCESS : ORCHARD_FAILURE;
}
#endif /* ORCHARD_BLACKBOARD */

/*
 * Sequence and fallback differ only in which child status ends the loop:
 * FAILURE for a sequence, SUCCESS for a fallback.
 */
static enum orchard_status tick_composite(struct orchard_tree *tree, struct orchard_node *node,
					  enum orchard_status stop, bool reactive)
{
	struct orchard_node *c = node->child;

	/* Memory variants resume at the child that was running */
	if (!reactive && node->cur != NULL) {
		c = node->cur;
	}
	enum orchard_status s;
	for (; c != NULL; c = c->next) {
		s = tick_node(tree, c);

		if (s == ORCHARD_RUNNING || s == stop) {
			/* A reactive node may have moved on from a later running child */
			if (node->cur != NULL && node->cur != c) {
				halt_node(tree, node->cur);
			}
			node->cur = (s == ORCHARD_RUNNING) ? c : NULL;
			return s;
		}
	}

	node->cur = NULL;
	return (stop == ORCHARD_FAILURE) ? ORCHARD_SUCCESS : ORCHARD_FAILURE;
}

static void halt_running_children(struct orchard_tree *tree, struct orchard_node *node)
{
	for (struct orchard_node *c = node->child; c != NULL; c = c->next) {
		halt_node(tree, c);
	}
}

/* A threshold as written: negative counts from the end, -1 is "all n" */
static int threshold(int16_t t, int n)
{
	return (t < 0) ? n + 1 + t : t;
}

/*
 * Ticks every child that has not finished in this run (bit set in state),
 * then decides: SUCCESS once `success` children succeeded, FAILURE once
 * `failure` failed or success is out of reach. The others are halted then.
 */
static enum orchard_status tick_parallel(struct orchard_tree *tree, struct orchard_node *node)
{
	int n = 0, ok = 0, ko = 0, need_ok, need_ko;
	uint32_t bit = 1;

	for (struct orchard_node *c = node->child; c != NULL; c = c->next, bit <<= 1) {
		if ((node->state & bit) == 0U && tick_node(tree, c) != ORCHARD_RUNNING) {
			node->state |= bit;
		}
		if ((node->state & bit) != 0U) {
			if (c->status == ORCHARD_SUCCESS) {
				ok++;
			} else {
				ko++;
			}
		}
		n++;
	}

	need_ok = threshold((int16_t)(node->arg & 0xFFFF), n);
	need_ko = threshold((int16_t)((uint32_t)node->arg >> 16), n);
	if (ok >= need_ok) {
		halt_running_children(tree, node);
		return ORCHARD_SUCCESS;
	}
	if (ko >= need_ko || ko > n - need_ok) {
		halt_running_children(tree, node);
		return ORCHARD_FAILURE;
	}
	return ORCHARD_RUNNING;
}

/* The condition decides once; the chosen branch runs to completion */
static enum orchard_status tick_if_then_else(struct orchard_tree *tree, struct orchard_node *node)
{
	struct orchard_node *then_branch = node->child->next;
	enum orchard_status s;

	if (node->cur == NULL) {
		s = tick_node(tree, node->child);
		if (s == ORCHARD_RUNNING) {
			return ORCHARD_RUNNING;
		}
		node->cur = (s == ORCHARD_SUCCESS) ? then_branch : then_branch->next;
		if (node->cur == NULL) {
			return ORCHARD_FAILURE;
		}
	}
	s = tick_node(tree, node->cur);
	if (s != ORCHARD_RUNNING) {
		node->cur = NULL;
	}
	return s;
}

/* The condition is re-checked every tick; the branch it no longer picks is halted */
static enum orchard_status tick_while_do_else(struct orchard_tree *tree, struct orchard_node *node)
{
	struct orchard_node *do_branch = node->child->next;
	struct orchard_node *else_branch = do_branch->next;
	struct orchard_node *target, *other;
	enum orchard_status s = tick_node(tree, node->child);

	if (s == ORCHARD_RUNNING) {
		return ORCHARD_RUNNING;
	}
	target = (s == ORCHARD_SUCCESS) ? do_branch : else_branch;
	other = (s == ORCHARD_SUCCESS) ? else_branch : do_branch;
	if (other != NULL) {
		halt_node(tree, other);
	}
	return (target != NULL) ? tick_node(tree, target) : ORCHARD_FAILURE;
}

#if ORCHARD_BLACKBOARD
/* Child number "key", the last one if out of range; switching halts the old one */
static enum orchard_status tick_switch(struct orchard_tree *tree, struct orchard_node *node)
{
	int32_t k = (tree->bb != NULL) ? orchard_bb_get_int(tree->bb, orchard_node_slot(node)) : -1;
	struct orchard_node *target = node->child;
	enum orchard_status s;

	for (int32_t i = 0; target->next != NULL && i != k; i++) {
		target = target->next;
	}
	if (k < 0) {
		while (target->next != NULL) {
			target = target->next;
		}
	}
	if (node->cur != NULL && node->cur != target) {
		halt_node(tree, node->cur);
	}
	s = tick_node(tree, target);
	node->cur = (s == ORCHARD_RUNNING) ? target : NULL;
	return s;
}
#endif

/*
 * repeat: run again after SUCCESS, "n" times in all; FAILURE ends it.
 * retry: the mirror image. One run of the child per tick at most, so a child
 * that finishes at once cannot spin inside a tick. n < 0: no limit.
 */
static enum orchard_status tick_repeat(struct orchard_tree *tree, struct orchard_node *node)
{
	enum orchard_status again = (node->type == ORCHARD_REPEAT) ? ORCHARD_SUCCESS : ORCHARD_FAILURE;
	int32_t n = orchard_node_arg(tree, node);
	enum orchard_status s;

	if (n == 0) {
		return ORCHARD_SUCCESS;
	}
	s = tick_node(tree, node->child);
	if (s != again) {
		return s;
	}
	node->state++;
	return (n > 0 && node->state >= (uint32_t)n) ? again : ORCHARD_RUNNING;
}

static enum orchard_status tick_node(struct orchard_tree *tree, struct orchard_node *node)
{
	enum orchard_status s;
#if ORCHARD_TRACE || ORCHARD_STATS
	uint8_t prev = node->status;
#endif

	switch (node->type) {
	case ORCHARD_SEQUENCE:
		s = tick_composite(tree, node, ORCHARD_FAILURE, false);
		break;
	case ORCHARD_FALLBACK:
		s = tick_composite(tree, node, ORCHARD_SUCCESS, false);
		break;
	case ORCHARD_REACTIVE_SEQUENCE:
		s = tick_composite(tree, node, ORCHARD_FAILURE, true);
		break;
	case ORCHARD_REACTIVE_FALLBACK:
		s = tick_composite(tree, node, ORCHARD_SUCCESS, true);
		break;
	case ORCHARD_INVERT:
		s = tick_node(tree, node->child);
		if (s != ORCHARD_RUNNING) {
			s = (s == ORCHARD_SUCCESS) ? ORCHARD_FAILURE : ORCHARD_SUCCESS;
		}
		break;
	case ORCHARD_WAIT:
		s = time_is_up(tree, node) ? ORCHARD_SUCCESS : ORCHARD_RUNNING;
		break;
	case ORCHARD_LEAF:
#if ORCHARD_BLACKBOARD
		/* The leaf's "out" entry, for orchard_bb_out_int() during the call */
		if (tree->bb != NULL) {
			tree->bb->out = node->slot;
		}
#endif
		tree->leaf_node = node;
		s = node->leaf->fn(tree->user, orchard_node_arg(tree, node), &node->state);
		tree->leaf_node = NULL;
#if ORCHARD_BLACKBOARD
		if (tree->bb != NULL) {
			tree->bb->out = 0;
		}
#endif
		if (s > ORCHARD_RUNNING) {
			s = ORCHARD_FAILURE;
		}
		break;
	case ORCHARD_THREADED:
		/* Without orchard_init_leaves() there is no thread to run it */
		s = (tree->threads != NULL)
			    ? tree->threads->tick(tree, node, orchard_node_arg(tree, node))
			    : ORCHARD_FAILURE;
		break;
#if ORCHARD_BLACKBOARD
	case ORCHARD_SET:
		s = tick_set(tree, node);
		break;
	case ORCHARD_CHECK:
		s = tick_check(tree, node);
		break;
#endif
#if ORCHARD_MATH
	case ORCHARD_MATH2:
	case ORCHARD_MATH1:
	case ORCHARD_MATH_CONDITION:
		s = orchard_math_tick(tree, node);
		break;
#endif
	case ORCHARD_PARALLEL:
		s = tick_parallel(tree, node);
		break;
	case ORCHARD_IF_THEN_ELSE:
		s = tick_if_then_else(tree, node);
		break;
	case ORCHARD_WHILE_DO_ELSE:
		s = tick_while_do_else(tree, node);
		break;
#if ORCHARD_BLACKBOARD
	case ORCHARD_SWITCH:
		s = tick_switch(tree, node);
		break;
#endif
	case ORCHARD_FORCE_SUCCESS:
	case ORCHARD_FORCE_FAILURE:
		s = tick_node(tree, node->child);
		if (s != ORCHARD_RUNNING) {
			s = (node->type == ORCHARD_FORCE_SUCCESS) ? ORCHARD_SUCCESS : ORCHARD_FAILURE;
		}
		break;
	case ORCHARD_REPEAT:
	case ORCHARD_RETRY:
		s = tick_repeat(tree, node);
		break;
	case ORCHARD_KEEP_RUNNING:
		s = tick_node(tree, node->child);
		if (s == ORCHARD_SUCCESS) {
			s = ORCHARD_RUNNING;
		}
		break;
	case ORCHARD_TIMEOUT:
		if (time_is_up(tree, node)) {
			halt_node(tree, node->child);
			s = ORCHARD_FAILURE;
		} else {
			s = tick_node(tree, node->child);
		}
		break;
	case ORCHARD_DELAY:
		s = time_is_up(tree, node) ? tick_node(tree, node->child) : ORCHARD_RUNNING;
		break;
	case ORCHARD_RUN_ONCE:
		if ((node->flags & ORCHARD_FLAG_DONE) != 0U) {
			s = ((node->flags & ORCHARD_FLAG_PASSED) != 0U) ? ORCHARD_SUCCESS
									 : ORCHARD_FAILURE;
		} else {
			s = tick_node(tree, node->child);
			if (s != ORCHARD_RUNNING) {
				node->flags |= (uint8_t)(ORCHARD_FLAG_DONE |
							 ((s == ORCHARD_SUCCESS) ? ORCHARD_FLAG_PASSED : 0U));
			}
		}
		break;
#if ORCHARD_DEMAND
	case ORCHARD_SCOPE:
		/* Held from the first tick until the child finishes or is halted */
		if (node->status != ORCHARD_RUNNING) {
			orchard_demand_hold(demand_of(tree, node));
		}
		s = tick_node(tree, node->child);
		if (s != ORCHARD_RUNNING) {
			orchard_demand_release(demand_of(tree, node));
		}
		break;
	case ORCHARD_RENEW:
		orchard_demand_renew(demand_of(tree, node));
		s = ORCHARD_SUCCESS;
		break;
#endif
	case ORCHARD_ALWAYS_SUCCESS:
		s = ORCHARD_SUCCESS;
		break;
	case ORCHARD_ALWAYS_FAILURE:
		s = ORCHARD_FAILURE;
		break;
	default:
		s = ORCHARD_FAILURE;
		break;
	}

	node->status = (uint8_t)s;
	node->flags |= ORCHARD_FLAG_TICKED;
	if (s != ORCHARD_RUNNING) {
		node->state = 0;
	}
#if ORCHARD_TRACE || ORCHARD_STATS
	orchard_observe(tree, node, prev, s);
#endif
	return s;
}

enum orchard_status orchard_tick(struct orchard_tree *tree)
{
	if (tree->root == NULL) {
		return ORCHARD_FAILURE;
	}
	/* Cheap next to the tick itself, and keeps "ticked" exact for reporting */
	for (size_t i = 0; i < tree->used; i++) {
		tree->pool[i].flags &= (uint8_t)~ORCHARD_FLAG_TICKED;
	}
	tree->now = clock_now(tree);
	tree->ticks++;
	{
		enum orchard_status s = tick_node(tree, tree->root);

#if ORCHARD_STATS
		tree->last_now = tree->now;
#endif
		return s;
	}
}

void orchard_halt(struct orchard_tree *tree)
{
	if (tree->root != NULL) {
		halt_node(tree, tree->root);
	}
}

void orchard_restart(struct orchard_tree *tree)
{
	orchard_halt(tree);
	for (size_t i = 0; i < tree->used; i++) {
		struct orchard_node *node = &tree->pool[i];

		node->status = ORCHARD_IDLE;
		node->cur = NULL;
		node->state = 0;
#if ORCHARD_TIME_64BIT
		node->state_hi = 0;
#endif
		node->flags &= (uint8_t)~ORCHARD_FLAG_TICKED;
		if (node->type == ORCHARD_RUN_ONCE) {
			node->flags &= (uint8_t)~(ORCHARD_FLAG_DONE | ORCHARD_FLAG_PASSED);
		}
	}
	tree->ticks = 0;
	reseed(tree);
	tree->now = clock_now(tree);
}
