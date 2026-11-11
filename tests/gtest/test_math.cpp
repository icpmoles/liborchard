/*
 * SPDX-License-Identifier: MIT
 *
 * math and math_condition nodes: JSON, the builder, ticking and the labels.
 * The tree document side is in test_cbor.cpp (MathNodes).
 */

#include <cmath>
#include <cstring>
#include <string>

#include <orchard/orchard.h>
#include <orchard/orchard_blackboard.h>
#include <orchard/orchard_build.h>
#include <orchard/orchard_json.h>
#include <orchard/orchard_report.h>

#include "fixture.h"

#if ORCHARD_MATH

namespace orchard_test {
namespace {

orchard_bb_entry entry(const char *name, uint8_t type)
{
	orchard_bb_entry e{};
	e.name = name;
	e.type = type;
	return e;
}

class MathTest : public ::testing::Test {
protected:
	enum { X, Y, F, FLAG, OUT, OUTF, OUTB };

	void SetUp() override
	{
		std::memset(&err, 0, sizeof(err));
		orchard_init(&tree, pool, 16, nullptr, 0, nullptr, clock_ms);
		entries[X] = entry("x", ORCHARD_BB_TYPE_INT);
		entries[Y] = entry("y", ORCHARD_BB_TYPE_INT);
		entries[F] = entry("f", ORCHARD_BB_TYPE_FLOAT);
		entries[FLAG] = entry("flag", ORCHARD_BB_TYPE_BOOL);
		entries[OUT] = entry("out", ORCHARD_BB_TYPE_INT);
		entries[OUTF] = entry("outf", ORCHARD_BB_TYPE_FLOAT);
		entries[OUTB] = entry("outb", ORCHARD_BB_TYPE_BOOL);
		orchard_bb_init(&bb, entries, 7);
		orchard_set_blackboard(&tree, &bb);
	}

	void TearDown() override { orchard_clear(&tree); }

	int load(const std::string &json)
	{
		return orchard_load_json(&tree, json.data(), json.size(), &err);
	}

	/* {"root": node}, loaded and ticked once */
	orchard_status run(const std::string &node)
	{
		EXPECT_EQ(load("{\"root\": " + node + "}"), 0) << err.msg << " at " << err.line << ":" << err.col;
		return orchard_tick(&tree);
	}

	std::string label() const
	{
		char buf[96];

		orchard_node_label(&tree, tree.root, buf, sizeof(buf));
		return buf;
	}

	int32_t out() { return orchard_bb_get_int(&bb, OUT); }
	float outf() { return orchard_bb_get_float(&bb, OUTF); }

