/*
 * SPDX-License-Identifier: MIT
 *
 * math and math_condition nodes: arithmetic and comparisons on blackboard
 * entries and literals, in place of a scripting language. See enum
 * orchard_math_op for what each op does, and node_types.h for how a node
 * stores its operands.
 */

#include <math.h>
#include <stdint.h>
#include <string.h>

#include <orchard/orchard.h>

#if ORCHARD_MATH

#include "blackboard.h"
#include "node_types.h"

/* Names by op code; NULL: no such op */
static const char *const names[32] = {
	[ORCHARD_MATH_ADD] = "+",       [ORCHARD_MATH_SUB] = "-",
	[ORCHARD_MATH_MUL] = "*",       [ORCHARD_MATH_DIV] = "/",
	[ORCHARD_MATH_MOD] = "%",       [ORCHARD_MATH_MIN] = "min",
	[ORCHARD_MATH_MAX] = "max",     [ORCHARD_MATH_POW] = "pow",
	[ORCHARD_MATH_ATAN2] = "atan2", [ORCHARD_MATH_HYPOT] = "hypot",
	[ORCHARD_MATH_NEG] = "neg",     [ORCHARD_MATH_ABS] = "abs",
	[ORCHARD_MATH_SQRT] = "sqrt",   [ORCHARD_MATH_SIN] = "sin",
	[ORCHARD_MATH_COS] = "cos",     [ORCHARD_MATH_TAN] = "tan",
	[ORCHARD_MATH_ASIN] = "asin",   [ORCHARD_MATH_ACOS] = "acos",
	[ORCHARD_MATH_ATAN] = "atan",   [ORCHARD_MATH_EXP] = "exp",
	[ORCHARD_MATH_LN] = "ln",       [ORCHARD_MATH_LOG10] = "log10",
	[ORCHARD_MATH_FLOOR] = "floor", [ORCHARD_MATH_CEIL] = "ceil",
	[ORCHARD_MATH_ROUND] = "round",
};

const char *orchard_math_op_name(unsigned int op)
{
	return (op < 32U) ? names[op] : NULL;
}

/* The ops of the C library's float functions (ORCHARD_MATH_FUNCTIONS) */
static bool function_op(unsigned int op)
{
	return op == ORCHARD_MATH_POW || op == ORCHARD_MATH_ATAN2 || op == ORCHARD_MATH_HYPOT ||
	       (op >= ORCHARD_MATH_SIN && op <= ORCHARD_MATH_LOG10);
}

/* The op is compiled in */
static bool supported(unsigned int op)
{
	return orchard_math_op_name(op) != NULL && (ORCHARD_MATH_FUNCTIONS || !function_op(op));
}

int orchard_math_op_find(const char *name, size_t len)
{
	for (unsigned int i = 0; i < 32U; i++) {
		if (supported(i) && strlen(names[i]) == len && memcmp(names[i], name, len) == 0) {
			return (int)i;
		}
	}
	return -1;
}

/* Ops that only make sense on floats: the node computes in float */
static bool float_only(unsigned int op)
{
	switch (op) {
	case ORCHARD_MATH_POW:
	case ORCHARD_MATH_ATAN2:
	case ORCHARD_MATH_HYPOT:
		return true;
	default:
		return op >= ORCHARD_MATH_SQRT && op <= ORCHARD_MATH_LOG10;
	}
}

static float bits_to_float(int32_t v)
{
	float f;

	memcpy(&f, &v, sizeof(f));
	return f;
}

static int32_t float_to_bits(float f)
{
	int32_t v;

	memcpy(&v, &f, sizeof(v));
	return v;
}

int32_t orchard_math_operand(const struct orchard_node *node, int which)
{
	return which == 0 ? node->arg : (int32_t)(intptr_t)node->ctx;
}

static void put(struct orchard_node *node, int which, int32_t v, bool entry)
{
	uint8_t bit = (which == 0) ? ORCHARD_FLAG_ARG_BB : ORCHARD_FLAG_ARG2_BB;

	if (which == 0) {
		node->arg = v;
	} else {
		node->ctx = (void *)(intptr_t)v;
	}
	node->flags = (uint8_t)(entry ? (node->flags | bit) : (node->flags & ~bit));
}

/* From int to float: the int literals already stored become floats */
static void to_float(struct orchard_node *node)
{
	if (node->type == ORCHARD_MATH_CONDITION || (node->flags & ORCHARD_FLAG_FLOAT) != 0U) {
		return;
	}
	node->flags |= ORCHARD_FLAG_FLOAT;
	if ((node->flags & ORCHARD_FLAG_ARG_BB) == 0U) {
		node->arg = float_to_bits((float)node->arg);
	}
	if ((node->flags & ORCHARD_FLAG_ARG2_BB) == 0U) {
		put(node, 1, float_to_bits((float)orchard_math_operand(node, 1)), false);
	}
}

