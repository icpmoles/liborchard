/*
 * SPDX-License-Identifier: MIT
 *
 * Tree documents of the orchard device protocol (§5, §6.1).
 *
 * The body is read in place. A first sweep resolves the blackboard table and
 * the leaf imports, and indexes the definitions: where their ports and nodes
 * start, and whether each node list forms exactly one tree. Then the same
 * expansion walk runs twice: dry (the check pass, nothing written) and for
 * real (the build pass). Every check is in the walk, so a tree that passes
 * the dry run builds, and a refused tree leaves the running one alone.
 *
 * The walk keeps two explicit stacks: open parents (bounded by the depth
 * limit) and subtree instances being expanded (bounded by the nesting
 * limit), each with its resolved port bindings. Nothing recurses.
 */

#include <string.h>

#include <orchard/orchard_blackboard.h>
#include <orchard/orchard_cbor.h>

#include "cbor_rd.h"
#include "node_types.h"

#define DOC_CATALOG 1U
#define DOC_TREE 2U
#define DOC_PVEC 3U
#define FORMAT_VERSION 1U

#define SUBTREE_CODE 23
#define MAX_CHILDREN 255U

/* Port bind flags (§4.5) */
#define BIND_LIT 1U
#define BIND_REF 2U

/* Port directions (§4.5, §5.4) */
#define DIR_IN 0U
#define DIR_OUT 1U
#define DIR_INOUT 2U

/* Port types (§4.5) that a leaf parameter takes */
#define PTYPE_INT 0U
#define PTYPE_FLOAT 1U
#define PTYPE_BOOL 2U

/* Leaf kinds (§4.5); KIND_ANY: not in the catalog, look in both tables */
#define KIND_ACTION 0U
#define KIND_CONDITION 1U
#define KIND_THREADED 2U
#define KIND_ANY 0xFFU

/* ------------------------------------------------------------------ CRC */

uint32_t orchard_crc32(uint32_t crc, const void *data, size_t len)
{
	/* Reflected polynomial 0xEDB88320, four bits at a time */
	static const uint32_t nibble[16] = {
		0x00000000U, 0x1DB71064U, 0x3B6E20C8U, 0x26D930ACU, 0x76DC4190U, 0x6B6B51F4U,
		0x4DB26158U, 0x5005713CU, 0xEDB88320U, 0xF00F9344U, 0xD6D6A3E8U, 0xCB61B38CU,
		0x9B64C2B0U, 0x86D3D2D4U, 0xA00AE278U, 0xBDBDF21CU,
	};
	const uint8_t *p = data;

	crc = ~crc;
	for (size_t i = 0; i < len; i++) {
		crc = (crc >> 4) ^ nibble[(crc ^ p[i]) & 0x0FU];
		crc = (crc >> 4) ^ nibble[(crc ^ ((uint32_t)p[i] >> 4)) & 0x0FU];
	}
	return ~crc;
}

const char *orchard_rc_name(int rc)
{
	static const char *const names[] = {
		"ok",           "unknown",          "bad_document",  "bad_version",
		"bad_crc",      "too_large",        "malformed",     "unknown_model",
		"unknown_leaf", "unknown_entry",    "type_mismatch", "bad_children",
		"bad_argument", "bad_subtree",      "no_local_entries", "init_failed",
		"catalog_mismatch", "io",           "busy",          "in_progress",
		"refused",      "no_tree",          "pvec_mismatch",
	};

	return (rc >= 0 && (size_t)rc < sizeof(names) / sizeof(names[0])) ? names[rc] : "unknown";
}

static void err_reset(struct orchard_load_error *e)
{
	memset(e, 0, sizeof(*e));
	e->sec = -1;
	e->def = -1;
	e->node = -1;
	e->port = -1;
	e->off = -1;
}

/* --------------------------------------------------------------- header */

/*
 * Next key of a map with unsigned keys: 1 with *key set, 0 if the entry had
 * another key type and was skipped whole, -1 on malformed input.
 */
static int next_key(struct cbor_rd *r, uint32_t *key)
{
	if (cbor_peek(r) != CBOR_UINT) {
		return (cbor_skip(r) && cbor_skip(r)) ? 0 : -1;
	}
	return cbor_uint(r, UINT32_MAX, key) ? 1 : -1;
}

static bool header_sections(struct cbor_rd *r, struct orchard_doc_header *h)
{
	size_t n, m;

	if (!cbor_array(r, &n)) {
		return false;
	}
	h->num_sections = (uint8_t)((n > 2U) ? 2U : n);
	for (size_t i = 0; i < n; i++) {
		uint32_t len, crc;

		if (!cbor_array(r, &m) || m != 2U || !cbor_uint(r, UINT32_MAX, &len) ||
		    !cbor_uint(r, UINT32_MAX, &crc)) {
			return false;
		}
		if (i == 0U) {
			h->body_len = len;
			h->body_crc = crc;
		} else if (i == 1U) {
			h->extra_len = len;
		}
	}
	return true;
}

static bool header_bytes(struct cbor_rd *r, uint8_t *out, size_t want)
{
	const uint8_t *s;
	size_t len;

	if (!cbor_bstr(r, &s, &len) || len != want) {
		return false;
	}
	memcpy(out, s, want);
	return true;
}

static bool header_needs(struct cbor_rd *r, struct orchard_doc_header *h)
{
	size_t n;

	if (!cbor_map(r, &n)) {
		return false;
	}
	for (size_t i = 0; i < n; i++) {
		uint32_t key;
		int k = next_key(r, &key);

		if (k < 0) {
			return false;
		}
		if (k == 0) {
			continue;
		}
		if (key < ORCHARD_DOC_NEEDS) {
			if (!cbor_uint(r, UINT32_MAX, &h->needs[key])) {
				return false;
			}
		} else if (!cbor_skip(r)) {
			return false;
		}
	}
	return true;
}

static bool header_meta(struct cbor_rd *r, struct orchard_doc_header *h)
{
	size_t n;

	if (!cbor_map(r, &n)) {
		return false;
	}
	for (size_t i = 0; i < n; i++) {
		uint32_t key;
		int k = next_key(r, &key);
		bool ok;

		if (k <= 0) {
			if (k < 0) {
				return false;
			}
			continue;
		}
		if (key == 0U) {
			ok = header_bytes(r, h->uuid, sizeof(h->uuid));
			h->has_uuid = ok;
		} else if (key == 1U) {
			ok = cbor_uint(r, UINT32_MAX, &h->rev);
		} else {
			ok = cbor_skip(r); /* title, author, ...: for the host */
		}
		if (!ok) {
			return false;
		}
	}
	return true;
}

int orchard_doc_read_header(const uint8_t *buf, size_t len, struct orchard_doc_header *h)
{
	struct cbor_rd r;
	size_t n;

	memset(h, 0, sizeof(*h));
	if (len < 3U || buf[0] != 0xD9U || buf[1] != 0xD9U || buf[2] != 0xF7U) {
		return ORCHARD_RC_BAD_DOCUMENT;
	}
	cbor_rd_init(&r, buf + 3, len - 3U);
	if (!cbor_map(&r, &n)) {
		return ORCHARD_RC_MALFORMED;
	}
	for (size_t i = 0; i < n; i++) {
		uint32_t key;
		int k = next_key(&r, &key);
		bool ok;

		if (k <= 0) {
			if (k < 0) {
				return ORCHARD_RC_MALFORMED;
			}
			continue;
		}
		switch (key) {
		case 0:
			ok = cbor_uint(&r, UINT32_MAX, &h->type);
			break;
		case 1:
			ok = cbor_uint(&r, UINT32_MAX, &h->version);
			break;
		case 2:
			ok = header_sections(&r, h);
			break;
		case 3:
			ok = header_bytes(&r, h->hash, sizeof(h->hash));
			h->has_hash = ok;
			break;
		case 4:
			ok = header_needs(&r, h);
			break;
		case 5:
			ok = header_meta(&r, h);
			break;
		default:
			ok = cbor_skip(&r); /* unknown keys are ignored (§3 rule 10) */
			break;
		}
		if (!ok) {
			return ORCHARD_RC_MALFORMED;
		}
	}
	h->len = (size_t)(r.p - buf);
	return ORCHARD_RC_OK;
}

/* -------------------------------------------------------------- catalog */

/* A reader over the catalog's body */
static bool cat_body(const struct orchard_catalog *cat, struct cbor_rd *r,
		     struct orchard_doc_header *h)
{
	if (cat == NULL || cat->doc == NULL ||
	    orchard_doc_read_header(cat->doc, cat->len, h) != ORCHARD_RC_OK || h->type != DOC_CATALOG ||
	    h->num_sections < 1U || h->body_len > cat->len - h->len) {
		return false;
	}
	cbor_rd_init(r, cat->doc + h->len, h->body_len);
	return true;
}

/* The list under body key `want` (5 leaves, 6 blackboard): *r at its first item */
static bool cat_list(const struct orchard_catalog *cat, uint32_t want, struct cbor_rd *r, size_t *n)
{
	struct orchard_doc_header h;
	size_t m;

	if (!cat_body(cat, r, &h) || !cbor_map(r, &m)) {
		return false;
	}
	for (size_t i = 0; i < m; i++) {
		uint32_t key;
		int k = next_key(r, &key);

		if (k < 0) {
			return false;
		}
		if (k == 0) {
			continue;
		}
		if (key == want) {
			return cbor_array(r, n);
		}
		if (!cbor_skip(r)) {
			return false;
		}
	}
	return false;
}

bool orchard_catalog_hash(const struct orchard_catalog *cat, uint8_t hash[8])
{
	struct orchard_doc_header h;
	struct cbor_rd r;

	if (!cat_body(cat, &r, &h) || !h.has_hash) {
		return false;
	}
	memcpy(hash, h.hash, sizeof(h.hash));
	return true;
}

