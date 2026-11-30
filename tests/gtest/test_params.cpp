/*
 * SPDX-License-Identifier: MIT
 *
 * Leaf parameters (struct orchard_param_def): set per node in JSON and with
 * the builder, read by plain leaves, init hooks and threaded leaves.
 */

#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

#include <orchard/orchard.h>
#include <orchard/orchard_blackboard.h>
#include <orchard/orchard_build.h>
#include <orchard/orchard_json.h>
#include <orchard/orchard_report.h>
#include <orchard/orchard_worker.h>

#include "fixture.h"

namespace orchard_test {
namespace {

struct Seen {
	int32_t max, period, beyond;
};

orchard_tree *ticking;
std::vector<Seen> calls;
std::vector<int32_t> inits;

const orchard_param_def glow_params[] = {ORCHARD_PARAM("max", 100), ORCHARD_PARAM("period", 2000)};

orchard_status glow(void *, int32_t, uint32_t *)
{
	calls.push_back({orchard_leaf_param(ticking, 0), orchard_leaf_param(ticking, 1),
			 orchard_leaf_param(ticking, 2)});
	return ORCHARD_SUCCESS;
}

int glow_init(void *, int32_t, void **)
{
	inits.push_back(orchard_leaf_param(ticking, 1));
	return 0;
}

orchard_status plain(void *, int32_t, uint32_t *) { return ORCHARD_SUCCESS; }

const orchard_leaf_def param_leaves[] = {
	ORCHARD_LEAF_PARAMS("glow", glow, glow_init, nullptr, glow_params),
	ORCHARD_LEAF("plain", plain),
};

class ParamTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		calls.clear();
		inits.clear();
		std::memset(&err, 0, sizeof(err));
		orchard_init(&tree, pool, 32, param_leaves, 2, nullptr, clock_ms);
		orchard_set_params(&tree, storage, 4);
		ticking = &tree;
#if ORCHARD_BLACKBOARD
		entries[0].name = "level";
		entries[0].type = ORCHARD_BB_TYPE_INT;
		entries[0].value.i = 7;
		orchard_bb_init(&bb, entries, 1);
		orchard_set_blackboard(&tree, &bb);
#endif
	}

	void TearDown() override { orchard_clear(&tree); }

	int load(const char *json) { return orchard_load_json(&tree, json, std::strlen(json), &err); }

	/* The n-th node in pool order */
	const orchard_node *at(size_t n) const { return &pool[n]; }

	orchard_node pool[32];
	orchard_param storage[4];
	orchard_tree tree;
	orchard_json_error err;
#if ORCHARD_BLACKBOARD
	orchard_bb_entry entries[1]{};
	orchard_blackboard bb;
#endif
};

TEST_F(ParamTest, JsonLiteralsAndDefaults)
{
	ASSERT_EQ(load(R"({"root": {"type": "sequence", "children": [
		{"type": "action", "name": "glow", "arg": 1, "period": 500, "max": 40},
		{"type": "action", "name": "glow", "max": true},
		{"type": "action", "name": "glow"}]}})"),
		  0)
		<< err.msg;
	EXPECT_EQ(tree.num_params, 3u);
	EXPECT_EQ(orchard_node_param(&tree, at(1), 0), 40);
	EXPECT_EQ(orchard_node_param(&tree, at(1), 1), 500);
	EXPECT_EQ(orchard_node_param(&tree, at(2), 0), 1);
	EXPECT_EQ(orchard_node_param(&tree, at(2), 1), 2000);
	EXPECT_EQ(orchard_node_param(&tree, at(3), 0), 100);
	/* No such parameter, not a leaf */
	EXPECT_EQ(orchard_node_param(&tree, at(1), 2), 0);
	EXPECT_EQ(orchard_node_param(&tree, at(0), 0), 0);

	/* The init hooks ran in pool order, each seeing its node's period */
	EXPECT_EQ(inits, (std::vector<int32_t>{500, 2000, 2000}));
	ASSERT_EQ(orchard_tick(&tree), ORCHARD_SUCCESS);
	ASSERT_EQ(calls.size(), 3u);
	EXPECT_EQ(calls[0].max, 40);
	EXPECT_EQ(calls[0].period, 500);
	EXPECT_EQ(calls[0].beyond, 0);
	EXPECT_EQ(calls[1].max, 1);
	EXPECT_EQ(calls[2].max, 100);
	/* Outside a leaf */
	EXPECT_EQ(orchard_leaf_param(&tree, 0), 0);
}

