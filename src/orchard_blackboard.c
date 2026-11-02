/*
 * SPDX-License-Identifier: MIT
 */

#include <errno.h>
#include <string.h>

#include <orchard/orchard_blackboard.h>

#include "blackboard.h"

int orchard_bb_init(struct orchard_blackboard *bb, struct orchard_bb_entry *entries,
		    size_t num_entries)
{
	if (num_entries > ORCHARD_BB_MAX_ENTRIES) {
		return -EINVAL;
	}
	bb->entries = entries;
	bb->num_entries = num_entries;
	bb->out = 0;
	orchard_port_bb_lock_init(bb);
	return 0;
}

void orchard_set_blackboard(struct orchard_tree *tree, struct orchard_blackboard *bb)
{
	tree->bb = bb;
}

int orchard_bb_find(const struct orchard_blackboard *bb, const char *name)
{
	for (size_t i = 0; i < bb->num_entries; i++) {
		if (strcmp(bb->entries[i].name, name) == 0) {
			return (int)i;
		}
	}
	return -ENOENT;
}

struct orchard_bb_typed orchard_bb_load(struct orchard_blackboard *bb, int slot)
{
	struct orchard_bb_typed t;
	unsigned int key = orchard_port_bb_lock(bb);

	t.type = bb->entries[slot].type;
	t.v = bb->entries[slot].value;
	orchard_port_bb_unlock(bb, key);
	return t;
}

void orchard_bb_store(struct orchard_blackboard *bb, int slot, struct orchard_bb_typed val)
{
	struct orchard_bb_entry *e = &bb->entries[slot];
	unsigned int key = orchard_port_bb_lock(bb);

	/* Pointers only go to pointers, numbers only to numbers */
	if (ORCHARD_BB_IS_HANDLE(e->type) == ORCHARD_BB_IS_HANDLE(val.type)) {
		switch (e->type) {
		case ORCHARD_BB_TYPE_INT:
			e->value.i = (val.type == ORCHARD_BB_TYPE_FLOAT) ? (int32_t)val.v.f
				     : (val.type == ORCHARD_BB_TYPE_BOOL)  ? (int32_t)val.v.b
									   : val.v.i;
			break;
		case ORCHARD_BB_TYPE_FLOAT:
			e->value.f = (val.type == ORCHARD_BB_TYPE_FLOAT) ? val.v.f
				     : (val.type == ORCHARD_BB_TYPE_BOOL)  ? (float)val.v.b
									   : (float)val.v.i;
			break;
		case ORCHARD_BB_TYPE_BOOL:
			e->value.b = (val.type == ORCHARD_BB_TYPE_FLOAT) ? val.v.f != 0.0f
				     : (val.type == ORCHARD_BB_TYPE_BOOL)  ? val.v.b
									   : val.v.i != 0;
			break;
		default:
			e->value.p = val.v.p;
			break;
		}
	}
	orchard_port_bb_unlock(bb, key);
}

static int32_t to_int(struct orchard_bb_typed t)
{
	switch (t.type) {
	case ORCHARD_BB_TYPE_INT:
		return t.v.i;
	case ORCHARD_BB_TYPE_FLOAT:
		return (int32_t)t.v.f;
	case ORCHARD_BB_TYPE_BOOL:
		return t.v.b ? 1 : 0;
	default:
		return 0;
	}
}

static float to_float(struct orchard_bb_typed t)
{
	return (t.type == ORCHARD_BB_TYPE_FLOAT) ? t.v.f : (float)to_int(t);
}

int32_t orchard_bb_get_int(struct orchard_blackboard *bb, int slot)
{
	return to_int(orchard_bb_load(bb, slot));
}

float orchard_bb_get_float(struct orchard_blackboard *bb, int slot)
{
	return to_float(orchard_bb_load(bb, slot));
}

bool orchard_bb_get_bool(struct orchard_blackboard *bb, int slot)
{
	return to_float(orchard_bb_load(bb, slot)) != 0.0f;
}

void *orchard_bb_get_ptr(struct orchard_blackboard *bb, int slot)
{
	struct orchard_bb_typed t = orchard_bb_load(bb, slot);

	return ORCHARD_BB_IS_HANDLE(t.type) ? t.v.p : NULL;
}

void orchard_bb_set_int(struct orchard_blackboard *bb, int slot, int32_t v)
{
	struct orchard_bb_typed t = {ORCHARD_BB_TYPE_INT, {.i = v}};

	orchard_bb_store(bb, slot, t);
}

void orchard_bb_set_float(struct orchard_blackboard *bb, int slot, float v)
{
	struct orchard_bb_typed t = {ORCHARD_BB_TYPE_FLOAT, {.f = v}};

	orchard_bb_store(bb, slot, t);
}

void orchard_bb_set_bool(struct orchard_blackboard *bb, int slot, bool v)
{
	struct orchard_bb_typed t = {ORCHARD_BB_TYPE_BOOL, {.b = v}};

	orchard_bb_store(bb, slot, t);
}

void orchard_bb_set_ptr(struct orchard_blackboard *bb, int slot, void *v)
{
	struct orchard_bb_typed t = {ORCHARD_BB_TYPE_PTR, {.p = v}};

	orchard_bb_store(bb, slot, t);
}

static int out_typed(struct orchard_blackboard *bb, struct orchard_bb_typed t)
{
	/* Written by the ticking thread only, around the leaf call */
	if (bb->out == 0) {
		return -ENOENT;
	}
	orchard_bb_store(bb, (int)bb->out - 1, t);
	return 0;
}

int orchard_bb_out_int(struct orchard_blackboard *bb, int32_t v)
{
	struct orchard_bb_typed t = {ORCHARD_BB_TYPE_INT, {.i = v}};

	return out_typed(bb, t);
}

int orchard_bb_out_float(struct orchard_blackboard *bb, float v)
{
	struct orchard_bb_typed t = {ORCHARD_BB_TYPE_FLOAT, {.f = v}};

	return out_typed(bb, t);
}

int orchard_bb_out_bool(struct orchard_blackboard *bb, bool v)
{
	struct orchard_bb_typed t = {ORCHARD_BB_TYPE_BOOL, {.b = v}};

	return out_typed(bb, t);
}

int32_t orchard_node_arg(const struct orchard_tree *tree, const struct orchard_node *node)
{
	if ((node->flags & ORCHARD_FLAG_ARG_BB) != 0U && tree->bb != NULL) {
		return orchard_bb_get_int(tree->bb, node->arg);
	}
	return node->arg;
}
