/*
 * SPDX-License-Identifier: MIT
 *
 * Recursive descent JSON reader that builds orchard nodes directly, without
 * an intermediate DOM.
 *
 * The document is read in two passes. The first checks the syntax and notes
 * where "root", "main" and each subtree definition in "trees" start. The
 * second builds the nodes from there, expanding each "subtree" node by
 * parsing its definition again with the instance's port bindings in scope.
 * Every "{name}" is resolved to a literal or a blackboard slot on the way, so
 * nothing is looked up by name while ticking. All state is on the C stack.
 */

#include <math.h>
#include <string.h>

#include <orchard/orchard_blackboard.h>
#include <orchard/orchard_json.h>

#include "node_types.h"

/* A string token, pointing into the input buffer (quotes excluded) */
struct str {
	const char *s;
	size_t len;
};

#if ORCHARD_JSON_SUBTREES
enum port_dir {
	PORT_IN,
	PORT_OUT,
	PORT_INOUT,
};

/* A port of a subtree instance, bound to a literal or a blackboard slot */
struct port {
	struct str name;
	int32_t value;    /* literal, or slot */
	uint8_t type;     /* ORCHARD_BB_TYPE_INT, _FLOAT or _BOOL */
	uint8_t dir;      /* enum port_dir */
	bool literal;     /* `value` is a literal, else a slot */
	bool pvec;        /* `value` is a parameter vector index */
	bool bound;       /* given by the instance, or a default */
};

struct scope {
	struct port ports[ORCHARD_JSON_MAX_PORTS];
	size_t n;
};

/* A definition in "trees": its name and the position of its object */
struct tree_def {
	struct str name;
	const char *at;
};
#endif

struct parser {
	struct orchard_tree *tree;
	const char *p;
	const char *end;
	const char *start;
	const char *err;
	const char *err_at;
	int depth;
#if ORCHARD_JSON_SUBTREES
	int subtree_depth;
	const struct scope *scope; /* ports of the subtree being expanded, NULL at top level */
	uint32_t expanding;        /* bit i: trees[i] is being expanded */
	struct tree_def defs[ORCHARD_JSON_MAX_TREES];
	size_t num_defs;
#endif
};

static bool fail(struct parser *ps, const char *msg)
{
	if (ps->err == NULL) {
		ps->err = msg;
		ps->err_at = ps->p;
	}
	return false;
}

static bool str_eq(struct str s, const char *lit)
{
	return strlen(lit) == s.len && memcmp(s.s, lit, s.len) == 0;
}

