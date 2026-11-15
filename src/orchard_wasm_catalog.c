/*
 * SPDX-License-Identifier: MIT
 *
 * WebAssembly leaves, the platform-neutral parts: finding the module in a leaf
 * file (protocol §4.9.1), decoding a leaf model from a module's memory (struct orchard_leaf_info of wasm/orchard_leaf.h) and
 * writing the catalog with the modules' leaves added (protocol §4).
 */

#include <string.h>

#include <orchard/orchard_cbor.h>
#include <orchard/orchard_wasm.h>

#include "cbor_rd.h"

/* ------------------------------------------------------------------ leaf model */

/* Offsets in struct orchard_leaf_info (orchard_leaf.h), little-endian */
#define INFO_MAGIC     0
#define INFO_VERSION   4
#define INFO_ID        6
#define INFO_KIND      8
#define INFO_NUM_PORTS 9
#define INFO_NAME      12
#define INFO_DOC       36
#define INFO_PORTS     132
#define PORT_SIZE      80

#define MAX_PARAMS 6

static uint16_t le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static int32_t le32(const uint8_t *p)
{
	return (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
			 ((uint32_t)p[3] << 24));
}

/* Copy a fixed field; false if it has no NUL */
static bool copy_str(char *dst, const uint8_t *src, size_t n)
{
	const void *nul = memchr(src, 0, n);

	if (nul == NULL) {
		return false;
	}
	memcpy(dst, src, (size_t)((const uint8_t *)nul - src) + 1U);
	return true;
}

/* [a-z0-9_]+ (spec §3 rule 9) */
static bool valid_name(const char *s)
{
	if (*s == '\0') {
		return false;
	}
	for (; *s != '\0'; s++) {
		if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '_')) {
			return false;
		}
	}
	return true;
}

/* Keys JSON nodes use: a parameter cannot be called like one (spec §4.5) */
static bool reserved_key(const char *s)
{
	static const char *const keys[] = {
		"type",  "name",     "arg",      "out",      "ms",       "n",     "value",
		"key",   "op",       "children", "comment",  "id",       "ports", "success",
		"failure", "resource", "default", "dir",
	};

	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		if (strcmp(s, keys[i]) == 0) {
			return true;
		}
	}
	return false;
}

/* 55799({0: 1, 1: module, ...}): the module's bstr header is in the first 16 bytes */
int orchard_wasm_leaf_file(const uint8_t *head, size_t head_len, uint32_t file_size,
			   uint32_t *off, uint32_t *len, const char **msg)
{
	struct cbor_rd r;
	uint8_t major, ai;
	uint64_t arg;
	uint32_t key, version;

	cbor_rd_init(&r, head, head_len < file_size ? head_len : file_size);
	if (!cbor_head(&r, &major, &ai, &arg) || major != CBOR_TAG || arg != 55799U) {
		*msg = "not a leaf file (no tag 55799)";
		return ORCHARD_RC_MALFORMED;
	}
	/* only the head is read: the map's count is not checked against the bytes left */
	if (!cbor_head(&r, &major, &ai, &arg) || major != CBOR_MAP || arg < 2U) {
		*msg = "not a leaf file (no map)";
		return ORCHARD_RC_MALFORMED;
	}
	if (!cbor_uint(&r, 0, &key) || !cbor_uint(&r, UINT32_MAX, &version)) {
		*msg = "no version (key 0)";
		return ORCHARD_RC_MALFORMED;
	}
	if (version != 1U) {
		*msg = "leaf file version not supported";
		return ORCHARD_RC_BAD_VERSION;
	}
	if (!cbor_uint(&r, 1, &key) || key != 1U || !cbor_head(&r, &major, &ai, &arg) ||
	    major != CBOR_BSTR) {
		*msg = "no module (key 1)";
		return ORCHARD_RC_MALFORMED;
	}
	*off = (uint32_t)(r.p - head);
	if (arg == 0U || arg > (uint64_t)(file_size - *off)) {
		*msg = "module past the end of the file";
		return ORCHARD_RC_MALFORMED;
	}
	*len = (uint32_t)arg;
	return ORCHARD_RC_OK;
}

