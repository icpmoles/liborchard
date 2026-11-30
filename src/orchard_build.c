/*
 * SPDX-License-Identifier: MIT
 *
 * Builds a tree from C calls. Same nodes and checks as the JSON loader.
 *
 * While building, a node's `cur` points to its parent (composites only use
 * `cur` while ticking). This catches a node added twice, which would corrupt
 * the sibling list. orchard_build_end() resets it.
 */

#include <stdarg.h>
#include <string.h>

#include <orchard/orchard_blackboard.h>
#include <orchard/orchard_build.h>

#include "node_types.h"

static struct orchard_node *fail(struct orchard_builder *b, const char *msg)
{
	if (b->err == NULL) {
		b->err = msg;
	}
	return NULL;
}

static struct orchard_node *new_node(struct orchard_builder *b, int type)
{
	struct orchard_tree *tree = b->tree;
	struct orchard_node *node;

	if (b->err != NULL) {
		return NULL;
	}
	if (tree->used >= tree->pool_size) {
		return fail(b, "node pool exhausted");
	}
	node = &tree->pool[tree->used++];
	memset(node, 0, sizeof(*node));
	node->type = (uint8_t)type;
	node->status = ORCHARD_IDLE;
	return node;
}

/* Child list entries must be fresh nodes of this tree, each used once */
static bool adopt(struct orchard_builder *b, struct orchard_node *parent,
		  struct orchard_node *child)
{
	const struct orchard_tree *tree = b->tree;

	if (child < tree->pool || child >= tree->pool + tree->used) {
		fail(b, "node is not from this tree");
		return false;
	}
	if (child->cur != NULL) {
		fail(b, "node already has a parent");
		return false;
	}
	child->cur = parent;
	return true;
}

void orchard_build_begin(struct orchard_builder *b, struct orchard_tree *tree)
{
	b->tree = tree;
	b->err = NULL;
	b->err_name = NULL;
	orchard_clear(tree);
}

static size_t count_nodes(const struct orchard_node *node)
{
	size_t n = 1;

	for (const struct orchard_node *c = node->child; c != NULL; c = c->next) {
		n += count_nodes(c);
	}
	return n;
}

int orchard_build_end(struct orchard_builder *b, struct orchard_node *root)
{
	struct orchard_tree *tree = b->tree;

	if (b->err == NULL) {
		if (root == NULL) {
			fail(b, "no root node");
		} else if (root->cur != NULL) {
			fail(b, "root is a child of another node");
		} else if (count_nodes(root) != tree->used) {
			fail(b, "node created but not added to the tree");
		}
	}
	if (b->err != NULL) {
		orchard_clear(tree);
		return -1;
	}

	for (size_t i = 0; i < tree->used; i++) {
		tree->pool[i].cur = NULL;
	}
	tree->root = root;
	if (orchard_init_nodes(tree, &b->err_name) != 0) {
		fail(b, "leaf init failed");
		orchard_clear(tree);
		return -1;
	}
	return 0;
}

struct orchard_node *orchard_new_composite(struct orchard_builder *b, int type, ...)
{
	struct orchard_node *node;
	struct orchard_node **tail;
	struct orchard_node *child;
	va_list ap;

	const struct orchard_type_desc *d = orchard_type_desc((uint8_t)type);
	size_t n = 0;

	/* No description: a type that is not built in (switch without the blackboard) */
	if (d == NULL ||
	    (type != ORCHARD_SEQUENCE && type != ORCHARD_FALLBACK &&
	     type != ORCHARD_REACTIVE_SEQUENCE && type != ORCHARD_REACTIVE_FALLBACK &&
	     type != ORCHARD_PARALLEL && type != ORCHARD_IF_THEN_ELSE &&
	     type != ORCHARD_WHILE_DO_ELSE && type != ORCHARD_SWITCH)) {
		return fail(b, "not a composite node type");
	}
	node = new_node(b, type);
	if (node != NULL && type == ORCHARD_PARALLEL) {
		/* All must succeed, one failure fails */
		node->arg = (int32_t)((1UL << 16) | 0xFFFFU);
	}