static void skip_ws(struct parser *ps)
{
	while (ps->p < ps->end &&
	       (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r')) {
		ps->p++;
	}
}

/* Consume `c` (after whitespace) if it is next */
static bool accept(struct parser *ps, char c)
{
	skip_ws(ps);
	if (ps->p < ps->end && *ps->p == c) {
		ps->p++;
		return true;
	}
	return false;
}

static bool expect(struct parser *ps, char c, const char *msg)
{
	return accept(ps, c) || fail(ps, msg);
}

static bool parse_string(struct parser *ps, struct str *out)
{
	if (!expect(ps, '"', "expected string")) {
		return false;
	}
	out->s = ps->p;
	while (ps->p < ps->end && *ps->p != '"') {
		/* Escapes are kept verbatim, names never need them */
		if (*ps->p == '\\') {
			ps->p++;
		}
		ps->p++;
	}
	if (ps->p >= ps->end) {
		return fail(ps, "unterminated string");
	}
	out->len = (size_t)(ps->p - out->s);
	ps->p++;
	return true;
}

static bool parse_int(struct parser *ps, int32_t *out)
{
	bool neg = false;
	int64_t v = 0;
	const char *digits;

	skip_ws(ps);
	if (ps->p < ps->end && *ps->p == '-') {
		neg = true;
		ps->p++;
	}
	digits = ps->p;
	while (ps->p < ps->end && *ps->p >= '0' && *ps->p <= '9') {
		v = v * 10 + (*ps->p - '0');
		/* INT32_MIN has no positive counterpart */
		if (v > (neg ? -(int64_t)INT32_MIN : INT32_MAX)) {
			return fail(ps, "integer out of range");
		}
		ps->p++;
	}
	if (ps->p == digits) {
		return fail(ps, "expected integer");
	}
	if (ps->p < ps->end && (*ps->p == '.' || *ps->p == 'e' || *ps->p == 'E')) {
		return fail(ps, "expected integer, not a fraction");
	}
	*out = (int32_t)(neg ? -v : v);
	return true;
}

static bool enter(struct parser *ps)
{
	return ++ps->depth <= ORCHARD_JSON_MAX_DEPTH || fail(ps, "nesting too deep");
}

/* Skip any JSON value, for keys the loader does not know */
static bool skip_value(struct parser *ps)
{
	struct str s;

	skip_ws(ps);
	if (ps->p >= ps->end) {
		return fail(ps, "expected value");
	}

	switch (*ps->p) {
	case '"':
		return parse_string(ps, &s);
	case '{':
	case '[': {
		char close = (*ps->p == '{') ? '}' : ']';

		ps->p++;
		if (!enter(ps)) {
			return false;
		}
		if (!accept(ps, close)) {
			do {
				if (close == '}' &&
				    !(parse_string(ps, &s) && expect(ps, ':', "expected ':'"))) {
					return false;
				}
				if (!skip_value(ps)) {
					return false;
				}
			} while (accept(ps, ','));
			if (!expect(ps, close, "expected ',' or closing bracket")) {
				return false;
			}
		}
		ps->depth--;
		return true;
	}
	default: {
		/* Numbers, true, false, null */
		const char *start = ps->p;

		while (ps->p < ps->end && strchr(",}] \t\r\n", *ps->p) == NULL) {
			ps->p++;
		}
		return ps->p != start || fail(ps, "expected value");
	}
	}
}

static struct orchard_node *new_node(struct parser *ps)
{
	struct orchard_tree *tree = ps->tree;
	struct orchard_node *node;

	if (tree->used >= tree->pool_size) {
		fail(ps, "node pool exhausted");
		return NULL;
	}
	node = &tree->pool[tree->used++];
	memset(node, 0, sizeof(*node));
	node->status = ORCHARD_IDLE;
	return node;
}

static bool parse_node(struct parser *ps, struct orchard_node **out);

static bool parse_children(struct parser *ps, struct orchard_node *node)
{
	struct orchard_node **tail = &node->child;

	if (!expect(ps, '[', "expected '[' for children") || !enter(ps)) {
		return false;
	}
	if (!accept(ps, ']')) {
		do {
			if (!parse_node(ps, tail)) {
				return false;
			}
			tail = &(*tail)->next;
		} while (accept(ps, ','));
		if (!expect(ps, ']', "expected ',' or ']'")) {
			return false;
		}
	}
	ps->depth--;
	return true;
}

/* A reference: a literal (through a port) or a blackboard slot */
struct ref {
	int32_t value;
	bool literal;
	bool pvec;  /* `value` is a parameter vector index */
	bool input; /* resolved through an input port */
};

/* A string value that is a reference: "{name}" or "$pN" */
static bool at_ref(const struct parser *ps)
{
	return ps->p < ps->end && *ps->p == '"' && ps->p + 1 < ps->end &&
	       (ps->p[1] == '{' || ps->p[1] == '$');
}

enum ref_use {
	USE_READ,     /* "arg", "value", check / switch "key" */
	USE_WRITE,    /* "out" */
	USE_RESOURCE, /* "resource": a demand */
};

#if ORCHARD_JSON_SUBTREES
static const struct port *find_port(const struct scope *sc, struct str name)
{
	for (size_t i = 0; sc != NULL && i < sc->n; i++) {
		if (sc->ports[i].name.len == name.len &&
		    memcmp(sc->ports[i].name.s, name.s, name.len) == 0) {
			return &sc->ports[i];
		}
	}
	return NULL;
}
#endif

/*
 * "{name}": a port of the subtree being expanded if it has one by that name,
 * else a blackboard entry. Errors point at the name.
 */
static bool parse_ref(struct parser *ps, enum ref_use use, struct ref *r)
{
#if ORCHARD_BLACKBOARD
	const struct orchard_blackboard *bb = ps->tree->bb;
#endif
#if ORCHARD_JSON_SUBTREES
	const struct port *port;
#endif
	struct str s;

	if (!parse_string(ps, &s)) {
		return false;
	}
	ps->p = s.s;
	r->input = false;
	r->pvec = false;
	if (s.len >= 1 && s.s[0] == '$') {
#if ORCHARD_PVEC
		uint32_t idx = 0;
		size_t i = 2;

		if (s.len < 3 || s.s[1] != 'p') {
			return fail(ps, "expected \"$p<index>\" of the parameter vector");
		}
		for (; i < s.len && s.s[i] >= '0' && s.s[i] <= '9' && idx <= 0xFFFFU; i++) {
			idx = idx * 10U + (uint32_t)(s.s[i] - '0');
		}
		if (i != s.len) {
			return fail(ps, "expected \"$p<index>\" of the parameter vector");
		}
		if (use != USE_READ) {
			return fail(ps, "the parameter vector is read-only");
		}
		if (ps->tree->pvec == NULL) {
			return fail(ps, "no parameter vector");
		}
		if (idx >= ps->tree->pvec_size) {
			return fail(ps, "parameter vector index out of range");
		}
		if (idx + 1U > ps->tree->pvec_need) {
			ps->tree->pvec_need = idx + 1U;
		}
		r->value = (int32_t)idx;
		r->literal = false;
		r->pvec = true;
		r->input = true;
		ps->p = s.s + s.len + 1;
		return true;
#else
		return fail(ps, "no parameter vector");
#endif
	}
	if (s.len < 3 || s.s[0] != '{' || s.s[s.len - 1] != '}') {
		return fail(ps, "expected \"{name}\" of a blackboard entry");
	}
	s.s++;
	s.len -= 2;
	ps->p = s.s;

#if ORCHARD_JSON_SUBTREES
	port = find_port(ps->scope, s);
	if (port != NULL) {
		if (use == USE_RESOURCE) {
			return fail(ps, "a port cannot be a resource");
		}
		if (use == USE_WRITE && port->dir == PORT_IN) {
			return fail(ps, "input port is written");
		}
		r->value = port->value;
		r->literal = port->literal;
		r->pvec = port->pvec;
		r->input = (port->dir == PORT_IN);
		ps->p = s.s + s.len + 2;
		return true;
	}
#endif

#if ORCHARD_BLACKBOARD
	if (bb == NULL) {
		return fail(ps, "no blackboard");
	}
	for (size_t i = 0; i < bb->num_entries; i++) {
		if (str_eq(s, bb->entries[i].name)) {
			uint8_t type = bb->entries[i].type;

			if (use == USE_RESOURCE && type != ORCHARD_BB_TYPE_DEMAND) {
				return fail(ps, "blackboard entry is not a demand");
			}
			if (use != USE_RESOURCE && ORCHARD_BB_IS_HANDLE(type)) {
				return fail(ps, "blackboard entry holds a pointer");
			}
			r->value = (int32_t)i;
			r->literal = false;
			ps->p = s.s + s.len + 2;
			return true;
		}
	}
	return fail(ps, "unknown blackboard entry");
#else
	(void)use;
	return fail(ps, "no blackboard");
#endif
}

#if ORCHARD_BLACKBOARD
/* A reference that must end at a blackboard entry ("key", "out", "resource"): its slot */
static bool parse_slot_ref(struct parser *ps, enum ref_use use, struct ref *r)
{
	const char *at;

	skip_ws(ps);
	at = ps->p;
	if (!parse_ref(ps, use, r)) {
		return false;
	}
	if (r->pvec && *(at + 1) == '$') {
		ps->p = at + 1;
		return fail(ps, "expected \"{name}\" of a blackboard entry");
	}
	if (r->literal || r->pvec) {
		ps->p = at + 2;
		return fail(ps, "port is bound to a value, not a blackboard entry");
	}
	return true;
}
#endif

/* An integer or true / false */
static bool parse_literal(struct parser *ps, int32_t *out)
{
	skip_ws(ps);
	if ((size_t)(ps->end - ps->p) >= 4 && memcmp(ps->p, "true", 4) == 0) {
		ps->p += 4;
		*out = 1;
		return true;
	}
	if ((size_t)(ps->end - ps->p) >= 5 && memcmp(ps->p, "false", 5) == 0) {
		ps->p += 5;
		*out = 0;
		return true;
	}
	return parse_int(ps, out);
}

/*
 * A JSON number as a double, without the C library's math (it may be left
 * out): `integral` if it has no fraction and no exponent.
 */
static bool parse_real(struct parser *ps, double *out, bool *integral)
{
	const char *start;
	const char *p;
	bool neg = false, digits = false;
	double v = 0.0;
	int exp10 = 0;

	skip_ws(ps);
	start = ps->p;
	p = start;
	*integral = true;
	if (p < ps->end && *p == '-') {
		neg = true;
		p++;
	}
	for (; p < ps->end && *p >= '0' && *p <= '9'; p++) {
		v = v * 10.0 + (*p - '0');
		digits = true;
	}
	if (p < ps->end && *p == '.') {
		*integral = false;
		for (p++; p < ps->end && *p >= '0' && *p <= '9'; p++) {
			v = v * 10.0 + (*p - '0');
			exp10--;
			digits = true;
		}
	}
	if (!digits) {
		return fail(ps, "expected a number");
	}
	ps->p = p;
	if (p < ps->end && (*p == 'e' || *p == 'E')) {
		int32_t e;

		*integral = false;
		ps->p++;
		if (ps->p < ps->end && *ps->p == '+') {
			ps->p++;
		}
		if (!parse_int(ps, &e) || e < -60 || e > 60) {
			return fail(ps, "exponent out of range");
		}
		exp10 += (int)e;
	}
	for (; exp10 > 0; exp10--) {
		v *= 10.0;
	}
	for (; exp10 < 0; exp10++) {
		v /= 10.0;
	}
	if (v > 3.0e38) {
		ps->p = start;
		return fail(ps, "number out of range");
	}
	*out = neg ? -v : v;
	return true;
}

/*
 * A literal of a leaf parameter with `q` fraction bits: an integer or
 * true / false; with q > 0 also a fraction, converted to fixed point.
 */
static bool parse_param_literal(struct parser *ps, unsigned int q, int32_t *out)
{
	const char *at;
	double d;
	bool integral;

	skip_ws(ps);
	if (q == 0U || (ps->p < ps->end && (*ps->p == 't' || *ps->p == 'f'))) {
		if (!parse_literal(ps, out)) {
			return false;
		}
		*out = orchard_fixed_from_int(*out, q);
		return true;
	}
	at = ps->p;
	if (!parse_real(ps, &d, &integral)) {
		return false;
	}
	d *= (double)((uint32_t)1 << q);
	if (d >= 2147483647.0 || d <= -2147483648.0) {
		ps->p = at;
		return fail(ps, "number out of range");
	}
	*out = (int32_t)((d < 0.0) ? d - 0.5 : d + 0.5);
	return true;
}

/* "arg", "ms", "n", "value": a literal, "{name}" or "$pN" */
static bool parse_value(struct parser *ps, struct orchard_node *node)
{
	struct ref r;

	skip_ws(ps);
	node->flags &= (uint8_t)~(ORCHARD_FLAG_ARG_BB | ORCHARD_FLAG_ARG_PV);
	if (ps->p < ps->end && *ps->p == '"') {
		/* Plain strings are a type error, "{...}" and "$pN" references */
		if (!at_ref(ps)) {
			return fail(ps, "expected integer");
		}
		if (!parse_ref(ps, USE_READ, &r)) {
			return false;
		}
		node->arg = r.value;
		if (r.pvec) {
			node->flags |= ORCHARD_FLAG_ARG_PV;
		} else if (!r.literal) {
			node->flags |= ORCHARD_FLAG_ARG_BB;
		}
		return true;
	}
	return parse_literal(ps, &node->arg);
}

#if ORCHARD_BLACKBOARD
static const char *const op_names[] = {"==", "!=", "<", "<=", ">", ">="};

/* "op" of check and math_condition, read once the node's type is known */
static bool apply_check_op(struct parser *ps, struct orchard_node *node, struct str s)
{
	for (size_t i = 0; i < sizeof(op_names) / sizeof(op_names[0]); i++) {
		if (str_eq(s, op_names[i])) {
			node->flags = (uint8_t)((node->flags & ~ORCHARD_FLAG_OP_MASK) |
						(i << ORCHARD_FLAG_OP_SHIFT));
			return true;
		}
	}
	ps->p = s.s;
	return fail(ps, "unknown op");
}
#endif

#if ORCHARD_MATH
/* "a" or "b" of math and math_condition, kept until the node's type is known */
struct operand {
	const char *at; /* NULL: not given */
	bool entry;
	bool flt;
	int32_t v; /* literal, or slot */
	float f;
	uint8_t type; /* entry: ORCHARD_BB_TYPE_* */
};

/* A JSON number with a fraction or an exponent, as a float */
static bool parse_fraction(struct parser *ps, const char *start, struct operand *o)
{
	const char *p = start;
	bool neg = false, frac = false;
	int64_t mant = 0;
	int scale = 0; /* mant times 10^scale */

	if (*p == '-') {
		neg = true;
		p++;
	}
	for (; p < ps->end; p++) {
		if (*p == '.' && !frac) {
			frac = true;
			continue;
		}
		if (*p < '0' || *p > '9') {
			break;
		}
		if (mant < 100000000000000000LL) {
			mant = mant * 10 + (*p - '0');
			scale -= frac ? 1 : 0;
		} else if (!frac) {
			scale++; /* beyond the precision of a float anyway */
		}
	}
	ps->p = p;
	if (p < ps->end && (*p == 'e' || *p == 'E')) {
		int32_t e;

		ps->p++;
		if (ps->p < ps->end && *ps->p == '+') {
			ps->p++;
		}
		if (!parse_int(ps, &e) || e < -60 || e > 60) {
			return fail(ps, "exponent out of range");
		}
		scale += (int)e;
	}
	o->f = (float)mant * powf(10.0f, (float)scale);
	if (neg) {
		o->f = -o->f;
	}
	if (!isfinite(o->f)) {
		ps->p = start;
		return fail(ps, "number out of range");
	}
	o->flt = true;
	return true;
}

/* "a" / "b": a number, true / false, or "{name}" */
static bool parse_operand(struct parser *ps, struct operand *o)
{
	struct ref r;

	skip_ws(ps);
	memset(o, 0, sizeof(*o));
	o->at = ps->p;
	if (ps->p < ps->end && *ps->p == '"') {
		if (!at_ref(ps)) {
			return fail(ps, "expected a number or \"{name}\"");
		}
		if (!parse_ref(ps, USE_READ, &r)) {
			return false;
		}
		if (r.pvec) {
			ps->p = o->at;
			return fail(ps, "math operands cannot read the parameter vector, "
					"set an entry from it");
		}
		o->v = r.value;
		o->entry = !r.literal;
		if (o->entry) {
			o->type = ps->tree->bb->entries[r.value].type;
		}
		return true;
	}
	{
		const char *start = ps->p;
		const char *p = (*start == '-') ? start + 1 : start;

		while (p < ps->end && *p >= '0' && *p <= '9') {
			p++;
		}
		if (p < ps->end && (*p == '.' || *p == 'e' || *p == 'E')) {
			return parse_fraction(ps, start, o);
		}
	}
	return parse_literal(ps, &o->v);
}
#endif

static bool parse_int16(struct parser *ps, int16_t *out)
{
	int32_t v;
	const char *at;

	skip_ws(ps);
	at = ps->p;
	if (!parse_int(ps, &v)) {
		return false;
	}
	if (v < INT16_MIN || v > INT16_MAX) {
		ps->p = at;
		return fail(ps, "integer out of range");
	}
	*out = (int16_t)v;
	return true;
}

static bool resolve_leaf(struct parser *ps, struct orchard_node *node, struct str name)
{
	const struct orchard_tree *tree = ps->tree;
	bool threaded = (node->type == ORCHARD_THREADED);
	bool other = false;

	for (size_t i = 0; i < tree->num_leaves; i++) {
		if (str_eq(name, tree->leaves[i].name)) {
			if (!threaded) {
				node->leaf = &tree->leaves[i];
				return true;
			}
			other = true;
		}
	}
	for (size_t i = 0; i < tree->num_threaded; i++) {
		if (str_eq(name, tree->threaded[i].leaf.name)) {
			if (threaded) {
				node->leaf = &tree->threaded[i].leaf;
				return true;
			}
			other = true;
		}
	}
	ps->p = name.s;
	if (other) {
		return fail(ps, threaded ? "leaf is not threaded" : "leaf is threaded");
	}
	return fail(ps, "unknown leaf name");
}

/*
 * A leaf's parameters: the keys of its object named after them, as "arg", a
 * literal or "{name}". Read once the leaf is known, as keys come in any order.
 */
static bool parse_params(struct parser *ps, struct orchard_node *node, const char *obj_start)
{
	const struct orchard_leaf_def *leaf = node->leaf;
	struct str key;

	if (leaf->num_params == 0U) {
		return true;
	}
	ps->p = obj_start;
	if (!expect(ps, '{', "expected node object") || accept(ps, '}')) {
		return true;
	}
	do {
		const char *at;
		int32_t v;
		uint8_t src = ORCHARD_PARAM_LITERAL;
		int i;

		if (!parse_string(ps, &key) || !expect(ps, ':', "expected ':'")) {
			return false;
		}
		i = orchard_param_find(leaf, key.s, key.len);
		if (i < 0) {
			if (!skip_value(ps)) {
				return false;
			}
			continue;
		}
		skip_ws(ps);
		at = ps->p;
		if (ps->p < ps->end && *ps->p == '"') {
			struct ref r;

			if (!at_ref(ps)) {
				return fail(ps, "expected integer");
			}
			if (!parse_ref(ps, USE_READ, &r)) {
				return false;
			}
			v = r.value;
			src = r.pvec      ? ORCHARD_PARAM_PVEC
			      : r.literal ? ORCHARD_PARAM_LITERAL
					  : ORCHARD_PARAM_ENTRY;
			if (r.literal) {
				/* Through a port: an integer, as written */
				v = orchard_fixed_from_int(v, leaf->params[i].frac_bits);
			}
		} else if (!parse_param_literal(ps, leaf->params[i].frac_bits, &v)) {
			return false;
		}
		if (orchard_param_put(ps->tree, node, (size_t)i, v, src) != 0) {
			ps->p = at;
			return fail(ps, "more leaf parameters than the parameter storage");
		}
	} while (accept(ps, ','));
	return true;
}

/* Keys seen in a node object, checked against its type at the end */
struct node_keys {
	const struct orchard_type_desc *desc; /* NULL: no "type", or a subtree */
#if ORCHARD_JSON_SUBTREES
	bool subtree;
#endif
	uint8_t seen;     /* KEY_* */
	bool key_input;   /* "key" came through an input port */
	bool has_success;
	bool has_failure;
	int16_t success;
	int16_t failure;
	struct str name;
#if ORCHARD_BLACKBOARD
	struct str op; /* "op", len 0 if none */
#endif
#if ORCHARD_MATH
	struct operand operand[2];
#endif
#if ORCHARD_JSON_SUBTREES
	struct str id;           /* subtree: the definition */
	const char *ports_at;    /* subtree: the "ports" object */
#endif
#if ORCHARD_NODE_IDS
	const char *uid_at;      /* "uid", NULL if none */
	int32_t uid;
#endif
};

#if ORCHARD_NODE_IDS
/* Store the node's explicit "uid": it must be unique in the tree */
static bool set_uid(struct parser *ps, const struct orchard_node *node, const struct node_keys *k)
{
	struct orchard_tree *tree = ps->tree;
	size_t idx = (size_t)(node - tree->pool);

	if (k->uid_at == NULL) {
		return true;
	}
	/* Path IDs are given after the build: every nonzero ID now is a uid */
	for (size_t i = 0; i < tree->used && i < tree->ids_size; i++) {
		if (i != idx && tree->ids[i] == (uint32_t)k->uid) {
			ps->p = k->uid_at;
			return fail(ps, "duplicate \"uid\"");
		}
	}
	tree->ids[idx] = (uint32_t)k->uid;
	return true;
}
#endif

#if ORCHARD_MATH
/* math and math_condition: the op, then the operands, which it decides about */
static bool math_node(struct parser *ps, struct orchard_node *node, const struct node_keys *k)
{
	const struct operand *o = k->operand;
	bool cond = (node->type == ORCHARD_MATH_CONDITION);
	bool two = true;

	if (cond) {
		if (k->op.len != 0 && !apply_check_op(ps, node, k->op)) {
			return false;
		}
	} else {
		int op = (k->op.len != 0) ? orchard_math_op_find(k->op.s, k->op.len) : 0;

		if (op < 0) {
			ps->p = k->op.s;
			return fail(ps, "unknown math op");
		}
		(void)orchard_math_set_op(node, (unsigned int)op);
		two = op < ORCHARD_MATH_UNARY;
		orchard_math_out_type(node, ps->tree->bb->entries[node->slot - 1U].type);
	}
	if (o[0].at == NULL) {
		return fail(ps, cond ? "math_condition needs \"a\" and \"b\"" : "math needs \"a\"");
	}
	if (two && o[1].at == NULL) {
		return fail(ps, cond ? "math_condition needs \"a\" and \"b\""
				     : "this math op needs \"b\"");
	}
	if (!two && o[1].at != NULL) {
		ps->p = o[1].at;
		return fail(ps, "this math op takes no \"b\"");
	}
	for (int i = 0; i < (two ? 2 : 1); i++) {
		int rc = 0;

		if (o[i].entry) {
			rc = orchard_math_set_entry(node, i, (int)o[i].v, o[i].type);
		} else if (o[i].flt) {
			rc = orchard_math_set_float(node, i, o[i].f);
		} else {
			orchard_math_set_int(node, i, o[i].v);
		}
		if (rc != 0) {
			ps->p = o[i].at;
			return fail(ps, "math_condition compares integers");
		}
	}
	return true;
}
#endif

static bool check_node(struct parser *ps, struct orchard_node *node, const struct node_keys *k)
{
	const struct orchard_type_desc *d = k->desc;
	uint8_t extra;
	size_t n = 0;

	for (struct orchard_node *c = node->child; c != NULL; c = c->next) {
		n++;
	}

	if (d == NULL) {
		return fail(ps, "node needs a \"type\"");
	}
	if (n < d->min_children || (d->max_children != ANY_CHILDREN && n > d->max_children)) {
		return fail(ps, d->children_msg);
	}
	/* "name" is allowed anywhere, as a label */
	extra = (uint8_t)(k->seen & ~(d->keys | KEY_NAME));
	if (extra & KEY_VALUE) {
		return fail(ps, "this node takes no \"arg\", \"ms\", \"n\" or \"value\"");
	}
#if ORCHARD_BLACKBOARD
	if (extra & KEY_KEY) {
		return fail(ps, "this node takes no \"key\"");
	}
	if (extra & KEY_OUT) {
		return fail(ps, "only leaves and math have an \"out\"");
	}
	if (extra & KEY_OP) {
		return fail(ps, "only check, math and math_condition have an \"op\"");
	}
	if (extra & KEY_RESOURCE) {
		return fail(ps, "only scope and renew have a \"resource\"");
	}
#endif
	if (extra & KEY_THRESH) {
		return fail(ps, "only parallel has \"success\" and \"failure\"");
	}
	if (extra & KEY_OPERANDS) {
		return fail(ps, "only math and math_condition have \"a\" and \"b\"");
	}
	if ((d->required & ~k->seen) != 0U) {
		return fail(ps, d->missing_msg);
	}

	switch (node->type) {
	case ORCHARD_WAIT:
	case ORCHARD_TIMEOUT:
	case ORCHARD_DELAY:
		/* A bound duration is checked when it is read */
		if (node->arg < 0 && (node->flags & ORCHARD_FLAG_ARG_BB) == 0U) {
			return fail(ps, node->type == ORCHARD_WAIT ? "wait needs \"ms\" >= 0"
								   : "\"ms\" must be >= 0");
		}
		return true;
#if ORCHARD_BLACKBOARD
	case ORCHARD_SET:
		return !k->key_input || fail(ps, "input port is written");
	case ORCHARD_CHECK:
		return k->op.len == 0 || apply_check_op(ps, node, k->op);
#endif
#if ORCHARD_MATH
	case ORCHARD_MATH2:
	case ORCHARD_MATH_CONDITION:
		return math_node(ps, node, k);
#endif
	case ORCHARD_PARALLEL:
		/* Defaults: all must succeed, one failure fails */
		node->arg = (int32_t)(((uint32_t)(uint16_t)(k->has_failure ? k->failure : 1) << 16) |
				      (uint16_t)(k->has_success ? k->success : -1));
		return true;
	case ORCHARD_LEAF:
	case ORCHARD_THREADED:
		return resolve_leaf(ps, node, k->name);
	default:
		return true;
	}
}

static bool parse_type(struct parser *ps, struct orchard_node *node, struct node_keys *k)
{
	struct str t;

	if (!parse_string(ps, &t)) {
		return false;
	}
#if ORCHARD_JSON_SUBTREES
	if (str_eq(t, "subtree")) {
		k->subtree = true;
		k->desc = NULL;
		return true;
	}
#endif
	for (size_t i = 0; i < orchard_num_type_descs; i++) {
		if (str_eq(t, orchard_type_descs[i].name)) {
			k->desc = &orchard_type_descs[i];
#if ORCHARD_JSON_SUBTREES
			k->subtree = false;
#endif
			node->type = k->desc->type;
			if (str_eq(t, "condition")) {
				node->flags |= ORCHARD_FLAG_CONDITION;
			}
			return true;
		}
	}
	ps->p = t.s;
	return fail(ps, "unknown node type");
}

#if ORCHARD_JSON_SUBTREES
static bool expand_subtree(struct parser *ps, const struct node_keys *k, const char *node_at,
			   struct orchard_node **out);
#endif

static bool parse_node(struct parser *ps, struct orchard_node **out)
{
	struct orchard_node *node = new_node(ps);
	struct str key;
	struct node_keys k;
#if ORCHARD_BLACKBOARD
	struct ref r;
#endif
	const char *obj_start;

	if (node == NULL) {
		return false;
	}
	memset(&k, 0, sizeof(k));
	skip_ws(ps);
	obj_start = ps->p;
	if (!expect(ps, '{', "expected node object") || !enter(ps)) {
		return false;
	}

	if (!accept(ps, '}')) {
		do {
			if (!parse_string(ps, &key) || !expect(ps, ':', "expected ':'")) {
				return false;
			}

			if (str_eq(key, "type")) {
				if (!parse_type(ps, node, &k)) {
					return false;
				}
			} else if (str_eq(key, "children")) {
				if (!parse_children(ps, node)) {
					return false;
				}
			} else if (str_eq(key, "name")) {
				if (!parse_string(ps, &k.name)) {
					return false;
				}
				k.seen |= KEY_NAME;
			} else if (str_eq(key, "arg") || str_eq(key, "ms") || str_eq(key, "n") ||
				   str_eq(key, "value")) {
				if (!parse_value(ps, node)) {
					return false;
				}
				k.seen |= KEY_VALUE;
			} else if (str_eq(key, "key") || str_eq(key, "out") ||
				   str_eq(key, "resource")) {
#if ORCHARD_BLACKBOARD
				bool is_key = str_eq(key, "key");
				bool is_out = str_eq(key, "out");

				if (!parse_slot_ref(ps,
						    is_out ? USE_WRITE
						    : is_key ? USE_READ
							     : USE_RESOURCE,
						    &r)) {
					return false;
				}
				node->slot = (uint8_t)(r.value + 1);
				k.seen |= is_key ? KEY_KEY : is_out ? KEY_OUT : KEY_RESOURCE;
				if (is_key) {
					k.key_input = r.input;
				}
#else
				skip_ws(ps);
				return fail(ps, "no blackboard");
#endif
#if ORCHARD_BLACKBOARD
			} else if (str_eq(key, "op")) {
				if (!parse_string(ps, &k.op)) {
					return false;
				}
				if (k.op.len == 0) {
					ps->p = k.op.s;
					return fail(ps, "unknown op");
				}
				k.seen |= KEY_OP;
#endif
#if ORCHARD_MATH
			} else if (str_eq(key, "a") || str_eq(key, "b")) {
				if (!parse_operand(ps, &k.operand[str_eq(key, "b") ? 1 : 0])) {
					return false;
				}
				k.seen |= KEY_OPERANDS;
#endif
#if ORCHARD_NODE_IDS
			} else if (str_eq(key, "uid")) {
				skip_ws(ps);
				k.uid_at = ps->p;
				if (!parse_int(ps, &k.uid)) {
					return false;
				}
				if (k.uid <= 0) {
					ps->p = k.uid_at;
					return fail(ps, "\"uid\" must be > 0");
				}
				if ((size_t)(node - ps->tree->pool) >= ps->tree->ids_size) {
					ps->p = k.uid_at;
					return fail(ps, "\"uid\" needs node ID storage");
				}
#endif
			} else if (str_eq(key, "success") || str_eq(key, "failure")) {
				bool success = str_eq(key, "success");

				if (!parse_int16(ps, success ? &k.success : &k.failure)) {
					return false;
				}
				*(success ? &k.has_success : &k.has_failure) = true;
				k.seen |= KEY_THRESH;
#if ORCHARD_JSON_SUBTREES
			} else if (str_eq(key, "id")) {
				if (!parse_string(ps, &k.id)) {
					return false;
				}
			} else if (str_eq(key, "ports")) {
				/* Bound once the definition is known, in expand_subtree() */
				skip_ws(ps);
				k.ports_at = ps->p;
				if (!skip_value(ps)) {
					return false;
				}
#endif
			} else if (!skip_value(ps)) {
				return false;
			}
		} while (accept(ps, ','));

		if (!expect(ps, '}', "expected ',' or '}'")) {
			return false;
		}
	}
	ps->depth--;

#if ORCHARD_JSON_SUBTREES
	if (k.subtree) {
		if (!expand_subtree(ps, &k, obj_start, out)) {
			return false;
		}
#if ORCHARD_NODE_IDS
		/* The instance's uid names the root of its copy */
		if (k.uid_at != NULL && (size_t)(*out - ps->tree->pool) >= ps->tree->ids_size) {
			ps->p = k.uid_at;
			return fail(ps, "\"uid\" needs node ID storage");
		}
		return set_uid(ps, *out, &k);
#else
		return true;
#endif
	}
#endif

	/* Errors about the node as a whole point at its opening brace */
	{
		const char *after = ps->p;

		ps->p = obj_start;
		if (!check_node(ps, node, &k)) {
			return false;
		}
		if (orchard_type_is_leaf(node->type) && !parse_params(ps, node, obj_start)) {
			return false;
		}
#if ORCHARD_NODE_IDS
		if (!set_uid(ps, node, &k)) {
			return false;
		}
#endif
		ps->p = after;
	}

	*out = node;
	return true;
}

#if ORCHARD_JSON_SUBTREES
/* "int", "float", "bool", optionally after "in ", "out " or "inout " */
static bool parse_port_type(struct parser *ps, struct str s, struct port *port)
{
	static const struct {
		const char *name;
		uint8_t dir;
	} dirs[] = {{"in ", PORT_IN}, {"out ", PORT_OUT}, {"inout ", PORT_INOUT}};
	static const struct {
		const char *name;
		uint8_t type;
	} types[] = {{"int", ORCHARD_BB_TYPE_INT},
		     {"float", ORCHARD_BB_TYPE_FLOAT},
		     {"bool", ORCHARD_BB_TYPE_BOOL}};

	for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
		size_t len = strlen(dirs[i].name);

		if (s.len > len && memcmp(s.s, dirs[i].name, len) == 0) {
			port->dir = dirs[i].dir;
			s.s += len;
			s.len -= len;
			break;
		}
	}
	for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
		if (str_eq(s, types[i].name)) {
			port->type = types[i].type;
			return true;
		}
	}
	ps->p = s.s;
	return fail(ps, "unknown port type");
}

