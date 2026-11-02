/*
 * SPDX-License-Identifier: MIT
 *
 * The JSON loader: what it accepts, and the message and position of every
 * error in the table of docs/50_tree_format.md.
 */

#include <climits>
#include <string>

#include "fixture.h"

namespace orchard_test {
namespace {

using JsonTest = OrchardTest;

TEST_F(JsonTest, LoadsTheExampleTree)
{
	load(R"({
	  "comment": "Same tree as the examples, shortened",
	  "root": {"type": "reactive_fallback", "children": [
	    {"type": "reactive_sequence", "children": [
	      {"type": "condition", "name": "button", "arg": 0},
	      {"type": "action", "name": "led_on", "arg": 1}]},
	    {"type": "action", "name": "led_off", "arg": 1}]}})");
	EXPECT_EQ(orchard_node_count(&tree), 5u);
	EXPECT_STREQ(orchard_node_type_name(node(0)), "reactive_fallback");
	EXPECT_STREQ(orchard_node_type_name(node(2)), "condition");
	EXPECT_STREQ(orchard_node_leaf_name(node(3)), "led_on");
	EXPECT_EQ(node(3)->arg, 1);
}

TEST_F(JsonTest, KeysInAnyOrderAndUnknownKeysIgnored)
{
	load(R"({"version": 2, "extra": [1, {"a": [true, null, -3.5e2]}, "s"],
	  "root": {"children": [{"arg": 4, "name": "led_on", "type": "action"}],
	           "comment": {"nested": ["anything"]}, "status": ["running"],
	           "type": "sequence"}})");
	EXPECT_EQ(orchard_node_count(&tree), 2u);
	EXPECT_EQ(node(1)->arg, 4);
}

TEST_F(JsonTest, ArgDefaultsToZero)
{
	load(R"({"root": {"type": "action", "name": "led_on"}})");
	EXPECT_EQ(node(0)->arg, 0);
}

TEST_F(JsonTest, ConditionIsReportedAsCondition)
{
	load(R"({"root": {"type": "sequence", "children": [
		{"type": "condition", "name": "button"}, {"type": "action", "name": "count"}]}})");
	EXPECT_STREQ(orchard_node_type_name(node(1)), "condition");
	EXPECT_STREQ(orchard_node_type_name(node(2)), "action");
}

TEST_F(JsonTest, AcceptsTheWholeInt32Range)
{
	load(R"({"root": {"type": "sequence", "children": [
		{"type": "action", "name": "count", "arg": 2147483647},
		{"type": "action", "name": "count", "arg": -2147483648}]}})");
	EXPECT_EQ(node(1)->arg, INT32_MAX);
	EXPECT_EQ(node(2)->arg, INT32_MIN);
}

TEST_F(JsonTest, ReadsOnlyLenBytes)
{
	const std::string json = R"({"root": {"type": "action", "name": "count"}}garbage)";
	ASSERT_EQ(orchard_load_json(&tree, json.data(), json.size() - 7, &err), 0) << err.msg;
}

TEST_F(JsonTest, AcceptsATrailingNul)
{
	const char json[] = R"({"root": {"type": "action", "name": "count"}})";
	/* sizeof includes the NUL, as when the file is compiled into the image */
	ASSERT_EQ(orchard_load_json(&tree, json, sizeof(json), &err), 0) << err.msg;
}

TEST_F(JsonTest, ReloadReplacesTheTree)
{
	load(R"({"root": {"type": "action", "name": "running"}})");
	tick();
	const uint32_t gen = tree.gen;

	load(R"({"root": {"type": "sequence", "children": [
		{"type": "action", "name": "count"}, {"type": "action", "name": "count"}]}})");
	EXPECT_EQ(orchard_node_count(&tree), 3u);
	EXPECT_EQ(tree.ticks, 0u);
	EXPECT_NE(tree.gen, gen);
}