	/*
	 * A NULL child ends the list early, but it is either ORCHARD_END or an
	 * error that is already recorded, so the result is never used.
	 */
	tail = (node != NULL) ? &node->child : NULL;
	va_start(ap, type);
	while ((child = va_arg(ap, struct orchard_node *)) != NULL) {
		if (tail != NULL && adopt(b, node, child)) {
			*tail = child;
			tail = &child->next;
			n++;
		}
	}
	va_end(ap);

	if (b->err != NULL) {
		return NULL;
	}
	if (n < d->min_children || (d->max_children != ANY_CHILDREN && n > d->max_children)) {
		return fail(b, d->children_msg);
	}
	return node;
}

struct orchard_node *orchard_new_invert(struct orchard_builder *b, struct orchard_node *child)
{
	struct orchard_node *node = new_node(b, ORCHARD_INVERT);

	if (node == NULL || child == NULL) {
		return fail(b, "invert needs exactly one child");
	}
	if (!adopt(b, node, child)) {
		return NULL;
	}
	node->child = child;
	return node;
}

struct orchard_node *orchard_new_wait(struct orchard_builder *b, int32_t ms)
{
	struct orchard_node *node;

	if (ms < 0) {
		return fail(b, "wait needs \"ms\" >= 0");
	}
	node = new_node(b, ORCHARD_WAIT);
	if (node != NULL) {
		node->arg = ms;
	}
	return node;
}

static struct orchard_node *new_leaf(struct orchard_builder *b, const char *name, int32_t arg,
				     int type, uint8_t flags)
{
	const struct orchard_tree *tree = b->tree;
	struct orchard_node *node;
	bool threaded = (type == ORCHARD_THREADED);
	bool other = false;

	if (name == NULL) {
		return fail(b, "leaf needs a \"name\"");
	}
	node = new_node(b, type);
	if (node == NULL) {
		return NULL;
	}
	node->arg = arg;
	node->flags = flags;
	for (size_t i = 0; i < tree->num_leaves; i++) {
		if (strcmp(name, tree->leaves[i].name) == 0) {
			if (!threaded) {
				node->leaf = &tree->leaves[i];
				return node;
			}
			other = true;
		}
	}
	for (size_t i = 0; i < tree->num_threaded; i++) {
		if (strcmp(name, tree->threaded[i].leaf.name) == 0) {
			if (threaded) {
				node->leaf = &tree->threaded[i].leaf;
				return node;
			}
			other = true;
		}
	}
	b->err_name = name;
	if (other) {
		return fail(b, threaded ? "leaf is not threaded" : "leaf is threaded");
	}
	return fail(b, "unknown leaf name");
}

struct orchard_node *orchard_new_action(struct orchard_builder *b, const char *name, int32_t arg)
{
	return new_leaf(b, name, arg, ORCHARD_LEAF, 0);
}

struct orchard_node *orchard_new_condition(struct orchard_builder *b, const char *name, int32_t arg)
{
	return new_leaf(b, name, arg, ORCHARD_LEAF, ORCHARD_FLAG_CONDITION);
}

struct orchard_node *orchard_new_threaded(struct orchard_builder *b, const char *name, int32_t arg)
{
	return new_leaf(b, name, arg, ORCHARD_THREADED, 0);
}

/* Store parameter `param` of a leaf node: a literal, a slot or a vector index (ORCHARD_PARAM_*) */
static struct orchard_node *put_param(struct orchard_builder *b, struct orchard_node *node,
				      const char *param, int32_t value, uint8_t src)
{
	int i;

	if (node == NULL) {
		return NULL;
	}
	if (!orchard_type_is_leaf(node->type)) {
		return fail(b, "only leaves have parameters");
	}
	i = (param != NULL) ? orchard_param_find(node->leaf, param, strlen(param)) : -1;
	if (i < 0) {
		b->err_name = param;
		return fail(b, "leaf has no such parameter");
	}
	if (orchard_param_put(b->tree, node, (size_t)i, value, src) != 0) {
		return fail(b, "more leaf parameters than the parameter storage");
	}
	return node;
}

struct orchard_node *orchard_with_param(struct orchard_builder *b, struct orchard_node *node,
					const char *param, int32_t value)
{
	if (b->err != NULL) {
		return NULL;
	}
	return put_param(b, node, param, value, ORCHARD_PARAM_LITERAL);
}