/*
 * A definition's "ports": {"led": "int", "done": "out bool",
 * "period": {"type": "int", "default": 500}, "level": {"type": "float", "dir": "inout"}}
 */
static bool parse_port_decls(struct parser *ps, struct scope *sc)
{
	struct str name, key, s;

	if (!expect(ps, '{', "expected '{' for ports") || !enter(ps)) {
		return false;
	}
	if (!accept(ps, '}')) {
		do {
			struct port *port;

			if (!parse_string(ps, &name) || !expect(ps, ':', "expected ':'")) {
				return false;
			}
			if (find_port(sc, name) != NULL) {
				ps->p = name.s;
				return fail(ps, "duplicate port");
			}
			if (sc->n == ORCHARD_JSON_MAX_PORTS) {
				ps->p = name.s;
				return fail(ps, "too many ports");
			}
			port = &sc->ports[sc->n++];
			memset(port, 0, sizeof(*port));
			port->name = name;
			port->type = 0xFF;

			skip_ws(ps);
			if (ps->p < ps->end && *ps->p == '"') {
				if (!parse_string(ps, &s) || !parse_port_type(ps, s, port)) {
					return false;
				}
				continue;
			}
			if (!expect(ps, '{', "expected port type") || !enter(ps)) {
				return false;
			}
			do {
				if (!parse_string(ps, &key) || !expect(ps, ':', "expected ':'")) {
					return false;
				}
				if (str_eq(key, "type")) {
					if (!parse_string(ps, &s) || !parse_port_type(ps, s, port)) {
						return false;
					}
				} else if (str_eq(key, "dir")) {
					if (!parse_string(ps, &s)) {
						return false;
					}
					if (str_eq(s, "in") || str_eq(s, "out") || str_eq(s, "inout")) {
						port->dir = str_eq(s, "in")    ? PORT_IN
							    : str_eq(s, "out") ? PORT_OUT
									       : PORT_INOUT;
					} else {
						ps->p = s.s;
						return fail(ps, "unknown port direction");
					}
				} else if (str_eq(key, "default")) {
					if (!parse_literal(ps, &port->value)) {
						return false;
					}
					port->literal = true;
					port->bound = true;
				} else if (!skip_value(ps)) {
					return false;
				}
			} while (accept(ps, ','));
			if (!expect(ps, '}', "expected ',' or '}'")) {
				return false;
			}
			ps->depth--;
			if (port->type == 0xFF) {
				ps->p = name.s;
				return fail(ps, "port needs a \"type\"");
			}
			if (port->bound && port->dir != PORT_IN) {
				ps->p = name.s;
				return fail(ps, "output port cannot have a default");
			}
		} while (accept(ps, ','));
		if (!expect(ps, '}', "expected ',' or '}'")) {
			return false;
		}
	}
	ps->depth--;
	return true;
}