unsigned int orchard_math_op(const struct orchard_node *node)
{
	unsigned int op = (node->flags & ORCHARD_FLAG_MATH_OP_MASK) >> ORCHARD_FLAG_MATH_OP_SHIFT;

	return (node->type == ORCHARD_MATH1) ? op + ORCHARD_MATH_UNARY : op;
}

int orchard_math_set_op(struct orchard_node *node, unsigned int op)
{
	if (!supported(op)) {
		return -1;
	}
	node->type = (op >= ORCHARD_MATH_UNARY) ? ORCHARD_MATH1 : ORCHARD_MATH2;
	node->flags = (uint8_t)((node->flags & ~ORCHARD_FLAG_MATH_OP_MASK) |
				((op % ORCHARD_MATH_UNARY) << ORCHARD_FLAG_MATH_OP_SHIFT));
	if (float_only(op)) {
		to_float(node);
	}
	return 0;
}

void orchard_math_set_int(struct orchard_node *node, int which, int32_t v)
{
	bool flt = (node->flags & ORCHARD_FLAG_FLOAT) != 0U;

	put(node, which, flt ? float_to_bits((float)v) : v, false);
}

int orchard_math_set_float(struct orchard_node *node, int which, float v)
{
	if (node->type == ORCHARD_MATH_CONDITION) {
		return -1;
	}
	to_float(node);
	put(node, which, float_to_bits(v), false);
	return 0;
}

int orchard_math_set_entry(struct orchard_node *node, int which, int slot, uint8_t type)
{
	if (type == ORCHARD_BB_TYPE_FLOAT) {
		if (node->type == ORCHARD_MATH_CONDITION) {
			return -1;
		}
		to_float(node);
	}
	put(node, which, slot, true);
	return 0;
}

void orchard_math_out_type(struct orchard_node *node, uint8_t type)
{
	if (type == ORCHARD_BB_TYPE_FLOAT) {
		to_float(node);
	}
}

/* ------------------------------------------------------------------ tick */

static struct orchard_bb_typed operand(const struct orchard_tree *tree,
				       const struct orchard_node *node, int which)
{
	uint8_t bit = (which == 0) ? ORCHARD_FLAG_ARG_BB : ORCHARD_FLAG_ARG2_BB;
	int32_t v = orchard_math_operand(node, which);
	struct orchard_bb_typed t = {ORCHARD_BB_TYPE_INT, {.i = v}};

	if ((node->flags & bit) != 0U) {
		return orchard_bb_load(tree->bb, v);
	}
	if ((node->flags & ORCHARD_FLAG_FLOAT) != 0U) {
		t.type = ORCHARD_BB_TYPE_FLOAT;
		t.v.f = bits_to_float(v);
	}
	return t;
}

static int64_t as_int(struct orchard_bb_typed t)
{
	switch (t.type) {
	case ORCHARD_BB_TYPE_BOOL:
		return t.v.b ? 1 : 0;
	case ORCHARD_BB_TYPE_FLOAT:
		/* Only a math_condition built by hand gets here: compare what fits */
		return (t.v.f >= -2147483648.0f && t.v.f < 2147483648.0f) ? (int64_t)t.v.f : 0;
	default:
		return t.v.i;
	}
}

static float as_float(struct orchard_bb_typed t)
{
	return (t.type == ORCHARD_BB_TYPE_FLOAT) ? t.v.f : (float)as_int(t);
}

static bool int_op(unsigned int op, int64_t a, int64_t b, int64_t *r)
{
	switch (op) {
	case ORCHARD_MATH_ADD:
		*r = a + b;
		return true;
	case ORCHARD_MATH_SUB:
		*r = a - b;
		return true;
	case ORCHARD_MATH_MUL:
		*r = a * b;
		return true;
	case ORCHARD_MATH_DIV:
		*r = (b != 0) ? a / b : 0;
		return b != 0;
	case ORCHARD_MATH_MOD:
		*r = (b != 0) ? a % b : 0;
		return b != 0;
	case ORCHARD_MATH_MIN:
		*r = (a < b) ? a : b;
		return true;
	case ORCHARD_MATH_MAX:
		*r = (a > b) ? a : b;
		return true;
	case ORCHARD_MATH_NEG:
		*r = -a;
		return true;
	case ORCHARD_MATH_ABS:
		*r = (a < 0) ? -a : a;
		return true;
	case ORCHARD_MATH_FLOOR:
	case ORCHARD_MATH_CEIL:
	case ORCHARD_MATH_ROUND:
		*r = a;
		return true;
	default:
		return false; /* float-only: the loaders made the node float */
	}
}