TEST_F(JsonTest, ErrorLeavesTheTreeEmpty)
{
	load(R"({"root": {"type": "action", "name": "count"}})");
	const uint32_t gen = tree.gen;
	const char bad[] = R"({"root": {"type": "nope"}})";

	ASSERT_EQ(orchard_load_json(&tree, bad, sizeof(bad) - 1, &err), -1);
	EXPECT_EQ(tree.root, nullptr);
	EXPECT_EQ(orchard_node_count(&tree), 0u);
	EXPECT_NE(tree.gen, gen);
	EXPECT_EQ(orchard_tick(&tree), ORCHARD_FAILURE);
	EXPECT_EQ(io.calls, 0);
}

TEST_F(JsonTest, NullErrorPointerIsAllowed)
{
	const char bad[] = "{";
	EXPECT_EQ(orchard_load_json(&tree, bad, 1, nullptr), -1);
}

TEST_F(JsonTest, PoolExhausted)
{
	orchard_node small[2];
	orchard_init(&tree, small, 2, leaves, num_leaves, &io, clock_ms);
	const char json[] = R"({"root": {"type": "sequence", "children": [
		{"type": "action", "name": "count"}, {"type": "action", "name": "count"}]}})";

	ASSERT_EQ(orchard_load_json(&tree, json, sizeof(json) - 1, &err), -1);
	EXPECT_STREQ(err.msg, "node pool exhausted");
}

TEST_F(JsonTest, NestingTooDeep)
{
	std::string deep(ORCHARD_JSON_MAX_DEPTH, '[');
	std::string json = R"({"x": )" + deep + std::string(ORCHARD_JSON_MAX_DEPTH, ']') +
			   R"(, "root": {"type": "action", "name": "count"}})";

	/* The document object is one level, so MAX_DEPTH arrays inside are one too many */
	ASSERT_EQ(orchard_load_json(&tree, json.data(), json.size(), &err), -1);
	EXPECT_STREQ(err.msg, "nesting too deep");

	json = R"({"x": )" + deep.substr(1) + std::string(ORCHARD_JSON_MAX_DEPTH - 1, ']') +
	       R"(, "root": {"type": "action", "name": "count"}})";
	EXPECT_EQ(orchard_load_json(&tree, json.data(), json.size(), &err), 0) << err.msg;
}

/*
 * Each error: the document, the message, and the text the position points at.
 * `at` must be the first occurrence in the document; `skip` moves the expected
 * position past the start of `at`.
 */
struct ErrorCase {
	const char *name;
	const char *json;
	const char *msg;
	const char *at;
	size_t skip;
};

class JsonErrorTest : public OrchardTest, public ::testing::WithParamInterface<ErrorCase> {};

TEST_P(JsonErrorTest, MessageAndPosition)
{
	const ErrorCase &c = GetParam();
	const std::string json = c.json;
	const size_t at = json.find(c.at);
	ASSERT_NE(at, std::string::npos) << "bad test case: '" << c.at << "' not in the document";

	unsigned line = 1, col = 1;
	for (size_t i = 0; i < at + c.skip; i++) {
		if (json[i] == '\n') {
			line++;
			col = 1;
		} else {
			col++;
		}
	}

	ASSERT_EQ(orchard_load_json(&tree, json.data(), json.size(), &err), -1);
	EXPECT_STREQ(err.msg, c.msg);
	EXPECT_EQ(err.line, line);
	EXPECT_EQ(err.col, col);
	EXPECT_EQ(tree.root, nullptr);
}