/*
 * An instance's "ports": {"led": 1, "done": "{done}"}, resolved in the scope
 * around the instance (ps->scope) and stored in the definition's scope `sc`.
 */
static bool parse_port_bindings(struct parser *ps, struct scope *sc)
{
#if ORCHARD_BLACKBOARD
	const struct orchard_blackboard *bb = ps->tree->bb;
#endif
	struct str name;

	if (!expect(ps, '{', "expected '{' for ports") || !enter(ps)) {
		return false;
	}
	if (!accept(ps, '}')) {
		do {
			struct port *port;
			const char *at;

			if (!parse_string(ps, &name) || !expect(ps, ':', "expected ':'")) {
				return false;
			}
			port = (struct port *)find_port(sc, name);
			if (port == NULL) {
				ps->p = name.s;
				return fail(ps, "unknown port");
			}
			skip_ws(ps);
			at = ps->p;
			if (ps->p < ps->end && *ps->p == '"') {
				struct ref r;

				if (!parse_ref(ps, port->dir == PORT_IN ? USE_READ : USE_WRITE, &r)) {
					return false;
				}
				port->value = r.value;
				port->literal = r.literal;
				port->pvec = r.pvec;
#if ORCHARD_BLACKBOARD
				if (!r.literal && !r.pvec && bb->entries[r.value].type != port->type) {
					ps->p = at + 2;
					return fail(ps, "port type does not match the blackboard entry");
				}
#endif
			} else {
				if (!parse_literal(ps, &port->value)) {
					return false;
				}
				port->literal = true;
				port->pvec = false;
			}
			if (port->literal && port->dir != PORT_IN) {
				ps->p = at;
				return fail(ps, "output port needs a blackboard entry");
			}
			port->bound = true;
		} while (accept(ps, ','));
		if (!expect(ps, '}', "expected ',' or '}'")) {
			return false;
		}
	}
	ps->depth--;
	return true;
}

