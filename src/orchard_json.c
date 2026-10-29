/*
 * SPDX-License-Identifier: MIT
 *
 * Recursive descent JSON reader that builds orchard nodes directly, without
 * an intermediate DOM.
 */

#include <string.h>

#include <orchard/orchard_json.h>

struct parser {
	struct orchard_tree *tree;
	const char *p;
	const char *end;
	const char *start;
	const char *err;
	const char *err_at;
	int depth;
};

/* A string token, pointing into the input buffer (quotes excluded) */
struct str {
	const char *s;
	size_t len;
};

static const struct {
	const char *name;
	enum orchard_node_type type;
} node_types[] = {
	{"sequence", ORCHARD_SEQUENCE},
	{"fallback", ORCHARD_FALLBACK},
	{"reactive_sequence", ORCHARD_REACTIVE_SEQUENCE},
	{"reactive_fallback", ORCHARD_REACTIVE_FALLBACK},
	{"invert", ORCHARD_INVERT},
	{"wait", ORCHARD_WAIT},
	{"action", ORCHARD_LEAF},
	/* Same node type, the flag only changes how it is reported */
	{"condition", ORCHARD_LEAF},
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

static bool resolve_leaf(struct parser *ps, struct orchard_node *node, struct str name)
{
	const struct orchard_tree *tree = ps->tree;

	if (name.s == NULL) {
		return fail(ps, "leaf needs a \"name\"");
	}
	for (size_t i = 0; i < tree->num_leaves; i++) {
		if (str_eq(name, tree->leaves[i].name)) {
			node->leaf = &tree->leaves[i];
			return true;
		}
	}
	ps->p = name.s;
	return fail(ps, "unknown leaf name");
}

static bool check_node(struct parser *ps, struct orchard_node *node, bool has_type,
		       struct str name)
{
	size_t n = 0;

	for (struct orchard_node *c = node->child; c != NULL; c = c->next) {
		n++;
	}

	if (!has_type) {
		return fail(ps, "node needs a \"type\"");
	}

	switch (node->type) {
	case ORCHARD_INVERT:
		return n == 1 || fail(ps, "invert needs exactly one child");
	case ORCHARD_WAIT:
		return node->arg >= 0 || fail(ps, "wait needs \"ms\" >= 0");
	case ORCHARD_LEAF:
		return resolve_leaf(ps, node, name);
	default:
		return n > 0 || fail(ps, "composite node needs children");
	}
}

static bool parse_node(struct parser *ps, struct orchard_node **out)
{
	struct orchard_node *node = new_node(ps);
	struct str key, name = {NULL, 0};
	bool has_type = false;
	const char *obj_start;

	if (node == NULL) {
		return false;
	}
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
				struct str t;
				size_t i;

				if (!parse_string(ps, &t)) {
					return false;
				}
				for (i = 0; i < sizeof(node_types) / sizeof(node_types[0]); i++) {
					if (str_eq(t, node_types[i].name)) {
						break;
					}
				}
				if (i == sizeof(node_types) / sizeof(node_types[0])) {
					ps->p = t.s;
					return fail(ps, "unknown node type");
				}
				node->type = (uint8_t)node_types[i].type;
				if (str_eq(t, "condition")) {
					node->flags |= ORCHARD_FLAG_CONDITION;
				}
				has_type = true;
			} else if (str_eq(key, "children")) {
				if (!parse_children(ps, node)) {
					return false;
				}
			} else if (str_eq(key, "name")) {
				if (!parse_string(ps, &name)) {
					return false;
				}
			} else if (str_eq(key, "arg") || str_eq(key, "ms")) {
				if (!parse_int(ps, &node->arg)) {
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

	/* Errors about the node as a whole point at its opening brace */
	{
		const char *after = ps->p;

		ps->p = obj_start;
		if (!check_node(ps, node, has_type, name)) {
			return false;
		}
		ps->p = after;
	}

	*out = node;
	return true;
}

static bool parse_document(struct parser *ps)
{
	struct str key;

	if (!expect(ps, '{', "expected '{'") || !enter(ps)) {
		return false;
	}
	if (!accept(ps, '}')) {
		do {
			if (!parse_string(ps, &key) || !expect(ps, ':', "expected ':'")) {
				return false;
			}
			if (str_eq(key, "root")) {
				if (ps->tree->root != NULL) {
					return fail(ps, "duplicate \"root\"");
				}
				if (!parse_node(ps, &ps->tree->root)) {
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
	skip_ws(ps);
	if (ps->p != ps->end && *ps->p != '\0') {
		return fail(ps, "trailing data after document");
	}
	if (ps->tree->root == NULL) {
		ps->p = ps->start;
		return fail(ps, "missing \"root\"");
	}
	return true;
}

int orchard_load_json(struct orchard_tree *tree, const char *json, size_t len,
		      struct orchard_json_error *err)
{
	struct parser ps = {
		.tree = tree,
		.p = json,
		.end = json + len,
		.start = json,
	};
	bool ok;

	orchard_clear(tree);
	ok = parse_document(&ps);

	if (err != NULL) {
		err->msg = ps.err;
		err->line = 1;
		err->col = 1;
		if (!ok) {
			for (const char *c = json; c < ps.err_at && c < ps.end; c++) {
				if (*c == '\n') {
					err->line++;
					err->col = 1;
				} else {
					err->col++;
				}
			}
		}
	}

	if (!ok) {
		orchard_clear(tree);
		return -1;
	}
	return 0;
}
