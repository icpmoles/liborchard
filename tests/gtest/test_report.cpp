/*
 * SPDX-License-Identifier: MIT
 *
 * orchard_report.h: visiting, names and the text printout.
 */

#include <string>
#include <vector>

#include <orchard/orchard_build.h>

#include "fixture.h"

namespace orchard_test {
namespace {

using ReportTest = OrchardTest;

std::vector<std::string> print(const orchard_tree &tree)
{
	std::vector<std::string> lines;

	orchard_print(
		&tree,
		[](void *ctx, const char *line) {
			static_cast<std::vector<std::string> *>(ctx)->push_back(line);
		},
		&lines);
	return lines;
}

TEST_F(ReportTest, VisitIsPreOrderWithDepth)
{
	load(R"({"root": {"type": "sequence", "children": [
		{"type": "invert", "children": [{"type": "action", "name": "count"}]},
		{"type": "wait", "ms": 1}]}})");

	std::vector<std::pair<size_t, unsigned>> seen;
	orchard_visit(
		&tree,
		[](void *ctx, const orchard_node *, size_t index, unsigned int depth) {
			static_cast<std::vector<std::pair<size_t, unsigned>> *>(ctx)->push_back(
				{index, depth});
		},
		&seen);
	EXPECT_EQ(seen, (std::vector<std::pair<size_t, unsigned>>{{0, 0}, {1, 1}, {2, 2}, {3, 1}}));
}

TEST_F(ReportTest, VisitOfAnEmptyTreeCallsNothing)
{
	int calls = 0;
	orchard_visit(
		&tree, [](void *ctx, const orchard_node *, size_t, unsigned int) { ++*static_cast<int *>(ctx); },
		&calls);
	EXPECT_EQ(calls, 0);
}

TEST_F(ReportTest, Names)
{
	EXPECT_STREQ(orchard_status_name(ORCHARD_SUCCESS), "SUCCESS");
	EXPECT_STREQ(orchard_status_name(ORCHARD_FAILURE), "FAILURE");
	EXPECT_STREQ(orchard_status_name(ORCHARD_RUNNING), "RUNNING");
	EXPECT_STREQ(orchard_status_name(ORCHARD_IDLE), "IDLE");

	load(R"({"root": {"type": "reactive_fallback", "children": [
		{"type": "sequence", "children": [{"type": "wait", "ms": 7}]},
		{"type": "fallback", "children": [{"type": "condition", "name": "button", "arg": 2}]},
		{"type": "reactive_sequence", "children": [{"type": "invert", "children": [
			{"type": "action", "name": "led_on", "arg": 4}]}]}]}})");

	std::vector<std::string> types;
	for (const orchard_node *n : nodes()) {
		types.push_back(orchard_node_type_name(n));
	}
	EXPECT_EQ(types, (std::vector<std::string>{"reactive_fallback", "sequence", "wait",
						   "fallback", "condition", "reactive_sequence",
						   "invert", "action"}));

	EXPECT_EQ(orchard_node_leaf_name(node(0)), nullptr);
	EXPECT_EQ(orchard_node_leaf_name(node(2)), nullptr);
	EXPECT_STREQ(orchard_node_leaf_name(node(4)), "button");
	EXPECT_FALSE(orchard_node_has_arg(node(1)));
	EXPECT_TRUE(orchard_node_has_arg(node(2)));
	EXPECT_TRUE(orchard_node_has_arg(node(7)));
}

TEST_F(ReportTest, PrintShowsStatusTickedAndIndent)
{
	load(R"({"root": {"type": "reactive_sequence", "children": [
		{"type": "condition", "name": "button", "arg": 0},
		{"type": "sequence", "children": [
			{"type": "action", "name": "led_on", "arg": 1},
			{"type": "wait", "ms": 100},
			{"type": "action", "name": "led_off", "arg": 1}]}]}})");

	EXPECT_EQ(print(tree), (std::vector<std::string>{
				       "  IDLE    reactive_sequence",
				       "  IDLE      condition button 0",
				       "  IDLE      sequence",
				       "  IDLE        action led_on 1",
				       "  IDLE        wait 100ms",
				       "  IDLE        action led_off 1",
			       }));

	io.button[0] = true;
	tick();
	EXPECT_EQ(print(tree), (std::vector<std::string>{
				       "* RUNNING reactive_sequence",
				       "* SUCCESS   condition button 0",
				       "* RUNNING   sequence",
				       "* SUCCESS     action led_on 1",
				       "* RUNNING     wait 100ms",
				       "  IDLE        action led_off 1",
			       }));
}

TEST_F(ReportTest, PrintCapsTheIndent)
{
	/*
	 * 20 levels of invert: the indent stops growing at 16 levels. Built in C,
	 * since a tree level takes two levels of JSON nesting and the loader stops
	 * at ORCHARD_JSON_MAX_DEPTH.
	 */
	orchard_builder b;
	orchard_build_begin(&b, &tree);
	orchard_node *n = orchard_new_action(&b, "count", 0);
	for (int i = 0; i < 20; i++) {
		n = orchard_new_invert(&b, n);
	}
	ASSERT_EQ(orchard_build_end(&b, n), 0) << b.err;

	const std::vector<std::string> lines = print(tree);
	ASSERT_EQ(lines.size(), 21u);
	EXPECT_EQ(lines[16], lines[17]);
	EXPECT_EQ(lines[20], "  IDLE    " + std::string(32, ' ') + "action count 0");
}

} // namespace
} // namespace orchard_test