static const struct tree_def *find_def(const struct parser *ps, struct str name)
{
	for (size_t i = 0; i < ps->num_defs; i++) {
		if (ps->defs[i].name.len == name.len &&
		    memcmp(ps->defs[i].name.s, name.s, name.len) == 0) {
			return &ps->defs[i];
		}
	}
	return NULL;
}

/*
 * Build trees[id] in place of a "subtree" node, or as the main tree
 * (k->ports_at NULL, node_at NULL). The subtree node itself is the last node
 * allocated, so it is handed back to the pool and the definition's root
 * takes its place.
 */
static bool expand_subtree(struct parser *ps, const struct node_keys *k, const char *node_at,
			   struct orchard_node **out)
{
	struct orchard_tree *tree = ps->tree;
	const struct scope *outer = ps->scope;
	const struct tree_def *def;
	const char *after = ps->p;
	const char *root_at = NULL;
	struct scope sc;
	struct str key;
	uint32_t bit;
	bool ok;

	if (node_at != NULL) {
		struct orchard_node *node = &tree->pool[tree->used - 1];

		if (node->child != NULL) {
			ps->p = node_at;
			return fail(ps, "subtree has no children");
		}
		tree->used--;
	}
	if (k->id.s == NULL) {
		ps->p = node_at;
		return fail(ps, "subtree needs an \"id\"");
	}
	def = find_def(ps, k->id);
	if (def == NULL) {
		ps->p = k->id.s;
		return fail(ps, "unknown subtree");
	}
	bit = 1UL << (def - ps->defs);
	if ((ps->expanding & bit) != 0U) {
		ps->p = k->id.s;
		return fail(ps, "subtree includes itself");
	}
	if (ps->subtree_depth >= ORCHARD_JSON_MAX_SUBTREE_DEPTH) {
		ps->p = (node_at != NULL) ? node_at : k->id.s;
		return fail(ps, "subtrees nested too deep");
	}

