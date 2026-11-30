/*
 * SPDX-License-Identifier: MIT
 *
 * Tree documents (orchard_cbor.h): the protocol's test vectors, the runtime
 * tree compared with the JSON loader's, and the error of every check.
 */

#include <cstdint>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include <orchard/orchard_blackboard.h>
#include <orchard/orchard_cbor.h>
#include <orchard/orchard_demand.h>
#include <orchard/orchard_port.h>
#include <orchard/orchard_worker.h>

#include "fixture.h"

namespace orchard_test {
namespace {

using Bytes = std::vector<uint8_t>;

Bytes read_file(const std::string &name)
{
	std::ifstream f(std::string(ORCHARD_SOURCE_DIR) + "/tests/data/" + name, std::ios::binary);

	return Bytes(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

/* ---- a small CBOR writer for hand-made bodies */

/* A CBOR item; a plain int converts to an integer item */
struct C {
	Bytes b;

	C() = default;
	explicit C(Bytes bytes) : b(std::move(bytes)) {}
	C(int v);
};

void head(Bytes &out, uint8_t major, uint64_t v)
{
	if (v < 24) {
		out.push_back(static_cast<uint8_t>(major << 5 | v));
	} else if (v <= 0xFF) {
		out.push_back(static_cast<uint8_t>(major << 5 | 24));
		out.push_back(static_cast<uint8_t>(v));
	} else if (v <= 0xFFFF) {
		out.push_back(static_cast<uint8_t>(major << 5 | 25));
		out.push_back(static_cast<uint8_t>(v >> 8));
		out.push_back(static_cast<uint8_t>(v));
	} else {
		out.push_back(static_cast<uint8_t>(major << 5 | 26));
		for (int s = 24; s >= 0; s -= 8) {
			out.push_back(static_cast<uint8_t>(v >> s));
		}
	}
}

C I(int64_t v)
{
	C c;

	if (v >= 0) {
		head(c.b, 0, static_cast<uint64_t>(v));
	} else {
		head(c.b, 1, static_cast<uint64_t>(-1 - v));
	}
	return c;
}

C::C(int v) : b(I(v).b) {}

[[maybe_unused]] C B(bool v) { return C(Bytes{static_cast<uint8_t>(v ? 0xF5 : 0xF4)}); }

[[maybe_unused]] C F(float v)
{
	uint32_t bits;
	C c(Bytes{0xFA});

	std::memcpy(&bits, &v, sizeof(bits));
	for (int s = 24; s >= 0; s -= 8) {
		c.b.push_back(static_cast<uint8_t>(bits >> s));
	}
	return c;
}

C T(const std::string &s)
{
	C c;

	head(c.b, 3, s.size());
	c.b.insert(c.b.end(), s.begin(), s.end());
	return c;
}

C A(std::initializer_list<C> items)
{
	C c;

	head(c.b, 4, items.size());
	for (const C &i : items) {
		c.b.insert(c.b.end(), i.b.begin(), i.b.end());
	}
	return c;
}

C M(std::initializer_list<std::pair<C, C>> items)
{
	C c;

	head(c.b, 5, items.size());
	for (const auto &kv : items) {
		c.b.insert(c.b.end(), kv.first.b.begin(), kv.first.b.end());
		c.b.insert(c.b.end(), kv.second.b.begin(), kv.second.b.end());
	}
	return c;
}

/* Value references */
[[maybe_unused]] C bbref(int i) { return A({I(0), I(i)}); }
[[maybe_unused]] C portref(int i) { return A({I(1), I(i)}); }

/* Model codes of §5.5 */
enum : int { SEQ = 0, FALLBACK = 1, RSEQ = 2, RFALLBACK = 3, PARALLEL = 4, SWITCH = 7,
	     REPEAT = 11, SCOPE = 17, WAIT = 18, SET = 19, CHECK = 20, ALWAYS = 22, SUBTREE = 23 };

#if ORCHARD_BLACKBOARD && ORCHARD_DEMAND
/* ---- the app/basic tables of the catalog vector */

orchard_status fade_run(void *, int32_t, orchard_worker *w)
{
	while (orchard_worker_sleep(w, 1)) {
	}
	return ORCHARD_FAILURE;
}

int refuse_init(void *, int32_t, void **) { return -1; }

orchard_status succeed(void *, int32_t, uint32_t *) { return ORCHARD_SUCCESS; }

orchard_worker fade_worker{};

const orchard_thread_def threaded[] = {
	{{"fade", nullptr, nullptr, nullptr, nullptr, 0}, fade_run, nullptr, &fade_worker, 1},
};

/* A worker serves one tree: a second tree needs its own */
orchard_worker fade_worker2{};

const orchard_thread_def threaded2[] = {
	{{"fade", nullptr, nullptr, nullptr, nullptr, 0}, fade_run, nullptr, &fade_worker2, 1},
};

orchard_bb_entry entry(const char *name, uint8_t type)
{
	orchard_bb_entry e{};

	e.name = name;
	e.type = type;
	return e;
}

class CborTest : public OrchardTest {
protected:
	void SetUp() override
	{
		OrchardTest::SetUp();
		orchard_demand_init(&sampler, 100);
		entries[0] = entry("button0", ORCHARD_BB_TYPE_BOOL);
		entries[1] = entry("button1", ORCHARD_BB_TYPE_BOOL);
		entries[2] = entry("button2", ORCHARD_BB_TYPE_BOOL);
		entries[3] = entry("blink_ms", ORCHARD_BB_TYPE_INT);
		entries[3].value.i = 100;
		entries[4] = entry("fade_level", ORCHARD_BB_TYPE_INT);
		entries[5] = entry("light", ORCHARD_BB_TYPE_INT);
		entries[6] = entry("sampler", ORCHARD_BB_TYPE_DEMAND);
		entries[6].value.p = &sampler;
		entries[7] = entry("temp", ORCHARD_BB_TYPE_FLOAT);
		orchard_bb_init(&bb, entries, 8);
		orchard_set_blackboard(&tree, &bb);
		ASSERT_EQ(orchard_init_leaves(&tree, threaded, 1), 0);

		catalog_doc = read_file("catalog-basic.cbor");
		ASSERT_FALSE(catalog_doc.empty());
		catalog = {catalog_doc.data(), catalog_doc.size()};
		opts.catalog = &catalog;
		opts.table = &table;
	}

	void TearDown() override
	{
		orchard_clear(&tree);
		orchard_deinit_leaves(&tree);
		orchard_demand_shutdown(&sampler);
	}

	/* The body of a test vector */
	Bytes body_of(const std::string &name)
	{
		Bytes doc = read_file(name);
		orchard_doc_header h;

		EXPECT_EQ(orchard_doc_read_header(doc.data(), doc.size(), &h), ORCHARD_RC_OK);
		return Bytes(doc.begin() + static_cast<long>(h.len),
			     doc.begin() + static_cast<long>(h.len + h.body_len));
	}

	int load_body(const Bytes &body, const orchard_cbor_opts *o)
	{
		return orchard_load_cbor(&tree, body.data(), body.size(), o, &lerr);
	}

	/* [bb, leaves, defs] with app/basic's catalog: imports led_on, led_off, fade by id */
	int load(const C &bbt, const C &defs)
	{
		body = A({bbt, A({I(2), I(3), I(5)}), defs}).b;
		return load_body(body, &opts);
	}

	int load_main(const C &bbt, std::initializer_list<C> nodes)
	{
		return load(bbt, A({A({A({}), A(nodes)})}));
	}

	unsigned int depth() const
	{
		unsigned int max = 0;

		orchard_visit(
			&tree,
			[](void *ctx, const orchard_node *, size_t, unsigned int d) {
				unsigned int *m = static_cast<unsigned int *>(ctx);
				if (d + 1 > *m) {
					*m = d + 1;
				}
			},
			&max);
		return max;
	}

	std::string where() const
	{
		return std::string(orchard_rc_name(lerr.rc)) + " def " + std::to_string(lerr.def) +
		       " node " + std::to_string(lerr.node) + " port " + std::to_string(lerr.port) +
		       ": " + (lerr.msg ? lerr.msg : "");
	}

	orchard_demand sampler;
	orchard_bb_entry entries[8];
	orchard_blackboard bb;
	Bytes catalog_doc;
	orchard_catalog catalog;
	orchard_cbor_table table;
	orchard_cbor_opts opts{};
	orchard_load_error lerr;
	Bytes body;
};

/* Declarations used by the hand-made trees: button0, blink_ms = 5, sampler, light */
C basic_bb() { return A({A({I(0), I(1), I(2)}), A({I(0), I(4), I(0), I(5)}), A({I(0), I(7), I(4)}),
			    A({I(0), T("light"), I(0)})}); }

/* ------------------------------------------------------------- vectors */

TEST_F(CborTest, Crc32IsZlibs)
{
	EXPECT_EQ(orchard_crc32(0, "123456789", 9), 0xCBF43926u);
	EXPECT_EQ(orchard_crc32(orchard_crc32(0, "1234", 4), "56789", 5), 0xCBF43926u);
}

TEST_F(CborTest, DecodesTheHeader)
{
	Bytes doc = read_file("tree-ids.obt");
	orchard_doc_header h;
	const uint8_t uuid[16] = {0x6F, 0x1C, 0x0B, 0x3E, 0x8A, 0x2D, 0x4F, 0x7B,
				  0x9C, 0x1E, 0x5A, 0x3D, 0x7B, 0x2F, 0x8E, 0x40};
	const uint8_t hash[8] = {0xCD, 0xEE, 0xA5, 0x68, 0x80, 0x3D, 0x5C, 0x58};

	ASSERT_EQ(orchard_doc_read_header(doc.data(), doc.size(), &h), ORCHARD_RC_OK);
	EXPECT_EQ(h.type, 2u);
	EXPECT_EQ(h.version, 1u);
	EXPECT_EQ(h.num_sections, 2u);
	EXPECT_EQ(h.len + h.body_len + h.extra_len, doc.size());
	EXPECT_EQ(h.needs[0], 27u);
	EXPECT_EQ(h.needs[1], 5u);
	EXPECT_TRUE(h.has_uuid);
	EXPECT_EQ(std::memcmp(h.uuid, uuid, 16), 0);
	EXPECT_EQ(h.rev, 3u);
	EXPECT_TRUE(h.has_hash);
	EXPECT_EQ(std::memcmp(h.hash, hash, 8), 0);
	EXPECT_EQ(orchard_crc32(0, doc.data() + h.len, h.body_len), h.body_crc);
	EXPECT_LE(h.len, ORCHARD_DOC_HEADER_MAX);
}

TEST_F(CborTest, CatalogHashAndCheck)
{
	uint8_t hash[8];
	const uint8_t want[8] = {0xCD, 0xEE, 0xA5, 0x68, 0x80, 0x3D, 0x5C, 0x58};

	ASSERT_TRUE(orchard_catalog_hash(&catalog, hash));
	EXPECT_EQ(std::memcmp(hash, want, 8), 0);
	EXPECT_EQ(orchard_catalog_check(&catalog, &tree, &lerr), ORCHARD_RC_OK) << lerr.msg;
}

TEST_F(CborTest, CatalogCheckFindsMissingLeaves)
{
	orchard_tree other;

	orchard_init(&other, pool, pool_size, leaves, 3, &io, clock_ms); /* no led_on */
	orchard_set_blackboard(&other, &bb);
	EXPECT_EQ(orchard_catalog_check(&catalog, &other, &lerr), ORCHARD_RC_UNKNOWN_LEAF);
	EXPECT_EQ(std::string(lerr.name, lerr.name_len), "led_on");
}

TEST_F(CborTest, LoadsTheVectorByIdAndByName)
{
	for (const char *name : {"tree-ids.obt", "tree-names.obt"}) {
		Bytes doc = read_file(name);
		orchard_doc_header h;

		ASSERT_EQ(orchard_load_doc(&tree, doc.data(), doc.size(), &opts, &h, &lerr),
			  ORCHARD_RC_OK)
			<< name << ": " << where();
		EXPECT_EQ(orchard_node_count(&tree), 27u) << name;
		EXPECT_EQ(depth(), 5u) << name;
		EXPECT_STREQ(orchard_node_type_name(node(0)), "reactive_fallback");
		EXPECT_EQ(table.num, 6u);
		EXPECT_EQ(table.slot[5], 6u); /* sampler */
	}
}

TEST_F(CborTest, ByNameNeedsNoCatalog)
{
	Bytes doc = read_file("tree-names.obt");

	ASSERT_EQ(orchard_load_doc(&tree, doc.data(), doc.size(), nullptr, nullptr, &lerr),
		  ORCHARD_RC_OK)
		<< where();
	EXPECT_EQ(orchard_node_count(&tree), 27u);
}

TEST_F(CborTest, ByIdNeedsTheCatalog)
{
	Bytes doc = read_file("tree-ids.obt");

	EXPECT_EQ(orchard_load_doc(&tree, doc.data(), doc.size(), nullptr, nullptr, &lerr),
		  ORCHARD_RC_UNKNOWN_ENTRY);
}

struct Flat {
	uint8_t type, flags, slot;
	int32_t arg;
	std::string leaf;
	unsigned int depth;
};

std::vector<Flat> flatten(const orchard_tree &t)
{
	std::vector<Flat> out;

	orchard_visit(
		&t,
		[](void *ctx, const orchard_node *n, size_t, unsigned int d) {
			static_cast<std::vector<Flat> *>(ctx)->push_back(
				{n->type, static_cast<uint8_t>(n->flags & ~ORCHARD_FLAG_TICKED), n->slot,
				 n->arg, n->leaf != nullptr ? n->leaf->name : "", d});
		},
		&out);
	return out;
}

/* §5.8: the expansion order is the JSON loader's, so runtime indices agree */
TEST_F(CborTest, SameRuntimeTreeAsTheJsonLoader)
{
	Bytes json = read_file("tree-basic.json");
	orchard_node pool2[pool_size];
	orchard_tree other;
	orchard_json_error jerr;
	Bytes doc = read_file("tree-ids.obt");

	orchard_init(&other, pool2, pool_size, leaves, num_leaves, &io, clock_ms);
	orchard_set_blackboard(&other, &bb);
	ASSERT_EQ(orchard_init_leaves(&other, threaded2, 1), 0);
	ASSERT_EQ(orchard_load_json(&other, reinterpret_cast<const char *>(json.data()), json.size(),
				    &jerr),
		  0)
		<< jerr.msg;
	ASSERT_EQ(orchard_load_doc(&tree, doc.data(), doc.size(), &opts, nullptr, &lerr), 0)
		<< where();

	std::vector<Flat> a = flatten(other), b = flatten(tree);
	ASSERT_EQ(a.size(), b.size());
	for (size_t i = 0; i < a.size(); i++) {
		EXPECT_EQ(a[i].type, b[i].type) << "node " << i;
		EXPECT_EQ(a[i].flags, b[i].flags) << "node " << i;
		EXPECT_EQ(a[i].slot, b[i].slot) << "node " << i;
		EXPECT_EQ(a[i].arg, b[i].arg) << "node " << i;
		EXPECT_EQ(a[i].leaf, b[i].leaf) << "node " << i;
		EXPECT_EQ(a[i].depth, b[i].depth) << "node " << i;
	}
	orchard_clear(&other);
	orchard_deinit_leaves(&other);
}

TEST_F(CborTest, AppliesTheBlackboardInitialization)
{
	Bytes doc = read_file("tree-ids.obt");

	orchard_bb_set_int(&bb, 3, 7);
	orchard_bb_set_int(&bb, 4, 9);
	ASSERT_EQ(orchard_load_doc(&tree, doc.data(), doc.size(), &opts, nullptr, &lerr), 0);
	EXPECT_EQ(orchard_bb_get_int(&bb, 3), 100); /* blink_ms */
	EXPECT_EQ(orchard_bb_get_int(&bb, 4), 0);   /* fade_level */
}

TEST_F(CborTest, InitIntoFloatAndBool)
{
	ASSERT_EQ(load_main(A({A({I(0), T("temp"), I(1), F(2.5f)}), A({I(0), T("button1"), I(2)})}),
			    {A({ALWAYS, I(0)})}),
		  ORCHARD_RC_OK)
		<< where();
	EXPECT_FLOAT_EQ(orchard_bb_get_float(&bb, 7), 2.5f);
}

TEST_F(CborTest, TicksLikeTheJsonTree)
{
	Bytes doc = read_file("tree-ids.obt");

	ASSERT_EQ(orchard_load_doc(&tree, doc.data(), doc.size(), &opts, nullptr, &lerr), 0);
	orchard_bb_set_bool(&bb, 0, true); /* button0: blink branch */
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_TRUE(io.led[1]);
}

/* -------------------------------------------------- refused trees */

TEST_F(CborTest, ARefusedTreeLeavesTheRunningOne)
{
	Bytes doc = read_file("tree-ids.obt");

	ASSERT_EQ(orchard_load_doc(&tree, doc.data(), doc.size(), &opts, nullptr, &lerr), 0);
	uint32_t gen = tree.gen;

	EXPECT_EQ(load_main(basic_bb(), {A({SUBTREE, I(0), M({{I(0), I(0)}})})}),
		  ORCHARD_RC_BAD_SUBTREE);
	EXPECT_EQ(orchard_node_count(&tree), 27u);
	EXPECT_EQ(tree.gen, gen);
}

TEST_F(CborTest, PoolTooSmall)
{
	Bytes doc = read_file("tree-ids.obt");
	orchard_tree small;

	orchard_init(&small, pool, 26, leaves, num_leaves, &io, clock_ms);
	orchard_set_blackboard(&small, &bb);
	ASSERT_EQ(orchard_init_leaves(&small, threaded2, 1), 0);
	/* The header's needs refuse it early */
	EXPECT_EQ(orchard_load_doc(&small, doc.data(), doc.size(), &opts, nullptr, &lerr),
		  ORCHARD_RC_TOO_LARGE);
	EXPECT_EQ(lerr.sec, 0);
	/* Without needs, the check pass does */
	Bytes b = body_of("tree-ids.obt");
	EXPECT_EQ(orchard_load_cbor(&small, b.data(), b.size(), &opts, &lerr), ORCHARD_RC_TOO_LARGE);
	EXPECT_EQ(lerr.sec, 1);
	orchard_deinit_leaves(&small);
}

TEST_F(CborTest, BadCrc)
{
	Bytes doc = read_file("tree-ids.obt");
	orchard_doc_header h;

	ASSERT_EQ(orchard_doc_read_header(doc.data(), doc.size(), &h), 0);
	doc[h.len + 10] ^= 1;
	EXPECT_EQ(orchard_load_doc(&tree, doc.data(), doc.size(), &opts, nullptr, &lerr),
		  ORCHARD_RC_BAD_CRC);
}

TEST_F(CborTest, NotATreeDocument)
{
	EXPECT_EQ(orchard_load_doc(&tree, catalog_doc.data(), catalog_doc.size(), &opts, nullptr,
				   &lerr),
		  ORCHARD_RC_BAD_DOCUMENT);
	const uint8_t json[] = "{\"root\": {}}";
	EXPECT_EQ(orchard_load_doc(&tree, json, sizeof(json), &opts, nullptr, &lerr),
		  ORCHARD_RC_BAD_DOCUMENT);
}

TEST_F(CborTest, SubtreeOrderRule)
{
	C sub = A({A({}), A({A({ALWAYS, I(0)})})});

	EXPECT_EQ(load(basic_bb(), A({A({A({}), A({A({SUBTREE, I(0), M({{I(0), I(2)}})})})}), sub})),
		  ORCHARD_RC_BAD_SUBTREE);
	/* defs[1] instantiating itself */
	EXPECT_EQ(load(basic_bb(), A({A({A({}), A({A({SUBTREE, I(0), M({{I(0), I(1)}})})})}),
				      A({A({}), A({A({SUBTREE, I(0), M({{I(0), I(1)}})})})})})),
		  ORCHARD_RC_BAD_SUBTREE);
	EXPECT_EQ(lerr.def, 1);
	EXPECT_EQ(lerr.node, 0);
}

TEST_F(CborTest, ErrorLocation)
{
	EXPECT_EQ(load_main(basic_bb(), {A({SEQ, I(2)}), A({ALWAYS, I(0)}),
					 A({-1, I(0), M({{I(0), bbref(9)}})})}),
		  ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_EQ(lerr.def, 0);
	EXPECT_EQ(lerr.node, 2);
	EXPECT_EQ(lerr.port, 0);
	EXPECT_EQ(lerr.sec, 1);
	EXPECT_GT(lerr.off, 0);
}

TEST_F(CborTest, StructureChecks)
{
	/* Two roots */
	EXPECT_EQ(load_main(basic_bb(), {A({ALWAYS, I(0)}), A({ALWAYS, I(0)})}),
		  ORCHARD_RC_BAD_CHILDREN);
	/* Missing child */
	EXPECT_EQ(load_main(basic_bb(), {A({SEQ, I(2)}), A({ALWAYS, I(0)})}),
		  ORCHARD_RC_BAD_CHILDREN);
	/* Child count outside the model's limits */
	EXPECT_EQ(load_main(basic_bb(), {A({ALWAYS, I(1)}), A({ALWAYS, I(0)})}),
		  ORCHARD_RC_BAD_CHILDREN);
	/* Unknown built-in, unknown import */
	EXPECT_EQ(load_main(basic_bb(), {A({99, I(0)})}), ORCHARD_RC_UNKNOWN_MODEL);
	EXPECT_EQ(load_main(basic_bb(), {A({-9, I(0)})}), ORCHARD_RC_UNKNOWN_LEAF);
	/* Trailing data, wrong body shape */
	Bytes b = A({basic_bb(), A({}), A({A({A({}), A({A({ALWAYS, I(0)})})})})}).b;
	b.push_back(0);
	EXPECT_EQ(load_body(b, &opts), ORCHARD_RC_MALFORMED);
	EXPECT_EQ(load_body(A({A({}), A({})}).b, &opts), ORCHARD_RC_MALFORMED);
}

TEST_F(CborTest, BindingRules)
{
	/* Literal on an out port (set key) */
	EXPECT_EQ(load_main(basic_bb(), {A({SET, I(0), M({{I(0), I(1)}, {I(1), I(2)}})})}),
		  ORCHARD_RC_BAD_ARGUMENT);
	/* Required port missing */
	EXPECT_EQ(load_main(basic_bb(), {A({REPEAT, I(1)}), A({ALWAYS, I(0)})}),
		  ORCHARD_RC_BAD_ARGUMENT);
	/* Unknown port index */
	EXPECT_EQ(load_main(basic_bb(), {A({ALWAYS, I(0), M({{I(0), I(1)}})})}),
		  ORCHARD_RC_BAD_ARGUMENT);
	/* A demand read as a value, a bool used as a resource */
	EXPECT_EQ(load_main(basic_bb(), {A({WAIT, I(0), M({{I(0), bbref(2)}})})}),
		  ORCHARD_RC_TYPE_MISMATCH);
	EXPECT_EQ(load_main(basic_bb(), {A({SCOPE, I(1), M({{I(0), bbref(0)}})}), A({ALWAYS, I(0)})}),
		  ORCHARD_RC_TYPE_MISMATCH);
	/* Writing a read-only entry (button0) */
	EXPECT_EQ(load_main(basic_bb(), {A({SET, I(0), M({{I(0), bbref(0)}, {I(1), B(true)}})})}),
		  ORCHARD_RC_BAD_ARGUMENT);
	/* Negative wait */
	EXPECT_EQ(load_main(basic_bb(), {A({WAIT, I(0), M({{I(0), I(-1)}})})}),
		  ORCHARD_RC_BAD_ARGUMENT);
	/* Port reference in the main tree */
	EXPECT_EQ(load_main(basic_bb(), {A({WAIT, I(0), M({{I(0), portref(0)}})})}),
		  ORCHARD_RC_BAD_ARGUMENT);
	/* And what is allowed: set from another entry, check with an op, wait on an entry */
	EXPECT_EQ(load_main(basic_bb(), {A({SEQ, I(3)}),
					 A({SET, I(0), M({{I(0), bbref(1)}, {I(1), bbref(3)}})}),
					 A({CHECK, I(0), M({{I(0), bbref(1)}, {I(1), I(4)}, {I(2), I(4)}})}),
					 A({WAIT, I(0), M({{I(0), bbref(1)}})})}),
		  ORCHARD_RC_OK)
		<< where();
	EXPECT_STREQ(orchard_check_op_name(node(2)), ">");
}

#if ORCHARD_MATH
TEST_F(CborTest, MathNodes)
{
	/* [0] blink_ms = 5 at activation, [1] fade_level, [2] sampler */
	const C bbt = A({A({I(0), I(4), I(0), I(5)}), A({I(0), T("fade_level"), I(0)}),
			 A({I(0), I(7), I(4)})});
	const C MATH = I(25), MATH_COND = I(26);
	char label[64];

	/* fade_level = blink_ms * 0.5 (2.5, rounded to 3); then ln(1) into it; blink_ms > 4 */
#if ORCHARD_MATH_FUNCTIONS
	ASSERT_EQ(load_main(bbt, {A({SEQ, I(3)}),
				  A({MATH, I(0),
				     M({{I(0), I(2)}, {I(1), bbref(0)}, {I(2), F(0.5f)}, {I(3), bbref(1)}})}),
				  A({MATH, I(0), M({{I(0), I(26)}, {I(1), I(1)}, {I(3), bbref(1)}})}),
				  A({MATH_COND, I(0), M({{I(0), I(4)}, {I(1), bbref(0)}, {I(2), I(4)}})})}),
		  ORCHARD_RC_OK)
		<< where();
	orchard_node_label(&tree, node(1), label, sizeof(label));
	EXPECT_STREQ(label, "math {fade_level} = {blink_ms} * 0.5");
	orchard_node_label(&tree, node(2), label, sizeof(label));
	EXPECT_STREQ(label, "math {fade_level} = ln(1.0)");
	orchard_node_label(&tree, node(3), label, sizeof(label));
	EXPECT_STREQ(label, "math_condition {blink_ms} > 4");
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
	EXPECT_EQ(orchard_bb_get_int(&bb, 4), 0);
#else
	/* ln is one of the float functions, not built in */
	EXPECT_EQ(load_main(bbt, {A({MATH, I(0), M({{I(0), I(26)}, {I(1), I(1)}, {I(3), bbref(1)}})})}),
		  ORCHARD_RC_BAD_ARGUMENT);
	(void)MATH_COND;
	(void)label;
#endif
	/* Without the ln node: the product */
	ASSERT_EQ(load_main(bbt, {A({MATH, I(0), M({{I(0), I(2)}, {I(1), bbref(0)}, {I(2), F(0.5f)},
						    {I(3), bbref(1)}})})}),
		  ORCHARD_RC_OK)
		<< where();
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
	EXPECT_EQ(orchard_bb_get_int(&bb, 4), 3);

	/* The op decides about b */
	EXPECT_EQ(load_main(bbt, {A({MATH, I(0), M({{I(0), I(19)}, {I(1), I(1)}, {I(2), I(2)},
						    {I(3), bbref(1)}})})}),
		  ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_EQ(load_main(bbt, {A({MATH, I(0), M({{I(1), I(1)}, {I(3), bbref(1)}})})}),
		  ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_EQ(lerr.port, 2);
	/* Unknown op, a literal out, a float into math_condition, a demand operand */
	EXPECT_EQ(load_main(bbt, {A({MATH, I(0), M({{I(0), I(12)}, {I(1), I(1)}, {I(2), I(1)},
						    {I(3), bbref(1)}})})}),
		  ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_EQ(load_main(bbt, {A({MATH, I(0), M({{I(1), I(1)}, {I(2), I(1)}, {I(3), I(0)}})})}),
		  ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_EQ(load_main(bbt, {A({MATH_COND, I(0), M({{I(1), F(1.5f)}, {I(2), I(1)}})})}),
		  ORCHARD_RC_TYPE_MISMATCH);
	EXPECT_EQ(load_main(bbt, {A({MATH, I(0), M({{I(1), bbref(2)}, {I(2), I(1)}, {I(3), bbref(1)}})})}),
		  ORCHARD_RC_TYPE_MISMATCH);
}
#endif

TEST_F(CborTest, ParallelThresholds)
{
	ASSERT_EQ(load_main(basic_bb(), {A({PARALLEL, I(2), M({{I(1), I(2)}})}), A({ALWAYS, I(0)}),
					 A({ALWAYS, I(0)})}),
		  ORCHARD_RC_OK)
		<< where();
	EXPECT_EQ(node(0)->arg, static_cast<int32_t>((2u << 16) | 0xFFFFu));
	EXPECT_EQ(load_main(basic_bb(), {A({PARALLEL, I(1), M({{I(0), bbref(1)}})}),
					 A({ALWAYS, I(0)})}),
		  ORCHARD_RC_BAD_ARGUMENT);
}

TEST_F(CborTest, Declarations)
{
	/* Tree-local entries */
	EXPECT_EQ(load_main(A({A({I(1), I(0), I(0)})}), {A({ALWAYS, I(0)})}),
		  ORCHARD_RC_NO_LOCAL_ENTRIES);
	/* Type differs from the firmware's */
	EXPECT_EQ(load_main(A({A({I(0), I(1), I(0)})}), {A({ALWAYS, I(0)})}),
		  ORCHARD_RC_TYPE_MISMATCH);
	/* Unknown id and name */
	EXPECT_EQ(load_main(A({A({I(0), I(99), I(0)})}), {A({ALWAYS, I(0)})}),
		  ORCHARD_RC_UNKNOWN_ENTRY);
	EXPECT_EQ(load_main(A({A({I(0), T("nope"), I(0)})}), {A({ALWAYS, I(0)})}),
		  ORCHARD_RC_UNKNOWN_ENTRY);
	EXPECT_EQ(std::string(lerr.name, lerr.name_len), "nope");
	/* Read-only entries are not initialized, demands have no init */
	EXPECT_EQ(load_main(A({A({I(0), I(1), I(2), B(true)})}), {A({ALWAYS, I(0)})}),
		  ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_EQ(load_main(A({A({I(0), I(7), I(4), I(0)})}), {A({ALWAYS, I(0)})}),
		  ORCHARD_RC_BAD_ARGUMENT);
}

TEST_F(CborTest, SubtreePorts)
{
	/* blink(led, period = 50) twice, then a subtree writing an out port */
	C blink = A({A({A({I(0), I(0)}), A({I(0), I(0), I(50)})}),
		     A({A({SEQ, I(2)}), A({-1, I(0), M({{I(0), portref(0)}})}),
			A({WAIT, I(0), M({{I(0), portref(1)}})})})});
	C writer = A({A({A({I(1), I(0)})}), A({A({SET, I(0), M({{I(0), portref(0)}, {I(1), I(3)}})})})});
	C main = A({A({}), A({A({SEQ, I(3)}), A({SUBTREE, I(0), M({{I(0), I(1)}, {I(1), M({{I(0), I(2)}})}})}),
			      A({SUBTREE, I(0), M({{I(0), I(1)}, {I(1), M({{I(0), I(3)}, {I(1), bbref(1)}})}})}),
			      A({SUBTREE, I(0), M({{I(0), I(2)}, {I(1), M({{I(0), bbref(1)}})}})})})});

	ASSERT_EQ(load(basic_bb(), A({main, blink, writer})), ORCHARD_RC_OK) << where();
	ASSERT_EQ(orchard_node_count(&tree), 8u);
	EXPECT_EQ(node(2)->arg, 2);  /* led_on {led} = 2 */
	EXPECT_EQ(node(3)->arg, 50); /* wait {period}, the default */
	EXPECT_EQ(node(6)->arg, 3);  /* wait {period} = {blink_ms}: slot 3 */
	EXPECT_EQ(node(6)->flags & ORCHARD_FLAG_ARG_BB, 0u + ORCHARD_FLAG_ARG_BB);
	EXPECT_EQ(node(7)->slot, 4u); /* set {out} = blink_ms */

	/* Unbound port without default; literal on an out port; wrong type */
	EXPECT_EQ(load(basic_bb(), A({A({A({}), A({A({SUBTREE, I(0), M({{I(0), I(1)}})})})}), blink})),
		  ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_EQ(load(basic_bb(), A({A({A({}), A({A({SUBTREE, I(0),
						     M({{I(0), I(1)}, {I(1), M({{I(0), I(3)}})}})})})}),
				  writer})),
		  ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_EQ(load(basic_bb(), A({A({A({}), A({A({SUBTREE, I(0),
						     M({{I(0), I(1)}, {I(1), M({{I(0), bbref(0)}})}})})})}),
				  writer})),
		  ORCHARD_RC_TYPE_MISMATCH);
}

TEST_F(CborTest, NestingLimit)
{
	/* defs[i] instantiates defs[i + 1], one level more than allowed */
	Bytes defs;
	size_t n = ORCHARD_CBOR_MAX_NESTING + 2;

	head(defs, 4, n);
	for (size_t i = 0; i < n; i++) {
		C d = (i + 1 < n) ? A({A({}), A({A({SUBTREE, I(0), M({{I(0), I(static_cast<int64_t>(i + 1))}})})})})
				  : A({A({}), A({A({ALWAYS, I(0)})})});
		defs.insert(defs.end(), d.b.begin(), d.b.end());
	}
	EXPECT_EQ(load(basic_bb(), C(defs)), ORCHARD_RC_TOO_LARGE);
}

TEST_F(CborTest, InitHookFailureEmptiesTheTree)
{
	const orchard_leaf_def refusing[] = {{"led_on", succeed, refuse_init, nullptr, nullptr, 0}};

	orchard_deinit_leaves(&tree);
	orchard_init(&tree, pool, pool_size, refusing, 1, &io, clock_ms);
	orchard_set_blackboard(&tree, &bb);
	ASSERT_EQ(orchard_init_leaves(&tree, threaded, 1), 0);
	Bytes b = A({A({}), A({T("led_on")}), A({A({A({}), A({A({-1, I(0)})})})})}).b;
	EXPECT_EQ(load_body(b, nullptr), ORCHARD_RC_INIT_FAILED);
	EXPECT_EQ(std::string(lerr.name, lerr.name_len), "led_on");
	EXPECT_EQ(orchard_node_count(&tree), 0u);
}

/* Every truncation and many single-byte changes: refused or loaded, never a crash */
TEST_F(CborTest, SurvivesDamagedBodies)
{
	Bytes good = body_of("tree-ids.obt");

	for (size_t len = 0; len < good.size(); len++) {
		Bytes b(good.begin(), good.begin() + static_cast<long>(len));
		EXPECT_NE(load_body(b, &opts), ORCHARD_RC_OK) << "length " << len;
	}
	for (size_t i = 0; i < good.size(); i++) {
		for (uint8_t v : {0x00, 0x01, 0x17, 0x18, 0x1B, 0x20, 0x3F, 0x5F, 0x7F, 0x80, 0x9F,
				  0xA1, 0xBF, 0xC0, 0xF5, 0xF9, 0xFB, 0xFF}) {
			Bytes b = good;
			b[i] = v;
			load_body(b, &opts);
			if (lerr.rc == ORCHARD_RC_OK) {
				EXPECT_LE(orchard_node_count(&tree), pool_size);
			}
		}
	}
}

/* ---- leaf parameters: in ports after the arg, by name */

const orchard_param_def glow_params[] = {ORCHARD_PARAM("max", 100), ORCHARD_PARAM("period", 2000)};

const orchard_leaf_def glow_leaves[] = {
	ORCHARD_LEAF_PARAMS("glow", succeed, nullptr, nullptr, glow_params),
};

/* A catalog document with only a leaf list (body key 5) */
Bytes catalog_of(const C &leaf_list)
{
	Bytes body = M({{I(5), leaf_list}}).b;
	Bytes doc{0xD9, 0xD9, 0xF7};
	Bytes h = M({{I(0), I(1)},
		     {I(1), I(1)},
		     {I(2), A({A({I(static_cast<int64_t>(body.size())),
				   I(orchard_crc32(0, body.data(), body.size()))})})}})
			  .b;

	doc.insert(doc.end(), h.begin(), h.end());
	doc.insert(doc.end(), body.begin(), body.end());
	return doc;
}

C port(const char *name, int dir, int type, const C &cons)
{
	return A({T(name), I(dir), I(type), I(3), cons});
}

C port(const char *name, int dir, int type) { return A({T(name), I(dir), I(type), I(3)}); }

/* glow: arg, max (default 100), period (required) */
C glow_model(std::initializer_list<C> ports) { return A({A({I(1), T("glow"), I(0), A(ports)})}); }

C glow_ok()
{
	return glow_model({port("arg", 0, 0, M({{I(0), I(0)}})), port("max", 0, 0, M({{I(0), I(100)}})),
			   port("period", 0, 0)});
}

class CborParamTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		orchard_demand_init(&sampler, 100);
		entries[0] = entry("level", ORCHARD_BB_TYPE_INT);
		entries[0].value.i = 9;
		entries[1] = entry("sampler", ORCHARD_BB_TYPE_DEMAND);
		entries[1].value.p = &sampler;
		orchard_bb_init(&bb, entries, 2);
		orchard_init(&tree, pool, 16, glow_leaves, 1, nullptr, clock_ms);
		orchard_set_blackboard(&tree, &bb);
		orchard_set_params(&tree, storage, 4);
		use(glow_ok());
	}

	void TearDown() override
	{
		orchard_clear(&tree);
		orchard_demand_shutdown(&sampler);
	}

	void use(const C &leaf_list)
	{
		catalog_doc = catalog_of(leaf_list);
		catalog = {catalog_doc.data(), catalog_doc.size()};
		opts.catalog = &catalog;
	}

	/* A sequence of glow nodes with these arguments; entries level and sampler */
	int load(std::initializer_list<C> args)
	{
		std::vector<C> nodes{A({SEQ, I(static_cast<int>(args.size()))})};
		C list;

		for (const C &a : args) {
			nodes.push_back(A({-1, I(0), a}));
		}
		head(list.b, 4, nodes.size());
		for (const C &n : nodes) {
			list.b.insert(list.b.end(), n.b.begin(), n.b.end());
		}
		body = A({A({A({I(0), T("level"), I(0)}), A({I(0), T("sampler"), I(4)})}),
			  A({T("glow")}), A({A({A({}), list})})})
			       .b;
		return orchard_load_cbor(&tree, body.data(), body.size(), &opts, &lerr);
	}

	int check() { return orchard_catalog_check(&catalog, &tree, &lerr); }

	orchard_demand sampler;
	orchard_bb_entry entries[2];
	orchard_blackboard bb;
	orchard_node pool[16];
	orchard_param storage[4];
	orchard_tree tree;
	Bytes catalog_doc;
	orchard_catalog catalog;
	orchard_cbor_opts opts{};
	orchard_load_error lerr;
	Bytes body;
};

TEST_F(CborParamTest, LoadsLiteralsReferencesAndDefaults)
{
	ASSERT_EQ(check(), ORCHARD_RC_OK) << lerr.msg;
	ASSERT_EQ(load({M({{I(0), I(1)}, {I(2), I(500)}}),
			M({{I(2), I(7)}, {I(1), bbref(0)}, {I(0), I(2)}})}),
		  ORCHARD_RC_OK)
		<< (lerr.msg ? lerr.msg : "");
	EXPECT_EQ(tree.num_params, 3u);
	EXPECT_EQ(pool[1].arg, 1);
	EXPECT_EQ(orchard_node_param(&tree, &pool[1], 0), 100); /* default */
	EXPECT_EQ(orchard_node_param(&tree, &pool[1], 1), 500);
	EXPECT_EQ(orchard_node_param(&tree, &pool[2], 0), 9); /* level */
	EXPECT_EQ(orchard_node_param(&tree, &pool[2], 1), 7);
	orchard_bb_set_int(&bb, 0, 11);
	EXPECT_EQ(orchard_node_param(&tree, &pool[2], 0), 11);
}

TEST_F(CborParamTest, BindingRules)
{
	/* period has no default */
	EXPECT_EQ(load({M({{I(0), I(1)}})}), ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_STREQ(lerr.msg, "required port not bound");
	EXPECT_EQ(lerr.port, 2);
	EXPECT_EQ(load({M({{I(2), F(1.5f)}})}), ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_EQ(load({M({{I(2), bbref(1)}})}), ORCHARD_RC_TYPE_MISMATCH);
	EXPECT_EQ(load({M({{I(2), B(true)}})}), ORCHARD_RC_OK) << lerr.msg;
	EXPECT_EQ(orchard_node_param(&tree, &pool[1], 1), 1);
}

TEST_F(CborParamTest, TooManyLeavesTheRunningTree)
{
	orchard_set_params(&tree, storage, 2);
	ASSERT_EQ(load({M({{I(1), I(5)}, {I(2), I(6)}})}), ORCHARD_RC_OK);
	EXPECT_EQ(load({M({{I(2), I(1)}}), M({{I(2), I(2)}}), M({{I(2), I(3)}})}),
		  ORCHARD_RC_TOO_LARGE);
	EXPECT_STREQ(lerr.msg, "more leaf parameters than the parameter storage");
	/* Refused in the check pass: the first tree is still there */
	ASSERT_NE(tree.root, nullptr);
	EXPECT_EQ(orchard_node_count(&tree), 2u);
	EXPECT_EQ(orchard_node_param(&tree, &pool[1], 0), 5);
	EXPECT_EQ(orchard_node_param(&tree, &pool[1], 1), 6);
}

TEST_F(CborParamTest, ParametersAreMatchedByName)
{
	/* Another order than the leaf table: loads, but the catalog check flags it */
	use(glow_model({port("arg", 0, 0, M({{I(0), I(0)}})), port("period", 0, 0),
			port("out", 1, 5), port("max", 0, 0, M({{I(0), I(100)}}))}));
	EXPECT_EQ(check(), ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_STREQ(lerr.msg, "leaf parameters differ from the leaf table");
	ASSERT_EQ(load({M({{I(1), I(300)}, {I(3), I(4)}})}), ORCHARD_RC_OK) << lerr.msg;
	EXPECT_EQ(orchard_node_param(&tree, &pool[1], 0), 4);
	EXPECT_EQ(orchard_node_param(&tree, &pool[1], 1), 300);

	/* A parameter the leaf does not have */
	use(glow_model({port("arg", 0, 0), port("max", 0, 0), port("min", 0, 0)}));
	EXPECT_EQ(load({M({{I(0), I(1)}, {I(1), I(1)}, {I(2), I(1)}})}), ORCHARD_RC_UNKNOWN_LEAF);
	EXPECT_STREQ(lerr.msg, "leaf parameter not in the leaf table");
	EXPECT_EQ(check(), ORCHARD_RC_BAD_ARGUMENT);
}

TEST_F(CborParamTest, CatalogCheck)
{
	/* Default differs from the leaf table's */
	use(glow_model({port("arg", 0, 0), port("max", 0, 0, M({{I(0), I(50)}})), port("period", 0, 0)}));
	EXPECT_EQ(check(), ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_STREQ(lerr.msg, "parameter default differs from the leaf table");
	/* Missing in the catalog */
	use(glow_model({port("arg", 0, 0), port("max", 0, 0)}));
	EXPECT_EQ(check(), ORCHARD_RC_BAD_ARGUMENT);
	/* Float parameters do not fit the runtime */
	use(glow_model({port("arg", 0, 0), port("max", 0, 1), port("period", 0, 0)}));
	EXPECT_EQ(check(), ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_EQ(load({M({{I(0), I(1)}})}), ORCHARD_RC_UNKNOWN_LEAF);
	/* Two out ports neither */
	use(glow_model({port("arg", 0, 0), port("a", 1, 5), port("b", 1, 5)}));
	EXPECT_EQ(check(), ORCHARD_RC_BAD_ARGUMENT);
}

TEST_F(CborParamTest, LeavesOutsideTheCatalogHaveNone)
{
	opts.catalog = nullptr;
	EXPECT_EQ(load({M({{I(2), I(1)}})}), ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_STREQ(lerr.msg, "unknown port index");
	EXPECT_EQ(load({M({{I(0), I(3)}})}), ORCHARD_RC_OK) << lerr.msg;
	EXPECT_EQ(orchard_node_param(&tree, &pool[1], 1), 2000);
}

#if ORCHARD_PVEC
/* ---- parameter vector ([2, i]), fixed-point parameters, vector documents */

int32_t dim_seen[2];
orchard_tree *dim_tree;

orchard_status dim(void *, int32_t, uint32_t *)
{
	dim_seen[0] = orchard_leaf_param(dim_tree, 0);
	dim_seen[1] = orchard_leaf_param(dim_tree, 1);
	return ORCHARD_SUCCESS;
}

/* gain: Q16.16, 0.5 by default; count: an int, 1 by default */
const orchard_param_def dim_params[] = {ORCHARD_PARAM_Q("gain", 0.5, 16), ORCHARD_PARAM("count", 1)};

const orchard_leaf_def dim_leaves[] = {
	ORCHARD_LEAF_PARAMS("dim", dim, nullptr, nullptr, dim_params),
};

/* dim's model: arg, gain (float, fraction bits `frac`), count */
C dim_model(int frac)
{
	C gain = (frac != 0) ? port("gain", 0, 1, M({{I(0), F(0.5f)}, {I(6), I(frac)}}))
			     : port("gain", 0, 1, M({{I(0), F(0.5f)}}));

	return A({A({I(7), T("dim"), I(0),
		     A({port("arg", 0, 0, M({{I(0), I(0)}})), gain,
			port("count", 0, 0, M({{I(0), I(1)}}))})})});
}

/* A document: magic, then the map */
Bytes doc_of(const C &map)
{
	Bytes doc{0xD9, 0xD9, 0xF7};

	doc.insert(doc.end(), map.b.begin(), map.b.end());
	return doc;
}

C pvref(int i) { return A({I(2), I(i)}); }

class CborLearnTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		entries[0] = entry("level", ORCHARD_BB_TYPE_INT);
		orchard_bb_init(&bb, entries, 1);
		orchard_init(&tree, pool, 16, dim_leaves, 1, nullptr, clock_ms);
		orchard_set_blackboard(&tree, &bb);
		orchard_set_params(&tree, storage, 8);
		orchard_set_pvec(&tree, pv, 4);
		std::memset(pv, 0, sizeof(pv));
		dim_tree = &tree;
		catalog_doc = catalog_of(dim_model(16));
		catalog = {catalog_doc.data(), catalog_doc.size()};
		opts.catalog = &catalog;
	}

	void TearDown() override { orchard_clear(&tree); }

	/* defs: imports dim; entry level */
	int load(const C &defs)
	{
		body = A({A({A({I(0), T("level"), I(0)})}), A({T("dim")}), defs}).b;
		return orchard_load_cbor(&tree, body.data(), body.size(), &opts, &lerr);
	}

	int load_main(std::initializer_list<C> nodes) { return load(A({A({A({}), A(nodes)})})); }

	int load_vec(const Bytes &doc, uint32_t crc = 0)
	{
		return orchard_load_pvec_doc(&tree, doc.data(), doc.size(), crc, &lerr);
	}

	const char *msg() const { return lerr.msg != nullptr ? lerr.msg : ""; }

	orchard_bb_entry entries[1];
	orchard_blackboard bb;
	orchard_node pool[16];
	orchard_param storage[8];
	orchard_pv pv[4];
	orchard_tree tree;
	Bytes catalog_doc;
	orchard_catalog catalog;
	orchard_cbor_opts opts{};
	orchard_load_error lerr;
	Bytes body;
};

TEST_F(CborLearnTest, CatalogFixedPointParameters)
{
	EXPECT_EQ(orchard_catalog_check(&catalog, &tree, &lerr), ORCHARD_RC_OK) << msg();

	Bytes other = catalog_of(dim_model(8));
	orchard_catalog c8 = {other.data(), other.size()};
	EXPECT_EQ(orchard_catalog_check(&c8, &tree, &lerr), ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_STREQ(msg(), "parameter fraction bits differ from the leaf table");

	/* A float parameter without fraction bits does not fit the runtime */
	Bytes plain = catalog_of(dim_model(0));
	orchard_catalog c0 = {plain.data(), plain.size()};
	EXPECT_EQ(orchard_catalog_check(&c0, &tree, &lerr), ORCHARD_RC_BAD_ARGUMENT);
}

TEST_F(CborLearnTest, FixedPointLiteralsAreRealValues)
{
	ASSERT_EQ(load_main({A({SEQ, I(3)}), A({-1, I(0), M({{I(1), F(0.25f)}})}),
			     A({-1, I(0), M({{I(1), I(2)}})}), A({-1, I(0)})}),
		  ORCHARD_RC_OK)
		<< msg();
	EXPECT_EQ(orchard_node_param(&tree, &pool[1], 0), 16384);
	EXPECT_EQ(orchard_node_param(&tree, &pool[2], 0), 131072);
	EXPECT_EQ(orchard_node_param(&tree, &pool[3], 0), 32768); /* the default */
	/* An int parameter takes no float */
	EXPECT_EQ(load_main({A({-1, I(0), M({{I(2), F(1.5f)}})})}), ORCHARD_RC_BAD_ARGUMENT);
}

TEST_F(CborLearnTest, VectorReferences)
{
	orchard_pvec_set_int(&tree, 0, 3);
	orchard_pvec_set_float(&tree, 1, 0.75f);
	orchard_pvec_set_int(&tree, 2, 25);
	ASSERT_EQ(load_main({A({SEQ, I(2)}),
			     A({-1, I(0), M({{I(0), pvref(0)}, {I(1), pvref(1)}, {I(2), pvref(0)}})}),
			     A({WAIT, I(0), M({{I(0), pvref(2)}})})}),
		  ORCHARD_RC_OK)
		<< msg();
	EXPECT_EQ(orchard_pvec_need(&tree), 3u);
	orchard_set_fixed_step(&tree, 10);
	orchard_restart(&tree);
	EXPECT_EQ(orchard_tick(&tree), ORCHARD_RUNNING);
	EXPECT_EQ(dim_seen[0], 49152); /* 0.75 in Q16.16 */
	EXPECT_EQ(dim_seen[1], 3);
	EXPECT_EQ(orchard_tick(&tree), ORCHARD_RUNNING); /* t = 10 */
	EXPECT_EQ(orchard_tick(&tree), ORCHARD_RUNNING); /* t = 20 */
	EXPECT_EQ(orchard_tick(&tree), ORCHARD_SUCCESS); /* t = 30 >= 25 */
}

TEST_F(CborLearnTest, VectorBindingRules)
{
	EXPECT_EQ(load_main({A({WAIT, I(0), M({{I(0), pvref(4)}})})}), ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_STREQ(msg(), "parameter vector index out of range");
	/* Entries only: check's key, set's key */
	EXPECT_EQ(load_main({A({CHECK, I(0), M({{I(0), pvref(0)}, {I(1), I(1)}})})}),
		  ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_EQ(load_main({A({SET, I(0), M({{I(0), pvref(0)}, {I(1), I(1)}})})}),
		  ORCHARD_RC_BAD_ARGUMENT);
	/* set's value may read it */
	EXPECT_EQ(load_main({A({SET, I(0), M({{I(0), bbref(0)}, {I(1), pvref(0)}})})}),
		  ORCHARD_RC_OK)
		<< msg();
	/* Literal-only ports */
	EXPECT_EQ(load_main({A({PARALLEL, I(1), M({{I(0), pvref(0)}})}), A({ALWAYS, I(0)})}),
		  ORCHARD_RC_BAD_ARGUMENT);
#if ORCHARD_MATH
	EXPECT_EQ(load_main({A({26, I(0), M({{I(1), pvref(0)}, {I(2), I(1)}})})}),
		  ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_STREQ(msg(), "math operands cannot read the parameter vector");
#endif
	orchard_set_pvec(&tree, nullptr, 0);
	EXPECT_EQ(load_main({A({WAIT, I(0), M({{I(0), pvref(0)}})})}), ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_STREQ(msg(), "no parameter vector");
}

TEST_F(CborLearnTest, SubtreeInPortBoundToTheVector)
{
	orchard_pvec_set_int(&tree, 1, 40);
	/* defs[1]: ports [in int], a wait on port 0 */
	C defs = A({A({A({}), A({A({SUBTREE, I(0), M({{I(0), I(1)}, {I(1), M({{I(0), pvref(1)}})}})})})}),
		    A({A({A({I(0), I(0)})}), A({A({WAIT, I(0), M({{I(0), portref(0)}})})})})});
	ASSERT_EQ(load(defs), ORCHARD_RC_OK) << msg();
	EXPECT_EQ(orchard_pvec_need(&tree), 2u);
	orchard_set_fixed_step(&tree, 20);
	orchard_restart(&tree);
	EXPECT_EQ(orchard_tick(&tree), ORCHARD_RUNNING); /* t = 0 */
	EXPECT_EQ(orchard_tick(&tree), ORCHARD_RUNNING); /* t = 20 */
	EXPECT_EQ(orchard_tick(&tree), ORCHARD_SUCCESS); /* t = 40 */

	/* An out port cannot be */
	defs = A({A({A({}), A({A({SUBTREE, I(0), M({{I(0), I(1)}, {I(1), M({{I(0), pvref(1)}})}})})})}),
		  A({A({A({I(1), I(0)})}), A({A({ALWAYS, I(0)})})})});
	EXPECT_EQ(load(defs), ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_STREQ(msg(), "output port needs a blackboard entry");
}

TEST_F(CborLearnTest, NeedsKey7IsCheckedAgainstTheStorage)
{
	Bytes b = A({A({}), A({}), A({A({A({}), A({A({ALWAYS, I(0)})})})})}).b;
	C sections = A({A({I(static_cast<int64_t>(b.size())), I(orchard_crc32(0, b.data(), b.size()))})});
	Bytes doc = doc_of(M({{I(0), I(2)}, {I(1), I(1)}, {I(2), sections}, {I(4), M({{I(7), I(5)}})}}));
	orchard_doc_header h;

	doc.insert(doc.end(), b.begin(), b.end());
	ASSERT_EQ(orchard_doc_read_header(doc.data(), doc.size(), &h), ORCHARD_RC_OK);
	EXPECT_EQ(h.needs[7], 5u);
	EXPECT_EQ(orchard_load_doc(&tree, doc.data(), doc.size(), &opts, nullptr, &lerr),
		  ORCHARD_RC_TOO_LARGE);
	EXPECT_EQ(lerr.sec, 0);
}

TEST_F(CborLearnTest, VectorDocuments)
{
	ASSERT_EQ(load_main({A({WAIT, I(0), M({{I(0), pvref(2)}})})}), ORCHARD_RC_OK) << msg();
	uint32_t crc = orchard_crc32(0, body.data(), body.size());

	Bytes doc = doc_of(M({{I(0), I(3)}, {I(1), I(1)}, {I(2), A({I(5), F(0.5f), B(true)})},
			      {I(3), I(crc)}}));
	ASSERT_EQ(load_vec(doc, crc), ORCHARD_RC_OK) << msg();
	EXPECT_EQ(pv[0].type, ORCHARD_PV_INT);
	EXPECT_EQ(pv[0].v.i, 5);
	EXPECT_EQ(pv[1].type, ORCHARD_PV_FLOAT);
	EXPECT_FLOAT_EQ(pv[1].v.f, 0.5f);
	EXPECT_EQ(pv[2].v.i, 1);
	EXPECT_EQ(pv[3].v.i, 0);

	/* Tuned for another body */
	EXPECT_EQ(load_vec(doc, crc + 1), ORCHARD_RC_PVEC_MISMATCH);
	EXPECT_EQ(load_vec(doc, 0), ORCHARD_RC_OK); /* not checked */

	/* Errors leave the vector as it was */
	pv[0].v.i = 42;
	EXPECT_EQ(load_vec(doc_of(M({{I(0), I(3)}, {I(1), I(1)}, {I(2), A({I(1), I(2)})}}))),
		  ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_STREQ(msg(), "fewer values than the tree reads");
	EXPECT_EQ(load_vec(doc_of(M({{I(0), I(3)}, {I(1), I(1)},
				     {I(2), A({I(1), I(2), I(3), I(4), I(5)})}}))),
		  ORCHARD_RC_TOO_LARGE);
	EXPECT_EQ(load_vec(doc_of(M({{I(0), I(2)}, {I(1), I(1)}, {I(2), A({})}}))),
		  ORCHARD_RC_BAD_DOCUMENT);
	EXPECT_EQ(load_vec(doc_of(M({{I(0), I(3)}, {I(1), I(2)}, {I(2), A({})}}))),
		  ORCHARD_RC_BAD_VERSION);
	EXPECT_EQ(load_vec(doc_of(M({{I(0), I(3)}, {I(1), I(1)}, {I(2), A({T("x")})}}))),
		  ORCHARD_RC_MALFORMED);
	EXPECT_EQ(pv[0].v.i, 42);
	EXPECT_STREQ(orchard_rc_name(ORCHARD_RC_PVEC_MISMATCH), "pvec_mismatch");
}
TEST_F(CborLearnTest, VectorDocumentRoundTrip)
{
	orchard_pvec_set_int(&tree, 0, -300);
	orchard_pvec_set_float(&tree, 1, 0.5f);
	orchard_pvec_set_float(&tree, 2, 1.0e-5f); /* not exact in float16 */
	orchard_pvec_set_float(&tree, 3, 6.0e-8f); /* a float16 subnormal, 2^-24 */
	pv[3].v.f = 5.9604644775390625e-8f;
	uint8_t buf[64];
	size_t n = orchard_encode_pvec_doc(&tree, 0xDEADBEEFu, buf, sizeof(buf));

	ASSERT_LE(n, sizeof(buf));
	Bytes doc(buf, buf + n);
	Bytes want = doc_of(M({{I(0), I(3)}, {I(1), I(1)},
			       {I(2), A({I(-300), C(Bytes{0xF9, 0x38, 0x00}), F(1.0e-5f),
					 C(Bytes{0xF9, 0x00, 0x01})})},
			       {I(3), I(0xDEADBEEF)}}));
	EXPECT_EQ(doc, want);

	std::memset(pv, 0, sizeof(pv));
	ASSERT_EQ(load_vec(doc, 0xDEADBEEFu), ORCHARD_RC_OK) << msg();
	EXPECT_EQ(pv[0].v.i, -300);
	EXPECT_FLOAT_EQ(pv[1].v.f, 0.5f);
	EXPECT_FLOAT_EQ(pv[2].v.f, 1.0e-5f);
	EXPECT_FLOAT_EQ(pv[3].v.f, 5.9604644775390625e-8f);
	EXPECT_EQ(orchard_check_pvec_doc(doc.data(), doc.size(), 4, 5, 0, &lerr),
		  ORCHARD_RC_BAD_ARGUMENT);
	EXPECT_EQ(orchard_check_pvec_doc(doc.data(), doc.size(), 3, 0, 0, &lerr),
		  ORCHARD_RC_TOO_LARGE);
	/* Too small a buffer: the size it needs */
	EXPECT_EQ(orchard_encode_pvec_doc(&tree, 0xDEADBEEFu, buf, 4), n);
}

#endif /* ORCHARD_PVEC */

#else /* !(ORCHARD_BLACKBOARD && ORCHARD_DEMAND) */

/* Without the blackboard: trees without entries load, the rest is refused */
using CborMinimalTest = OrchardTest;

TEST_F(CborMinimalTest, Crc32IsZlibs)
{
	EXPECT_EQ(orchard_crc32(0, "123456789", 9), 0xCBF43926u);
}

TEST_F(CborMinimalTest, DecodesTheHeader)
{
	Bytes doc = read_file("tree-ids.obt");
	orchard_doc_header h;

	ASSERT_EQ(orchard_doc_read_header(doc.data(), doc.size(), &h), ORCHARD_RC_OK);
	EXPECT_EQ(h.type, 2u);
	EXPECT_EQ(h.needs[0], 27u);
}

TEST_F(CborMinimalTest, LoadsATreeWithoutEntries)
{
	Bytes b = A({A({}), A({T("led_on"), T("button")}),
		     A({A({A({}), A({A({SEQ, I(2)}), A({-2, I(0), M({{I(0), I(1)}})}),
				   A({-1, I(0), M({{I(0), I(3)}})})})})})}).b;
	orchard_load_error lerr;

	ASSERT_EQ(orchard_load_cbor(&tree, b.data(), b.size(), nullptr, &lerr), ORCHARD_RC_OK)
		<< (lerr.msg ? lerr.msg : "");
	EXPECT_EQ(orchard_node_count(&tree), 3u);
	EXPECT_STREQ(orchard_node_leaf_name(node(2)), "led_on");
	EXPECT_EQ(node(2)->arg, 3);
}

TEST_F(CborMinimalTest, RefusesEntriesAndTheirBuiltins)
{
	Bytes doc = read_file("tree-names.obt");
	orchard_load_error lerr;

	EXPECT_EQ(orchard_load_doc(&tree, doc.data(), doc.size(), nullptr, nullptr, &lerr),
		  ORCHARD_RC_UNKNOWN_ENTRY);
	for (int code : {SWITCH, SCOPE, SET, CHECK}) {
		Bytes b = A({A({}), A({}), A({A({A({}), A({A({code, I(0)})})})})}).b;

		EXPECT_EQ(orchard_load_cbor(&tree, b.data(), b.size(), nullptr, &lerr),
			  ORCHARD_RC_UNKNOWN_MODEL)
			<< "code " << code;
	}
}
#endif

} // namespace
} // namespace orchard_test