/* How a node uses a port's value */
enum use {
	U_ARG,      /* node->arg: literal, or an entry read on every tick */
	U_MS,       /* U_ARG, and a literal must be >= 0 */
	U_KEY,      /* node->slot, read: an entry */
	U_OUT,      /* node->slot, written: a writable entry */
	U_RES,      /* node->slot: a demand entry */
	U_THRESH_S, /* parallel success threshold, literal */
	U_THRESH_F, /* parallel failure threshold, literal */
	U_OP,       /* check and math_condition op, literal */
	U_MATH_OP,  /* math op, literal */
	U_A,        /* math, math_condition: first operand, literal (int or float) or entry */
	U_B,        /* second operand */
	U_PARAM,    /* leaf parameter: literal, or an entry read when the leaf asks */
};

struct bport {
	uint8_t use;
	uint8_t bind;
	uint8_t required;
	/* Default; U_PARAM: the catalog's default, then, in configure(), the parameter index */
	int32_t def;
};

/* Ports of a leaf: its arg, its out and its parameters */
#define LEAF_MAX_PORTS (2U + ORCHARD_PARAMS_MAX)

/*
 * A leaf model, mapped onto the runtime's leaf: the first in port is the arg,
 * the next in ports are parameters (struct orchard_param_def, by name), and
 * one out port is the "out" (slot).
 */
struct leaf_model {
	const char *name;
	size_t name_len;
	const uint8_t *at; /* the model in the catalog, NULL for a generic leaf */
	uint8_t kind;
	uint8_t nports;
	struct bport port[LEAF_MAX_PORTS];
	const char *pname[LEAF_MAX_PORTS];
	size_t plen[LEAF_MAX_PORTS];
	uint8_t frac[LEAF_MAX_PORTS]; /* fixed-point parameters: constraint 6, else 0 */
	bool unsupported; /* ports the runtime cannot give a leaf */
};

static void generic_leaf(struct leaf_model *m, const char *name, size_t len)
{
	memset(m, 0, sizeof(*m));
	m->name = name;
	m->name_len = len;
	m->kind = KIND_ANY;
	m->nports = 2;
	m->port[0].use = U_ARG;
	m->port[0].bind = BIND_LIT | BIND_REF;
	m->port[1].use = U_OUT;
	m->port[1].bind = BIND_REF;
}

/* leaf-model = [id, name, kind, [* port-model]] */
static bool parse_leaf_model(struct cbor_rd *r, uint32_t *id, struct leaf_model *m)
{
	size_t n, np;
	uint32_t kind;
	bool has_arg = false;
	bool has_out = false;

	memset(m, 0, sizeof(*m));
	m->at = r->p;
	if (!cbor_array(r, &n) || n != 4U || !cbor_uint(r, 0xFFFFU, id) ||
	    !cbor_tstr(r, &m->name, &m->name_len) || !cbor_uint(r, 2, &kind) ||
	    !cbor_array(r, &np)) {
		return false;
	}
	m->kind = (uint8_t)kind;
	m->nports = (uint8_t)((np > LEAF_MAX_PORTS) ? LEAF_MAX_PORTS : np);
	if (np > LEAF_MAX_PORTS) {
		m->unsupported = true;
	}
	for (size_t i = 0; i < np; i++) {
		struct bport dummy;
		struct bport *bp = (i < LEAF_MAX_PORTS) ? &m->port[i] : &dummy;
		size_t pn;
		uint32_t dir, type, bind;
		uint32_t frac = 0;
		struct cbor_lit def = {LIT_INT, 0, 0.0f};
		bool has_def = false;
		const char *pname;
		size_t plen;

		/* port-model = [name, dir, type, bind, ? constraints] */
		if (!cbor_array(r, &pn) || pn < 4U || pn > 5U || !cbor_tstr(r, &pname, &plen) ||
		    !cbor_uint(r, 2, &dir) || !cbor_uint(r, 0xFF, &type) ||
		    !cbor_uint(r, 3, &bind)) {
			return false;
		}
		if (i < LEAF_MAX_PORTS) {
			m->pname[i] = pname;
			m->plen[i] = plen;
		}
		memset(bp, 0, sizeof(*bp));
		bp->bind = (uint8_t)bind;
		if (dir == DIR_IN) {
			bp->use = has_arg ? U_PARAM : U_ARG;
			bp->required = 1;
			has_arg = true;
		} else {
			if (has_out) {
				m->unsupported = true;
			}
			bp->use = U_OUT;
			bp->bind = BIND_REF;
			has_out = true;
		}
		if (pn == 5U) {
			size_t cn;

			if (!cbor_map(r, &cn)) {
				return false;
			}
			for (size_t c = 0; c < cn; c++) {
				uint32_t key;
				int k = next_key(r, &key);

				if (k < 0) {
					return false;
				}
				if (k == 0) {
					continue;
				}
				if (key == 0U && dir == DIR_IN) {
					if (!cbor_literal(r, &def)) {
						return false;
					}
					has_def = true;
				} else if (key == 6U) {
					if (!cbor_uint(r, ORCHARD_Q_MAX, &frac) || frac == 0U) {
						return false;
					}
				} else if (!cbor_skip(r)) {
					return false;
				}
			}
		}
		if (bp->use == U_PARAM) {
			/*
			 * Parameters are integers: int, bool as 0 and 1, or a float
			 * with fraction bits (constraint 6), fixed point (§4.5)
			 */
			bool fixed = (type == PTYPE_FLOAT && frac != 0U);

			if (type != PTYPE_INT && type != PTYPE_BOOL && !fixed) {
				m->unsupported = true;
			}
			if (i < LEAF_MAX_PORTS) {
				m->frac[i] = (uint8_t)frac;
			}
			if (has_def) {
				bp->def = (def.kind == LIT_FLOAT) ? orchard_fixed_from_float(def.f, frac)
								  : orchard_fixed_from_int(def.i, frac);
			}
		} else if (has_def) {
			if (def.kind == LIT_FLOAT) {
				m->unsupported = true;
			}
			bp->def = def.i;
		}
		if (has_def) {
			bp->required = 0;
		}
	}
	return true;
}

/*
 * Parameter index in `leaf` of each U_PARAM port of `m`, in its `def`. False
 * if the leaf has no parameter by that name.
 */
static bool map_params(struct leaf_model *m, const struct orchard_leaf_def *leaf)
{
	for (uint8_t p = 0; p < m->nports; p++) {
		int i;

		if (m->port[p].use != U_PARAM) {
			continue;
		}
		i = orchard_param_find(leaf, m->pname[p], m->plen[p]);
		if (i < 0) {
			return false;
		}
		m->port[p].def = i;
	}
	return true;
}

/* Find a leaf by id or name: 1 found, 0 not found, -1 catalog malformed */
static int cat_find_leaf(const struct orchard_catalog *cat, bool by_id, uint32_t id,
			 const char *name, size_t len, struct leaf_model *m)
{
	struct cbor_rd r;
	size_t n;

	if (!cat_list(cat, 5, &r, &n)) {
		return -1;
	}
	for (size_t i = 0; i < n; i++) {
		uint32_t lid;

		if (!parse_leaf_model(&r, &lid, m)) {
			return -1;
		}
		if (by_id ? (lid == id)
			  : (m->name_len == len && memcmp(m->name, name, len) == 0)) {
			return 1;
		}
	}
	return 0;
}

struct bb_model {
	const char *name;
	size_t name_len;
	uint32_t type;
	uint32_t access;
};

/* bb-entry = [id, name, type, access, ? init, ? [hw group, item]] */
static bool parse_bb_model(struct cbor_rd *r, uint32_t *id, struct bb_model *m)
{
	size_t n;

	if (!cbor_array(r, &n) || n < 4U || n > 6U || !cbor_uint(r, 0xFFFFU, id) ||
	    !cbor_tstr(r, &m->name, &m->name_len) || !cbor_uint(r, 0xFF, &m->type) ||
	    !cbor_uint(r, 1, &m->access)) {
		return false;
	}
	for (size_t i = 4; i < n; i++) {
		if (!cbor_skip(r)) {
			return false;
		}
	}
	return true;
}

#if ORCHARD_BLACKBOARD
static int cat_find_bb(const struct orchard_catalog *cat, bool by_id, uint32_t id,
		       const char *name, size_t len, struct bb_model *m)
{
	struct cbor_rd r;
	size_t n;

	if (!cat_list(cat, 6, &r, &n)) {
		return -1;
	}
	for (size_t i = 0; i < n; i++) {
		uint32_t eid;

		if (!parse_bb_model(&r, &eid, m)) {
			return -1;
		}
		if (by_id ? (eid == id)
			  : (m->name_len == len && memcmp(m->name, name, len) == 0)) {
			return 1;
		}
	}
	return 0;
}
#endif

/* -------------------------------------------------------- runtime tables */

static bool name_eq(const char *c_name, const char *s, size_t len)
{
	return c_name != NULL && strlen(c_name) == len && memcmp(c_name, s, len) == 0;
}

#if ORCHARD_BLACKBOARD
static int rt_find_bb(const struct orchard_blackboard *bb, const char *s, size_t len)
{
	for (size_t i = 0; bb != NULL && i < bb->num_entries; i++) {
		if (name_eq(bb->entries[i].name, s, len)) {
			return (int)i;
		}
	}
	return -1;
}
#endif

/* The leaf `s` in the plain or the threaded table; *other: found in the other one */
static const struct orchard_leaf_def *rt_find_leaf(const struct orchard_tree *t, const char *s,
						   size_t len, bool threaded, bool *other)
{
	for (size_t i = 0; i < t->num_leaves; i++) {
		if (name_eq(t->leaves[i].name, s, len)) {
			if (!threaded) {
				return &t->leaves[i];
			}
			*other = true;
		}
	}
	for (size_t i = 0; i < t->num_threaded; i++) {
		if (name_eq(t->threaded[i].leaf.name, s, len)) {
			if (threaded) {
				return &t->threaded[i].leaf;
			}
			*other = true;
		}
	}
	return NULL;
}