	/* The definition: its port declarations, and where its root is */
	sc.n = 0;
	ps->p = def->at;
	if (!expect(ps, '{', "expected tree definition object") || !enter(ps)) {
		return false;
	}
	if (!accept(ps, '}')) {
		do {
			if (!parse_string(ps, &key) || !expect(ps, ':', "expected ':'")) {
				return false;
			}
			if (str_eq(key, "ports")) {
				if (!parse_port_decls(ps, &sc)) {
					return false;
				}
			} else if (str_eq(key, "root")) {
				skip_ws(ps);
				root_at = ps->p;
				if (!skip_value(ps)) {
					return false;
				}
			} else if (!skip_value(ps)) {
				return false;
			}
		} while (accept(ps, ','));
		if (!expect(ps, '}', "expected ',' or '}'")) {
			return false;
		}
	}
	ps->depth--;
	if (root_at == NULL) {
		ps->p = def->at;
		return fail(ps, "tree definition needs a \"root\"");
	}

	/* The instance's bindings, resolved where the instance is */
	if (k->ports_at != NULL) {
		ps->p = k->ports_at;
		if (!parse_port_bindings(ps, &sc)) {
			return false;
		}
	}
	for (size_t i = 0; i < sc.n; i++) {
		if (!sc.ports[i].bound) {
			ps->p = (node_at != NULL) ? node_at : sc.ports[i].name.s;
			return fail(ps, "subtree port not bound");
		}
	}

