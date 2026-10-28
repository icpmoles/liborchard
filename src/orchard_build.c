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

#include <orchard/orchard_build.h>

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
	return 0;
}

struct orchard_node *orchard_new_composite(struct orchard_builder *b, int type, ...)
{
	struct orchard_node *node;
	struct orchard_node **tail;
	struct orchard_node *child;
	va_list ap;

	if (type != ORCHARD_SEQUENCE && type != ORCHARD_FALLBACK &&
	    type != ORCHARD_REACTIVE_SEQUENCE && type != ORCHARD_REACTIVE_FALLBACK) {
		return fail(b, "not a composite node type");
	}
	node = new_node(b, type);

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
		}
	}
	va_end(ap);

	if (b->err != NULL) {
		return NULL;
	}
	if (node->child == NULL) {
		return fail(b, "composite node needs children");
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
				     uint8_t flags)
{
	const struct orchard_tree *tree = b->tree;
	struct orchard_node *node;

	if (name == NULL) {
		return fail(b, "leaf needs a \"name\"");
	}
	node = new_node(b, ORCHARD_LEAF);
	if (node == NULL) {
		return NULL;
	}
	for (size_t i = 0; i < tree->num_leaves; i++) {
		if (strcmp(name, tree->leaves[i].name) == 0) {
			node->leaf = &tree->leaves[i];
			node->arg = arg;
			node->flags = flags;
			return node;
		}
	}
	b->err_name = name;
	return fail(b, "unknown leaf name");
}

struct orchard_node *orchard_new_action(struct orchard_builder *b, const char *name,
					int32_t arg)
{
	return new_leaf(b, name, arg, 0);
}

struct orchard_node *orchard_new_condition(struct orchard_builder *b, const char *name,
					   int32_t arg)
{
	return new_leaf(b, name, arg, ORCHARD_FLAG_CONDITION);
}
