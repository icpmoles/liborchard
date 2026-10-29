/*
 * SPDX-License-Identifier: MIT
 *
 * Building trees with orchard_build.h: the result, and every error.
 */

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <orchard/orchard_build.h>

#include "example_tree.h"
#include "fixture.h"

namespace orchard_test {
namespace {

class BuildTest : public OrchardTest {
protected:
	/* Build, expect failure with msg, and expect the tree to be left empty */
	void expect_error(orchard_node *root, const char *msg)
	{
		EXPECT_EQ(orchard_build_end(&b, root), -1);
		ASSERT_NE(b.err, nullptr);
		EXPECT_STREQ(b.err, msg);
		EXPECT_EQ(tree.root, nullptr);
		EXPECT_EQ(orchard_node_count(&tree), 0u);
	}

	orchard_builder b;
};

/* One line per node in pre-order: depth, type, leaf name and arg */
std::vector<std::string> describe(const orchard_tree &tree)
{
	std::vector<std::string> out;

	orchard_visit(
		&tree,
		[](void *ctx, const orchard_node *n, size_t, unsigned int depth) {
			std::ostringstream line;
			const char *leaf = orchard_node_leaf_name(n);

			line << depth << ' ' << orchard_node_type_name(n);
			if (leaf != nullptr) {
				line << ' ' << leaf;
			}
			if (orchard_node_has_arg(n)) {
				line << ' ' << n->arg;
			}
			static_cast<std::vector<std::string> *>(ctx)->push_back(line.str());
		},
		&out);
	return out;
}

TEST_F(BuildTest, BuildsAWorkingTree)
{
	orchard_build_begin(&b, &tree);
	orchard_node *root = orchard_new_sequence(
		&b, orchard_new_condition(&b, "button", 0),
		orchard_new_invert(&b, orchard_new_action(&b, "fail", 0)),
		orchard_new_wait(&b, 0), orchard_new_action(&b, "led_on", 2));

	ASSERT_EQ(orchard_build_end(&b, root), 0) << b.err;
	EXPECT_EQ(b.err, nullptr);
	EXPECT_EQ(orchard_node_count(&tree), 6u);

	EXPECT_EQ(tick(), ORCHARD_FAILURE); /* button 0 is not held */
	io.button[0] = true;
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
	EXPECT_TRUE(io.led[2]);
}

TEST_F(BuildTest, ReportsLikeALoadedTree)
{
	orchard_build_begin(&b, &tree);
	ASSERT_EQ(orchard_build_end(&b, orchard_new_fallback(&b,
						orchard_new_condition(&b, "button", 1),
						orchard_new_action(&b, "count", 0))),
		  0);
	EXPECT_EQ(describe(tree),
		  (std::vector<std::string>{"0 fallback", "1 condition button 1", "1 action count 0"}));
}

TEST_F(BuildTest, ExampleTreeMatchesTheJsonFile)
{
	std::ifstream file(ORCHARD_SOURCE_DIR "/examples/posix/tree.json");
	ASSERT_TRUE(file.good());
	std::stringstream json;
	json << file.rdbuf();

	load(json.str().c_str());
	const std::vector<std::string> loaded = describe(tree);
	ASSERT_EQ(loaded.size(), 22u);

	ASSERT_EQ(example_tree_build(&b, &tree), 0) << b.err;
	EXPECT_EQ(describe(tree), loaded);
}

TEST_F(BuildTest, BuildingAgainReplacesTheTree)
{
	load(R"({"root": {"type": "action", "name": "count"}})");
	const uint32_t gen = tree.gen;

	orchard_build_begin(&b, &tree);
	ASSERT_EQ(orchard_build_end(&b, orchard_new_wait(&b, 5)), 0);
	EXPECT_EQ(orchard_node_count(&tree), 1u);
	EXPECT_NE(tree.gen, gen);
}

TEST_F(BuildTest, UnknownLeafName)
{
	orchard_build_begin(&b, &tree);
	expect_error(orchard_new_sequence(&b, orchard_new_action(&b, "nope", 0),
					  orchard_new_action(&b, "count", 0)),
		     "unknown leaf name");
	EXPECT_STREQ(b.err_name, "nope");
}

TEST_F(BuildTest, LeafWithoutName)
{
	orchard_build_begin(&b, &tree);
	expect_error(orchard_new_action(&b, nullptr, 0), "leaf needs a \"name\"");
}

TEST_F(BuildTest, NegativeWait)
{
	orchard_build_begin(&b, &tree);
	expect_error(orchard_new_wait(&b, -1), "wait needs \"ms\" >= 0");
}

TEST_F(BuildTest, InvertWithoutChild)
{
	orchard_build_begin(&b, &tree);
	expect_error(orchard_new_invert(&b, nullptr), "invert needs exactly one child");
}

TEST_F(BuildTest, NotACompositeType)
{
	orchard_build_begin(&b, &tree);
	expect_error(orchard_new_composite(&b, ORCHARD_WAIT, orchard_new_action(&b, "count", 0),
					   ORCHARD_END),
		     "not a composite node type");
}

TEST_F(BuildTest, PoolExhausted)
{
	orchard_node small[3];
	orchard_init(&tree, small, 3, leaves, num_leaves, &io, clock_ms);
	orchard_build_begin(&b, &tree);
	expect_error(orchard_new_sequence(&b, orchard_new_action(&b, "count", 0),
					  orchard_new_action(&b, "count", 0),
					  orchard_new_action(&b, "count", 0)),
		     "node pool exhausted");
}

TEST_F(BuildTest, SameNodeTwice)
{
	orchard_build_begin(&b, &tree);
	orchard_node *a = orchard_new_action(&b, "count", 0);
	expect_error(orchard_new_sequence(&b, a, a), "node already has a parent");
}

TEST_F(BuildTest, NodeInTwoParents)
{
	orchard_build_begin(&b, &tree);
	orchard_node *a = orchard_new_action(&b, "count", 0);
	orchard_node *first = orchard_new_sequence(&b, a);
	expect_error(orchard_new_sequence(&b, first, a), "node already has a parent");
}

TEST_F(BuildTest, NodeNotAddedToTheTree)
{
	orchard_build_begin(&b, &tree);
	orchard_new_action(&b, "count", 0);
	expect_error(orchard_new_action(&b, "count", 1), "node created but not added to the tree");
}

TEST_F(BuildTest, RootIsAChild)
{
	orchard_build_begin(&b, &tree);
	orchard_node *a = orchard_new_action(&b, "count", 0);
	orchard_new_sequence(&b, a);
	expect_error(a, "root is a child of another node");
}

TEST_F(BuildTest, NodeFromAnotherTree)
{
	orchard_node other[1];
	orchard_build_begin(&b, &tree);
	expect_error(orchard_new_sequence(&b, &other[0]), "node is not from this tree");
}

TEST_F(BuildTest, NoRoot)
{
	orchard_build_begin(&b, &tree);
	expect_error(nullptr, "no root node");
}

TEST_F(BuildTest, FirstErrorIsKept)
{
	/* Separate statements: the order of function arguments is unspecified */
	orchard_build_begin(&b, &tree);
	orchard_node *wait = orchard_new_wait(&b, -1);
	orchard_node *leaf = orchard_new_action(&b, "nope", 0);
	EXPECT_EQ(leaf, nullptr);
	expect_error(orchard_new_sequence(&b, wait, leaf), "wait needs \"ms\" >= 0");
	EXPECT_EQ(b.err_name, nullptr);
}

} // namespace
} // namespace orchard_test