	ps->scope = &sc;
	ps->expanding |= bit;
	ps->subtree_depth++;
	ps->p = root_at;
	ok = parse_node(ps, out);
	ps->subtree_depth--;
	ps->expanding &= ~bit;
	ps->scope = outer;
	if (ok) {
		ps->p = after;
	}
	return ok;
}

/* "trees": {"name": {definition}, ...}, only noted in the first pass */
static bool parse_defs(struct parser *ps)
{
	struct str name;

	if (!expect(ps, '{', "expected '{' for trees") || !enter(ps)) {
		return false;
	}
	if (!accept(ps, '}')) {
		do {
			if (!parse_string(ps, &name) || !expect(ps, ':', "expected ':'")) {
				return false;
			}
			if (find_def(ps, name) != NULL) {
				ps->p = name.s;
				return fail(ps, "duplicate tree");
			}
			if (ps->num_defs == ORCHARD_JSON_MAX_TREES) {
				ps->p = name.s;
				return fail(ps, "too many trees");
			}
			skip_ws(ps);
			ps->defs[ps->num_defs].name = name;
			ps->defs[ps->num_defs].at = ps->p;
			ps->num_defs++;
			if (!skip_value(ps)) {
				return false;
			}
		} while (accept(ps, ','));
		if (!expect(ps, '}', "expected ',' or '}'")) {
			return false;
		}
	}
	ps->depth--;
	return true;
}
#endif /* ORCHARD_JSON_SUBTREES */

