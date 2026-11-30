/*
 * SPDX-License-Identifier: MIT
 *
 * What learning loops build on: the parameter vector ("$pN", fixed-point
 * leaf parameters), deterministic execution (tick time, fixed step, seeded
 * random numbers, restart), stable node IDs, the trace ring and the stats.
 */

#include <cstring>
#include <string>
#include <vector>

#include <orchard/orchard.h>
#include <orchard/orchard_blackboard.h>
#include <orchard/orchard_build.h>
#include <orchard/orchard_json.h>
#include <orchard/orchard_report.h>
#include <orchard/orchard_trace.h>

#include "fixture.h"

namespace orchard_test {
namespace {

/* ------------------------------------------------------------ leaves of these tests */

struct Probe {
	int32_t arg, gain_raw, n;
	float gain;
	orchard_time_t now;
};

orchard_tree *ticking;
std::vector<Probe> probes;
std::vector<uint32_t> draws;
int clock_calls;

orchard_time_t counting_clock()
{
	clock_calls++;
	return now_ms;
}

/* gain: Q16.16, 1.5 by default; count: an int ("n" is the node's "arg") */
const orchard_param_def probe_params[] = {ORCHARD_PARAM_Q("gain", 1.5, 16),
						 ORCHARD_PARAM("count", 1)};

orchard_status probe(void *, int32_t arg, uint32_t *)
{
	probes.push_back({arg, orchard_leaf_param(ticking, 0), orchard_leaf_param(ticking, 1),
			  orchard_leaf_param_float(ticking, 0), orchard_now(ticking)});
	return ORCHARD_SUCCESS;
}

orchard_status dice(void *, int32_t, uint32_t *)
{
	draws.push_back(orchard_rand(ticking));
	return ORCHARD_SUCCESS;
}

orchard_status ok(void *, int32_t, uint32_t *) { return ORCHARD_SUCCESS; }
orchard_status ko(void *, int32_t, uint32_t *) { return ORCHARD_FAILURE; }
orchard_status busy(void *, int32_t, uint32_t *) { return ORCHARD_RUNNING; }

/* SUCCESS while `gate` is set: a condition the test flips */
bool gate;
orchard_status gated(void *, int32_t, uint32_t *) { return gate ? ORCHARD_SUCCESS : ORCHARD_FAILURE; }

const orchard_leaf_def learn_leaves[] = {
	ORCHARD_LEAF_PARAMS("probe", probe, nullptr, nullptr, probe_params),
	ORCHARD_LEAF("dice", dice),
	ORCHARD_LEAF("ok", ok),
	ORCHARD_LEAF("ko", ko),
	ORCHARD_LEAF("busy", busy),
	ORCHARD_LEAF("gated", gated),
};

class LearnTest : public ::testing::Test {
protected:
	static constexpr size_t pool_size = 32;

	void SetUp() override
	{
		probes.clear();
		draws.clear();
		gate = false;
		now_ms = 0;
		clock_calls = 0;
		std::memset(&err, 0, sizeof(err));
		std::memset(pv, 0, sizeof(pv));
		orchard_init(&tree, pool, pool_size, learn_leaves,
			     sizeof(learn_leaves) / sizeof(learn_leaves[0]), nullptr, counting_clock);
		orchard_set_params(&tree, params, 8);
#if ORCHARD_PVEC
		orchard_set_pvec(&tree, pv, 4);
#endif
#if ORCHARD_NODE_IDS
		orchard_set_node_ids(&tree, ids, pool_size);
#endif
		ticking = &tree;
	}

	void TearDown() override { orchard_clear(&tree); }

	int load(const char *json) { return orchard_load_json(&tree, json, std::strlen(json), &err); }

	void must_load(const char *json) { ASSERT_EQ(load(json), 0) << err.msg << " at " << err.line << ":" << err.col; }

	std::string error() const { return err.msg != nullptr ? err.msg : ""; }

	orchard_status tick(uint32_t ms = 10)
	{
		orchard_status s = orchard_tick(&tree);

		now_ms += ms;
		return s;
	}

