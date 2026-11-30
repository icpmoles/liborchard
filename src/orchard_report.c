/*
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>
#include <string.h>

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
	if ((node->flags & ORCHARD_FLAG_ARG_BB) == 0U || tree->bb == NULL || orchard_arg_is_pvec(node)) {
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

/* " 42" or " {name}"; `as_bool` writes literals as true / false */
static int print_arg(char *buf, size_t cap, const struct orchard_tree *tree,
		     const struct orchard_node *node, const char *suffix, bool as_bool)
{
	const char *ref = orchard_node_arg_ref(tree, node);

	if (orchard_arg_is_pvec(node)) {
		return snprintf(buf, cap, " $p%ld%s", (long)node->arg, suffix);
	}
	if (ref != NULL) {
		return snprintf(buf, cap, " {%s}%s", ref, suffix);
	}
	if (as_bool) {
		return snprintf(buf, cap, " %s%s", node->arg != 0 ? "true" : "false", suffix);
	}
	return snprintf(buf, cap, " %ld%s", (long)node->arg, suffix);
}

/* snprintf() result, clamped to what was written */
static size_t advance(int n, size_t cap)
{
	if (n < 0) {
		return 0;
	}
	return ((size_t)n < cap) ? (size_t)n : cap - 1U;
}

#if ORCHARD_MATH
/*
 * Operand `which` of a math node: "{name}", "42" or "0.5". Floats are written by
 * hand, to three decimals, as printf may be built without them (Zephyr).
 */
static int print_operand(char *buf, size_t cap, const struct orchard_tree *tree,
			 const struct orchard_node *node, int which)
{
	uint8_t bit = (which == 0) ? ORCHARD_FLAG_ARG_BB : ORCHARD_FLAG_ARG2_BB;
	int32_t v = orchard_math_operand(node, which);
	float f;
	long whole, milli;
	char frac[12];

	if ((node->flags & bit) != 0U) {
		return snprintf(buf, cap, "{%s}", tree->bb != NULL ? tree->bb->entries[v].name : "?");
	}
	if ((node->flags & ORCHARD_FLAG_FLOAT) == 0U) {
		return snprintf(buf, cap, "%ld", (long)v);
	}
	memcpy(&f, &v, sizeof(f));
	if (!(f > -1e9f && f < 1e9f)) {
		return snprintf(buf, cap, "%s", f < 0.0f ? "-big" : "big");
	}
	milli = (long)((f < 0.0f ? -f : f) * 1000.0f + 0.5f);
	whole = milli / 1000;
	(void)snprintf(frac, sizeof(frac), "%03ld", milli % 1000);
	for (int i = 2; i > 0 && frac[i] == '0'; i--) {
		frac[i] = '\0'; /* 0.500 -> 0.5, 2.000 -> 2.0 */
	}
	return snprintf(buf, cap, "%s%ld.%s", f < 0.0f ? "-" : "", whole, frac);
}
#endif

/* " name=0.25": a fixed-point value with `q` fraction bits, to three decimals */
static int print_fixed(char *buf, size_t cap, const char *name, int32_t v, unsigned int q)
{
	uint64_t mag = (v < 0) ? (uint64_t)(-(int64_t)v) : (uint64_t)v;
	uint64_t milli = (mag * 1000U + ((uint64_t)1 << (q - 1U))) >> q;
	char frac[8];

	(void)snprintf(frac, sizeof(frac), "%03u", (unsigned int)(milli % 1000U));
	for (int i = 2; i > 0 && frac[i] == '0'; i--) {
		frac[i] = '\0';
	}
	return snprintf(buf, cap, " %s=%s%lu.%s", name, v < 0 ? "-" : "",
			(unsigned long)(milli / 1000U), frac);
}

/* " name=42", " name={entry}" or " name=$p3" per parameter the tree set; defaults are left out */
static size_t print_params(char *buf, size_t cap, const struct orchard_tree *tree,
			   const struct orchard_node *node)
{
	size_t n = 0;

	for (size_t i = 0; i < node->leaf->num_params && i < ORCHARD_PARAMS_MAX; i++) {
		const struct orchard_param *p = orchard_param_get(tree, node, i);
		const char *name = node->leaf->params[i].name;
		unsigned int q = node->leaf->params[i].frac_bits;

		if (p == NULL) {
			continue;
		}
#if ORCHARD_BLACKBOARD
		if (p->src == ORCHARD_PARAM_ENTRY && tree->bb != NULL) {
			n += advance(snprintf(buf + n, cap - n, " %s={%s}", name,
					      tree->bb->entries[p->value].name),
				     cap - n);
			continue;
		}
#endif
		if (p->src == ORCHARD_PARAM_PVEC) {
			n += advance(snprintf(buf + n, cap - n, " %s=$p%ld", name, (long)p->value),
				     cap - n);
		} else if (q != 0U) {
			n += advance(print_fixed(buf + n, cap - n, name, p->value, q), cap - n);
		} else {
			n += advance(snprintf(buf + n, cap - n, " %s=%ld", name, (long)p->value),
				     cap - n);
		}
	}
	return n;
}

