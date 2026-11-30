/*
 * SPDX-License-Identifier: MIT
 *
 * How each node type ticks, as described in docs/50_tree_format.md. The
 * scenarios drawn in docs/figures/nodes/ are repeated here tick by tick.
 */

#include "fixture.h"

namespace orchard_test {
namespace {

using NodeTest = OrchardTest;

/* A composite with two leaves: "button 0" and "click 1", as in the figures */
std::string button_click(const char *type)
{
	return std::string(R"({"root": {"type": ")") + type + R"(", "children": [
		{"type": "condition", "name": "button", "arg": 0},
		{"type": "action", "name": "click", "arg": 1}]}})";
}

TEST_F(NodeTest, NoTreeFailsWithoutCallingLeaves)
{
	EXPECT_EQ(orchard_tick(&tree), ORCHARD_FAILURE);
	EXPECT_EQ(io.calls, 0);
}

TEST_F(NodeTest, TickCountsAndTickedFlags)
{
	load(R"({"root": {"type": "fallback", "children": [
		{"type": "action", "name": "count"},
		{"type": "action", "name": "count"}]}})");
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
	EXPECT_EQ(snapshot(), "success success -");
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
	EXPECT_EQ(tree.ticks, 2u);
	EXPECT_EQ(io.calls, 2);
}

/* sequence */

TEST_F(NodeTest, SequenceSucceedsWhenAllChildrenSucceed)
{
	load(R"({"root": {"type": "sequence", "children": [
		{"type": "action", "name": "count"}, {"type": "action", "name": "count"}]}})");
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
	EXPECT_EQ(io.calls, 2);
}

TEST_F(NodeTest, SequenceStopsAtTheFirstFailure)
{
	load(R"({"root": {"type": "sequence", "children": [
		{"type": "action", "name": "fail"}, {"type": "action", "name": "count"}]}})");
	EXPECT_EQ(tick(), ORCHARD_FAILURE);
	EXPECT_EQ(snapshot(), "failure failure -");
	EXPECT_EQ(io.calls, 0);
}

TEST_F(NodeTest, SequenceResumesAtTheRunningChild) /* figures/nodes/sequence.json */
{
	load(button_click("sequence").c_str());

	io.button[0] = true;
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(snapshot(), "running success running");

	io.button[0] = false; /* not looked at again */
	io.button[1] = true;
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(snapshot(), "running - running");

	io.button[1] = false;
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
	EXPECT_EQ(snapshot(), "success - success");
}

TEST_F(NodeTest, SequenceStartsOverAfterFinishing)
{
	load(R"({"root": {"type": "sequence", "children": [
		{"type": "action", "name": "count"}, {"type": "action", "name": "fail"}]}})");
	EXPECT_EQ(tick(), ORCHARD_FAILURE);
	EXPECT_EQ(tick(), ORCHARD_FAILURE);
	EXPECT_EQ(io.calls, 2);
}

/* fallback */

TEST_F(NodeTest, FallbackStopsAtTheFirstSuccess)
{
	load(R"({"root": {"type": "fallback", "children": [
		{"type": "action", "name": "fail"}, {"type": "action", "name": "count"},
		{"type": "action", "name": "count"}]}})");
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
	EXPECT_EQ(snapshot(), "success failure success -");
	EXPECT_EQ(io.calls, 1);
}

TEST_F(NodeTest, FallbackFailsWhenAllChildrenFail)
{
	load(R"({"root": {"type": "fallback", "children": [
		{"type": "action", "name": "fail"}, {"type": "condition", "name": "button"}]}})");
	EXPECT_EQ(tick(), ORCHARD_FAILURE);
	EXPECT_EQ(snapshot(), "failure failure failure");
}

TEST_F(NodeTest, FallbackResumesAtTheRunningChild) /* figures/nodes/fallback.json */
{
	load(button_click("fallback").c_str());

	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(snapshot(), "running failure running");

	io.button[0] = true; /* not looked at: the fallback is busy with the click */
	io.button[1] = true;
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(snapshot(), "running - running");

	io.button[1] = false;
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
	EXPECT_EQ(snapshot(), "success - success");
}

/* reactive_sequence, reactive_fallback and halting */

TEST_F(NodeTest, ReactiveSequenceRechecksAndHalts) /* figures/nodes/reactive_sequence.json */
{
	load(button_click("reactive_sequence").c_str());

	io.button[0] = true;
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(snapshot(), "running success running");

	io.button[0] = false;
	EXPECT_EQ(tick(), ORCHARD_FAILURE);
	EXPECT_EQ(snapshot(), "failure failure -");
	EXPECT_EQ(orchard_node_status(node(2)), ORCHARD_IDLE); /* halted */
}

TEST_F(NodeTest, HaltingClearsTheLeafState)
{
	load(button_click("reactive_sequence").c_str());

	io.button[0] = true;
	io.button[1] = true; /* click has seen the press: *state is 1 */
	EXPECT_EQ(tick(), ORCHARD_RUNNING);

	io.button[0] = false; /* halts the click */
	EXPECT_EQ(tick(), ORCHARD_FAILURE);

	/* Button 1 is released now. With its state kept, click would succeed */
	io.button[0] = true;
	io.button[1] = false;
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(snapshot(), "running success running");
}

