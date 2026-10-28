/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>

#include <orchard/orchard_report.h>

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
	switch (node->type) {
	case ORCHARD_SEQUENCE:
		return "sequence";
	case ORCHARD_FALLBACK:
		return "fallback";
	case ORCHARD_REACTIVE_SEQUENCE:
		return "reactive_sequence";
	case ORCHARD_REACTIVE_FALLBACK:
		return "reactive_fallback";
	case ORCHARD_INVERT:
		return "invert";
	case ORCHARD_WAIT:
		return "wait";
	case ORCHARD_LEAF:
		return (node->flags & ORCHARD_FLAG_CONDITION) ? "condition" : "action";
	default:
		return "?";
	}
}

const char *orchard_node_leaf_name(const struct orchard_node *node)
{
	return (node->type == ORCHARD_LEAF && node->leaf != NULL) ? node->leaf->name : NULL;
}

bool orchard_node_has_arg(const struct orchard_node *node)
{
	return node->type == ORCHARD_LEAF || node->type == ORCHARD_WAIT;
}

struct print_ctx {
	orchard_print_fn out;
	void *ctx;
};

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
		if (node->type == ORCHARD_WAIT) {
			snprintf(line + n, sizeof(line) - (size_t)n, " %ldms", (long)node->arg);
		} else if (leaf != NULL) {
			snprintf(line + n, sizeof(line) - (size_t)n, " %s %ld", leaf, (long)node->arg);
		}
	}
	pc->out(pc->ctx, line);
}

void orchard_print(const struct orchard_tree *tree, orchard_print_fn out, void *ctx)
{
	struct print_ctx pc = {.out = out, .ctx = ctx};

	orchard_visit(tree, print_node, &pc);
}