	orchard_node pool[pool_size];
	orchard_tree tree;
	orchard_param params[8];
	orchard_pv pv[4];
	uint32_t ids[pool_size];
#if ORCHARD_TRACE
	orchard_trace_rec ring[16];
#endif
#if ORCHARD_STATS
	/* Outlives the test body: TearDown()'s orchard_clear() zeroes it */
	orchard_node_stats stats[pool_size];
#endif
	orchard_json_error err;
};

/* ---------------------------------------------------------------- parameter vector */

#if ORCHARD_PVEC
TEST_F(LearnTest, WaitReadsItsDurationFromTheVector)
{
	orchard_set_fixed_step(&tree, 10);
	orchard_pvec_set_int(&tree, 0, 30);
	must_load(R"({"root": {"type": "wait", "ms": "$p0"}})");
	EXPECT_EQ(orchard_pvec_need(&tree), 1u);
	EXPECT_EQ(tick(), ORCHARD_RUNNING); /* t = 0 */
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(tick(), ORCHARD_SUCCESS); /* t = 30 */

	/* Same tree, new value: no reload */
	orchard_pvec_set_float(&tree, 0, 9.6f); /* rounds to 10 */
	orchard_restart(&tree);
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
}

TEST_F(LearnTest, LeafArgAndParametersFromTheVector)
{
	orchard_pvec_set_int(&tree, 0, 5);
	orchard_pvec_set_float(&tree, 1, 0.5f);
	orchard_pvec_set_float(&tree, 2, 2.6f);
	must_load(R"({"root": {"type": "action", "name": "probe",
			     "arg": "$p0", "gain": "$p1", "count": "$p2"}})");
	EXPECT_EQ(orchard_pvec_need(&tree), 3u);
	tick();
	ASSERT_EQ(probes.size(), 1u);
	EXPECT_EQ(probes[0].arg, 5);
	EXPECT_EQ(probes[0].gain_raw, 32768); /* 0.5 in Q16.16 */
	EXPECT_FLOAT_EQ(probes[0].gain, 0.5f);
	EXPECT_EQ(probes[0].n, 3);

	/* An int in a fixed-point parameter is the real value */
	const char vec[] = R"({"comment": "run 7", "pvec": [7, 2, 4]})";
	ASSERT_EQ(orchard_load_pvec_json(&tree, vec, sizeof(vec) - 1, &err), 0) << error();
	tick();
	EXPECT_EQ(probes[1].arg, 7);
	EXPECT_FLOAT_EQ(probes[1].gain, 2.0f);
	EXPECT_EQ(probes[1].n, 4);
	EXPECT_EQ(pv[3].v.i, 0); /* entries after the last value are zeroed */
}

TEST_F(LearnTest, VectorFileIsCheckedAgainstTheTree)
{
	must_load(R"({"root": {"type": "sequence", "children": [
		{"type": "wait", "ms": "$p0"}, {"type": "wait", "ms": "$p2"}]}})");
	EXPECT_EQ(orchard_pvec_need(&tree), 3u);

	orchard_pvec_set_int(&tree, 0, 11);
	const char shorter[] = "[1, 2]";
	EXPECT_EQ(orchard_load_pvec_json(&tree, shorter, sizeof(shorter) - 1, &err), -1);
	EXPECT_EQ(error(), "fewer values than the tree reads");
	EXPECT_EQ(orchard_pvec_int(&tree, 0), 11); /* left as it was */

	const char longer[] = "[1, 2, 3, 4, 5]";
	EXPECT_EQ(orchard_load_pvec_json(&tree, longer, sizeof(longer) - 1, &err), -1);
	EXPECT_EQ(error(), "more values than the parameter vector storage");
	EXPECT_EQ(err.col, 14u);

	const char bad[] = "[1, \"x\", 3]";
	EXPECT_EQ(orchard_load_pvec_json(&tree, bad, sizeof(bad) - 1, &err), -1);

	const char typed[] = "[1, 2.5e1, true]";
	ASSERT_EQ(orchard_load_pvec_json(&tree, typed, sizeof(typed) - 1, &err), 0) << error();
	EXPECT_EQ(pv[0].type, ORCHARD_PV_INT);
	EXPECT_EQ(pv[1].type, ORCHARD_PV_FLOAT);
	EXPECT_FLOAT_EQ(pv[1].v.f, 25.0f);
	EXPECT_EQ(pv[2].v.i, 1);
}