int orchard_wasm_leaf_decode(const uint8_t *raw, size_t len, struct orchard_wasm_leaf *leaf,
			     const char **msg)
{
	size_t params = 0, outs = 0;

#define FAIL(m)                                                                                    \
	do {                                                                                       \
		*msg = (m);                                                                        \
		return ORCHARD_RC_MALFORMED;                                                       \
	} while (0)

	memset(leaf, 0, sizeof(*leaf));
	if (len < ORCHARD_WASM_INFO_SIZE || memcmp(raw + INFO_MAGIC, "OWL1", 4) != 0) {
		FAIL("orchard_leaf_info: no leaf model (magic)");
	}
	if (le16(raw + INFO_VERSION) != 1U) {
		FAIL("orchard_leaf_info: unknown layout version");
	}
	leaf->id = le16(raw + INFO_ID);
	leaf->kind = raw[INFO_KIND];
	leaf->num_ports = raw[INFO_NUM_PORTS];
	if (!copy_str(leaf->name, raw + INFO_NAME, sizeof(leaf->name)) || !valid_name(leaf->name)) {
		FAIL("leaf name must be [a-z0-9_], at most 23 characters");
	}
	if (!copy_str(leaf->doc, raw + INFO_DOC, sizeof(leaf->doc))) {
		FAIL("leaf doc is not terminated");
	}
	if (leaf->kind == 2U) {
		FAIL("threaded leaves cannot be WebAssembly: use an action");
	}
	if (leaf->kind > 1U) {
		FAIL("kind must be ORCHARD_ACTION or ORCHARD_CONDITION");
	}
	if (leaf->num_ports == 0U || leaf->num_ports > ORCHARD_WASM_MAX_PORTS) {
		FAIL("a leaf has 1 to 8 ports, the first is its argument");
	}
	for (size_t i = 0; i < leaf->num_ports; i++) {
		const uint8_t *p = raw + INFO_PORTS + i * PORT_SIZE;
		struct orchard_wasm_port *port = &leaf->ports[i];

		if (!copy_str(port->name, p, sizeof(port->name)) ||
		    !copy_str(port->unit, p + 16, sizeof(port->unit)) ||
		    !copy_str(port->doc, p + 24, sizeof(port->doc))) {
			FAIL("port strings are not terminated");
		}
		if (!valid_name(port->name)) {
			FAIL("port names must be [a-z0-9_], at most 15 characters");
		}
		for (size_t j = 0; j < i; j++) {
			if (strcmp(leaf->ports[j].name, port->name) == 0) {
				FAIL("two ports have the same name");
			}
		}
		port->dir = p[56];
		port->type = p[57];
		port->bind = p[58];
		port->has_default = p[59] != 0U;
		port->has_min = p[60] != 0U;
		port->has_max = p[61] != 0U;
		port->has_hw = p[62] != 0U;
		port->def = le32(p + 64);
		port->min = le32(p + 68);
		port->max = le32(p + 72);
		port->hw = le32(p + 76);

		if (port->dir == 0U) {
			if (i > 0U) {
				params++;
				if (reserved_key(port->name)) {
					FAIL("a parameter cannot be named like a JSON key (n, ms, value...)");
				}
			}
			if (port->type != 0U && !(i > 0U && port->type == 2U)) {
				FAIL("the argument is an int, parameters are int or bool");
			}
			if ((port->bind & 3U) == 0U || (port->bind & ~3U) != 0U) {
				FAIL("in ports take a literal, an entry or both");
			}
		} else if (port->dir == 1U) {
			outs++;
			if (i == 0U) {
				FAIL("the first port is the argument, an in port");
			}
			if (port->bind != 2U || port->has_default || port->has_min || port->has_max) {
				FAIL("the out port takes an entry, without default or range");
			}
			if (port->type != 0U && port->type != 1U && port->type != 2U && port->type != 5U) {
				FAIL("the out port is int, float, bool or scalar");
			}
		} else {
			FAIL("ports are in or out");
		}
		if (port->has_min && port->has_max && port->min > port->max) {
			FAIL("port range: min is above max");
		}
		if (port->has_default && ((port->has_min && port->def < port->min) ||
					  (port->has_max && port->def > port->max))) {
			FAIL("port default is out of its range");
		}
		if (port->has_hw && (port->hw < 0 || port->hw > 255)) {
			FAIL("port hardware group must be 0 to 255");
		}
	}
	if (params > MAX_PARAMS) {
		FAIL("at most 6 parameters");
	}
	if (outs > 1U) {
		FAIL("at most one out port");
	}
	*msg = NULL;
	return ORCHARD_RC_OK;
#undef FAIL
}

