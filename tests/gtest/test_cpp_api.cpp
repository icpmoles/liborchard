/*
 * SPDX-License-Identifier: MIT
 *
 * orchard.hpp: plans computed by the compiler, Tree<N>, and member functions
 * as leaves. Trees that must not compile are in tests/compile_fail.
 */

#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <orchard/orchard.hpp>
#include <orchard/orchard_report.h>

namespace {

class Board {
public:
	orchard_status button(int32_t arg, uint32_t *)
	{
		return pressed[index(arg)] ? ORCHARD_SUCCESS : ORCHARD_FAILURE;
	}

	orchard_status led_on(int32_t arg, uint32_t *) { return set(arg, true); }
	orchard_status led_off(int32_t arg, uint32_t *) { return set(arg, false); }
	orchard_status led_toggle(int32_t arg, uint32_t *) { return set(arg, !leds[index(arg)]); }

	orchard_status explode(int32_t arg, uint32_t *)
	{
		if (arg == 0) {
			throw std::runtime_error("boom");
		}
		throw 42; /* not a std::exception */
	}

	bool pressed[3] = {};
	bool leds[5] = {};

private:
	static std::size_t index(int32_t arg)
	{
		if (arg < 0 || arg >= 5) {
			throw std::out_of_range("index");
		}
		return static_cast<std::size_t>(arg);
	}