size_t orchard_node_label(const struct orchard_tree *tree, const struct orchard_node *node,
			  char *buf, size_t cap)
{
	const char *leaf = orchard_node_leaf_name(node);
	const char *slot = orchard_node_slot_ref(tree, node);
	size_t n;

	if (cap == 0U) {
		return 0;
	}
	n = advance(snprintf(buf, cap, "%s", orchard_node_type_name(node)), cap);

	switch (node->type) {
	case ORCHARD_WAIT:
	case ORCHARD_TIMEOUT:
	case ORCHARD_DELAY:
		n += advance(print_arg(buf + n, cap - n, tree, node, "ms", false), cap - n);
		break;
	case ORCHARD_REPEAT:
	case ORCHARD_RETRY:
		n += advance(print_arg(buf + n, cap - n, tree, node, "x", false), cap - n);
		break;
	case ORCHARD_PARALLEL:
		n += advance(snprintf(buf + n, cap - n, " %d/%d", (int)(int16_t)(node->arg & 0xFFFF),
				      (int)(int16_t)((uint32_t)node->arg >> 16)),
			     cap - n);
		break;
	case ORCHARD_SWITCH:
	case ORCHARD_SCOPE:
	case ORCHARD_RENEW:
		n += advance(snprintf(buf + n, cap - n, " {%s}", slot != NULL ? slot : "?"), cap - n);
		break;
#if ORCHARD_MATH
	case ORCHARD_MATH2:
	case ORCHARD_MATH1: {
		const char *op = orchard_math_op_name(orchard_math_op(node));
		bool infix = node->type == ORCHARD_MATH2 && (op[0] < 'a' || op[0] > 'z');

		n += advance(snprintf(buf + n, cap - n, " {%s} = %s", slot != NULL ? slot : "?",
				      infix ? "" : op),
			     cap - n);
		n += advance(snprintf(buf + n, cap - n, "%s", infix ? "" : "("), cap - n);
		n += advance(print_operand(buf + n, cap - n, tree, node, 0), cap - n);
		if (node->type == ORCHARD_MATH2) {
			n += advance(snprintf(buf + n, cap - n, "%s%s%s", infix ? " " : ", ",
					      infix ? op : "", infix ? " " : ""),
				     cap - n);
			n += advance(print_operand(buf + n, cap - n, tree, node, 1), cap - n);
		}
		n += advance(snprintf(buf + n, cap - n, "%s", infix ? "" : ")"), cap - n);
		break;
	}
	case ORCHARD_MATH_CONDITION:
		n += advance(snprintf(buf + n, cap - n, " "), cap - n);
		n += advance(print_operand(buf + n, cap - n, tree, node, 0), cap - n);
		n += advance(snprintf(buf + n, cap - n, " %s ", orchard_check_op_name(node)), cap - n);
		n += advance(print_operand(buf + n, cap - n, tree, node, 1), cap - n);
		break;
#endif
	case ORCHARD_SET:
	case ORCHARD_CHECK: {
		bool is_bool = slot != NULL &&
			       tree->bb->entries[node->slot - 1U].type == ORCHARD_BB_TYPE_BOOL;

		n += advance(snprintf(buf + n, cap - n, " {%s} %s", slot != NULL ? slot : "?",
				      node->type == ORCHARD_SET ? "=" : orchard_check_op_name(node)),
			     cap - n);
		n += advance(print_arg(buf + n, cap - n, tree, node, "", is_bool), cap - n);
		break;
	}
	default:
		if (leaf != NULL) {
			n += advance(snprintf(buf + n, cap - n, " %s", leaf), cap - n);
			n += advance(print_arg(buf + n, cap - n, tree, node, "", false), cap - n);
			if (slot != NULL) {
				n += advance(snprintf(buf + n, cap - n, " -> {%s}", slot), cap - n);
			}
			n += print_params(buf + n, cap - n, tree, node);
		}
		break;
	}
	return n;
}

static void print_node(void *ctx, const struct orchard_node *node, size_t index,
		       unsigned int depth)
{
	const struct print_ctx *pc = ctx;
	unsigned int indent = 2U * ((depth < PRINT_MAX_INDENT) ? depth : PRINT_MAX_INDENT);
	char line[96];
	int n;

	(void)index;
	n = snprintf(line, sizeof(line), "%c %-7s %*s", orchard_node_ticked(node) ? '*' : ' ',
		     orchard_status_name(orchard_node_status(node)), (int)indent, "");
	if (n > 0 && (size_t)n < sizeof(line)) {
		orchard_node_label(pc->tree, node, line + n, sizeof(line) - (size_t)n);
	}
	pc->out(pc->ctx, line);
}

void orchard_print(const struct orchard_tree *tree, orchard_print_fn out, void *ctx)
{
	struct print_ctx pc = {.tree = tree, .out = out, .ctx = ctx};

	orchard_visit(tree, print_node, &pc);
}