int orchard_catalog_check(const struct orchard_catalog *cat, const struct orchard_tree *tree,
			  struct orchard_load_error *err)
{
	struct orchard_load_error e;
	struct cbor_rd r;
	size_t n;

	err_reset(&e);
	if (!cat_list(cat, 5, &r, &n)) {
		e.rc = ORCHARD_RC_MALFORMED;
		e.msg = "catalog has no leaf list";
		goto out;
	}
	for (size_t i = 0; i < n; i++) {
		const struct orchard_leaf_def *leaf;
		struct leaf_model m;
		uint32_t id;
		bool other = false;
		bool same;
		size_t k;

		if (!parse_leaf_model(&r, &id, &m)) {
			e.rc = ORCHARD_RC_MALFORMED;
			e.msg = "catalog leaf malformed";
			goto out;
		}
		e.name = m.name;
		e.name_len = m.name_len;
		if (m.unsupported) {
			e.rc = ORCHARD_RC_BAD_ARGUMENT;
			e.msg = "leaf ports do not fit the runtime (arg, int or fixed-point parameters, "
				"one out)";
			goto out;
		}
		leaf = rt_find_leaf(tree, m.name, m.name_len, m.kind == KIND_THREADED, &other);
		if (leaf == NULL) {
			e.rc = ORCHARD_RC_UNKNOWN_LEAF;
			e.msg = other ? "leaf kind differs from the leaf table" : "leaf not in the leaf table";
			goto out;
		}
		/* Parameters: the in ports after the arg, same names, order and defaults */
		k = 0;
		same = leaf->num_params <= ORCHARD_PARAMS_MAX;
		for (uint8_t p = 0; same && p < m.nports; p++) {
			if (m.port[p].use != U_PARAM) {
				continue;
			}
			if (k >= leaf->num_params ||
			    !name_eq(leaf->params[k].name, m.pname[p], m.plen[p])) {
				same = false;
				break;
			}
			if (m.frac[p] != leaf->params[k].frac_bits) {
				e.rc = ORCHARD_RC_BAD_ARGUMENT;
				e.msg = "parameter fraction bits differ from the leaf table";
				goto out;
			}
			if (m.port[p].required == 0U && m.port[p].def != leaf->params[k].def) {
				e.rc = ORCHARD_RC_BAD_ARGUMENT;
				e.msg = "parameter default differs from the leaf table";
				goto out;
			}
			k++;
		}
		if (!same || k != leaf->num_params) {
			e.rc = ORCHARD_RC_BAD_ARGUMENT;
			e.msg = "leaf parameters differ from the leaf table";
			goto out;
		}
	}
	if (!cat_list(cat, 6, &r, &n)) {
		n = 0;
	}
	for (size_t i = 0; i < n; i++) {
		struct bb_model m;
		uint32_t id;

		if (!parse_bb_model(&r, &id, &m)) {
			e.rc = ORCHARD_RC_MALFORMED;
			e.msg = "catalog blackboard entry malformed";
			goto out;
		}
		e.name = m.name;
		e.name_len = m.name_len;
#if ORCHARD_BLACKBOARD
		{
			int slot = rt_find_bb(tree->bb, m.name, m.name_len);

			if (slot < 0) {
				e.rc = ORCHARD_RC_UNKNOWN_ENTRY;
				e.msg = "entry not in the blackboard";
				goto out;
			}
			if (tree->bb->entries[slot].type != m.type) {
				e.rc = ORCHARD_RC_TYPE_MISMATCH;
				e.msg = "entry type differs from the blackboard";
				goto out;
			}
		}
#else
		e.rc = ORCHARD_RC_UNKNOWN_ENTRY;
		e.msg = "no blackboard";
		goto out;
#endif
	}
	e.name = NULL;
	e.name_len = 0;
out:
	if (err != NULL) {
		*err = e;
	}
	return e.rc;
}

/* --------------------------------------------------------------- loader */

struct builtin {
	uint8_t code;
	uint8_t type;
	uint8_t min;
	uint8_t max;
	uint8_t nports;
	/* math has 4 ports, the others 3 at most: no room for a 4th without it (flash) */
	struct bport port[ORCHARD_MATH ? 4 : 3];
};

#define LR (BIND_LIT | BIND_REF)

/* Built-in models (§5.5), as far as they are compiled in */
static const struct builtin builtins[] = {
	{0, ORCHARD_SEQUENCE, 1, 255, 0, {{0}}},
	{1, ORCHARD_FALLBACK, 1, 255, 0, {{0}}},
	{2, ORCHARD_REACTIVE_SEQUENCE, 1, 255, 0, {{0}}},
	{3, ORCHARD_REACTIVE_FALLBACK, 1, 255, 0, {{0}}},
	{4, ORCHARD_PARALLEL, 1, PARALLEL_MAX_CHILDREN, 2,
	 {{U_THRESH_S, LR, 0, -1}, {U_THRESH_F, LR, 0, 1}}},
	{5, ORCHARD_IF_THEN_ELSE, 2, 3, 0, {{0}}},
	{6, ORCHARD_WHILE_DO_ELSE, 2, 3, 0, {{0}}},
#if ORCHARD_BLACKBOARD
	{7, ORCHARD_SWITCH, 2, 255, 1, {{U_KEY, BIND_REF, 1, 0}}},
#endif
	{8, ORCHARD_INVERT, 1, 1, 0, {{0}}},
	{9, ORCHARD_FORCE_SUCCESS, 1, 1, 0, {{0}}},
	{10, ORCHARD_FORCE_FAILURE, 1, 1, 0, {{0}}},
	{11, ORCHARD_REPEAT, 1, 1, 1, {{U_ARG, LR, 1, 0}}},
	{12, ORCHARD_RETRY, 1, 1, 1, {{U_ARG, LR, 1, 0}}},
	{13, ORCHARD_KEEP_RUNNING, 1, 1, 0, {{0}}},
	{14, ORCHARD_TIMEOUT, 1, 1, 1, {{U_MS, LR, 1, 0}}},
	{15, ORCHARD_DELAY, 1, 1, 1, {{U_MS, LR, 1, 0}}},
	{16, ORCHARD_RUN_ONCE, 1, 1, 0, {{0}}},
#if ORCHARD_DEMAND
	{17, ORCHARD_SCOPE, 1, 1, 1, {{U_RES, BIND_REF, 1, 0}}},
#endif
	{18, ORCHARD_WAIT, 0, 0, 1, {{U_MS, LR, 0, 0}}},
#if ORCHARD_BLACKBOARD
	{19, ORCHARD_SET, 0, 0, 2, {{U_OUT, BIND_REF, 1, 0}, {U_ARG, LR, 1, 0}}},
	{20, ORCHARD_CHECK, 0, 0, 3,
	 {{U_KEY, BIND_REF, 1, 0}, {U_ARG, LR, 1, 0}, {U_OP, BIND_LIT, 0, 0}}},
#endif
#if ORCHARD_DEMAND
	{21, ORCHARD_RENEW, 0, 0, 1, {{U_RES, BIND_REF, 1, 0}}},
#endif
	{22, ORCHARD_ALWAYS_SUCCESS, 0, 0, 0, {{0}}},
	{24, ORCHARD_ALWAYS_FAILURE, 0, 0, 0, {{0}}},
#if ORCHARD_MATH
	{25, ORCHARD_MATH2, 0, 0, 4,
	 {{U_MATH_OP, BIND_LIT, 0, 0}, {U_A, LR, 1, 0}, {U_B, LR, 0, 0}, {U_OUT, BIND_REF, 1, 0}}},
	{26, ORCHARD_MATH_CONDITION, 0, 0, 3,
	 {{U_OP, BIND_LIT, 0, 0}, {U_A, LR, 1, 0}, {U_B, LR, 1, 0}, {0, 0, 0, 0}}},
#endif
};

static const struct builtin *find_builtin(int32_t code)
{
	for (size_t i = 0; i < sizeof(builtins) / sizeof(builtins[0]); i++) {
		if (builtins[i].code == code) {
			return &builtins[i];
		}
	}
	return NULL;
}

/* An entry of the tree's blackboard table, resolved to a firmware slot */
struct decl {
	uint8_t slot;
	uint8_t type;
	bool ro;
	uint32_t init_off; /* offset of the init literal in the body, 0 if none */
};

/* A leaf import, resolved; its ports are read again from the catalog when a node uses it */
struct import {
	const struct orchard_leaf_def *leaf;
	const uint8_t *model; /* its model in the catalog, NULL for a generic leaf */
	uint8_t node_type;
	uint8_t flags;
};

/* A definition: where its port declarations and its nodes start */
struct defn {
	const uint8_t *ports;
	const uint8_t *nodes;
	uint8_t nports;
};

/* A subtree port as bound by the instance being expanded */
struct bound {
	int32_t v; /* literal, slot or vector index */
	uint8_t type;
	uint8_t dir;
	bool literal;
	bool pvec; /* `v` is an index in the parameter vector */
	bool ro;
};

/* A subtree instance being expanded */
struct scope {
	struct bound port[ORCHARD_CBOR_MAX_PORTS];
	uint8_t nports;
	uint8_t def;
	uint8_t height;          /* open parents when the instance started */
	int16_t resume_node;     /* node index after the instance, in the outer definition */
	const uint8_t *resume;   /* where the outer definition goes on */
};

/* An open parent: where its next child goes and how many are left */
struct parent {
	struct orchard_node **tail;
	uint16_t left;
};