#if ORCHARD_BLACKBOARD
/* Slot of the blackboard entry `name` that tree files may use, or -1 with the error set */
static int find_entry(struct orchard_builder *b, const char *name)
{
	const struct orchard_blackboard *bb = b->tree->bb;
	int slot;

	if (bb == NULL) {
		fail(b, "no blackboard");
		return -1;
	}
	slot = (name != NULL) ? orchard_bb_find(bb, name) : -1;
	if (slot < 0) {
		b->err_name = name;
		fail(b, "unknown blackboard entry");
		return -1;
	}
	if (ORCHARD_BB_IS_HANDLE(bb->entries[slot].type)) {
		b->err_name = name;
		fail(b, "blackboard entry holds a pointer");
		return -1;
	}
	return slot;
}

static struct orchard_node *new_bb_node(struct orchard_builder *b, int type, const char *key,
					uint8_t flags, int32_t value)
{
	int slot = find_entry(b, key);
	struct orchard_node *node;

	if (slot < 0) {
		return NULL;
	}
	node = new_node(b, type);
	if (node != NULL) {
		node->slot = (uint8_t)(slot + 1);
		node->flags = flags;
		node->arg = value;
	}
	return node;
}

struct orchard_node *orchard_new_set(struct orchard_builder *b, const char *key, int32_t value)
{
	return new_bb_node(b, ORCHARD_SET, key, 0, value);
}

struct orchard_node *orchard_new_check(struct orchard_builder *b, const char *key,
				       enum orchard_check_op op, int32_t value)
{
	if ((unsigned int)op > ORCHARD_OP_GE) {
		return fail(b, "unknown op");
	}
	return new_bb_node(b, ORCHARD_CHECK, key, (uint8_t)(op << ORCHARD_FLAG_OP_SHIFT), value);
}

struct orchard_node *orchard_bind(struct orchard_builder *b, struct orchard_node *node,
				  const char *name)
{
	int slot;

	if (node == NULL) {
		return NULL;
	}
	if ((orchard_type_desc(node->type)->keys & KEY_VALUE) == 0U) {
		return fail(b, "node has no value to bind");
	}
	slot = find_entry(b, name);
	if (slot < 0) {
		return NULL;
	}
	node->arg = slot;
	node->flags |= ORCHARD_FLAG_ARG_BB;
	return node;
}

struct orchard_node *orchard_bind_param(struct orchard_builder *b, struct orchard_node *node,
					const char *param, const char *name)
{
	int slot;

	if (node == NULL || b->err != NULL) {
		return NULL;
	}
	slot = find_entry(b, name);
	if (slot < 0) {
		return NULL;
	}
	return put_param(b, node, param, slot, ORCHARD_PARAM_ENTRY);
}

struct orchard_node *orchard_bind_out(struct orchard_builder *b, struct orchard_node *node,
				      const char *name)
{
	int slot;

	if (node == NULL) {
		return NULL;
	}
	if (node->type != ORCHARD_LEAF && node->type != ORCHARD_THREADED) {
		return fail(b, "only leaves have an \"out\"");
	}
	slot = find_entry(b, name);
	if (slot < 0) {
		return NULL;
	}
	node->slot = (uint8_t)(slot + 1);
	return node;
}
#endif /* ORCHARD_BLACKBOARD */

#if ORCHARD_MATH
struct orchard_node *orchard_new_math(struct orchard_builder *b, enum orchard_math_op op,
				      const char *out, int32_t a, int32_t bv)
{
	int slot = find_entry(b, out);
	struct orchard_node *node;

	if (slot < 0) {
		return NULL;
	}
	node = new_node(b, ORCHARD_MATH2);
	if (node != NULL) {
		node->slot = (uint8_t)(slot + 1);
		/* an op that is not compiled in (ORCHARD_MATH_FUNCTIONS) is unknown too */
		if (orchard_math_set_op(node, (unsigned int)op) != 0) {
			return fail(b, "unknown math op");
		}
		orchard_math_out_type(node, b->tree->bb->entries[slot].type);
		orchard_math_set_int(node, 0, a);
		orchard_math_set_int(node, 1, (op < ORCHARD_MATH_UNARY) ? bv : 0);
	}
	return node;
}