TEST_F(LearnTest, VectorReferencesAreCheckedWhenLoading)
{
	EXPECT_EQ(load(R"({"root": {"type": "wait", "ms": "$p4"}})"), -1);
	EXPECT_EQ(error(), "parameter vector index out of range");
	EXPECT_EQ(load(R"({"root": {"type": "wait", "ms": "$q1"}})"), -1);
	EXPECT_EQ(load(R"({"root": {"type": "wait", "ms": "$p"}})"), -1);
	EXPECT_EQ(load(R"({"root": {"type": "wait", "ms": "$p1x"}})"), -1);

	orchard_set_pvec(&tree, nullptr, 0);
	EXPECT_EQ(load(R"({"root": {"type": "wait", "ms": "$p0"}})"), -1);
	EXPECT_EQ(error(), "no parameter vector");
}

TEST_F(LearnTest, FixedPointLiteralsAndDefaults)
{
	must_load(R"({"root": {"type": "sequence", "children": [
		{"type": "action", "name": "probe", "gain": 0.25},
		{"type": "action", "name": "probe", "gain": 2},
		{"type": "action", "name": "probe", "gain": -1.5e-1},
		{"type": "action", "name": "probe"}]}})");
	tick();
	ASSERT_EQ(probes.size(), 4u);
	EXPECT_EQ(probes[0].gain_raw, 16384);
	EXPECT_EQ(probes[1].gain_raw, 131072);
	EXPECT_EQ(probes[2].gain_raw, -9830); /* -0.15 * 65536 = -9830.4 */
	EXPECT_EQ(probes[3].gain_raw, 98304); /* the default, 1.5 */
	EXPECT_FLOAT_EQ(probes[3].gain, 1.5f);

	char label[64];
	orchard_node_label(&tree, &pool[1], label, sizeof(label));
	EXPECT_STREQ(label, "action probe 0 gain=0.25");

	/* An integer parameter takes no fraction */
	EXPECT_EQ(load(R"({"root": {"type": "action", "name": "probe", "count": 0.5}})"), -1);
}

TEST_F(LearnTest, ReportsShowVectorReferences)
{
	must_load(R"({"root": {"type": "sequence", "children": [
		{"type": "wait", "ms": "$p0"},
		{"type": "action", "name": "probe", "arg": "$p1", "gain": "$p2"}]}})");
	char label[64];

	orchard_node_label(&tree, &pool[1], label, sizeof(label));
	EXPECT_STREQ(label, "wait $p0ms");
	orchard_node_label(&tree, &pool[2], label, sizeof(label));
	EXPECT_STREQ(label, "action probe $p1 gain=$p2");
}

TEST_F(LearnTest, VectorIsReadOnlyAndNotForMath)
{
	EXPECT_EQ(load(R"({"root": {"type": "action", "name": "ok", "out": "$p0"}})"), -1);
#if ORCHARD_MATH
	EXPECT_EQ(load(R"({"root": {"type": "math_condition", "op": "<", "a": "$p0", "b": 1}})"), -1);
	EXPECT_EQ(error(), "math operands cannot read the parameter vector, set an entry from it");
#endif
}

#if ORCHARD_JSON_SUBTREES
TEST_F(LearnTest, SubtreePortBoundToTheVector)
{
	orchard_set_fixed_step(&tree, 10);
	orchard_pvec_set_int(&tree, 1, 20);
	must_load(R"({"main": "m", "trees": {
		"pause": {"ports": {"ms": "int"}, "root": {"type": "wait", "ms": "{ms}"}},
		"m": {"root": {"type": "subtree", "id": "pause", "ports": {"ms": "$p1"}}}}})");
	EXPECT_EQ(orchard_pvec_need(&tree), 2u);
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
}
#endif