struct loader {
	struct orchard_tree *tree;
	const struct orchard_catalog *cat;
	const uint8_t *body;
	const uint8_t *end;
	struct orchard_load_error err;
	int16_t def;
	int16_t node;
	int16_t port;
	bool build;     /* walk(): the build pass */
	size_t nparams; /* walk(): leaf parameters so far, in the check pass */
	uint8_t nbb;
	uint8_t nimp;
	uint8_t ndefs;
	struct decl bb[ORCHARD_CBOR_MAX_BB];
	struct import imp[ORCHARD_CBOR_MAX_IMPORTS];
	struct defn defs[ORCHARD_CBOR_MAX_DEFS];
};

static int fail(struct loader *ld, int rc, const uint8_t *at, const char *msg)
{
	struct orchard_load_error *e = &ld->err;

	if (e->rc == ORCHARD_RC_OK) {
		e->rc = (uint8_t)rc;
		e->sec = 1;
		e->def = ld->def;
		e->node = ld->node;
		e->port = ld->port;
		e->off = (at != NULL) ? (int32_t)(at - ld->body) : -1;
		e->msg = msg;
	}
	return rc;
}

static int fail_name(struct loader *ld, int rc, const uint8_t *at, const char *msg,
		     const char *name, size_t len)
{
	fail(ld, rc, at, msg);
	if (ld->err.name == NULL) {
		ld->err.name = name;
		ld->err.name_len = len;
	}
	return rc;
}

#define MALFORMED(ld, at) fail((ld), ORCHARD_RC_MALFORMED, (at), "not as in the CDDL")

/* bb: [* [0, key, type, ? init] / [1, type, init]] */
static int parse_bb_table(struct loader *ld, struct cbor_rd *r)
{
	size_t n;

	if (!cbor_array(r, &n)) {
		return MALFORMED(ld, r->p);
	}
	if (n > ORCHARD_CBOR_MAX_BB) {
		return fail(ld, ORCHARD_RC_TOO_LARGE, r->p, "too many blackboard declarations");
	}
	for (size_t i = 0; i < n; i++) {
		const uint8_t *at = r->p;
		struct decl *d = &ld->bb[i];
		const char *name = NULL;
		size_t m, len = 0;
		uint32_t kind, id = 0, type;
		bool ro = false;

		if (!cbor_array(r, &m) || m < 3U || m > 4U || !cbor_uint(r, 1, &kind)) {
			return MALFORMED(ld, at);
		}
		if (kind != 0U) {
			return fail(ld, ORCHARD_RC_NO_LOCAL_ENTRIES, at,
				    "tree-local entries are not supported");
		}
		if (cbor_peek(r) == CBOR_TSTR) {
			if (!cbor_tstr(r, &name, &len)) {
				return MALFORMED(ld, at);
			}
		} else if (!cbor_uint(r, 0xFFFFU, &id)) {
			return MALFORMED(ld, at);
		}
		if (!cbor_uint(r, 4, &type) || type == ORCHARD_BB_TYPE_PTR) {
			return MALFORMED(ld, at);
		}

#if ORCHARD_BLACKBOARD
		{
			struct bb_model bm;
			int found = cat_find_bb(ld->cat, name == NULL, id, name, len, &bm);
			int slot;

			if (name == NULL) {
				if (found <= 0) {
					return fail(ld, ORCHARD_RC_UNKNOWN_ENTRY, at,
						    (ld->cat == NULL) ? "entry id needs the catalog"
								      : "entry id not in the catalog");
				}
				name = bm.name;
				len = bm.name_len;
			}
			ro = (found > 0 && bm.access == 1U);
			slot = rt_find_bb(ld->tree->bb, name, len);
			if (slot < 0) {
				return fail_name(ld, ORCHARD_RC_UNKNOWN_ENTRY, at,
						 "entry not in the blackboard", name, len);
			}
			if (ld->tree->bb->entries[slot].type != type) {
				return fail_name(ld, ORCHARD_RC_TYPE_MISMATCH, at,
						 "declared type differs from the entry", name, len);
			}
			d->slot = (uint8_t)slot;
		}
#else
		return fail(ld, ORCHARD_RC_UNKNOWN_ENTRY, at, "no blackboard");
#endif
		d->type = (uint8_t)type;
		d->ro = ro;
		d->init_off = 0;
		if (m == 4U) {
			struct cbor_lit lit;

			if (type == ORCHARD_BB_TYPE_DEMAND) {
				return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "a demand has no init");
			}
			if (ro) {
				return fail_name(ld, ORCHARD_RC_BAD_ARGUMENT, at,
						 "read-only entry initialized", name, len);
			}
			d->init_off = (uint32_t)(r->p - ld->body);
			if (!cbor_literal(r, &lit)) {
				return MALFORMED(ld, at);
			}
		}
	}
	ld->nbb = (uint8_t)n;
	return ORCHARD_RC_OK;
}

/* leaves: [* id / name] */
static int parse_imports(struct loader *ld, struct cbor_rd *r)
{
	size_t n;

	if (!cbor_array(r, &n)) {
		return MALFORMED(ld, r->p);
	}
	if (n > ORCHARD_CBOR_MAX_IMPORTS) {
		return fail(ld, ORCHARD_RC_TOO_LARGE, r->p, "too many leaf imports");
	}
	for (size_t i = 0; i < n; i++) {
		const uint8_t *at = r->p;
		struct import *imp = &ld->imp[i];
		struct leaf_model m;
		const char *name = NULL;
		size_t len = 0;
		uint32_t id = 0;
		bool threaded, other = false;
		int found;

		if (cbor_peek(r) == CBOR_TSTR) {
			if (!cbor_tstr(r, &name, &len)) {
				return MALFORMED(ld, at);
			}
		} else if (!cbor_uint(r, 0xFFFFU, &id)) {
			return MALFORMED(ld, at);
		}
		found = cat_find_leaf(ld->cat, name == NULL, id, name, len, &m);
		if (found <= 0) {
			if (name == NULL) {
				return fail(ld, ORCHARD_RC_UNKNOWN_LEAF, at,
					    (ld->cat == NULL) ? "leaf id needs the catalog"
							      : "leaf id not in the catalog");
			}
			/* Not in the catalog: the generic ports of JSON trees */
			generic_leaf(&m, name, len);
		}
		if (m.unsupported) {
			return fail_name(ld, ORCHARD_RC_UNKNOWN_LEAF, at,
					 "leaf ports do not fit the runtime", m.name, m.name_len);
		}

		threaded = (m.kind == KIND_THREADED);
		imp->leaf = rt_find_leaf(ld->tree, m.name, m.name_len, threaded, &other);
		if (imp->leaf == NULL && m.kind == KIND_ANY && other) {
			threaded = true;
			imp->leaf = rt_find_leaf(ld->tree, m.name, m.name_len, true, &other);
		}
		if (imp->leaf == NULL) {
			return fail_name(ld, ORCHARD_RC_UNKNOWN_LEAF, at,
					 other ? (threaded ? "leaf is not threaded" : "leaf is threaded")
					       : "unknown leaf name",
					 m.name, m.name_len);
		}
		imp->node_type = threaded ? ORCHARD_THREADED : ORCHARD_LEAF;
		imp->flags = (m.kind == KIND_CONDITION) ? ORCHARD_FLAG_CONDITION : 0U;
		if (!map_params(&m, imp->leaf)) {
			return fail_name(ld, ORCHARD_RC_UNKNOWN_LEAF, at,
					 "leaf parameter not in the leaf table", m.name, m.name_len);
		}
		imp->model = m.at;
	}
	ld->nimp = (uint8_t)n;
	return ORCHARD_RC_OK;
}

/* port-decl = [dir, type, ? default] */
static bool read_port_decl(struct cbor_rd *r, struct bound *b, struct cbor_lit *def, bool *has_def)
{
	size_t m;
	uint32_t dir, type;

	if (!cbor_array(r, &m) || m < 2U || m > 3U || !cbor_uint(r, DIR_INOUT, &dir) ||
	    !cbor_uint(r, ORCHARD_BB_TYPE_BOOL, &type)) {
		return false;
	}
	memset(b, 0, sizeof(*b));
	b->dir = (uint8_t)dir;
	b->type = (uint8_t)type;
	*has_def = (m == 3U);
	return !*has_def || cbor_literal(r, def);
}

/* defs: [+ [ports, nodes]], checking that each node list is exactly one tree */
static int index_defs(struct loader *ld, struct cbor_rd *r)
{
	size_t n;

	if (!cbor_array(r, &n) || n == 0U) {
		return MALFORMED(ld, r->p);
	}
	if (n > ORCHARD_CBOR_MAX_DEFS) {
		return fail(ld, ORCHARD_RC_TOO_LARGE, r->p, "too many definitions");
	}
	for (size_t d = 0; d < n; d++) {
		struct defn *def = &ld->defs[d];
		size_t m, np, nn;
		uint32_t remaining = 1;

		ld->def = (int16_t)d;
		ld->node = -1;
		if (!cbor_array(r, &m) || m != 2U || !cbor_array(r, &np)) {
			return MALFORMED(ld, r->p);
		}
		if (np > ORCHARD_CBOR_MAX_PORTS) {
			return fail(ld, ORCHARD_RC_TOO_LARGE, r->p, "too many ports");
		}
		if (d == 0U && np != 0U) {
			return fail(ld, ORCHARD_RC_MALFORMED, r->p, "the main tree has no ports");
		}
		def->ports = r->p;
		def->nports = (uint8_t)np;
		for (size_t p = 0; p < np; p++) {
			const uint8_t *at = r->p;
			struct bound b;
			struct cbor_lit lit;
			bool has_def;

			ld->port = (int16_t)p;
			if (!read_port_decl(r, &b, &lit, &has_def)) {
				return MALFORMED(ld, at);
			}
			if (has_def && b.dir != DIR_IN) {
				return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at,
					    "only in ports have a default");
			}
			if (has_def && lit.kind == LIT_FLOAT) {
				return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at,
					    "float literals are not supported");
			}
		}
		ld->port = -1;

		if (!cbor_array(r, &nn) || nn == 0U || nn > 0x7FFFU) {
			return MALFORMED(ld, r->p);
		}
		def->nodes = r->p;
		for (size_t k = 0; k < nn; k++) {
			const uint8_t *at = r->p;
			size_t len;
			int32_t model;
			uint32_t nchild;

			ld->node = (int16_t)k;
			if (!cbor_array(r, &len) || len < 2U || len > 3U || !cbor_int32(r, &model) ||
			    !cbor_uint(r, MAX_CHILDREN, &nchild) ||
			    (len == 3U && (cbor_peek(r) != CBOR_MAP || !cbor_skip(r)))) {
				return MALFORMED(ld, at);
			}
			if (remaining == 0U) {
				return fail(ld, ORCHARD_RC_BAD_CHILDREN, at,
					    "nodes left after the tree is complete");
			}
			remaining = remaining - 1U + nchild;
		}
		if (remaining != 0U) {
			ld->node = -1;
			return fail(ld, ORCHARD_RC_BAD_CHILDREN, r->p, "children missing at the end");
		}
	}
	ld->def = -1;
	ld->node = -1;
	ld->ndefs = (uint8_t)n;
	return ORCHARD_RC_OK;
}