/* ------------------------------------------------------------------ CBOR */

struct rd {
	const uint8_t *p;
	size_t n;
	size_t i;
};

/* Head of the next item: major type and argument (definite lengths only) */
static bool rd_head(struct rd *r, uint8_t *major, uint64_t *val)
{
	uint8_t ib, ai;
	size_t extra;

	if (r->i >= r->n) {
		return false;
	}
	ib = r->p[r->i++];
	*major = ib >> 5;
	ai = ib & 0x1fU;
	if (ai < 24U) {
		*val = ai;
		return true;
	}
	if (ai > 27U) {
		return false;
	}
	extra = (size_t)1 << (ai - 24U);
	if (r->n - r->i < extra) {
		return false;
	}
	*val = 0;
	for (size_t k = 0; k < extra; k++) {
		*val = (*val << 8) | r->p[r->i++];
	}
	return true;
}

static bool rd_skip(struct rd *r, int depth)
{
	uint8_t major;
	uint64_t val;

	if (depth > 16 || !rd_head(r, &major, &val)) {
		return false;
	}
	switch (major) {
	case 2:
	case 3:
		if (val > r->n - r->i) {
			return false;
		}
		r->i += (size_t)val;
		return true;
	case 4:
	case 5:
		for (uint64_t k = 0; k < (major == 5U ? val * 2U : val); k++) {
			if (!rd_skip(r, depth + 1)) {
				return false;
			}
		}
		return true;
	case 6:
		return rd_skip(r, depth + 1);
	default:
		return true; /* ints and simple values: the head was all of it */
	}
}

/* Find map key `key` (an uint) of the map at the reader: value position, or false */
static bool rd_find_key(struct rd *r, uint64_t key)
{
	uint8_t major;
	uint64_t n, k;

	if (!rd_head(r, &major, &n) || major != 5U) {
		return false;
	}
	for (uint64_t e = 0; e < n; e++) {
		if (!rd_head(r, &major, &k)) {
			return false;
		}
		if (major == 0U && k == key) {
			return true;
		}
		if (!rd_skip(r, 1)) {
			return false;
		}
	}
	return false;
}

/* The array under `key` of the map in `buf`: offsets of its head, first item and end */
struct span {
	size_t head;
	size_t items;
	size_t end;
	uint64_t count;
};

static bool find_array(const uint8_t *buf, size_t len, uint64_t key, struct span *s)
{
	struct rd r = {buf, len, 0};
	uint8_t major;

	if (!rd_find_key(&r, key)) {
		return false;
	}
	s->head = r.i;
	if (!rd_head(&r, &major, &s->count) || major != 4U) {
		return false;
	}
	s->items = r.i;
	for (uint64_t k = 0; k < s->count; k++) {
		if (!rd_skip(&r, 1)) {
			return false;
		}
	}
	s->end = r.i;
	return true;
}

struct wr {
	uint8_t *p;
	size_t n;
	size_t cap;
	bool full;
};

static void wr_bytes(struct wr *w, const void *src, size_t len)
{
	if (w->full || w->cap - w->n < len) {
		w->full = true;
		return;
	}
	memmove(w->p + w->n, src, len);
	w->n += len;
}