#if ORCHARD_BLACKBOARD
TEST_F(LearnTest, SetCopiesAFloatEntryOfTheVector)
{
	orchard_bb_entry entries[1]{};
	orchard_blackboard bb;

	entries[0].name = "threshold";
	entries[0].type = ORCHARD_BB_TYPE_FLOAT;
	orchard_bb_init(&bb, entries, 1);
	orchard_set_blackboard(&tree, &bb);
	orchard_pvec_set_float(&tree, 0, 0.75f);
	must_load(R"({"root": {"type": "set", "key": "{threshold}", "value": "$p0"}})");
	tick();
	EXPECT_FLOAT_EQ(orchard_bb_get_float(&bb, 0), 0.75f);
	orchard_clear(&tree);
}
#endif

TEST_F(LearnTest, BuilderBindsTheVector)
{
	orchard_builder b;

	orchard_pvec_set_int(&tree, 0, 3);
	orchard_pvec_set_float(&tree, 3, 0.125f);
	orchard_build_begin(&b, &tree);
	orchard_node *root = orchard_new_sequence(
		&b, orchard_bind_pvec(&b, orchard_new_action(&b, "probe", 0), 0),
		orchard_bind_param_pvec(&b, orchard_new_action(&b, "probe", 0), "gain", 3));
	ASSERT_EQ(orchard_build_end(&b, root), 0) << b.err;
	EXPECT_EQ(orchard_pvec_need(&tree), 4u);
	tick();
	ASSERT_EQ(probes.size(), 2u);
	EXPECT_EQ(probes[0].arg, 3);
	EXPECT_FLOAT_EQ(probes[1].gain, 0.125f);

	orchard_build_begin(&b, &tree);
	root = orchard_bind_pvec(&b, orchard_new_wait(&b, 0), 4);
	EXPECT_EQ(orchard_build_end(&b, root), -1);
	EXPECT_STREQ(b.err, "parameter vector index out of range");
}
#endif /* ORCHARD_PVEC */

/* ------------------------------------------------------------------- determinism */

TEST_F(LearnTest, TheClockIsReadOncePerTick)
{
	must_load(R"({"root": {"type": "parallel", "children": [
		{"type": "wait", "ms": 50}, {"type": "wait", "ms": 70},
		{"type": "timeout", "ms": 90, "children": [{"type": "action", "name": "busy"}]}]}})");
	clock_calls = 0;
	tick();
	tick();
	EXPECT_EQ(clock_calls, 2);
}

TEST_F(LearnTest, FixedStepNeverReadsTheClock)
{
	orchard_set_fixed_step(&tree, 25);
	must_load(R"({"root": {"type": "reactive_sequence", "children": [
		{"type": "action", "name": "probe"}, {"type": "wait", "ms": 50}]}})");
	clock_calls = 0;
	now_ms = 123456; /* ignored */
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(tick(), ORCHARD_SUCCESS); /* t = 50 */
	EXPECT_EQ(clock_calls, 0);
	ASSERT_EQ(probes.size(), 3u);
	EXPECT_EQ(probes[0].now, 0u);
	EXPECT_EQ(probes[1].now, 25u);
	EXPECT_EQ(probes[2].now, 50u);
}

TEST_F(LearnTest, RandomNumbersFollowTheDocumentedGenerator)
{
	/* xoshiro128** seeded by splitmix32, as a Python or JS port computes it */
	orchard_seed(&tree, 0);
	EXPECT_EQ(orchard_rand(&tree), 0xe308dc58u);
	EXPECT_EQ(orchard_rand(&tree), 0x4392d0e4u);
	orchard_seed(&tree, 42);
	EXPECT_EQ(orchard_rand(&tree), 0xa91e1cacu);
	EXPECT_EQ(orchard_rand(&tree), 0x207b36e9u);
	EXPECT_EQ(orchard_rand(&tree), 0x1c987ffau);

	for (int i = 0; i < 1000; i++) {
		EXPECT_LT(orchard_rand_below(&tree, 7), 7u);
		float f = orchard_rand_float(&tree);
		EXPECT_GE(f, 0.0f);
		EXPECT_LT(f, 1.0f);
	}
	EXPECT_EQ(orchard_rand_below(&tree, 0), 0u);
}