static float float_op(unsigned int op, float a, float b)
{
	switch (op) {
	case ORCHARD_MATH_ADD:
		return a + b;
	case ORCHARD_MATH_SUB:
		return a - b;
	case ORCHARD_MATH_MUL:
		return a * b;
	case ORCHARD_MATH_DIV:
		return a / b;
	case ORCHARD_MATH_MOD:
		return fmodf(a, b);
	case ORCHARD_MATH_MIN:
		return fminf(a, b);
	case ORCHARD_MATH_MAX:
		return fmaxf(a, b);
	case ORCHARD_MATH_NEG:
		return -a;
	case ORCHARD_MATH_ABS:
		return fabsf(a);
	case ORCHARD_MATH_SQRT:
		return sqrtf(a);
	case ORCHARD_MATH_FLOOR:
		return floorf(a);
	case ORCHARD_MATH_CEIL:
		return ceilf(a);
	case ORCHARD_MATH_ROUND:
		return roundf(a);
#if ORCHARD_MATH_FUNCTIONS
	case ORCHARD_MATH_POW:
		return powf(a, b);
	case ORCHARD_MATH_ATAN2:
		return atan2f(a, b);
	case ORCHARD_MATH_HYPOT:
		return hypotf(a, b);
	case ORCHARD_MATH_SIN:
		return sinf(a);
	case ORCHARD_MATH_COS:
		return cosf(a);
	case ORCHARD_MATH_TAN:
		return tanf(a);
	case ORCHARD_MATH_ASIN:
		return asinf(a);
	case ORCHARD_MATH_ACOS:
		return acosf(a);
	case ORCHARD_MATH_ATAN:
		return atanf(a);
	case ORCHARD_MATH_EXP:
		return expf(a);
	case ORCHARD_MATH_LN:
		return logf(a);
	case ORCHARD_MATH_LOG10:
		return log10f(a);
#endif
	default:
		return NAN;
	}
}

static int32_t saturate(int64_t v)
{
	return (v > INT32_MAX) ? INT32_MAX : (v < INT32_MIN) ? INT32_MIN : (int32_t)v;
}

static enum orchard_status tick_math(const struct orchard_tree *tree,
				     const struct orchard_node *node)
{
	unsigned int op = orchard_math_op(node);
	int slot = orchard_node_slot(node);
	struct orchard_bb_typed a = operand(tree, node, 0);
	struct orchard_bb_typed b = {ORCHARD_BB_TYPE_INT, {.i = 0}};
	struct orchard_bb_typed out = orchard_bb_load(tree->bb, slot);

	if (node->type == ORCHARD_MATH2) {
		b = operand(tree, node, 1);
	}
	if ((node->flags & ORCHARD_FLAG_FLOAT) != 0U) {
		float r = float_op(op, as_float(a), as_float(b));

		if (!isfinite(r)) {
			return ORCHARD_FAILURE;
		}
		switch (out.type) {
		case ORCHARD_BB_TYPE_FLOAT:
			out.v.f = r;
			break;
		case ORCHARD_BB_TYPE_BOOL:
			out.v.b = r != 0.0f;
			break;
		default:
			r = roundf(r);
			out.v.i = (r >= 2147483647.0f)    ? INT32_MAX
				  : (r <= -2147483648.0f) ? INT32_MIN
							  : (int32_t)r;
			break;
		}
	} else {
		int64_t r;

		if (!int_op(op, as_int(a), as_int(b), &r)) {
			return ORCHARD_FAILURE;
		}
		if (out.type == ORCHARD_BB_TYPE_BOOL) {
			out.v.b = r != 0;
		} else {
			/* a float out made the node float, so this is an int */
			out.v.i = saturate(r);
		}
	}
	orchard_bb_store(tree->bb, slot, out);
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

enum orchard_status orchard_math_tick(const struct orchard_tree *tree,
				      const struct orchard_node *node)
{
	if (tree->bb == NULL &&
	    (node->type != ORCHARD_MATH_CONDITION ||
	     (node->flags & (ORCHARD_FLAG_ARG_BB | ORCHARD_FLAG_ARG2_BB)) != 0U)) {
		return ORCHARD_FAILURE;
	}
	if (node->type == ORCHARD_MATH_CONDITION) {
		unsigned int op = (node->flags & ORCHARD_FLAG_OP_MASK) >> ORCHARD_FLAG_OP_SHIFT;

		return compare(as_int(operand(tree, node, 0)), as_int(operand(tree, node, 1)), op)
			       ? ORCHARD_SUCCESS
			       : ORCHARD_FAILURE;
	}
	return tick_math(tree, node);
}

#endif /* ORCHARD_MATH */