TEST_F(ParamTest, OtherKeysAndOtherLeavesAreIgnored)
{
	ASSERT_EQ(load(R"({"root": {"type": "sequence", "children": [
		{"type": "action", "name": "plain", "max": 3},
		{"max": 4, "type": "action", "comment": "max first", "name": "glow", "min": 1}]}})"),
		  0)
		<< err.msg;
	EXPECT_EQ(tree.num_params, 1u);
	EXPECT_EQ(orchard_node_param(&tree, at(1), 0), 0);
	EXPECT_EQ(orchard_node_param(&tree, at(2), 0), 4);
}

TEST_F(ParamTest, StorageLimits)
{
	orchard_set_params(&tree, storage, 1);
	EXPECT_NE(load(R"({"root": {"type": "action", "name": "glow", "max": 1, "period": 2}})"), 0);
	EXPECT_STREQ(err.msg, "more leaf parameters than the parameter storage");
	EXPECT_EQ(err.col, 65u); /* the value of "period" */
	EXPECT_EQ(tree.root, nullptr);
	EXPECT_EQ(tree.num_params, 0u);

	/* Without storage, only defaults */
	orchard_set_params(&tree, nullptr, 4);
	EXPECT_NE(load(R"({"root": {"type": "action", "name": "glow", "max": 1}})"), 0);
	EXPECT_EQ(load(R"({"root": {"type": "action", "name": "glow"}})"), 0) << err.msg;
}

TEST_F(ParamTest, BadValues)
{
	EXPECT_NE(load(R"({"root": {"type": "action", "name": "glow", "max": 1.5}})"), 0);
	EXPECT_NE(load(R"({"root": {"type": "action", "name": "glow", "max": "high"}})"), 0);
	EXPECT_STREQ(err.msg, "expected integer");
}

TEST_F(ParamTest, ReplacingTheTreeDropsItsParameters)
{
	ASSERT_EQ(load(R"({"root": {"type": "action", "name": "glow", "max": 1, "period": 2}})"), 0);
	EXPECT_EQ(tree.num_params, 2u);
	ASSERT_EQ(load(R"({"root": {"type": "action", "name": "glow"}})"), 0);
	EXPECT_EQ(tree.num_params, 0u);
	EXPECT_EQ(orchard_node_param(&tree, at(0), 0), 100);
}

#if ORCHARD_BLACKBOARD
TEST_F(ParamTest, LabelsShowWhatTheTreeSet)
{
	char label[64];

	ASSERT_EQ(load(R"({"root": {"type": "action", "name": "glow", "arg": 2, "period": "{level}"}})"),
		  0)
		<< err.msg;
	orchard_node_label(&tree, at(0), label, sizeof(label));
	EXPECT_STREQ(label, "action glow 2 period={level}");
	ASSERT_EQ(load(R"({"root": {"type": "action", "name": "glow", "max": -5}})"), 0);
	orchard_node_label(&tree, at(0), label, sizeof(label));
	EXPECT_STREQ(label, "action glow 0 max=-5");
}

TEST_F(ParamTest, JsonBoundToAnEntry)
{
	ASSERT_EQ(load(R"({"root": {"type": "action", "name": "glow", "max": "{level}"}})"), 0)
		<< err.msg;
	ASSERT_EQ(orchard_tick(&tree), ORCHARD_SUCCESS);
	orchard_bb_set_int(&bb, 0, 42);
	ASSERT_EQ(orchard_tick(&tree), ORCHARD_SUCCESS);
	ASSERT_EQ(calls.size(), 2u);
	EXPECT_EQ(calls[0].max, 7);
	EXPECT_EQ(calls[1].max, 42);
	EXPECT_EQ(inits, (std::vector<int32_t>{2000}));

	EXPECT_NE(load(R"({"root": {"type": "action", "name": "glow", "max": "{nope}"}})"), 0);
	EXPECT_STREQ(err.msg, "unknown blackboard entry");
}
#endif

