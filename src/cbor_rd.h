/*
 * SPDX-License-Identifier: MIT
 *
 * Minimal CBOR reader (RFC 8949) for the tree loader, the catalog and the
 * state file. Reads in place, bounds-checked, without recursion or
 * allocation. Definite lengths only; indefinite lengths are refused, as the
 * protocol allows (spec §3 rule 2).
 */

#ifndef ORCHARD_CBOR_RD_H_
#define ORCHARD_CBOR_RD_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum cbor_major {
	CBOR_UINT,
	CBOR_NINT,
	CBOR_BSTR,
	CBOR_TSTR,
	CBOR_ARRAY,
	CBOR_MAP,
	CBOR_TAG,
	CBOR_SIMPLE,
	CBOR_NONE = 0xFF, /* end of input */
};

/* Simple values (major 7) */
#define CBOR_FALSE 20U
#define CBOR_TRUE 21U
#define CBOR_NULL 22U
/* Additional information of floats */
#define CBOR_AI_HALF 25U
#define CBOR_AI_SINGLE 26U
#define CBOR_AI_DOUBLE 27U

struct cbor_rd {
	const uint8_t *p;
	const uint8_t *end;
};

static inline void cbor_rd_init(struct cbor_rd *r, const uint8_t *buf, size_t len)
{
	r->p = buf;
	r->end = buf + len;
}

static inline size_t cbor_left(const struct cbor_rd *r)
{
	return (size_t)(r->end - r->p);
}

static inline uint8_t cbor_peek(const struct cbor_rd *r)
{
	return (r->p < r->end) ? (uint8_t)(*r->p >> 5) : (uint8_t)CBOR_NONE;
}

/* An item's head: major type, additional information and argument */
static inline bool cbor_head(struct cbor_rd *r, uint8_t *major, uint8_t *ai, uint64_t *arg)
{
	uint64_t v = 0;
	size_t n;

	if (r->p >= r->end) {
		return false;
	}
	*major = (uint8_t)(*r->p >> 5);
	*ai = (uint8_t)(*r->p & 0x1FU);
	r->p++;
	if (*ai < 24U) {
		*arg = *ai;
		return true;
	}
	if (*ai > 27U) {
		return false; /* reserved, or indefinite length */
	}
	n = (size_t)1U << (*ai - 24U);
	if (cbor_left(r) < n) {
		return false;
	}
	for (size_t i = 0; i < n; i++) {
		v = (v << 8) | r->p[i];
	}
	r->p += n;
	*arg = v;
	return true;
}

static inline bool cbor_uint(struct cbor_rd *r, uint32_t max, uint32_t *out)
{
	uint8_t major, ai;
	uint64_t v;

	if (!cbor_head(r, &major, &ai, &v) || major != CBOR_UINT || v > max) {
		return false;
	}
	*out = (uint32_t)v;
	return true;
}

static inline bool cbor_int32(struct cbor_rd *r, int32_t *out)
{
	uint8_t major, ai;
	uint64_t v;

	if (!cbor_head(r, &major, &ai, &v)) {
		return false;
	}
	if (major == CBOR_UINT && v <= (uint64_t)INT32_MAX) {
		*out = (int32_t)v;
		return true;
	}
	if (major == CBOR_NINT && v <= (uint64_t)INT32_MAX) {
		*out = (int32_t)(-1 - (int64_t)v);
		return true;
	}
	return false;
}

/* A container head; the count is bounded by the bytes left, one per item at least */
static inline bool cbor_container(struct cbor_rd *r, uint8_t want, size_t *n)
{
	uint8_t major, ai;
	uint64_t v;

	if (!cbor_head(r, &major, &ai, &v) || major != want) {
		return false;
	}
	if (v > cbor_left(r) || (want == CBOR_MAP && v > cbor_left(r) / 2U)) {
		return false;
	}
	*n = (size_t)v;
	return true;
}

static inline bool cbor_array(struct cbor_rd *r, size_t *n)
{
	return cbor_container(r, CBOR_ARRAY, n);
}

static inline bool cbor_map(struct cbor_rd *r, size_t *n)
{
	return cbor_container(r, CBOR_MAP, n);
}

