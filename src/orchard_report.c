/*
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>

#include <orchard/orchard_blackboard.h>
#include <orchard/orchard_report.h>

#include "node_types.h"

/* Deepest indent orchard_print() draws, deeper nodes line up at this level */
#define PRINT_MAX_INDENT 16

static void visit_node(const struct orchard_node *node, orchard_visit_fn fn, void *ctx,
		       size_t *index, unsigned int depth)
{
	fn(ctx, node, (*index)++, depth);
	for (const struct orchard_node *c = node->child; c != NULL; c = c->next) {
		visit_node(c, fn, ctx, index, depth + 1);
	}
}

void orchard_visit(const struct orchard_tree *tree, orchard_visit_fn fn, void *ctx)
{
	size_t index = 0;

	if (tree->root != NULL) {
		visit_node(tree->root, fn, ctx, &index, 0);
	}
}

const char *orchard_status_name(enum orchard_status status)
{
	switch (status) {
	case ORCHARD_SUCCESS:
		return "SUCCESS";
	case ORCHARD_FAILURE:
		return "FAILURE";
	case ORCHARD_RUNNING:
		return "RUNNING";
	default:
		return "IDLE";
	}
}

const char *orchard_node_type_name(const struct orchard_node *node)
{
	const struct orchard_type_desc *d;

	if (node->type == ORCHARD_LEAF) {
		return (node->flags & ORCHARD_FLAG_CONDITION) ? "condition" : "action";
	}
	d = orchard_type_desc(node->type);
	return (d != NULL) ? d->name : "?";
}

const char *orchard_node_leaf_name(const struct orchard_node *node)
{
	bool leaf = (node->type == ORCHARD_LEAF || node->type == ORCHARD_THREADED);

	return (leaf && node->leaf != NULL) ? node->leaf->name : NULL;
}

bool orchard_node_has_arg(const struct orchard_node *node)
{
	const struct orchard_type_desc *d = orchard_type_desc(node->type);

	return d != NULL && (d->keys & KEY_VALUE) != 0U;
}

const char *orchard_node_arg_ref(const struct orchard_tree *tree, const struct orchard_node *node)
{
	if ((node->flags & ORCHARD_FLAG_ARG_BB) == 0U || tree->bb == NULL) {
		return NULL;
	}
	return tree->bb->entries[node->arg].name;
}

const char *orchard_node_slot_ref(const struct orchard_tree *tree, const struct orchard_node *node)
{
	if (node->slot == 0U || tree->bb == NULL) {
		return NULL;
	}
	return tree->bb->entries[node->slot - 1U].name;
}

const char *orchard_check_op_name(const struct orchard_node *node)
{
	static const char *const names[] = {"==", "!=", "<", "<=", ">", ">="};
	unsigned int op = (node->flags & ORCHARD_FLAG_OP_MASK) >> ORCHARD_FLAG_OP_SHIFT;

	return (op < sizeof(names) / sizeof(names[0])) ? names[op] : "?";
}

struct print_ctx {
	const struct orchard_tree *tree;
	orchard_print_fn out;
	void *ctx;
};

/* " 42" or " {name}" */
static int print_arg(char *buf, size_t cap, const struct orchard_tree *tree,
		     const struct orchard_node *node, const char *suffix)
{
	const char *ref = orchard_node_arg_ref(tree, node);

	return ref != NULL ? snprintf(buf, cap, " {%s}%s", ref, suffix)
			   : snprintf(buf, cap, " %ld%s", (long)node->arg, suffix);
}

static void print_node(void *ctx, const struct orchard_node *node, size_t index,
		       unsigned int depth)
{
	const struct print_ctx *pc = ctx;
	const char *leaf = orchard_node_leaf_name(node);
	unsigned int indent = 2U * ((depth < PRINT_MAX_INDENT) ? depth : PRINT_MAX_INDENT);
	char line[96];
	int n;

	(void)index;
	n = snprintf(line, sizeof(line), "%c %-7s %*s%s", orchard_node_ticked(node) ? '*' : ' ',
		     orchard_status_name(orchard_node_status(node)), (int)indent, "",
		     orchard_node_type_name(node));

	if (n > 0 && (size_t)n < sizeof(line)) {
		const char *slot = orchard_node_slot_ref(pc->tree, node);
		char *p = line + n;
		size_t cap = sizeof(line) - (size_t)n;
		int m = 0;

		if (node->type == ORCHARD_WAIT || node->type == ORCHARD_TIMEOUT ||
		    node->type == ORCHARD_DELAY) {
			m = print_arg(p, cap, pc->tree, node, "ms");
		} else if (node->type == ORCHARD_REPEAT || node->type == ORCHARD_RETRY) {
			m = print_arg(p, cap, pc->tree, node, "x");
		} else if (node->type == ORCHARD_PARALLEL) {
			snprintf(p, cap, " %d/%d", (int)(int16_t)(node->arg & 0xFFFF),
				 (int)(int16_t)((uint32_t)node->arg >> 16));
		} else if (node->type == ORCHARD_SWITCH || node->type == ORCHARD_SCOPE ||
			   node->type == ORCHARD_RENEW) {
			snprintf(p, cap, " {%s}", slot != NULL ? slot : "?");
		} else if (leaf != NULL) {
			m = snprintf(p, cap, " %s", leaf);
			if (m > 0 && (size_t)m < cap) {
				m += print_arg(p + m, cap - (size_t)m, pc->tree, node, "");
			}
			if (slot != NULL && m > 0 && (size_t)m < cap) {
				snprintf(p + m, cap - (size_t)m, " -> {%s}", slot);
			}
		} else if (node->type == ORCHARD_SET || node->type == ORCHARD_CHECK) {
			m = snprintf(p, cap, " {%s} %s", slot != NULL ? slot : "?",
				     node->type == ORCHARD_SET ? "=" : orchard_check_op_name(node));
			if (m > 0 && (size_t)m < cap) {
				print_arg(p + m, cap - (size_t)m, pc->tree, node, "");
			}
		}
	}
	pc->out(pc->ctx, line);
}

void orchard_print(const struct orchard_tree *tree, orchard_print_fn out, void *ctx)
{
	struct print_ctx pc = {.tree = tree, .out = out, .ctx = ctx};

	orchard_visit(tree, print_node, &pc);
}