	orchard_node pool[16];
	orchard_tree tree;
	orchard_bb_entry entries[7];
	orchard_blackboard bb;
	orchard_json_error err;
};

std::string math(const char *op, const char *a, const char *b, const char *out = "{out}")
{
	std::string s = std::string("{\"type\": \"math\", \"op\": \"") + op + "\", \"a\": " + a;
	if (b != nullptr) {
		s += std::string(", \"b\": ") + b;
	}
	return s + ", \"out\": \"" + out + "\"}";
}

TEST_F(MathTest, IntegerOps)
{
	orchard_bb_set_int(&bb, X, 7);
	EXPECT_EQ(run(math("+", "\"{x}\"", "3")), ORCHARD_SUCCESS);
	EXPECT_EQ(out(), 10);
	EXPECT_EQ(label(), "math {out} = {x} + 3");
	run(math("-", "\"{x}\"", "10"));
	EXPECT_EQ(out(), -3);
	run(math("*", "\"{x}\"", "-6"));
	EXPECT_EQ(out(), -42);
	run(math("/", "\"{x}\"", "2"));
	EXPECT_EQ(out(), 3) << "integer division truncates";
	run(math("/", "-7", "2"));
	EXPECT_EQ(out(), -3);
	run(math("%", "-7", "2"));
	EXPECT_EQ(out(), -1) << "the sign of a";
	run(math("min", "\"{x}\"", "5"));
	EXPECT_EQ(out(), 5);
	EXPECT_EQ(label(), "math {out} = min({x}, 5)");
	run(math("max", "\"{x}\"", "5"));
	EXPECT_EQ(out(), 7);
	run(math("neg", "\"{x}\"", nullptr));
	EXPECT_EQ(out(), -7);
	EXPECT_EQ(label(), "math {out} = neg({x})");
	run(math("abs", "-4", nullptr));
	EXPECT_EQ(out(), 4);
	run(math("round", "\"{x}\"", nullptr));
	EXPECT_EQ(out(), 7) << "ints are left as they are";
}

TEST_F(MathTest, SaturatesAndRefusesDivisionByZero)
{
	orchard_bb_set_int(&bb, X, INT32_MAX);
	run(math("+", "\"{x}\"", "1"));
	EXPECT_EQ(out(), INT32_MAX);
	run(math("*", "-2147483648", "2"));
	EXPECT_EQ(out(), INT32_MIN);
	run(math("neg", "-2147483648", nullptr));
	EXPECT_EQ(out(), INT32_MAX);

	orchard_bb_set_int(&bb, OUT, 99);
	orchard_bb_set_int(&bb, Y, 0);
	EXPECT_EQ(run(math("/", "\"{x}\"", "\"{y}\"")), ORCHARD_FAILURE);
	EXPECT_EQ(out(), 99) << "out is left as it was";
	EXPECT_EQ(run(math("%", "1", "0")), ORCHARD_FAILURE);
}

TEST_F(MathTest, FloatOps)
{
	orchard_bb_set_int(&bb, X, 7);
	/* A float literal makes the node float; out is an int: rounded */
	run(math("*", "\"{x}\"", "0.5"));
	EXPECT_EQ(out(), 4) << "3.5 rounds away from zero";
	EXPECT_EQ(label(), "math {out} = {x} * 0.5");
	/* A float out makes it float too: no integer division */
	run(math("/", "\"{x}\"", "2", "{outf}"));
	EXPECT_FLOAT_EQ(outf(), 3.5f);
	EXPECT_EQ(label(), "math {outf} = {x} / 2.0");
	/* A float entry */
	orchard_bb_set_float(&bb, F, 1.25f);
	run(math("+", "\"{f}\"", "1", "{outf}"));
	EXPECT_FLOAT_EQ(outf(), 2.25f);
	run(math("sqrt", "2.25", nullptr, "{outf}"));
	EXPECT_FLOAT_EQ(outf(), 1.5f);
	run(math("floor", "-2.5", nullptr));
	EXPECT_EQ(out(), -3);
	run(math("ceil", "-2.5", nullptr));
	EXPECT_EQ(out(), -2);
	run(math("round", "-2.5", nullptr));
	EXPECT_EQ(out(), -3);

	/* Not a finite number: FAILURE, out untouched */
	orchard_bb_set_float(&bb, OUTF, 9.0f);
	EXPECT_EQ(run(math("sqrt", "-1", nullptr, "{outf}")), ORCHARD_FAILURE);
	EXPECT_EQ(run(math("/", "1.0", "0", "{outf}")), ORCHARD_FAILURE);
	EXPECT_FLOAT_EQ(outf(), 9.0f);
	/* Beyond an int32: saturated */
	run(math("*", "1e10", "1"));
	EXPECT_EQ(out(), INT32_MAX);
}

#if ORCHARD_MATH_FUNCTIONS
TEST_F(MathTest, FunctionOps)
{
	orchard_bb_set_float(&bb, F, 1.25f);
	run(math("atan2", "1", "1", "{outf}"));
	EXPECT_NEAR(outf(), 0.7853982f, 1e-6f);
	run(math("hypot", "3", "4"));
	EXPECT_EQ(out(), 5);
	run(math("pow", "2", "10"));
	EXPECT_EQ(out(), 1024);
	run(math("sin", "\"{f}\"", nullptr, "{outf}"));
	EXPECT_NEAR(outf(), std::sin(1.25f), 1e-6f);
	EXPECT_EQ(label(), "math {outf} = sin({f})");
	run(math("ln", "1", nullptr, "{outf}"));
	EXPECT_FLOAT_EQ(outf(), 0.0f);
	run(math("exp", "1", nullptr, "{outf}"));
	EXPECT_NEAR(outf(), 2.7182817f, 1e-6f);
	run(math("log10", "1e3", nullptr));
	EXPECT_EQ(out(), 3);
	run(math("cos", "0", nullptr, "{outb}"));
	EXPECT_TRUE(orchard_bb_get_bool(&bb, OUTB));
	orchard_bb_set_float(&bb, OUTF, 9.0f);
	EXPECT_EQ(run(math("ln", "0", nullptr, "{outf}")), ORCHARD_FAILURE);
	EXPECT_FLOAT_EQ(outf(), 9.0f);
	run(math("pow", "10", "12"));
	EXPECT_EQ(out(), INT32_MAX);
}
#else
TEST_F(MathTest, FunctionOpsAreLeftOut)
{
	std::string json = "{\"root\": " + math("sin", "1", nullptr, "{outf}") + "}";
	EXPECT_NE(load(json), 0);
	EXPECT_STREQ(err.msg, "unknown math op");
}
#endif

TEST_F(MathTest, ReadsEntriesOnEveryTick)
{
	orchard_bb_set_int(&bb, X, 1);
	run(math("+", "\"{x}\"", "\"{x}\""));
	EXPECT_EQ(out(), 2);
	orchard_bb_set_int(&bb, X, 20);
	orchard_tick(&tree);
	EXPECT_EQ(out(), 40);
	/* bool entries are 0 and 1 */
	orchard_bb_set_bool(&bb, FLAG, true);
	run(math("+", "\"{flag}\"", "true"));
	EXPECT_EQ(out(), 2);
}

TEST_F(MathTest, Condition)
{
	orchard_bb_set_int(&bb, X, 4);
	const char *tree_lt = "{\"type\": \"math_condition\", \"op\": \"<\", \"a\": \"{x}\", \"b\": 5}";
	EXPECT_EQ(run(tree_lt), ORCHARD_SUCCESS);
	EXPECT_EQ(label(), "math_condition {x} < 5");
	orchard_bb_set_int(&bb, X, 5);
	EXPECT_EQ(orchard_tick(&tree), ORCHARD_FAILURE);
	EXPECT_EQ(run("{\"type\": \"math_condition\", \"a\": 3, \"b\": \"{x}\"}"), ORCHARD_FAILURE)
		<< "== by default";
	EXPECT_EQ(run("{\"type\": \"math_condition\", \"op\": \">=\", \"a\": \"{x}\", \"b\": \"{x}\"}"),
		  ORCHARD_SUCCESS);
	EXPECT_EQ(run("{\"type\": \"math_condition\", \"op\": \"!=\", \"a\": 1, \"b\": 2}"),
		  ORCHARD_SUCCESS);
}

TEST_F(MathTest, JsonErrors)
{
	struct {
		const char *node;
		const char *msg;
	} bad[] = {
		{"{\"type\": \"math\", \"op\": \"neg\", \"a\": 1, \"b\": 2, \"out\": \"{out}\"}",
		 "this math op takes no \"b\""},
		{"{\"type\": \"math\", \"op\": \"+\", \"a\": 1, \"out\": \"{out}\"}",
		 "this math op needs \"b\""},
		{"{\"type\": \"math\", \"op\": \"cube\", \"a\": 1, \"out\": \"{out}\"}",
		 "unknown math op"},
		{"{\"type\": \"math\", \"op\": \"+\", \"a\": 1, \"b\": 2}", "math needs \"a\" and an \"out\""},
		{"{\"type\": \"math\", \"op\": \"+\", \"b\": 2, \"out\": \"{out}\"}", "math needs \"a\""},
		{"{\"type\": \"math_condition\", \"a\": 1.5, \"b\": 2}", "math_condition compares integers"},
		{"{\"type\": \"math_condition\", \"a\": \"{f}\", \"b\": 2}",
		 "math_condition compares integers"},
		{"{\"type\": \"math_condition\", \"op\": \"+\", \"a\": 1, \"b\": 2}", "unknown op"},
		{"{\"type\": \"wait\", \"ms\": 1, \"a\": 2}", "only math and math_condition have \"a\" and \"b\""},
		{"{\"type\": \"math\", \"a\": \"text\", \"b\": 1, \"out\": \"{out}\"}",
		 "expected a number or \"{name}\""},
	};
	for (const auto &t : bad) {
		std::string json = std::string("{\"root\": ") + t.node + "}";
		EXPECT_NE(load(json), 0) << t.node;
		EXPECT_STREQ(err.msg, t.msg) << t.node;
	}
}

TEST_F(MathTest, Builder)
{
	orchard_builder b;
	orchard_node *mul, *cond, *seq;

	orchard_bb_set_int(&bb, X, 6);
	orchard_build_begin(&b, &tree);
	mul = orchard_new_math(&b, ORCHARD_MATH_MUL, "out", 0, 0);
	mul = orchard_bind_operand(&b, mul, 0, "x");
	mul = orchard_with_float_operand(&b, mul, 1, 1.5f);
	cond = orchard_new_math_condition(&b, ORCHARD_OP_GT, 0, 8);
	cond = orchard_bind_operand(&b, cond, 0, "out");
	seq = orchard_new_composite(&b, ORCHARD_SEQUENCE, mul, cond, nullptr);
	ASSERT_EQ(orchard_build_end(&b, seq), 0) << b.err;
	EXPECT_EQ(orchard_tick(&tree), ORCHARD_SUCCESS);
	EXPECT_EQ(out(), 9);

	/* Errors */
	orchard_build_begin(&b, &tree);
	EXPECT_EQ(orchard_with_float_operand(&b, orchard_new_math_condition(&b, ORCHARD_OP_EQ, 1, 2),
					     1, 0.5f),
		  nullptr);
	EXPECT_STREQ(b.err, "math_condition compares integers");
	orchard_build_begin(&b, &tree);
	EXPECT_EQ(orchard_bind_operand(&b, orchard_new_math(&b, ORCHARD_MATH_NEG, "outf", 0, 0), 1,
				       "x"),
		  nullptr);
	EXPECT_STREQ(b.err, "node has no such operand");
	orchard_build_begin(&b, &tree);
	EXPECT_EQ(orchard_new_math(&b, static_cast<orchard_math_op>(12), "out", 0, 0), nullptr);
	EXPECT_STREQ(b.err, "unknown math op");
}

} // namespace
} // namespace orchard_test

#endif /* ORCHARD_MATH */