/* A value as resolved in a scope: a literal, or a firmware slot */
struct val {
	bool literal;
	uint8_t kind;    /* literal: LIT_* */
	int32_t v;       /* literal, or slot */
	float f;         /* literal of kind LIT_FLOAT */
	uint8_t type;    /* slot: ORCHARD_BB_TYPE_* */
	bool ro;         /* slot: read-only for trees */
	bool through_in; /* reached through an in port */
	bool pvec;       /* `v` is an index in the parameter vector */
};

/* value = literal / [0, i] / [1, i] / [2, i] */
static int read_value(struct loader *ld, struct cbor_rd *r, const struct scope *sc, struct val *v)
{
	const uint8_t *at = r->p;

	memset(v, 0, sizeof(*v));
	if (cbor_peek(r) == CBOR_ARRAY) {
		size_t n;
		uint32_t k, i;

		if (!cbor_array(r, &n) || n != 2U || !cbor_uint(r, 2, &k) ||
		    !cbor_uint(r, 0xFFFFU, &i)) {
			return MALFORMED(ld, at);
		}
		if (k == 2U) {
#if ORCHARD_PVEC
			struct orchard_tree *t = ld->tree;

			if (t->pvec == NULL) {
				return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "no parameter vector");
			}
			if (i >= t->pvec_size) {
				return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at,
					    "parameter vector index out of range");
			}
			if (ld->build && i + 1U > t->pvec_need) {
				t->pvec_need = i + 1U;
			}
			v->pvec = true;
			v->v = (int32_t)i;
			v->through_in = true;
			return ORCHARD_RC_OK;
#else
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "no parameter vector");
#endif
		}
		if (k == 0U) {
			if (i >= ld->nbb) {
				return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at,
					    "blackboard reference out of range");
			}
			v->v = ld->bb[i].slot;
			v->type = ld->bb[i].type;
			v->ro = ld->bb[i].ro;
			return ORCHARD_RC_OK;
		}
		if (sc->def == 0U || i >= sc->nports) {
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "port reference out of range");
		}
		v->literal = sc->port[i].literal;
		v->pvec = sc->port[i].pvec;
		v->kind = LIT_INT;
		v->v = sc->port[i].v;
		v->type = sc->port[i].type;
		v->ro = sc->port[i].ro;
		v->through_in = (sc->port[i].dir == DIR_IN);
		return ORCHARD_RC_OK;
	}
	{
		struct cbor_lit lit;

		if (!cbor_literal(r, &lit)) {
			return MALFORMED(ld, at);
		}
		v->literal = true;
		v->kind = lit.kind;
		v->v = lit.i;
		v->f = lit.f;
	}
	return ORCHARD_RC_OK;
}

/* Store a port's value in the node, checking the binding rules (§5.4) */
static int apply_port(struct loader *ld, struct orchard_node *node, const struct bport *p,
		      const struct val *v, const uint8_t *at, int32_t *thresh)
{
	/* Leaf parameters: p->def is the parameter's index, from map_params() */
	unsigned int frac = (p->use == U_PARAM) ? node->leaf->params[p->def].frac_bits : 0U;

	if (v->literal && v->kind == LIT_FLOAT && p->use != U_A && p->use != U_B && frac == 0U) {
		return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "float literals are not supported here");
	}
#if ORCHARD_PVEC
	/* A vector entry stands for a literal the host tunes (§5.4) */
	if (v->pvec) {
		if ((p->bind & BIND_LIT) == 0U) {
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "port needs a blackboard entry");
		}
		switch (p->use) {
		case U_ARG:
		case U_MS:
			node->arg = v->v;
			node->flags = (uint8_t)((node->flags & ~ORCHARD_FLAG_ARG_BB) |
						ORCHARD_FLAG_ARG_PV);
			return ORCHARD_RC_OK;
		case U_PARAM:
			break;
		case U_A:
		case U_B:
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at,
				    "math operands cannot read the parameter vector");
		default:
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at,
				    "port takes a literal, not a parameter vector entry");
		}
	}
#endif
	if (v->literal && (p->bind & BIND_LIT) == 0U && p->use != U_OP) {
		return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "port needs a blackboard entry");
	}

	switch (p->use) {
	case U_ARG:
	case U_MS:
		if (v->literal) {
			if (p->use == U_MS && v->v < 0) {
				return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "ms must be >= 0");
			}
			node->arg = v->v;
			node->flags &= (uint8_t)~(ORCHARD_FLAG_ARG_BB | ORCHARD_FLAG_ARG_PV);
			return ORCHARD_RC_OK;
		}
		if (v->type == ORCHARD_BB_TYPE_DEMAND) {
			return fail(ld, ORCHARD_RC_TYPE_MISMATCH, at, "a demand is not a value");
		}
		if ((p->bind & BIND_REF) == 0U) {
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "port takes a literal only");
		}
		node->arg = v->v;
		node->flags = (uint8_t)((node->flags & ~ORCHARD_FLAG_ARG_PV) | ORCHARD_FLAG_ARG_BB);
		return ORCHARD_RC_OK;
	case U_KEY:
	case U_OUT:
	case U_RES:
		if (v->literal) {
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at,
				    "port is bound to a value, not a blackboard entry");
		}
		if ((p->use == U_RES) != (v->type == ORCHARD_BB_TYPE_DEMAND)) {
			return fail(ld, ORCHARD_RC_TYPE_MISMATCH, at,
				    (p->use == U_RES) ? "entry is not a demand" : "a demand is not a value");
		}
		if (p->use == U_OUT && v->through_in) {
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "input port is written");
		}
		if (p->use == U_OUT && v->ro) {
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "read-only entry is written");
		}
		node->slot = (uint8_t)(v->v + 1);
#if ORCHARD_MATH
		if (node->type == ORCHARD_MATH2 || node->type == ORCHARD_MATH1) {
			orchard_math_out_type(node, v->type);
		}
#endif
		return ORCHARD_RC_OK;
#if ORCHARD_MATH
	case U_MATH_OP:
		if (!v->literal || v->v < 0 || orchard_math_set_op(node, (unsigned int)v->v) != 0) {
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "unknown math op");
		}
		return ORCHARD_RC_OK;
	case U_A:
	case U_B: {
		int which = (p->use == U_B);
		int rc = 0;

		if (!v->literal) {
			if (v->type == ORCHARD_BB_TYPE_DEMAND) {
				return fail(ld, ORCHARD_RC_TYPE_MISMATCH, at, "a demand is not a value");
			}
			rc = orchard_math_set_entry(node, which, v->v, v->type);
		} else if (v->kind == LIT_FLOAT) {
			rc = orchard_math_set_float(node, which, v->f);
		} else {
			orchard_math_set_int(node, which, v->v);
		}
		if (rc != 0) {
			return fail(ld, ORCHARD_RC_TYPE_MISMATCH, at, "math_condition compares integers");
		}
		return ORCHARD_RC_OK;
	}
#endif
	case U_THRESH_S:
	case U_THRESH_F:
		if (!v->literal) {
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at,
				    "parallel thresholds take a literal only");
		}
		if (v->v < INT16_MIN || v->v > INT16_MAX) {
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "threshold out of range");
		}
		thresh[p->use == U_THRESH_F] = v->v;
		return ORCHARD_RC_OK;
	case U_PARAM: {
		uint8_t src = v->pvec      ? ORCHARD_PARAM_PVEC
			      : v->literal ? ORCHARD_PARAM_LITERAL
					   : ORCHARD_PARAM_ENTRY;
		int32_t value = v->v;

		if (src == ORCHARD_PARAM_ENTRY && v->type == ORCHARD_BB_TYPE_DEMAND) {
			return fail(ld, ORCHARD_RC_TYPE_MISMATCH, at, "a demand is not a value");
		}
		if (src == ORCHARD_PARAM_ENTRY && (p->bind & BIND_REF) == 0U) {
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "port takes a literal only");
		}
		if (src == ORCHARD_PARAM_LITERAL) {
			/* A fixed-point parameter's literal is the real value */
			value = (v->kind == LIT_FLOAT) ? orchard_fixed_from_float(v->f, frac)
						       : orchard_fixed_from_int(v->v, frac);
		}
		/* Checked against the storage in the check pass, stored in the build pass */
		if (ld->build ? orchard_param_put(ld->tree, node, (size_t)p->def, value, src) != 0
			      : ++ld->nparams > ld->tree->params_size) {
			return fail(ld, ORCHARD_RC_TOO_LARGE, at,
				    "more leaf parameters than the parameter storage");
		}
		return ORCHARD_RC_OK;
	}
	case U_OP:
		if (!v->literal || v->v < ORCHARD_OP_EQ || v->v > ORCHARD_OP_GE) {
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "unknown op");
		}
		node->flags = (uint8_t)((node->flags & ~ORCHARD_FLAG_OP_MASK) |
					((uint32_t)v->v << ORCHARD_FLAG_OP_SHIFT));
		return ORCHARD_RC_OK;
	default:
		return fail(ld, ORCHARD_RC_UNKNOWN, at, "internal error");
	}
}