#if ORCHARD_JSON_SUBTREES
TEST_F(ParamTest, ThroughSubtreePorts)
{
	ASSERT_EQ(load(R"({"main": "m", "trees": {
		"g": {"ports": {"top": "int"},
		      "root": {"type": "action", "name": "glow", "max": "{top}"}},
		"m": {"root": {"type": "subtree", "id": "g", "ports": {"top": 33}}}}})"),
		  0)
		<< err.msg;
	EXPECT_EQ(orchard_node_param(&tree, at(0), 0), 33);
}
#endif

TEST_F(ParamTest, Builder)
{
	orchard_builder b;

	orchard_build_begin(&b, &tree);
	orchard_node *g = orchard_with_param(&b, orchard_new_action(&b, "glow", 0), "period", 9);
	ASSERT_NE(g, nullptr) << b.err;
	ASSERT_EQ(orchard_with_param(&b, g, "max", 8), g);
	ASSERT_EQ(orchard_with_param(&b, g, "period", 10), g); /* replaces */
	ASSERT_EQ(orchard_build_end(&b, g), 0) << b.err;
	EXPECT_EQ(tree.num_params, 2u);
	EXPECT_EQ(orchard_node_param(&tree, g, 0), 8);
	EXPECT_EQ(orchard_node_param(&tree, g, 1), 10);
	/* Kept sorted, so set in any order */
	EXPECT_EQ(storage[0].index, 0u);
	EXPECT_EQ(storage[1].index, 1u);

	orchard_build_begin(&b, &tree);
	EXPECT_EQ(orchard_with_param(&b, orchard_new_action(&b, "glow", 0), "min", 1), nullptr);
	EXPECT_STREQ(b.err, "leaf has no such parameter");
	EXPECT_STREQ(b.err_name, "min");

	orchard_build_begin(&b, &tree);
	EXPECT_EQ(orchard_with_param(&b, orchard_new_wait(&b, 1), "max", 1), nullptr);
	EXPECT_STREQ(b.err, "only leaves have parameters");

	orchard_set_params(&tree, storage, 1);
	orchard_build_begin(&b, &tree);
	g = orchard_new_action(&b, "glow", 0);
	EXPECT_EQ(orchard_with_param(&b, orchard_with_param(&b, g, "max", 1), "period", 2), nullptr);
	EXPECT_STREQ(b.err, "more leaf parameters than the parameter storage");
}

#if ORCHARD_BLACKBOARD
TEST_F(ParamTest, BuilderBinds)
{
	orchard_builder b;

	orchard_build_begin(&b, &tree);
	orchard_node *g = orchard_bind_param(&b, orchard_new_action(&b, "glow", 0), "max", "level");
	ASSERT_EQ(orchard_build_end(&b, g), 0) << b.err;
	EXPECT_EQ(orchard_node_param(&tree, g, 0), 7);
	orchard_bb_set_int(&bb, 0, -3);
	EXPECT_EQ(orchard_node_param(&tree, g, 0), -3);
}
#endif

/* ---- threaded leaves: the parameters as they were when the run started */

std::atomic<int32_t> run_max{-1};
std::atomic<int32_t> run_period{-1};
std::atomic<int32_t> run_beyond{-1};

orchard_status pulse(void *, int32_t, orchard_worker *w)
{
	run_max = orchard_worker_param(w, 0);
	run_period = orchard_worker_param(w, 1);
	run_beyond = orchard_worker_param(w, ORCHARD_PARAMS_MAX);
	return ORCHARD_SUCCESS;
}

TEST_F(ParamTest, ThreadedLeavesGetASnapshot)
{
	static orchard_worker worker{};
	static const orchard_thread_def threaded[] = {
		{ORCHARD_LEAF_PARAMS("pulse", nullptr, nullptr, nullptr, glow_params), pulse, nullptr,
		 &worker, 1},
	};

	ASSERT_EQ(orchard_init_leaves(&tree, threaded, 1), 0);
	ASSERT_EQ(load(R"({"root": {"type": "threaded", "name": "pulse", "max": 12}})"), 0)
		<< err.msg;
	orchard_status s = ORCHARD_RUNNING;

	for (int i = 0; i < 1000 && s == ORCHARD_RUNNING; i++) {
		s = orchard_tick(&tree);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	EXPECT_EQ(s, ORCHARD_SUCCESS);
	EXPECT_EQ(run_max, 12);
	EXPECT_EQ(run_period, 2000);
	EXPECT_EQ(run_beyond, 0);
	orchard_clear(&tree);
	orchard_deinit_leaves(&tree);
}

} // namespace
} // namespace orchard_test