const ErrorCase error_cases[] = {
	{"UnknownNodeType", R"({"root": {"type": "bogus"}})", "unknown node type", "bogus", 0},
	{"UnknownLeafName", R"({"root": {"type": "action", "name": "nope"}})",
	 "unknown leaf name", "nope", 0},
	{"NameComparedByteForByte", R"({"root": {"type": "action", "name": "count "}})",
	 "unknown leaf name", "count ", 0},
	{"NodeWithoutType", R"({"root": {"name": "count"}})", "node needs a \"type\"",
	 "{\"name\"", 0},
	{"LeafWithoutName", R"({"root": {"type": "action", "arg": 1}})",
	 "leaf needs a \"name\"", "{\"type\"", 0},
	{"CompositeWithoutChildren", R"({"root": {"type": "sequence"}})",
	 "composite node needs children", "{\"type\"", 0},
	{"CompositeWithEmptyChildren", R"({"root": {"type": "fallback", "children": []}})",
	 "composite node needs children", "{\"type\"", 0},
	{"InvertWithTwoChildren",
	 R"({"root": {"type": "invert", "children": [
	   {"type": "action", "name": "count"}, {"type": "action", "name": "count"}]}})",
	 "invert needs exactly one child", "{\"type\": \"invert\"", 0},
	{"NegativeWait", R"({"root": {"type": "wait", "ms": -5}})", "wait needs \"ms\" >= 0",
	 "{\"type\"", 0},
	{"Fraction", R"({"root": {"type": "action", "name": "count", "arg": 1.5}})",
	 "expected integer, not a fraction", ".5", 0},
	{"Exponent", R"({"root": {"type": "wait", "ms": 1e3}})",
	 "expected integer, not a fraction", "e3", 0},
	{"IntegerTooLarge", R"({"root": {"type": "action", "name": "count", "arg": 2147483648}})",
	 "integer out of range", "2147483648", 9},
	{"IntegerTooSmall", R"({"root": {"type": "action", "name": "count", "arg": -2147483649}})",
	 "integer out of range", "2147483649", 9},
	{"StringForInteger", R"({"root": {"type": "action", "name": "count", "arg": "1"}})",
	 "expected integer", "\"1\"", 0},
	{"MissingRoot", R"({"comment": "no tree here"})", "missing \"root\"", "{", 0},
	{"DuplicateRoot",
	 R"({"root": {"type": "action", "name": "count"}, "root": {"type": "wait"}})",
	 "duplicate \"root\"", ", \"root\":", 9},
	{"TrailingData", R"({"root": {"type": "action", "name": "count"}} x)",
	 "trailing data after document", "x", 0},
	{"RootNotAnObject", R"({"root": 5})", "expected node object", "5", 0},
	{"EmptyInput", "", "expected '{'", "", 0},
	{"UnterminatedString", R"({"root": {"type": "action)", "unterminated string",
	 "action", 6},
	{"MissingColon", R"({"root" {"type": "wait"}})", "expected ':'", "{\"type\"", 0},
	{"ErrorOnALaterLine", "{\n  \"root\": {\n    \"type\": \"sequence\",\n"
	 "    \"children\": [{\"type\": \"blink\"}]\n  }\n}",
	 "unknown node type", "blink", 0},
#if !ORCHARD_BLACKBOARD
	/* Built without the blackboard (scripts/run-tests.sh: build/tests-minimal) */
	{"SetWithoutBlackboard", R"({"root": {"type": "set", "key": "{x}", "value": 1}})",
	 "unknown node type", "set", 0},
	{"OutWithoutBlackboard",
	 R"({"root": {"type": "action", "name": "count", "out": "{x}"}})", "no blackboard",
	 "\"{x}\"", 0},
	{"EntryWithoutBlackboard", R"({"root": {"type": "wait", "ms": "{period}"}})",
	 "no blackboard", "period", 0},
#endif
#if !ORCHARD_DEMAND
	{"ScopeWithoutDemands", R"({"root": {"type": "scope", "resource": "{x}"}})",
	 "unknown node type", "scope", 0},
#endif
#if !ORCHARD_JSON_SUBTREES
	/* Built without subtrees: "trees" and "main" are unknown keys, so no "root" */
	{"SubtreeWithoutSubtrees", R"({"root": {"type": "subtree", "id": "x"}})",
	 "unknown node type", "subtree", 0},
	{"MainWithoutSubtrees", R"({"main": "x", "trees": {"x": {"root": {"type": "wait"}}}})",
	 "missing \"root\"", "{", 0},
#endif
};

INSTANTIATE_TEST_SUITE_P(Errors, JsonErrorTest, ::testing::ValuesIn(error_cases),
			 [](const ::testing::TestParamInfo<ErrorCase> &info) {
				 return std::string(info.param.name);
			 });

} // namespace
} // namespace orchard_test