/* A text or byte string, in place */
static inline bool cbor_str(struct cbor_rd *r, uint8_t want, const uint8_t **s, size_t *len)
{
	uint8_t major, ai;
	uint64_t v;

	if (!cbor_head(r, &major, &ai, &v) || major != want || v > cbor_left(r)) {
		return false;
	}
	*s = r->p;
	*len = (size_t)v;
	r->p += v;
	return true;
}

static inline bool cbor_tstr(struct cbor_rd *r, const char **s, size_t *len)
{
	const uint8_t *p;

	if (!cbor_str(r, CBOR_TSTR, &p, len)) {
		return false;
	}
	*s = (const char *)p;
	return true;
}

static inline bool cbor_bstr(struct cbor_rd *r, const uint8_t **s, size_t *len)
{
	return cbor_str(r, CBOR_BSTR, s, len);
}

/* Skip one whole item. Iterative: counts the items still to skip. */
static inline bool cbor_skip(struct cbor_rd *r)
{
	size_t pending = 1;

	while (pending > 0U) {
		uint8_t major, ai;
		uint64_t v;

		if (!cbor_head(r, &major, &ai, &v)) {
			return false;
		}
		pending--;
		switch (major) {
		case CBOR_BSTR:
		case CBOR_TSTR:
			if (v > cbor_left(r)) {
				return false;
			}
			r->p += v;
			break;
		case CBOR_ARRAY:
		case CBOR_MAP:
			/* Every item takes a byte at least: bounds `pending` by the input */
			if (v > cbor_left(r) || (major == CBOR_MAP && v > cbor_left(r) / 2U)) {
				return false;
			}
			pending += (size_t)((major == CBOR_MAP) ? 2U * v : v);
			break;
		case CBOR_TAG:
			pending++;
			break;
		default:
			break;
		}
	}
	return true;
}

/* A literal value: int, bool or float, as in a tree's "value" (spec §5.4) */
enum cbor_lit_kind {
	LIT_INT,
	LIT_BOOL,
	LIT_FLOAT,
};

struct cbor_lit {
	uint8_t kind;
	int32_t i; /* int, or bool as 0 / 1 */
	float f;
};

static inline float cbor_half_to_float(uint16_t h)
{
	uint32_t sign = (uint32_t)(h >> 15) << 31;
	uint32_t exp = (h >> 10) & 0x1FU;
	uint32_t mant = h & 0x3FFU;
	uint32_t bits;
	float f;

	if (exp == 0U) {
		/* Zero or subnormal: mant * 2^-24 */
		f = (float)mant * 5.9604644775390625e-8f;
		return (sign != 0U) ? -f : f;
	}
	if (exp == 31U) {
		bits = sign | 0x7F800000U | (mant << 13);
	} else {
		bits = sign | ((exp + 112U) << 23) | (mant << 13);
	}
	memcpy(&f, &bits, sizeof(f));
	return f;
}

static inline bool cbor_literal(struct cbor_rd *r, struct cbor_lit *lit)
{
	uint8_t major = cbor_peek(r);
	uint8_t ai;
	uint64_t v;

	if (major == CBOR_UINT || major == CBOR_NINT) {
		lit->kind = LIT_INT;
		return cbor_int32(r, &lit->i);
	}
	if (major != CBOR_SIMPLE || !cbor_head(r, &major, &ai, &v)) {
		return false;
	}
	if (ai == CBOR_FALSE || ai == CBOR_TRUE) {
		lit->kind = LIT_BOOL;
		lit->i = (ai == CBOR_TRUE) ? 1 : 0;
		return true;
	}
	if (ai == CBOR_AI_HALF) {
		lit->kind = LIT_FLOAT;
		lit->f = cbor_half_to_float((uint16_t)v);
		return true;
	}
	if (ai == CBOR_AI_SINGLE) {
		uint32_t bits = (uint32_t)v;

		lit->kind = LIT_FLOAT;
		memcpy(&lit->f, &bits, sizeof(lit->f));
		return true;
	}
	/* float64 is not allowed (spec §3 rule 5), null is not a literal */
	return false;
}

/* Text string equal to the NUL-terminated `name` */
static inline bool cbor_str_eq(const char *s, size_t len, const char *name)
{
	return strlen(name) == len && memcmp(s, name, len) == 0;
}

#endif /* ORCHARD_CBOR_RD_H_ */