static bool parse_document(struct parser *ps)
{
	const char *root_at = NULL;
#if ORCHARD_JSON_SUBTREES
	struct node_keys main_tree;
#endif
	struct str key;

#if ORCHARD_JSON_SUBTREES
	memset(&main_tree, 0, sizeof(main_tree));
#endif
	if (!expect(ps, '{', "expected '{'") || !enter(ps)) {
		return false;
	}
	if (!accept(ps, '}')) {
		do {
			if (!parse_string(ps, &key) || !expect(ps, ':', "expected ':'")) {
				return false;
			}
			if (str_eq(key, "root")) {
				if (root_at != NULL) {
					return fail(ps, "duplicate \"root\"");
				}
				skip_ws(ps);
				root_at = ps->p;
				if (!skip_value(ps)) {
					return false;
				}
#if ORCHARD_JSON_SUBTREES
			} else if (str_eq(key, "main")) {
				if (!parse_string(ps, &main_tree.id)) {
					return false;
				}
			} else if (str_eq(key, "trees")) {
				if (ps->num_defs != 0U) {
					return fail(ps, "duplicate \"trees\"");
				}
				if (!parse_defs(ps)) {
					return false;
				}
#endif
			} else if (!skip_value(ps)) {
				return false;
			}
		} while (accept(ps, ','));
		if (!expect(ps, '}', "expected ',' or '}'")) {
			return false;
		}
	}
	skip_ws(ps);
	if (ps->p != ps->end && *ps->p != '\0') {
		return fail(ps, "trailing data after document");
	}

	/* Second pass, still one level deep in the document object */
#if ORCHARD_JSON_SUBTREES
	if (root_at != NULL && main_tree.id.s != NULL) {
		ps->p = main_tree.id.s;
		return fail(ps, "both \"root\" and \"main\"");
	}
#endif
	if (root_at != NULL) {
		ps->p = root_at;
		return parse_node(ps, &ps->tree->root);
	}
#if ORCHARD_JSON_SUBTREES
	if (main_tree.id.s != NULL) {
		return expand_subtree(ps, &main_tree, NULL, &ps->tree->root);
	}
#endif
	ps->p = ps->start;
	return fail(ps, "missing \"root\"");
}

/* Fill `err` from the parser: the message and where it points */
static void report(const struct parser *ps, bool ok, struct orchard_json_error *err)
{
	if (err == NULL) {
		return;
	}
	err->msg = ps->err;
	err->line = 1;
	err->col = 1;
	if (!ok) {
		for (const char *c = ps->start; c < ps->err_at && c < ps->end; c++) {
			if (*c == '\n') {
				err->line++;
				err->col = 1;
			} else {
				err->col++;
			}
		}
	}
}

int orchard_load_json(struct orchard_tree *tree, const char *json, size_t len,
		      struct orchard_json_error *err)
{
	/* Static would save stack, but loading several trees at once must work */
	struct parser ps;

	memset(&ps, 0, sizeof(ps));
	ps.tree = tree;
	ps.p = json;
	ps.end = json + len;
	ps.start = json;
	const char *init_name = NULL;
	bool ok;

	orchard_clear(tree);
	ok = parse_document(&ps);

	report(&ps, ok, err);

	if (ok && orchard_init_nodes(tree, &init_name) != 0) {
		/* The tree is valid, a leaf's init hook refused it */
		if (err != NULL) {
			err->msg = "leaf init failed";
			err->line = 0;
			err->col = 0;
		}
		ok = false;
	}

	if (!ok) {
		orchard_clear(tree);
		return -1;
	}
	return 0;
}

#if ORCHARD_PVEC
/* [values]: stores them in `out` if not NULL, counts them in `*n` */
static bool parse_pvec_array(struct parser *ps, struct orchard_pv *out, size_t *n)
{
	*n = 0;
	if (!expect(ps, '[', "expected '[' of values") || !enter(ps)) {
		return false;
	}
	if (!accept(ps, ']')) {
		do {
			struct orchard_pv v;
			const char *at;

			memset(&v, 0, sizeof(v));
			skip_ws(ps);
			at = ps->p;
			if (ps->p < ps->end && (*ps->p == 't' || *ps->p == 'f')) {
				if (!parse_literal(ps, &v.v.i)) {
					return false;
				}
			} else {
				double d;
				bool integral;

				if (!parse_real(ps, &d, &integral)) {
					return false;
				}
				if (integral && d >= -2147483648.0 && d <= 2147483647.0) {
					v.v.i = (int32_t)d;
				} else {
					v.type = ORCHARD_PV_FLOAT;
					v.v.f = (float)d;
				}
			}
			if (*n >= ps->tree->pvec_size) {
				ps->p = at;
				return fail(ps, "more values than the parameter vector storage");
			}
			if (out != NULL) {
				out[*n] = v;
			}
			(*n)++;
		} while (accept(ps, ','));
		if (!expect(ps, ']', "expected ',' or ']'")) {
			return false;
		}
	}
	ps->depth--;
	return true;
}

/* [values], or an object with "pvec": [values] */
static bool parse_pvec_doc(struct parser *ps, struct orchard_pv *out, size_t *n)
{
	bool found = false;
	struct str key;

	skip_ws(ps);
	if (ps->p < ps->end && *ps->p == '[') {
		if (!parse_pvec_array(ps, out, n)) {
			return false;
		}
	} else {
		if (!expect(ps, '{', "expected '[' or '{'") || !enter(ps)) {
			return false;
		}
		if (!accept(ps, '}')) {
			do {
				if (!parse_string(ps, &key) || !expect(ps, ':', "expected ':'")) {
					return false;
				}
				if (str_eq(key, "pvec")) {
					if (found) {
						return fail(ps, "duplicate \"pvec\"");
					}
					if (!parse_pvec_array(ps, out, n)) {
						return false;
					}
					found = true;
				} else if (!skip_value(ps)) {
					return false;
				}
			} while (accept(ps, ','));
			if (!expect(ps, '}', "expected ',' or '}'")) {
				return false;
			}
		}
		ps->depth--;
		if (!found) {
			ps->p = ps->start;
			return fail(ps, "missing \"pvec\"");
		}
	}
	skip_ws(ps);
	if (ps->p != ps->end && *ps->p != '\0') {
		return fail(ps, "trailing data after document");
	}
	return true;
}

int orchard_load_pvec_json(struct orchard_tree *tree, const char *json, size_t len,
			   struct orchard_json_error *err)
{
	struct parser ps;
	size_t n = 0;
	bool ok;

	memset(&ps, 0, sizeof(ps));
	ps.tree = tree;
	ps.p = json;
	ps.end = json + len;
	ps.start = json;

	if (tree->pvec == NULL) {
		ok = fail(&ps, "no parameter vector");
	} else {
		/* Checked whole first, so a bad document leaves the vector as it was */
		ok = parse_pvec_doc(&ps, NULL, &n);
		if (ok && n < tree->pvec_need) {
			ps.p = json;
			ok = fail(&ps, "fewer values than the tree reads");
		}
	}
	report(&ps, ok, err);
	if (!ok) {
		return -1;
	}
	ps.p = json;
	ps.depth = 0;
	(void)parse_pvec_doc(&ps, tree->pvec, &n);
	memset(&tree->pvec[n], 0, (tree->pvec_size - n) * sizeof(tree->pvec[0]));
	return 0;
}
#endif