TEST_F(NodeTest, ReactiveSequenceHaltsWhenAnEarlierChildRuns)
{
	load(R"({"root": {"type": "reactive_sequence", "children": [
		{"type": "action", "name": "hold", "arg": 0},
		{"type": "action", "name": "running"}]}})");

	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(snapshot(), "running success running");

	io.button[0] = true;
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(snapshot(), "running running -");
	EXPECT_EQ(orchard_node_status(node(2)), ORCHARD_IDLE);
}

TEST_F(NodeTest, ReactiveFallbackRechecksAndHalts) /* figures/nodes/reactive_fallback.json */
{
	load(button_click("reactive_fallback").c_str());

	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(snapshot(), "running failure running");

	io.button[0] = true;
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
	EXPECT_EQ(snapshot(), "success success -");
	EXPECT_EQ(orchard_node_status(node(2)), ORCHARD_IDLE);
}

TEST_F(NodeTest, HaltResetsOnlyRunningNodes) /* figures/nodes/halt.json */
{
	load(R"({"root": {"type": "reactive_sequence", "children": [
		{"type": "condition", "name": "button", "arg": 0},
		{"type": "sequence", "children": [
			{"type": "action", "name": "led_on", "arg": 1},
			{"type": "wait", "ms": 100},
			{"type": "action", "name": "led_off", "arg": 1}]}]}})");

	io.button[0] = true;
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(snapshot(), "running success running success running -");

	io.button[0] = false;
	EXPECT_EQ(tick(), ORCHARD_FAILURE);
	EXPECT_EQ(snapshot(), "failure failure - - - -");
	EXPECT_EQ(orchard_node_status(node(2)), ORCHARD_IDLE);    /* sequence halted */
	EXPECT_EQ(orchard_node_status(node(3)), ORCHARD_SUCCESS); /* led_on kept */
	EXPECT_EQ(orchard_node_status(node(4)), ORCHARD_IDLE);    /* wait halted */
	EXPECT_EQ(orchard_node_status(node(5)), ORCHARD_IDLE);    /* led_off never ran */
	EXPECT_TRUE(io.led[1]);                                   /* halting undoes nothing */
}

TEST_F(NodeTest, OrchardHaltStartsTheTreeOver)
{
	load(R"({"root": {"type": "sequence", "children": [
		{"type": "action", "name": "count"}, {"type": "action", "name": "running"}]}})");

	tick();
	tick(); /* resumes at "running": count is not called again */
	EXPECT_EQ(io.calls, 1 + 2);

	orchard_halt(&tree);
	for (const orchard_node *n : nodes()) {
		EXPECT_NE(orchard_node_status(n), ORCHARD_RUNNING);
	}
	tick();
	EXPECT_EQ(io.calls, 1 + 2 + 2); /* count and running both called */
}

/* invert */

TEST_F(NodeTest, InvertSwapsSuccessAndFailure) /* figures/nodes/invert.json */
{
	load(R"({"root": {"type": "invert", "children": [
		{"type": "condition", "name": "button", "arg": 2}]}})");
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
	io.button[2] = true;
	EXPECT_EQ(tick(), ORCHARD_FAILURE);
}

TEST_F(NodeTest, InvertPassesRunningThrough)
{
	load(R"({"root": {"type": "invert", "children": [{"type": "action", "name": "running"}]}})");
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
}

/* wait */

TEST_F(NodeTest, WaitRunsForItsDuration) /* figures/nodes/wait.json */
{
	load(R"({"root": {"type": "sequence", "children": [
		{"type": "action", "name": "led_on", "arg": 0},
		{"type": "wait", "ms": 500},
		{"type": "action", "name": "led_off", "arg": 0}]}})");

	EXPECT_EQ(tick(), ORCHARD_RUNNING); /* tick 1, t = 0 */
	EXPECT_EQ(snapshot(), "running success running -");
	for (int t = 2; t <= 50; t++) {
		ASSERT_EQ(tick(), ORCHARD_RUNNING) << "tick " << t;
	}
	EXPECT_EQ(snapshot(), "running - running -");
	EXPECT_EQ(now_ms, 500u);
	EXPECT_EQ(tick(), ORCHARD_SUCCESS); /* tick 51, t = 500 ms */
	EXPECT_EQ(snapshot(), "success - success success");
	EXPECT_EQ(tick(), ORCHARD_RUNNING); /* tick 52: starts over, with a new start time */
	EXPECT_EQ(snapshot(), "running success running -");
}

TEST_F(NodeTest, WaitResolutionIsTheTickPeriod)
{
	load(R"({"root": {"type": "wait", "ms": 15}})");
	EXPECT_EQ(tick(), ORCHARD_RUNNING); /* t = 0 */
	EXPECT_EQ(tick(), ORCHARD_RUNNING); /* t = 10 */
	EXPECT_EQ(tick(), ORCHARD_SUCCESS); /* t = 20: 15 ms are over */
}

TEST_F(NodeTest, WaitOfZeroSucceedsAtOnce)
{
	load(R"({"root": {"type": "wait", "ms": 0}})");
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
}