TEST_F(LearnTest, SameSeedSameEpisode)
{
	const char *json = R"({"root": {"type": "sequence", "children": [
		{"type": "action", "name": "dice"}, {"type": "action", "name": "dice"}]}})";

	orchard_seed(&tree, 7);
	must_load(json);
	tick();
	tick();
	std::vector<uint32_t> first = draws;

	/* Reloading starts the sequence over */
	draws.clear();
	must_load(json);
	tick();
	tick();
	EXPECT_EQ(draws, first);

	/* So does a restart */
	draws.clear();
	orchard_restart(&tree);
	tick();
	tick();
	EXPECT_EQ(draws, first);
}

TEST_F(LearnTest, RestartResetsEveryNode)
{
	orchard_set_fixed_step(&tree, 10);
	must_load(R"({"root": {"type": "sequence", "children": [
		{"type": "run_once", "children": [{"type": "action", "name": "probe"}]},
		{"type": "wait", "ms": 100}]}})");
	tick();
	tick();
	EXPECT_EQ(probes.size(), 1u);
	EXPECT_EQ(tree.ticks, 2u);

	orchard_restart(&tree);
	EXPECT_EQ(tree.ticks, 0u);
	EXPECT_EQ(orchard_node_status(tree.root), ORCHARD_IDLE);
	tick();
	ASSERT_EQ(probes.size(), 2u); /* run_once runs again */
	EXPECT_EQ(probes[1].now, 0u); /* at time 0 again */
}

TEST(Determinism, CppTreeSeedsItselfOnFirstUse)
{
	orchard_tree t;

	std::memset(&t, 0, sizeof(t));
	EXPECT_NE(orchard_rand(&t), 0u);
}

/* --------------------------------------------------------------------- node IDs */

#if ORCHARD_NODE_IDS
TEST_F(LearnTest, PathIdsAreFnvOfTheChildIndices)
{
	must_load(R"({"root": {"type": "sequence", "children": [
		{"type": "action", "name": "ok"},
		{"type": "invert", "children": [{"type": "action", "name": "ko"}]}]}})");
	EXPECT_EQ(orchard_node_id(&tree, &pool[0]), ORCHARD_ROOT_ID);
	EXPECT_EQ(orchard_node_id(&tree, &pool[1]), 0x117697cdu);
	EXPECT_EQ(orchard_node_id(&tree, &pool[2]), 0xeb741d64u);
	EXPECT_EQ(orchard_node_id(&tree, &pool[3]), 0xfb69b604u);
	EXPECT_EQ(orchard_node_by_id(&tree, 0xfb69b604u), &pool[3]);
	EXPECT_EQ(orchard_node_by_id(&tree, 12345u), nullptr);

	/* The same without storage: computed on demand */
	orchard_set_node_ids(&tree, nullptr, 0);
	must_load(R"({"root": {"type": "sequence", "children": [
		{"type": "action", "name": "ok"},
		{"type": "invert", "children": [{"type": "action", "name": "ko"}]}]}})");
	EXPECT_EQ(orchard_node_id(&tree, &pool[3]), 0xfb69b604u);
}

TEST_F(LearnTest, EditingABranchKeepsTheOtherIds)
{
	must_load(R"({"root": {"type": "fallback", "children": [
		{"type": "action", "name": "ko"},
		{"type": "action", "name": "ok"}]}})");
	uint32_t second = orchard_node_id(&tree, &pool[2]);

	/* A node added inside the first branch shifts pool indices, not IDs */
	must_load(R"({"root": {"type": "fallback", "children": [
		{"type": "invert", "children": [{"type": "action", "name": "ok"}]},
		{"type": "action", "name": "ok"}]}})");
	EXPECT_EQ(orchard_node_id(&tree, &pool[3]), second);
}