/* Preferred serialization (spec §3 rule 1) */
static void wr_head(struct wr *w, uint8_t major, uint64_t val)
{
	uint8_t b[9];
	size_t len;

	if (val < 24U) {
		b[0] = (uint8_t)(major << 5 | val);
		len = 1;
	} else if (val <= 0xffU) {
		b[0] = (uint8_t)(major << 5 | 24U);
		b[1] = (uint8_t)val;
		len = 2;
	} else if (val <= 0xffffU) {
		b[0] = (uint8_t)(major << 5 | 25U);
		b[1] = (uint8_t)(val >> 8);
		b[2] = (uint8_t)val;
		len = 3;
	} else if (val <= 0xffffffffU) {
		b[0] = (uint8_t)(major << 5 | 26U);
		for (int k = 0; k < 4; k++) {
			b[1 + k] = (uint8_t)(val >> (24 - 8 * k));
		}
		len = 5;
	} else {
		b[0] = (uint8_t)(major << 5 | 27U);
		for (int k = 0; k < 8; k++) {
			b[1 + k] = (uint8_t)(val >> (56 - 8 * k));
		}
		len = 9;
	}
	wr_bytes(w, b, len);
}

static void wr_int(struct wr *w, int64_t v)
{
	if (v >= 0) {
		wr_head(w, 0, (uint64_t)v);
	} else {
		wr_head(w, 1, (uint64_t)(-1 - v));
	}
}

static void wr_str(struct wr *w, const char *s)
{
	size_t len = strlen(s);

	wr_head(w, 3, len);
	wr_bytes(w, s, len);
}

/* leaf-model = [id, name, kind, [* port-model]] */
static void wr_leaf(struct wr *w, const struct orchard_wasm_leaf *l)
{
	wr_head(w, 4, 4);
	wr_int(w, l->id);
	wr_str(w, l->name);
	wr_int(w, l->kind);
	wr_head(w, 4, l->num_ports);
	for (size_t i = 0; i < l->num_ports; i++) {
		const struct orchard_wasm_port *p = &l->ports[i];
		size_t opts = (size_t)p->has_default + p->has_min + p->has_max + p->has_hw +
			      (p->unit[0] != '\0');

		/* port-model = [name, dir, type, bind, ? {0 default, 1 min, 2 max, 3 hw, 5 unit}] */
		wr_head(w, 4, opts != 0U ? 5U : 4U);
		wr_str(w, p->name);
		wr_int(w, p->dir);
		wr_int(w, p->type);
		wr_int(w, p->bind);
		if (opts == 0U) {
			continue;
		}
		wr_head(w, 5, opts);
		if (p->has_default) {
			wr_int(w, 0);
			if (p->type == 2U) {
				wr_head(w, 7, p->def != 0 ? 21U : 20U);
			} else {
				wr_int(w, p->def);
			}
		}
		if (p->has_min) {
			wr_int(w, 1);
			wr_int(w, p->min);
		}
		if (p->has_max) {
			wr_int(w, 2);
			wr_int(w, p->max);
		}
		if (p->has_hw) {
			wr_int(w, 3);
			wr_int(w, p->hw);
		}
		if (p->unit[0] != '\0') {
			wr_int(w, 5);
			wr_str(w, p->unit);
		}
	}
}

static bool has_docs(const struct orchard_wasm_leaf *l)
{
	if (l->doc[0] != '\0') {
		return true;
	}
	for (size_t i = 0; i < l->num_ports; i++) {
		if (l->ports[i].doc[0] != '\0') {
			return true;
		}
	}
	return false;
}

