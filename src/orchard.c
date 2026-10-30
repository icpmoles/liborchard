/*
 * SPDX-License-Identifier: MIT
 */

#include <string.h>

#include <orchard/orchard.h>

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
}

void orchard_clear(struct orchard_tree *tree)
{
	tree->used = 0;
	tree->root = NULL;
	tree->ticks = 0;
	tree->gen++;
}

/* Reset a node that was RUNNING and is not going to be ticked to completion */
static void halt_node(struct orchard_node *node)
{
	if (node->status != ORCHARD_RUNNING) {
		return;
	}
	for (struct orchard_node *c = node->child; c != NULL; c = c->next) {
		halt_node(c);
	}
	node->status = ORCHARD_IDLE;
	node->cur = NULL;
	node->state = 0;
}

static enum orchard_status tick_node(struct orchard_tree *tree, struct orchard_node *node);

/* A wait node's start time: state, plus state_hi with a 64-bit clock */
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

	for (; c != NULL; c = c->next) {
		enum orchard_status s = tick_node(tree, c);

		if (s == ORCHARD_RUNNING || s == stop) {
			/* A reactive node may have moved on from a later running child */
			if (node->cur != NULL && node->cur != c) {
				halt_node(node->cur);
			}
			node->cur = (s == ORCHARD_RUNNING) ? c : NULL;
			return s;
		}
	}

	node->cur = NULL;
	return (stop == ORCHARD_FAILURE) ? ORCHARD_SUCCESS : ORCHARD_FAILURE;
}

static enum orchard_status tick_node(struct orchard_tree *tree, struct orchard_node *node)
{
	enum orchard_status s;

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
		if (node->status != ORCHARD_RUNNING) {
			set_wait_start(node, tree->now_ms());
		}
		/* Unsigned: with a 32-bit clock the difference is right across the wrap */
		s = (orchard_time_t)(tree->now_ms() - wait_start(node)) >= (orchard_time_t)node->arg
			    ? ORCHARD_SUCCESS
			    : ORCHARD_RUNNING;
		break;
	case ORCHARD_LEAF:
		s = node->leaf->fn(tree->user, node->arg, &node->state);
		if (s > ORCHARD_RUNNING) {
			s = ORCHARD_FAILURE;
		}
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
	tree->ticks++;
	return tick_node(tree, tree->root);
}

void orchard_halt(struct orchard_tree *tree)
{
	if (tree->root != NULL) {
		halt_node(tree->root);
	}
}