/* The sizes given in README.md and docs/10_api.md */
TEST(Layout, NodeAndTreeSizes)
{
	/*
	 * The tree's tail (determinism, parameter vector, trace, stats) depends on
	 * the features built in: the members before it must not move.
	 */
	if (sizeof(void *) == 4) {
		EXPECT_EQ(sizeof(orchard_node), ORCHARD_TIME_64BIT ? 36u : 32u);
		EXPECT_EQ(offsetof(orchard_tree, now), 72u);
	} else if (sizeof(void *) == 8) {
		EXPECT_EQ(sizeof(orchard_node), 56u);
		EXPECT_EQ(offsetof(orchard_tree, now), 136u);
	}
}

TEST_F(NodeTest, WaitHandlesClockWraparound)
{
	static_assert(sizeof(orchard_time_t) == (ORCHARD_TIME_64BIT ? 8 : 4),
		      "orchard_time_t does not follow ORCHARD_TIME_64BIT");
	load(R"({"root": {"type": "wait", "ms": 100}})");
	now_ms = static_cast<orchard_time_t>(-16); /* 16 ms before the clock wraps */
	int ticks = 1;

	while (tick() == ORCHARD_RUNNING) {
		ASSERT_LT(++ticks, 20);
	}
	EXPECT_EQ(ticks, 11);
}

TEST_F(NodeTest, WaitCrossesThe32BitBoundary)
{
	/* A 32-bit clock wraps here, a 64-bit one carries into the high word */
	load(R"({"root": {"type": "wait", "ms": 100}})");
	now_ms = static_cast<orchard_time_t>(0xFFFFFFF0u);
	int ticks = 1;

	while (tick() == ORCHARD_RUNNING) {
		ASSERT_LT(++ticks, 20);
	}
	EXPECT_EQ(ticks, 11);
}

#if ORCHARD_TIME_64BIT
TEST_F(NodeTest, WaitKeepsTheHighWordOfItsStart)
{
	/* After 2^32 ms of uptime: losing the high word would end the wait at once */
	load(R"({"root": {"type": "wait", "ms": 100}})");
	now_ms = orchard_time_t{5} << 32;
	int ticks = 1;

	while (tick() == ORCHARD_RUNNING) {
		ASSERT_LT(++ticks, 20);
	}
	EXPECT_EQ(ticks, 11);
}
#endif

TEST_F(NodeTest, WaitCountsTimeWhileNotTicked)
{
	load(R"({"root": {"type": "wait", "ms": 100}})");
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	now_ms += 1000; /* the application stopped ticking for a second */
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
}

TEST_F(NodeTest, HaltedWaitStartsOver)
{
	load(R"({"root": {"type": "reactive_sequence", "children": [
		{"type": "condition", "name": "button", "arg": 0},
		{"type": "wait", "ms": 100}]}})");

	io.button[0] = true;
	for (int i = 0; i < 8; i++) {
		tick(); /* 80 ms of the 100 */
	}
	io.button[0] = false;
	EXPECT_EQ(tick(), ORCHARD_FAILURE); /* halts the wait */

	io.button[0] = true;
	int ticks = 1;
	while (tick() == ORCHARD_RUNNING) {
		ticks++;
	}
	EXPECT_EQ(ticks, 11); /* the full 100 ms again */
}

/* action, condition */

TEST_F(NodeTest, LeafGetsItsArg)
{
	load(R"({"root": {"type": "action", "name": "led_on", "arg": 3}})");
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
	EXPECT_TRUE(io.led[3]);
}

TEST_F(NodeTest, LeafStateIsKeptWhileRunningAndClearedAfter)
{
	load(R"({"root": {"type": "action", "name": "steps", "arg": 2}})");
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(io.last_state, 0u);
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(io.last_state, 1u);
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
	EXPECT_EQ(io.last_state, 2u);
	EXPECT_EQ(tick(), ORCHARD_RUNNING); /* starts again from 0 */
	EXPECT_EQ(io.last_state, 0u);
}

TEST_F(NodeTest, InvalidLeafResultIsFailure)
{
	load(R"({"root": {"type": "action", "name": "bogus"}})");
	EXPECT_EQ(tick(), ORCHARD_FAILURE);
	EXPECT_EQ(orchard_node_status(node(0)), ORCHARD_FAILURE);
}

TEST_F(NodeTest, ConditionAndActionTickTheSameWay) /* figures/nodes/leaves.json */
{
	load(R"({"root": {"type": "sequence", "children": [
		{"type": "condition", "name": "button", "arg": 0},
		{"type": "action", "name": "click", "arg": 1},
		{"type": "action", "name": "led_toggle", "arg": 2}]}})");

	io.button[0] = true;
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(snapshot(), "running success running -");
	io.button[1] = true;
	EXPECT_EQ(tick(), ORCHARD_RUNNING);
	EXPECT_EQ(snapshot(), "running - running -");
	io.button[1] = false;
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
	EXPECT_EQ(snapshot(), "success - success success");
	EXPECT_TRUE(io.led[2]);
}

} // namespace
} // namespace orchard_test