TEST_F(LearnTest, ExplicitUids)
{
	must_load(R"({"root": {"type": "sequence", "uid": 100, "children": [
		{"type": "action", "name": "ok", "uid": 7},
		{"type": "action", "name": "ko"}]}})");
	EXPECT_EQ(orchard_node_id(&tree, &pool[0]), 100u);
	EXPECT_EQ(orchard_node_id(&tree, &pool[1]), 7u);
	/* Path IDs do not depend on the uids above */
	EXPECT_EQ(orchard_node_id(&tree, &pool[2]), 0xeb741d64u);

	EXPECT_EQ(load(R"({"root": {"type": "sequence", "children": [
		{"type": "action", "name": "ok", "uid": 7},
		{"type": "action", "name": "ko", "uid": 7}]}})"), -1);
	EXPECT_EQ(error(), "duplicate \"uid\"");
	EXPECT_EQ(err.line, 3u);
	EXPECT_EQ(load(R"({"root": {"type": "action", "name": "ok", "uid": 0}})"), -1);

	orchard_set_node_ids(&tree, nullptr, 0);
	EXPECT_EQ(load(R"({"root": {"type": "action", "name": "ok", "uid": 1}})"), -1);
	EXPECT_EQ(error(), "\"uid\" needs node ID storage");
}

#if ORCHARD_JSON_SUBTREES
TEST_F(LearnTest, SubtreeInstanceUidNamesItsRoot)
{
	must_load(R"({"main": "m", "trees": {
		"two": {"root": {"type": "sequence", "children": [
			{"type": "action", "name": "ok"}, {"type": "action", "name": "ok"}]}},
		"m": {"root": {"type": "fallback", "children": [
			{"type": "subtree", "id": "two", "uid": 5},
			{"type": "subtree", "id": "two", "uid": 6}]}}}})");
	const orchard_node *a = orchard_node_by_id(&tree, 5);
	const orchard_node *b = orchard_node_by_id(&tree, 6);
	ASSERT_NE(a, nullptr);
	ASSERT_NE(b, nullptr);
	EXPECT_EQ(a->type, ORCHARD_SEQUENCE);
	EXPECT_NE(a, b);
}
#endif
#endif /* ORCHARD_NODE_IDS */

/* ------------------------------------------------------------------------ trace */

#if ORCHARD_TRACE
std::vector<orchard_trace_rec> drain(orchard_tree *t)
{
	std::vector<orchard_trace_rec> out;
	orchard_trace_rec r;

	while (orchard_trace_read(t, &r, 1) == 1) {
		out.push_back(r);
	}
	return out;
}

TEST_F(LearnTest, TraceRecordsStatusChanges)
{
	orchard_set_trace(&tree, ring, 16, ORCHARD_TRACE_CHANGES);
	must_load(R"({"root": {"type": "sequence", "children": [
		{"type": "condition", "name": "gated"}, {"type": "action", "name": "ok"}]}})");
	tick();
	tick(); /* nothing changes */
	gate = true;
	tick();

	auto r = drain(&tree);
	ASSERT_EQ(r.size(), 5u);
	/* Children before their parent */
	EXPECT_EQ(r[0].tick, 1u);
	EXPECT_EQ(r[0].node, 1u);
	EXPECT_EQ(r[0].prev, ORCHARD_IDLE);
	EXPECT_EQ(r[0].status, ORCHARD_FAILURE);
	EXPECT_EQ(r[1].node, 0u);
	EXPECT_EQ(r[2].tick, 3u);
	EXPECT_EQ(r[2].node, 1u);
	EXPECT_EQ(r[2].status, ORCHARD_SUCCESS);
	EXPECT_EQ(r[3].node, 2u);
	EXPECT_EQ(r[4].node, 0u);
	EXPECT_EQ(r[4].prev, ORCHARD_FAILURE);
	EXPECT_EQ(r[4].status, ORCHARD_SUCCESS);
}