	orchard_status set(int32_t arg, bool on)
	{
		leds[index(arg)] = on;
		return ORCHARD_SUCCESS;
	}
};

orchard_time_t fake_now;
orchard_time_t fake_clock() { return fake_now; }

constexpr orchard_leaf_def leaves[] = {
	{"button", orchard::member_leaf<Board, &Board::button>, nullptr, nullptr, nullptr, 0},
	{"led_on", orchard::member_leaf<Board, &Board::led_on>, nullptr, nullptr, nullptr, 0},
	{"led_off", orchard::member_leaf<Board, &Board::led_off>, nullptr, nullptr, nullptr, 0},
	/* C++17 shorthand */
	{"led_toggle", orchard::leaf<&Board::led_toggle>, nullptr, nullptr, nullptr, 0},
	{"explode", orchard::leaf<&Board::explode>, nullptr, nullptr, nullptr, 0},
};

using namespace orchard;

/* Hold button 0: LED 1 on, otherwise off */
constexpr auto small_plan = compile(
	leaves, reactive_fallback(reactive_sequence(condition("button", 0), action("led_on", 1)),
				  action("led_off", 1)));

/* Everything below is checked by the compiler, not at run time */
static_assert(small_plan.size() == 5, "five nodes");
static_assert(small_plan.ok(), "no error");
static_assert(small_plan.entries[0].type == ORCHARD_REACTIVE_FALLBACK, "root first");
static_assert(small_plan.entries[0].child == 1 && small_plan.entries[1].next == 4, "pre-order links");
static_assert(small_plan.entries[2].leaf == 0 && small_plan.entries[2].flags == ORCHARD_FLAG_CONDITION,
	      "condition button resolved to leaves[0]");
static_assert(small_plan.entries[3].leaf == 1 && small_plan.entries[3].arg == 1, "led_on 1");
static_assert(small_plan.entries[4].next == none, "last child");

/* The example tree (examples/posix/tree.json), written in C++ */
constexpr auto example_plan = compile(
	leaves,
	reactive_fallback(
		reactive_sequence(condition("button", 0),
				  sequence(action("led_on", 1), wait(100), action("led_off", 1), wait(100))),
		reactive_sequence(condition("button", 1), invert(condition("button", 2)),
				  action("led_on", 2), action("led_on", 3)),
		sequence(action("led_off", 1), action("led_off", 2), action("led_off", 3),
			 action("led_on", 0), wait(500), action("led_off", 0), wait(500))));
static_assert(example_plan.size() == 22, "22 nodes, like tree.json");

std::vector<std::string> describe(const orchard_tree *tree)
{
	std::vector<std::string> out;

	orchard_visit(
		tree,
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

class CppApiTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		fake_now = 0;
		set_exception_handler(nullptr);
	}

	Board board;
	Tree<32> tree{leaves, &board, fake_clock};
};

/* The constructor is constexpr, so a Tree with static storage needs no code at startup */
constexpr Tree<2> constant_tree(leaves, nullptr, fake_clock);

TEST_F(CppApiTest, ConstructorMatchesOrchardInit)
{
	static Board other;
	Tree<4> t(leaves, &other, fake_clock);
	orchard_node pool[4];
	orchard_tree expected;

	orchard_init(&expected, pool, 4, leaves, 5, &other, fake_clock);
	const orchard_tree *got = t.get();
	EXPECT_EQ(got->pool_size, expected.pool_size);
	EXPECT_EQ(got->used, expected.used);
	EXPECT_EQ(got->root, expected.root);
	EXPECT_EQ(got->leaves, expected.leaves);
	EXPECT_EQ(got->num_leaves, expected.num_leaves);
	EXPECT_EQ(got->user, expected.user);
	EXPECT_EQ(got->now_ms, expected.now_ms);
	EXPECT_EQ(got->ticks, expected.ticks);
	EXPECT_EQ(got->gen, expected.gen);
	EXPECT_EQ(constant_tree.get()->pool_size, 2u);
}

TEST_F(CppApiTest, CompileTimePlanTicks)
{
	ASSERT_FALSE(tree.load(small_plan));
	EXPECT_EQ(tree.node_count(), 5u);

	EXPECT_EQ(tree.tick(), ORCHARD_SUCCESS); /* led_off branch */
	EXPECT_FALSE(board.leds[1]);
	board.pressed[0] = true;
	EXPECT_EQ(tree.tick(), ORCHARD_SUCCESS);
	EXPECT_TRUE(board.leds[1]);
}

TEST_F(CppApiTest, ExamplePlanMatchesTheJsonFile)
{
	std::ifstream file(ORCHARD_SOURCE_DIR "/examples/posix/tree.json");
	std::stringstream json;
	json << file.rdbuf();
	orchard_json_error err;

	ASSERT_EQ(tree.load_json(json.str().data(), json.str().size(), &err), 0) << err.msg;
	const std::vector<std::string> loaded = describe(tree.get());
	ASSERT_EQ(loaded.size(), 22u);

	ASSERT_FALSE(tree.load(example_plan));
	EXPECT_EQ(describe(tree.get()), loaded);
}

TEST_F(CppApiTest, PlanLivesInFlashAndLoadsAgain)
{
	/* A plan holds no node pointers: the same one loads into any Tree */
	Tree<22> exact(leaves, &board, fake_clock);
	ASSERT_FALSE(exact.load(example_plan));
	ASSERT_FALSE(tree.load(example_plan));
	EXPECT_EQ(describe(exact.get()), describe(tree.get()));
	EXPECT_EQ(Tree<22>::capacity(), 22u);
}

TEST_F(CppApiTest, LoadingReplacesTheTree)
{
	ASSERT_FALSE(tree.load(small_plan));
	tree.tick();
	const uint32_t gen = tree.get()->gen;

	ASSERT_FALSE(tree.load(example_plan));
	EXPECT_EQ(tree.get()->ticks, 0u);
	EXPECT_NE(tree.get()->gen, gen);
}

TEST_F(CppApiTest, RuntimeBuild)
{
	ASSERT_FALSE(tree.build(sequence(condition("button", 2), action("led_toggle", 4))));
	board.pressed[2] = true;
	EXPECT_EQ(tree.tick(), ORCHARD_SUCCESS);
	EXPECT_TRUE(board.leds[4]);
}

TEST_F(CppApiTest, RuntimeBuildReportsUnknownLeaf)
{
	ASSERT_FALSE(tree.load(small_plan));
	const char *name = "nope"; /* not a constant: compile() runs at run time */

	const Error err = tree.build(sequence(action(name), wait(1)));
	ASSERT_TRUE(err);
	EXPECT_STREQ(err.msg, "unknown leaf name");
	EXPECT_STREQ(err.name, "nope");
	EXPECT_EQ(tree.get()->root, nullptr);
	EXPECT_EQ(tree.tick(), ORCHARD_FAILURE);
}

TEST_F(CppApiTest, RuntimeBuildReportsNegativeWait)
{
	int32_t ms = -5;
	const Error err = tree.build(wait(ms));
	ASSERT_TRUE(err);
	EXPECT_STREQ(err.msg, "wait needs \"ms\" >= 0");
}

TEST_F(CppApiTest, WaitUsesTheGivenClock)
{
	ASSERT_FALSE(tree.build(wait(30)));
	EXPECT_EQ(tree.tick(), ORCHARD_RUNNING);
	fake_now = 29;
	EXPECT_EQ(tree.tick(), ORCHARD_RUNNING);
	fake_now = 30;
	EXPECT_EQ(tree.tick(), ORCHARD_SUCCESS);
}

TEST_F(CppApiTest, ExceptionStopsAtTheLeaf)
{
	static std::string seen;
	seen.clear();
	set_exception_handler([](const char *what) { seen = what; });

	ASSERT_FALSE(tree.build(fallback(action("led_on", 9), action("led_on", 4))));
	EXPECT_EQ(tree.tick(), ORCHARD_SUCCESS); /* led_on 9 throws, the fallback goes on */
	EXPECT_EQ(seen, "index");
	EXPECT_TRUE(board.leds[4]);
}

TEST_F(CppApiTest, NonStandardExceptionStopsToo)
{
	static std::string seen;
	set_exception_handler([](const char *what) { seen = what; });

	ASSERT_FALSE(tree.build(action("explode", 1)));
	EXPECT_EQ(tree.tick(), ORCHARD_FAILURE);
	EXPECT_EQ(seen, "unknown exception");
}

TEST_F(CppApiTest, NoHandlerStillFails)
{
	ASSERT_FALSE(tree.build(action("explode", 0)));
	EXPECT_EQ(tree.tick(), ORCHARD_FAILURE);
}

TEST_F(CppApiTest, CApiOnTheSameTree)
{
	ASSERT_FALSE(tree.load(small_plan));
	tree.tick();
	std::vector<std::string> lines;
	orchard_print(
		tree.get(),
		[](void *ctx, const char *line) {
			static_cast<std::vector<std::string> *>(ctx)->push_back(line);
		},
		&lines);
	ASSERT_EQ(lines.size(), 5u);
	EXPECT_EQ(lines[0], "* SUCCESS reactive_fallback");
	EXPECT_EQ(lines[4], "* SUCCESS   action led_off 1");
}

} // namespace