/* A node other than a subtree: its model, child count and arguments */
static int configure(struct loader *ld, struct cbor_rd *r, struct orchard_node *node,
		     int32_t model, uint32_t nchild, bool has_args, const struct scope *sc,
		     const uint8_t *at)
{
	struct leaf_model m;
	const struct bport *ports;
	int32_t thresh[2] = {-1, 1};
	uint32_t seen = 0;
	uint8_t nports, min, max;
	int rc;

	if (model >= 0) {
		const struct builtin *b = find_builtin(model);

		if (b == NULL) {
			return fail(ld, ORCHARD_RC_UNKNOWN_MODEL, at,
				    "built-in model unknown or not compiled in");
		}
		node->type = b->type;
		ports = b->port;
		nports = b->nports;
		min = b->min;
		max = b->max;
	} else {
		const struct import *imp;
		int32_t idx = -1 - model;

		if (idx >= ld->nimp) {
			return fail(ld, ORCHARD_RC_UNKNOWN_LEAF, at, "leaf import out of range");
		}
		imp = &ld->imp[idx];
		node->type = imp->node_type;
		node->leaf = imp->leaf;
		node->flags = imp->flags;
		if (imp->model != NULL) {
			struct cbor_rd mr;
			uint32_t id;

			/* Read and mapped without error by parse_imports() */
			cbor_rd_init(&mr, imp->model, (size_t)(ld->cat->doc + ld->cat->len - imp->model));
			if (!parse_leaf_model(&mr, &id, &m) || !map_params(&m, imp->leaf)) {
				return fail(ld, ORCHARD_RC_UNKNOWN, at, "internal error");
			}
		} else {
			generic_leaf(&m, NULL, 0);
		}
		ports = m.port;
		nports = m.nports;
		min = 0;
		max = 0;
	}
	if (nchild < min || nchild > max) {
		return fail(ld, ORCHARD_RC_BAD_CHILDREN, at,
			    "number of children outside the model's limits");
	}

	/* Defaults; ports that write or select an entry have none */
	for (uint8_t p = 0; p < nports; p++) {
		if (!ports[p].required && (ports[p].use == U_ARG || ports[p].use == U_MS)) {
			node->arg = ports[p].def;
		}
	}

	if (has_args) {
		size_t n;

		if (!cbor_map(r, &n)) {
			return MALFORMED(ld, at);
		}
		for (size_t i = 0; i < n; i++) {
			const uint8_t *vat;
			uint32_t key;
			struct val v;

			if (!cbor_uint(r, 0xFFFFU, &key)) {
				return MALFORMED(ld, r->p);
			}
			ld->port = (int16_t)key;
			vat = r->p;
			if (key >= nports) {
				return fail(ld, ORCHARD_RC_BAD_ARGUMENT, vat, "unknown port index");
			}
			if ((seen & (1UL << key)) != 0U) {
				return MALFORMED(ld, vat);
			}
			seen |= 1UL << key;
			rc = read_value(ld, r, sc, &v);
			if (rc == ORCHARD_RC_OK) {
				rc = apply_port(ld, node, &ports[key], &v, vat, thresh);
			}
			if (rc != ORCHARD_RC_OK) {
				return rc;
			}
		}
	}
	for (uint8_t p = 0; p < nports; p++) {
		if (ports[p].required && (seen & (1UL << p)) == 0U) {
			ld->port = p;
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "required port not bound");
		}
	}
#if ORCHARD_MATH
	/* "b" (port 2) is there for the ops with two operands, and only for them */
	if ((node->type == ORCHARD_MATH2 || node->type == ORCHARD_MATH_CONDITION) &&
	    (seen & (1UL << 2)) == 0U) {
		ld->port = 2;
		return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "this op needs b");
	}
	if (node->type == ORCHARD_MATH1 && (seen & (1UL << 2)) != 0U) {
		ld->port = 2;
		return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "this op takes no b");
	}
#endif
	ld->port = -1;
	if (node->type == ORCHARD_PARALLEL) {
		node->arg = (int32_t)(((uint32_t)(uint16_t)thresh[1] << 16) | (uint16_t)thresh[0]);
	}
	return ORCHARD_RC_OK;
}

/* [23, 0, {0: def, ? 1: {port => value}}]: the new scope, bindings resolved in `outer` */
static int enter_subtree(struct loader *ld, struct cbor_rd *r, bool has_args,
			 const struct scope *outer, struct scope *sc, const uint8_t *at)
{
	const uint8_t *bind_at = NULL;
	uint32_t j = UINT32_MAX;
	uint32_t bound = 0;
	struct cbor_rd pr;
	size_t n;

	if (!has_args || !cbor_map(r, &n)) {
		return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "subtree needs a definition");
	}
	for (size_t i = 0; i < n; i++) {
		uint32_t key;

		if (!cbor_uint(r, 1, &key)) {
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, r->p, "unknown subtree argument");
		}
		if (key == 0U) {
			if (!cbor_uint(r, 0xFFFFU, &j)) {
				return MALFORMED(ld, r->p);
			}
		} else {
			if (cbor_peek(r) != CBOR_MAP) {
				return MALFORMED(ld, r->p);
			}
			bind_at = r->p;
			if (!cbor_skip(r)) {
				return MALFORMED(ld, r->p);
			}
		}
	}
	if (j == UINT32_MAX) {
		return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "subtree needs a definition");
	}
	if (j <= outer->def || j >= ld->ndefs) {
		return fail(ld, ORCHARD_RC_BAD_SUBTREE, at,
			    "subtree must refer to a later definition");
	}

	/* The definition's ports, with their defaults */
	sc->def = (uint8_t)j;
	sc->nports = ld->defs[j].nports;
	cbor_rd_init(&pr, ld->defs[j].ports, (size_t)(ld->end - ld->defs[j].ports));
	for (uint8_t p = 0; p < sc->nports; p++) {
		struct cbor_lit lit;
		bool has_def;

		if (!read_port_decl(&pr, &sc->port[p], &lit, &has_def)) {
			return MALFORMED(ld, pr.p);
		}
		sc->port[p].pvec = false;
		if (has_def) {
			sc->port[p].literal = true;
			sc->port[p].v = lit.i;
			bound |= 1UL << p;
		}
	}

	/* The instance's bindings */
	if (bind_at != NULL) {
		uint32_t given = 0;

		cbor_rd_init(&pr, bind_at, (size_t)(ld->end - bind_at));
		if (!cbor_map(&pr, &n)) {
			return MALFORMED(ld, bind_at);
		}
		for (size_t i = 0; i < n; i++) {
			const uint8_t *vat;
			struct bound *b;
			uint32_t p;
			struct val v;
			int rc;

			if (!cbor_uint(&pr, 0xFFFFU, &p)) {
				return MALFORMED(ld, pr.p);
			}
			ld->port = (int16_t)p;
			vat = pr.p;
			if (p >= sc->nports) {
				return fail(ld, ORCHARD_RC_BAD_ARGUMENT, vat, "unknown subtree port");
			}
			if ((given & (1UL << p)) != 0U) {
				return MALFORMED(ld, vat);
			}
			given |= 1UL << p;
			rc = read_value(ld, &pr, outer, &v);
			if (rc != ORCHARD_RC_OK) {
				return rc;
			}
			b = &sc->port[p];
			if (v.literal) {
				if (b->dir != DIR_IN) {
					return fail(ld, ORCHARD_RC_BAD_ARGUMENT, vat,
						    "output port needs a blackboard entry");
				}
				if (v.kind == LIT_FLOAT) {
					return fail(ld, ORCHARD_RC_BAD_ARGUMENT, vat,
						    "float literals are not supported here");
				}
				b->literal = true;
				b->pvec = false;
				b->v = v.v;
			} else if (v.pvec) {
				if (b->dir != DIR_IN) {
					return fail(ld, ORCHARD_RC_BAD_ARGUMENT, vat,
						    "output port needs a blackboard entry");
				}
				b->literal = false;
				b->pvec = true;
				b->v = v.v;
			} else {
				if (v.type != b->type) {
					return fail(ld, ORCHARD_RC_TYPE_MISMATCH, vat,
						    "port type differs from the entry");
				}
				if (b->dir != DIR_IN && (v.ro || v.through_in)) {
					return fail(ld, ORCHARD_RC_BAD_ARGUMENT, vat,
						    v.ro ? "read-only entry is written"
							 : "input port is written");
				}
				b->literal = false;
				b->pvec = false;
				b->v = v.v;
				b->ro = v.ro;
			}
			bound |= 1UL << p;
		}
	}
	for (uint8_t p = 0; p < sc->nports; p++) {
		if ((bound & (1UL << p)) == 0U) {
			ld->port = p;
			return fail(ld, ORCHARD_RC_BAD_ARGUMENT, at, "subtree port not bound");
		}
	}
	ld->port = -1;
	return ORCHARD_RC_OK;
}

/*
 * Expand defs[0] (§5.8). Dry: check only, the tree is not touched. Build:
 * the tree must be empty, nodes are taken from the pool in expansion order.
 */