struct orchard_node *orchard_new_math_condition(struct orchard_builder *b, enum orchard_check_op op,
						int32_t a, int32_t bv)
{
	struct orchard_node *node;

	if ((unsigned int)op > ORCHARD_OP_GE) {
		return fail(b, "unknown op");
	}
	node = new_node(b, ORCHARD_MATH_CONDITION);
	if (node != NULL) {
		node->flags = (uint8_t)(op << ORCHARD_FLAG_OP_SHIFT);
		orchard_math_set_int(node, 0, a);
		orchard_math_set_int(node, 1, bv);
	}
	return node;
}

static bool is_math(const struct orchard_node *node)
{
	return node->type == ORCHARD_MATH2 || node->type == ORCHARD_MATH1 ||
	       node->type == ORCHARD_MATH_CONDITION;
}

struct orchard_node *orchard_bind_operand(struct orchard_builder *b, struct orchard_node *node,
					  int which, const char *name)
{
	int slot;

	if (node == NULL) {
		return NULL;
	}
	if (!is_math(node) || which < 0 || which > 1 || (which == 1 && node->type == ORCHARD_MATH1)) {
		return fail(b, "node has no such operand");
	}
	slot = find_entry(b, name);
	if (slot < 0) {
		return NULL;
	}
	if (orchard_math_set_entry(node, which, slot, b->tree->bb->entries[slot].type) != 0) {
		b->err_name = name;
		return fail(b, "math_condition compares integers");
	}
	return node;
}

struct orchard_node *orchard_with_float_operand(struct orchard_builder *b,
						struct orchard_node *node, int which, float v)
{
	if (node == NULL) {
		return NULL;
	}
	if (!is_math(node) || which < 0 || which > 1 || (which == 1 && node->type == ORCHARD_MATH1)) {
		return fail(b, "node has no such operand");
	}
	if (orchard_math_set_float(node, which, v) != 0) {
		return fail(b, "math_condition compares integers");
	}
	return node;
}
#endif /* ORCHARD_MATH */

struct orchard_node *orchard_new_decorator(struct orchard_builder *b, int type, int32_t value,
					   struct orchard_node *child)
{
	struct orchard_node *node;

	switch (type) {
	case ORCHARD_INVERT:
	case ORCHARD_FORCE_SUCCESS:
	case ORCHARD_FORCE_FAILURE:
	case ORCHARD_KEEP_RUNNING:
	case ORCHARD_RUN_ONCE:
	case ORCHARD_REPEAT:
	case ORCHARD_RETRY:
		break;
	case ORCHARD_TIMEOUT:
	case ORCHARD_DELAY:
		if (value < 0) {
			return fail(b, "\"ms\" must be >= 0");
		}
		break;
	default:
		return fail(b, "not a decorator node type");
	}
	node = new_node(b, type);
	if (node == NULL || child == NULL) {
		return fail(b, "decorator needs exactly one child");
	}
	if (!adopt(b, node, child)) {
		return NULL;
	}
	node->child = child;
	node->arg = value;
	return node;
}

#if ORCHARD_BLACKBOARD
struct orchard_node *orchard_with_key(struct orchard_builder *b, struct orchard_node *node,
				      const char *key)
{
	int slot;

	if (node == NULL) {
		return NULL;
	}
	if (node->type != ORCHARD_SWITCH) {
		return fail(b, "this node takes no \"key\"");
	}
	slot = find_entry(b, key);
	if (slot < 0) {
		return NULL;
	}
	node->slot = (uint8_t)(slot + 1);
	return node;
}
#endif

struct orchard_node *orchard_with_thresholds(struct orchard_builder *b, struct orchard_node *node,
					     int16_t success, int16_t failure)
{
	if (node == NULL) {
		return NULL;
	}
	if (node->type != ORCHARD_PARALLEL) {
		return fail(b, "only parallel has \"success\" and \"failure\"");
	}
	node->arg = (int32_t)(((uint32_t)(uint16_t)failure << 16) | (uint16_t)success);
	return node;
}