TEST_F(LearnTest, TraceRecordsHalts)
{
	orchard_set_trace(&tree, ring, 16, ORCHARD_TRACE_CHANGES);
	gate = true;
	must_load(R"({"root": {"type": "reactive_sequence", "children": [
		{"type": "condition", "name": "gated"}, {"type": "action", "name": "busy"}]}})");
	tick();
	drain(&tree);
	gate = false;
	tick();
	auto r = drain(&tree);
	ASSERT_EQ(r.size(), 3u);
	EXPECT_EQ(r[0].node, 1u); /* gated: SUCCESS -> FAILURE */
	EXPECT_EQ(r[1].node, 2u); /* busy halted */
	EXPECT_EQ(r[1].prev, ORCHARD_RUNNING);
	EXPECT_EQ(r[1].status, ORCHARD_IDLE);
	EXPECT_EQ(r[2].node, 0u);
}

TEST_F(LearnTest, TraceAllAndOverflow)
{
	orchard_set_trace(&tree, ring, 4, ORCHARD_TRACE_ALL);
	must_load(R"({"root": {"type": "sequence", "children": [
		{"type": "action", "name": "ok"}, {"type": "action", "name": "ok"}]}})");
	tick();
	tick(); /* 6 records into 4 */
	EXPECT_EQ(orchard_trace_pending(&tree), 4u);
	EXPECT_EQ(orchard_trace_dropped(&tree), 2u);
	auto r = drain(&tree);
	ASSERT_EQ(r.size(), 4u);
	EXPECT_EQ(r[0].tick, 1u); /* the oldest kept: the root at tick 1 */
	EXPECT_EQ(r[0].node, 0u);
	EXPECT_EQ(r[3].tick, 2u);
	EXPECT_EQ(r[3].node, 0u);

	tick();
	must_load(R"({"root": {"type": "action", "name": "ok"}})");
	EXPECT_EQ(orchard_trace_pending(&tree), 0u); /* loading empties it */
	EXPECT_EQ(orchard_trace_dropped(&tree), 0u);
}
#endif /* ORCHARD_TRACE */

/* ------------------------------------------------------------------------ stats */

#if ORCHARD_STATS
TEST_F(LearnTest, StatsCountResultsAndRunningTime)
{
	orchard_set_stats(&tree, stats, pool_size);
	orchard_set_fixed_step(&tree, 10);
	must_load(R"({"root": {"type": "reactive_sequence", "children": [
		{"type": "condition", "name": "gated"}, {"type": "wait", "ms": 30}]}})");
	gate = true;
	tick(); /* t = 0: wait RUNNING */
	tick(); /* 10 */
	tick(); /* 20 */
	tick(); /* 30: SUCCESS */
	const orchard_node_stats *w = orchard_stats_of(&tree, &pool[2]);
	ASSERT_NE(w, nullptr);
	EXPECT_EQ(w->ticks, 4u);
	EXPECT_EQ(w->running, 3u);
	EXPECT_EQ(w->successes, 1u);
	EXPECT_EQ(w->running_ms, 30u);

	tick(); /* starts again, RUNNING */
	gate = false;
	tick(); /* halted */
	EXPECT_EQ(w->halts, 1u);
	const orchard_node_stats *c = orchard_stats_of(&tree, &pool[1]);
	EXPECT_EQ(c->successes, 5u);
	EXPECT_EQ(c->failures, 1u);

	/* Restart keeps them, loading zeroes them */
	orchard_restart(&tree);
	EXPECT_EQ(c->ticks, 6u);
	must_load(R"({"root": {"type": "action", "name": "ok"}})");
	EXPECT_EQ(c->ticks, 0u);
	EXPECT_EQ(w->ticks, 0u);
}
#endif

} // namespace
} // namespace orchard_test