static int walk(struct loader *ld, bool build)
{
	struct parent open[ORCHARD_CBOR_MAX_DEPTH];
	struct scope scopes[ORCHARD_CBOR_MAX_NESTING + 1];
	struct orchard_tree *tree = ld->tree;
	struct orchard_node scratch;
	struct cbor_rd r;
	size_t nh = 0; /* open parents */
	size_t sh = 1; /* scopes, the main tree's included */
	size_t count = 0;

	memset(&scopes[0], 0, sizeof(scopes[0]));
	ld->build = build;
	ld->nparams = 0;
	ld->def = 0;
	ld->node = 0;
	ld->port = -1;
	cbor_rd_init(&r, ld->defs[0].nodes, (size_t)(ld->end - ld->defs[0].nodes));

	for (;;) {
		const struct scope *sc = &scopes[sh - 1U];
		const uint8_t *at = r.p;
		struct orchard_node *node;
		size_t len;
		int32_t model;
		uint32_t nchild;
		int rc;

		if (!cbor_array(&r, &len) || !cbor_int32(&r, &model) ||
		    !cbor_uint(&r, MAX_CHILDREN, &nchild)) {
			return MALFORMED(ld, at);
		}

		if (model == SUBTREE_CODE) {
			struct scope *inner;

			if (nchild != 0U) {
				return fail(ld, ORCHARD_RC_BAD_CHILDREN, at, "subtree has no children");
			}
			if (sh > ORCHARD_CBOR_MAX_NESTING) {
				return fail(ld, ORCHARD_RC_TOO_LARGE, at, "subtrees nested too deep");
			}
			inner = &scopes[sh];
			rc = enter_subtree(ld, &r, len == 3U, sc, inner, at);
			if (rc != ORCHARD_RC_OK) {
				return rc;
			}
			inner->height = (uint8_t)nh;
			inner->resume = r.p;
			inner->resume_node = (int16_t)(ld->node + 1);
			sh++;
			ld->def = inner->def;
			ld->node = 0;
			cbor_rd_init(&r, ld->defs[inner->def].nodes,
				     (size_t)(ld->end - ld->defs[inner->def].nodes));
			continue;
		}

		if (nh >= ORCHARD_CBOR_MAX_DEPTH) {
			return fail(ld, ORCHARD_RC_TOO_LARGE, at, "tree deeper than the depth limit");
		}
		if (count >= tree->pool_size) {
			return fail(ld, ORCHARD_RC_TOO_LARGE, at, "more nodes than the node pool");
		}
		node = build ? &tree->pool[tree->used] : &scratch;
		memset(node, 0, sizeof(*node));
		node->status = ORCHARD_IDLE;
		rc = configure(ld, &r, node, model, nchild, len == 3U, sc, at);
		if (rc != ORCHARD_RC_OK) {
			return rc;
		}
		count++;
		if (build) {
			tree->used++;
			if (nh > 0U) {
				*open[nh - 1U].tail = node;
				open[nh - 1U].tail = &node->next;
			} else {
				tree->root = node;
			}
		}
		if (nh > 0U) {
			open[nh - 1U].left--;
		}
		if (nchild > 0U) {
			open[nh].tail = &node->child;
			open[nh].left = (uint16_t)nchild;
			nh++;
		}
		ld->node++;

		/* Close finished parents; a finished definition returns to its instance */
		for (;;) {
			size_t floor = scopes[sh - 1U].height;

			while (nh > floor && open[nh - 1U].left == 0U) {
				nh--;
			}
			if (nh != floor) {
				break;
			}
			if (sh == 1U) {
				ld->def = -1;
				ld->node = -1;
				return ORCHARD_RC_OK;
			}
			sh--;
			cbor_rd_init(&r, scopes[sh].resume, (size_t)(ld->end - scopes[sh].resume));
			ld->def = scopes[sh - 1U].def;
			ld->node = scopes[sh].resume_node;
		}
	}
}

#if ORCHARD_BLACKBOARD
/* Blackboard initialization (§5.3), after the build and the leaves' init hooks */
static void apply_init(struct loader *ld)
{
	struct orchard_blackboard *bb = ld->tree->bb;

	for (size_t i = 0; i < ld->nbb; i++) {
		const struct decl *d = &ld->bb[i];
		struct cbor_rd r;
		struct cbor_lit lit;

		if (d->init_off == 0U) {
			continue;
		}
		cbor_rd_init(&r, ld->body + d->init_off, (size_t)(ld->end - ld->body) - d->init_off);
		if (!cbor_literal(&r, &lit)) {
			continue; /* checked before */
		}
		switch (lit.kind) {
		case LIT_FLOAT:
			orchard_bb_set_float(bb, d->slot, lit.f);
			break;
		case LIT_BOOL:
			orchard_bb_set_bool(bb, d->slot, lit.i != 0);
			break;
		default:
			orchard_bb_set_int(bb, d->slot, lit.i);
			break;
		}
	}
}
#endif

int orchard_load_cbor(struct orchard_tree *tree, const uint8_t *body, size_t len,
		      const struct orchard_cbor_opts *opts, struct orchard_load_error *err)
{
	/* About 1.2 KiB with the default limits; static would not be reentrant */
	struct loader ld;
	struct cbor_rd r;
	size_t n;
	int rc;

	memset(&ld, 0, sizeof(ld));
	err_reset(&ld.err);
	ld.tree = tree;
	ld.cat = (opts != NULL) ? opts->catalog : NULL;
	ld.body = body;
	ld.end = body + len;
	ld.def = -1;
	ld.node = -1;
	ld.port = -1;
	cbor_rd_init(&r, body, len);

	/* Check pass */
	if (!cbor_array(&r, &n) || n != 3U) {
		rc = MALFORMED(&ld, body);
		goto out;
	}
	rc = parse_bb_table(&ld, &r);
	if (rc == ORCHARD_RC_OK) {
		rc = parse_imports(&ld, &r);
	}
	if (rc == ORCHARD_RC_OK) {
		rc = index_defs(&ld, &r);
	}
	if (rc == ORCHARD_RC_OK && r.p != ld.end) {
		rc = fail(&ld, ORCHARD_RC_MALFORMED, r.p, "data after the body");
	}
	if (rc == ORCHARD_RC_OK) {
		rc = walk(&ld, false);
	}
	if (rc != ORCHARD_RC_OK) {
		goto out;
	}

	/* Build pass */
	if (opts != NULL && opts->before_build != NULL) {
		opts->before_build(opts->user);
	}
	orchard_clear(tree);
	rc = walk(&ld, true);
	if (rc != ORCHARD_RC_OK) {
		orchard_clear(tree);
		goto out;
	}
	{
		const char *name = NULL;

		if (orchard_init_nodes(tree, &name) != 0) {
			orchard_clear(tree);
			err_reset(&ld.err);
			ld.err.rc = ORCHARD_RC_INIT_FAILED;
			ld.err.msg = "leaf init failed";
			ld.err.name = name;
			ld.err.name_len = (name != NULL) ? strlen(name) : 0U;
			rc = ORCHARD_RC_INIT_FAILED;
			goto out;
		}
	}
#if ORCHARD_BLACKBOARD
	apply_init(&ld);
#endif
	if (opts != NULL && opts->table != NULL) {
		opts->table->num = ld.nbb;
		for (size_t i = 0; i < ld.nbb; i++) {
			opts->table->slot[i] = ld.bb[i].slot;
		}
	}

out:
	if (err != NULL) {
		*err = ld.err;
	}
	return rc;
}

/* ------------------------------------------------------------ documents */

static int header_fail(struct orchard_load_error *err, int rc, const char *msg)
{
	if (err != NULL) {
		err_reset(err);
		err->rc = (uint8_t)rc;
		err->sec = 0;
		err->msg = msg;
	}
	return rc;
}

int orchard_load_doc_body(struct orchard_tree *tree, const struct orchard_doc_header *hdr,
			  const uint8_t *body, const struct orchard_cbor_opts *opts,
			  struct orchard_load_error *err)
{
	const uint32_t *nd = hdr->needs;

	if (hdr->type != DOC_TREE) {
		return header_fail(err, ORCHARD_RC_BAD_DOCUMENT, "not a tree document");
	}
	if (hdr->version != FORMAT_VERSION) {
		return header_fail(err, ORCHARD_RC_BAD_VERSION, "format version not supported");
	}
	if (hdr->num_sections < 1U) {
		return header_fail(err, ORCHARD_RC_MALFORMED, "no body section");
	}
	if (nd[3] > 0U) {
		return header_fail(err, ORCHARD_RC_NO_LOCAL_ENTRIES,
				   "tree-local entries are not supported");
	}
	if (nd[0] > tree->pool_size || nd[1] > ORCHARD_CBOR_MAX_DEPTH ||
	    nd[2] > ORCHARD_CBOR_MAX_BB || nd[4] > ORCHARD_CBOR_MAX_DEFS ||
	    nd[5] > ORCHARD_CBOR_MAX_NESTING || nd[6] > ORCHARD_CBOR_MAX_PORTS ||
#if ORCHARD_PVEC
	    nd[7] > tree->pvec_size) {
#else
	    nd[7] > 0U) {
#endif
		return header_fail(err, ORCHARD_RC_TOO_LARGE, "needs exceed the limits");
	}
#if ORCHARD_CBOR_STRICT_CATALOG
	{
		uint8_t hash[8];

		if (opts == NULL || !orchard_catalog_hash(opts->catalog, hash) ||
		    !hdr->has_hash || memcmp(hash, hdr->hash, sizeof(hash)) != 0) {
			return header_fail(err, ORCHARD_RC_CATALOG_MISMATCH,
					   "validated against another catalog");
		}
	}
#endif
	if (orchard_crc32(0, body, hdr->body_len) != hdr->body_crc) {
		header_fail(err, ORCHARD_RC_BAD_CRC, "body CRC does not match");
		if (err != NULL) {
			err->sec = 1;
		}
		return ORCHARD_RC_BAD_CRC;
	}
	return orchard_load_cbor(tree, body, hdr->body_len, opts, err);
}

int orchard_load_doc(struct orchard_tree *tree, const uint8_t *doc, size_t len,
		     const struct orchard_cbor_opts *opts, struct orchard_doc_header *hdr,
		     struct orchard_load_error *err)
{
	struct orchard_doc_header h;
	int rc = orchard_doc_read_header(doc, len, &h);