#if ORCHARD_DEMAND
/* Slot of the demand entry `name`, or -1 with the error set */
static int find_demand(struct orchard_builder *b, const char *name)
{
	const struct orchard_blackboard *bb = b->tree->bb;
	int slot = (bb != NULL && name != NULL) ? orchard_bb_find(bb, name) : -1;

	if (slot < 0 || bb->entries[slot].type != ORCHARD_BB_TYPE_DEMAND) {
		b->err_name = name;
		fail(b, (bb == NULL) ? "no blackboard" : "blackboard entry is not a demand");
		return -1;
	}
	return slot;
}

struct orchard_node *orchard_new_scope(struct orchard_builder *b, const char *resource,
				       struct orchard_node *child)
{
	int slot = find_demand(b, resource);
	struct orchard_node *node;

	if (slot < 0) {
		return NULL;
	}
	node = orchard_new_decorator(b, ORCHARD_INVERT, 0, child);
	if (node != NULL) {
		node->type = ORCHARD_SCOPE;
		node->slot = (uint8_t)(slot + 1);
	}
	return node;
}

struct orchard_node *orchard_new_renew(struct orchard_builder *b, const char *resource)
{
	int slot = find_demand(b, resource);
	struct orchard_node *node;

	if (slot < 0) {
		return NULL;
	}
	node = new_node(b, ORCHARD_RENEW);
	if (node != NULL) {
		node->slot = (uint8_t)(slot + 1);
	}
	return node;
}
#endif /* ORCHARD_DEMAND */

struct orchard_node *orchard_new_always(struct orchard_builder *b, bool success)
{
	return new_node(b, success ? ORCHARD_ALWAYS_SUCCESS : ORCHARD_ALWAYS_FAILURE);
}

#if ORCHARD_PVEC
/* Entry `index` of the vector, noted as read by the tree */
static bool use_pvec(struct orchard_builder *b, size_t index)
{
	if (b->tree->pvec == NULL) {
		fail(b, "no parameter vector");
		return false;
	}
	if (index >= b->tree->pvec_size) {
		fail(b, "parameter vector index out of range");
		return false;
	}
	if (index + 1U > b->tree->pvec_need) {
		b->tree->pvec_need = index + 1U;
	}
	return true;
}

struct orchard_node *orchard_bind_pvec(struct orchard_builder *b, struct orchard_node *node,
				       size_t index)
{
	if (node == NULL || b->err != NULL) {
		return NULL;
	}
	if ((orchard_type_desc(node->type)->keys & KEY_VALUE) == 0U) {
		return fail(b, "node has no value to bind");
	}
	if (!use_pvec(b, index)) {
		return NULL;
	}
	node->arg = (int32_t)index;
	node->flags = (uint8_t)((node->flags & ~ORCHARD_FLAG_ARG_BB) | ORCHARD_FLAG_ARG_PV);
	return node;
}

struct orchard_node *orchard_bind_param_pvec(struct orchard_builder *b, struct orchard_node *node,
					     const char *param, size_t index)
{
	if (node == NULL || b->err != NULL) {
		return NULL;
	}
	if (!use_pvec(b, index)) {
		return NULL;
	}
	return put_param(b, node, param, (int32_t)index, ORCHARD_PARAM_PVEC);
}
#endif

#if ORCHARD_NODE_IDS
struct orchard_node *orchard_with_uid(struct orchard_builder *b, struct orchard_node *node,
				      uint32_t uid)
{
	size_t idx;

	if (node == NULL || b->err != NULL) {
		return NULL;
	}
	idx = (size_t)(node - b->tree->pool);
	if (uid == 0U || uid > (uint32_t)INT32_MAX) {
		return fail(b, "\"uid\" must be > 0");
	}
	if (idx >= b->tree->ids_size) {
		return fail(b, "\"uid\" needs node ID storage");
	}
	for (size_t i = 0; i < b->tree->used && i < b->tree->ids_size; i++) {
		if (i != idx && b->tree->ids[i] == uid) {
			return fail(b, "duplicate \"uid\"");
		}
	}
	b->tree->ids[idx] = uid;
	return node;
}
#endif