/* [leaf id, doc, ? [* port doc / null]] */
static void wr_leaf_docs(struct wr *w, const struct orchard_wasm_leaf *l)
{
	bool ports = false;

	for (size_t i = 0; i < l->num_ports; i++) {
		ports = ports || l->ports[i].doc[0] != '\0';
	}
	wr_head(w, 4, ports ? 3U : 2U);
	wr_int(w, l->id);
	wr_str(w, l->doc);
	if (ports) {
		wr_head(w, 4, l->num_ports);
		for (size_t i = 0; i < l->num_ports; i++) {
			if (l->ports[i].doc[0] != '\0') {
				wr_str(w, l->ports[i].doc);
			} else {
				wr_head(w, 7, 22U); /* null */
			}
		}
	}
}

/* Copy `section` with `count` new items written by `item` appended to the array under `key` */
static bool splice(struct wr *w, const uint8_t *sec, size_t len, uint64_t key,
		   const struct orchard_wasm_leaf *leaves, size_t n,
		   void (*item)(struct wr *, const struct orchard_wasm_leaf *),
		   bool (*want)(const struct orchard_wasm_leaf *))
{
	struct span s;
	size_t add = 0;

	if (!find_array(sec, len, key, &s)) {
		return false;
	}
	for (size_t i = 0; i < n; i++) {
		add += (want == NULL || want(&leaves[i])) ? 1U : 0U;
	}
	wr_bytes(w, sec, s.head);
	wr_head(w, 4, s.count + add);
	wr_bytes(w, sec + s.items, s.end - s.items);
	for (size_t i = 0; i < n; i++) {
		if (want == NULL || want(&leaves[i])) {
			item(w, &leaves[i]);
		}
	}
	wr_bytes(w, sec + s.end, len - s.end);
	return true;
}

/*
 * Docs section (§4.7) with the leaves' docs added to key 0: appended to its
 * array, or key 0 inserted first if the section has none, or a new section
 */
static bool add_docs(struct wr *w, const struct orchard_doc_header *h, const uint8_t *sec,
		     const struct orchard_wasm_leaf *leaves, size_t n)
{
	size_t len = (h->num_sections >= 2U) ? h->extra_len : 0U;
	struct rd r = {sec, len, 0};
	struct span s;
	size_t add = 0;
	uint8_t major;
	uint64_t entries = 0;

	if (len > 0U && find_array(sec, len, 0, &s)) {
		return splice(w, sec, len, 0, leaves, n, wr_leaf_docs, has_docs);
	}
	if (len > 0U && (!rd_head(&r, &major, &entries) || major != 5U)) {
		return false;
	}
	for (size_t i = 0; i < n; i++) {
		add += has_docs(&leaves[i]) ? 1U : 0U;
	}
	/* Key 0 sorts first: the existing entries follow unchanged */
	wr_head(w, 5, entries + 1U);
	wr_int(w, 0);
	wr_head(w, 4, add);
	for (size_t i = 0; i < n; i++) {
		if (has_docs(&leaves[i])) {
			wr_leaf_docs(w, &leaves[i]);
		}
	}
	wr_bytes(w, sec + r.i, len - r.i);
	return true;
}

/* Spec §3 rule 8 */
static void fnv1a64(const uint8_t *p, size_t n, uint8_t out[8])
{
	uint64_t h = 0xcbf29ce484222325ULL;

	for (size_t i = 0; i < n; i++) {
		h ^= p[i];
		h *= 0x100000001b3ULL;
	}
	for (int k = 0; k < 8; k++) {
		out[k] = (uint8_t)(h >> (56 - 8 * k));
	}
}

static bool read_header(const struct orchard_catalog *base, struct orchard_doc_header *h)
{
	return base != NULL && base->doc != NULL &&
	       orchard_doc_read_header(base->doc, base->len, h) == ORCHARD_RC_OK && h->type == 1U &&
	       h->len + h->body_len + h->extra_len <= base->len;
}