	if (hdr != NULL) {
		*hdr = h;
	}
	if (rc != ORCHARD_RC_OK) {
		return header_fail(err, rc, (rc == ORCHARD_RC_BAD_DOCUMENT) ? "no CBOR magic"
									    : "header malformed");
	}
	if (h.body_len > len - h.len) {
		return header_fail(err, ORCHARD_RC_MALFORMED, "document shorter than its body");
	}
	return orchard_load_doc_body(tree, &h, doc + h.len, opts, err);
}

#if ORCHARD_PVEC
/* values: [* literal]; stored in `out` unless NULL */
static bool pvec_values(struct cbor_rd *r, struct orchard_pv *out, size_t cap, size_t *n,
			bool *too_many)
{
	if (!cbor_array(r, n)) {
		return false;
	}
	*too_many = *n > cap;
	for (size_t i = 0; i < *n; i++) {
		struct cbor_lit lit;

		if (!cbor_literal(r, &lit)) {
			return false;
		}
		if (out != NULL && i < cap) {
			memset(&out[i], 0, sizeof(out[i]));
			if (lit.kind == LIT_FLOAT) {
				out[i].type = ORCHARD_PV_FLOAT;
				out[i].v.f = lit.f;
			} else {
				out[i].v.i = lit.i;
			}
		}
	}
	return true;
}

/* The whole document: values stored in `out` unless NULL, the body CRC it names in `crc` */
static int pvec_doc(const uint8_t *doc, size_t len, struct orchard_pv *out, size_t cap,
		    size_t *n, uint32_t *crc, const char **msg)
{
	struct cbor_rd r;
	size_t keys;
	uint32_t type = 0, version = 0;
	bool has_values = false, too_many = false;

	*crc = 0;
	*n = 0;
	if (len < 3U || doc[0] != 0xD9U || doc[1] != 0xD9U || doc[2] != 0xF7U) {
		*msg = "no CBOR magic";
		return ORCHARD_RC_BAD_DOCUMENT;
	}
	cbor_rd_init(&r, doc + 3, len - 3U);
	if (!cbor_map(&r, &keys)) {
		*msg = "document malformed";
		return ORCHARD_RC_MALFORMED;
	}
	for (size_t i = 0; i < keys; i++) {
		uint32_t key;
		int k = next_key(&r, &key);
		bool ok = true;

		if (k <= 0) {
			if (k < 0) {
				*msg = "document malformed";
				return ORCHARD_RC_MALFORMED;
			}
			continue;
		}
		switch (key) {
		case 0:
			ok = cbor_uint(&r, UINT32_MAX, &type);
			if (ok && type != DOC_PVEC) {
				*msg = "not a parameter vector document";
				return ORCHARD_RC_BAD_DOCUMENT;
			}
			break;
		case 1:
			ok = cbor_uint(&r, UINT32_MAX, &version);
			if (ok && version != FORMAT_VERSION) {
				*msg = "format version not supported";
				return ORCHARD_RC_BAD_VERSION;
			}
			break;
		case 2:
			ok = pvec_values(&r, out, cap, n, &too_many);
			has_values = ok;
			break;
		case 3:
			ok = cbor_uint(&r, UINT32_MAX, crc);
			break;
		default:
			ok = cbor_skip(&r);
			break;
		}
		if (!ok) {
			*msg = "document malformed";
			return ORCHARD_RC_MALFORMED;
		}
	}
	if (type != DOC_PVEC || version == 0U || !has_values || r.p != r.end) {
		*msg = (type != DOC_PVEC) ? "not a parameter vector document" : "document malformed";
		return (type != DOC_PVEC) ? ORCHARD_RC_BAD_DOCUMENT : ORCHARD_RC_MALFORMED;
	}
	if (too_many) {
		*msg = "more values than the parameter vector storage";
		return ORCHARD_RC_TOO_LARGE;
	}
	return ORCHARD_RC_OK;
}

int orchard_check_pvec_doc(const uint8_t *doc, size_t len, size_t size, size_t need,
			   uint32_t body_crc, struct orchard_load_error *err)
{
	const char *msg = NULL;
	uint32_t crc;
	size_t n;
	int rc = pvec_doc(doc, len, NULL, size, &n, &crc, &msg);

	if (rc != ORCHARD_RC_OK) {
		return header_fail(err, rc, msg);
	}
	if (body_crc != 0U && crc != 0U && crc != body_crc) {
		return header_fail(err, ORCHARD_RC_PVEC_MISMATCH,
				   "the vector was tuned for another tree body");
	}
	if (n < need) {
		return header_fail(err, ORCHARD_RC_BAD_ARGUMENT, "fewer values than the tree reads");
	}
	if (err != NULL) {
		err_reset(err);
	}
	return ORCHARD_RC_OK;
}

int orchard_load_pvec_doc(struct orchard_tree *tree, const uint8_t *doc, size_t len,
			  uint32_t body_crc, struct orchard_load_error *err)
{
	const char *msg = NULL;
	uint32_t crc;
	size_t n;
	int rc;

	if (tree->pvec == NULL) {
		return header_fail(err, ORCHARD_RC_TOO_LARGE, "no parameter vector");
	}
	/* Checked whole first, so a bad document leaves the vector as it was */
	rc = orchard_check_pvec_doc(doc, len, tree->pvec_size, tree->pvec_need, body_crc, err);
	if (rc != ORCHARD_RC_OK) {
		return rc;
	}
	(void)pvec_doc(doc, len, tree->pvec, tree->pvec_size, &n, &crc, &msg);
	memset(&tree->pvec[n], 0, (tree->pvec_size - n) * sizeof(tree->pvec[0]));
	return ORCHARD_RC_OK;
}

/* ---- writing one: the CBOR head of an item, then its argument */

struct wr {
	uint8_t *p;
	size_t cap;
	size_t n;
};

static void wr_byte(struct wr *w, uint8_t b)
{
	if (w->n < w->cap) {
		w->p[w->n] = b;
	}
	w->n++;
}

static void wr_head(struct wr *w, uint8_t major, uint32_t v)
{
	if (v < 24U) {
		wr_byte(w, (uint8_t)((major << 5) | v));
	} else if (v <= 0xFFU) {
		wr_byte(w, (uint8_t)((major << 5) | 24U));
		wr_byte(w, (uint8_t)v);
	} else if (v <= 0xFFFFU) {
		wr_byte(w, (uint8_t)((major << 5) | 25U));
		wr_byte(w, (uint8_t)(v >> 8));
		wr_byte(w, (uint8_t)v);
	} else {
		wr_byte(w, (uint8_t)((major << 5) | 26U));
		for (int sh = 24; sh >= 0; sh -= 8) {
			wr_byte(w, (uint8_t)(v >> sh));
		}
	}
}

static void wr_int(struct wr *w, int32_t v)
{
	if (v >= 0) {
		wr_head(w, CBOR_UINT, (uint32_t)v);
	} else {
		wr_head(w, CBOR_NINT, (uint32_t)(-1 - v));
	}
}

/* float16 bits of `f` if that keeps its value exactly (§3 rule 5), else -1 */
static int32_t float_to_half(float f)
{
	uint32_t bits, m;
	int32_t e;
	uint16_t sign;

	memcpy(&bits, &f, sizeof(bits));
	sign = (uint16_t)((bits >> 16) & 0x8000U);
	e = (int32_t)((bits >> 23) & 0xFFU) - 127;
	m = bits & 0x7FFFFFU;
	if ((bits & 0x7FFFFFFFU) == 0U) {
		return sign;
	}
	if (e == 128) {
		/* inf, or a NaN whose payload fits */
		return ((m & 0x1FFFU) == 0U) ? (int32_t)(sign | 0x7C00U | (m >> 13)) : -1;
	}
	if (e >= -14 && e <= 15) {
		return ((m & 0x1FFFU) == 0U)
			       ? (int32_t)(sign | (uint32_t)((e + 15) << 10) | (m >> 13))
			       : -1;
	}
	if (e >= -24 && e < -14) {
		uint32_t full = 0x800000U | m;
		uint32_t shift = (uint32_t)(-(e + 1));

		return ((full & ((1UL << shift) - 1U)) == 0U) ? (int32_t)(sign | (full >> shift))
							       : -1;
	}
	return -1;
}

static void wr_float(struct wr *w, float f)
{
	int32_t h = float_to_half(f);
	uint32_t bits;

	if (h >= 0) {
		wr_byte(w, 0xF9U);
		wr_byte(w, (uint8_t)(h >> 8));
		wr_byte(w, (uint8_t)h);
		return;
	}
	memcpy(&bits, &f, sizeof(bits));
	wr_byte(w, 0xFAU);
	for (int sh = 24; sh >= 0; sh -= 8) {
		wr_byte(w, (uint8_t)(bits >> sh));
	}
}

size_t orchard_encode_pvec_doc(const struct orchard_tree *tree, uint32_t body_crc, uint8_t *buf,
			       size_t cap)
{
	struct wr w = {buf, cap, 0};

	wr_byte(&w, 0xD9U);
	wr_byte(&w, 0xD9U);
	wr_byte(&w, 0xF7U);
	wr_head(&w, CBOR_MAP, (body_crc != 0U) ? 4U : 3U);
	wr_int(&w, 0);
	wr_int(&w, (int32_t)DOC_PVEC);
	wr_int(&w, 1);
	wr_int(&w, (int32_t)FORMAT_VERSION);
	wr_int(&w, 2);
	wr_head(&w, CBOR_ARRAY, (uint32_t)tree->pvec_size);
	for (size_t i = 0; i < tree->pvec_size; i++) {
		if (tree->pvec[i].type == ORCHARD_PV_FLOAT) {
			wr_float(&w, tree->pvec[i].v.f);
		} else {
			wr_int(&w, tree->pvec[i].v.i);
		}
	}
	if (body_crc != 0U) {
		wr_int(&w, 3);
		wr_head(&w, CBOR_UINT, body_crc);
	}
	return w.n;
}
#endif