int orchard_wasm_catalog_has(const struct orchard_catalog *base, uint16_t id, const char *name)
{
	struct orchard_doc_header h;
	struct span s;
	const uint8_t *body;
	struct rd r;

	if (!read_header(base, &h)) {
		return -1;
	}
	body = base->doc + h.len;
	if (!find_array(body, h.body_len, 5, &s)) {
		return -1;
	}
	r = (struct rd){body, s.end, s.items};
	for (uint64_t k = 0; k < s.count; k++) {
		size_t start = r.i;
		uint8_t major;
		uint64_t v, len;

		/* [id, name, ...] */
		if (!rd_head(&r, &major, &v) || major != 4U || !rd_head(&r, &major, &v) ||
		    major != 0U) {
			return -1;
		}
		if (v == id) {
			return 1;
		}
		if (!rd_head(&r, &major, &len) || major != 3U || len > r.n - r.i) {
			return -1;
		}
		if (len == strlen(name) && memcmp(body + r.i, name, (size_t)len) == 0) {
			return 2;
		}
		r.i = start;
		if (!rd_skip(&r, 1)) {
			return -1;
		}
	}
	return 0;
}

int orchard_wasm_catalog_build(const struct orchard_catalog *base,
			       const struct orchard_wasm_leaf *leaves, size_t num_leaves,
			       uint8_t *buf, size_t cap, size_t *len)
{
	/* Longest header: magic, map, keys, two sections of two 5-byte uints, hash */
	enum { HDR_MAX = 48 };
	struct orchard_doc_header h;
	uint8_t hdr[HDR_MAX];
	struct wr w, hw = {hdr, 0, sizeof(hdr), false};
	size_t body_len, docs_len = 0;
	uint8_t hash[8];
	bool docs;

	if (!read_header(base, &h)) {
		return ORCHARD_RC_MALFORMED;
	}
	if (cap < HDR_MAX) {
		return ORCHARD_RC_TOO_LARGE;
	}
	docs = h.num_sections >= 2U && h.extra_len > 0U;
	for (size_t i = 0; !docs && i < num_leaves; i++) {
		docs = has_docs(&leaves[i]);
	}

	/* Body and docs after room for the header, moved down once it is known */
	w = (struct wr){buf + HDR_MAX, 0, cap - HDR_MAX, false};
	if (!splice(&w, base->doc + h.len, h.body_len, 5, leaves, num_leaves, wr_leaf, NULL)) {
		return ORCHARD_RC_MALFORMED;
	}
	body_len = w.n;
	if (docs && !add_docs(&w, &h, base->doc + h.len + h.body_len, leaves, num_leaves)) {
		return ORCHARD_RC_MALFORMED;
	}
	if (w.full) {
		return ORCHARD_RC_TOO_LARGE;
	}
	docs_len = w.n - body_len;

	/* 55799({0: 1, 1: 1, 2: [[body len, crc], ? [docs len, crc]], 3: hash}) */
	fnv1a64(buf + HDR_MAX, body_len, hash);
	wr_bytes(&hw, "\xd9\xd9\xf7", 3);
	wr_head(&hw, 5, 4);
	wr_int(&hw, 0);
	wr_int(&hw, 1);
	wr_int(&hw, 1);
	wr_int(&hw, 1);
	wr_int(&hw, 2);
	wr_head(&hw, 4, docs ? 2U : 1U);
	wr_head(&hw, 4, 2);
	wr_int(&hw, (int64_t)body_len);
	wr_int(&hw, orchard_crc32(0, buf + HDR_MAX, body_len));
	if (docs) {
		wr_head(&hw, 4, 2);
		wr_int(&hw, (int64_t)docs_len);
		wr_int(&hw, orchard_crc32(0, buf + HDR_MAX + body_len, docs_len));
	}
	wr_int(&hw, 3);
	wr_head(&hw, 2, sizeof(hash));
	wr_bytes(&hw, hash, sizeof(hash));
	if (hw.full) {
		return ORCHARD_RC_TOO_LARGE;
	}
	memmove(buf + hw.n, buf + HDR_MAX, body_len + docs_len);
	memcpy(buf, hdr, hw.n);
	*len = hw.n + body_len + docs_len;
	return ORCHARD_RC_OK;
}
