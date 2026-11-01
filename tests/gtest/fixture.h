/*
 * SPDX-License-Identifier: MIT
 *
 * Shared test fixture: a tree with simulated buttons, a fake clock and a set
 * of test leaves, plus helpers to load JSON and to describe the last tick.
 */

#ifndef ORCHARD_TEST_FIXTURE_H_
#define ORCHARD_TEST_FIXTURE_H_

#include <cstring>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <orchard/orchard.h>
#include <orchard/orchard_json.h>
#include <orchard/orchard_report.h>

namespace orchard_test {

/* The fake clock read by wait nodes, advanced by the tests */
extern orchard_time_t now_ms;
orchard_time_t clock_ms();

/* Inputs and observations shared with the leaves through the user pointer */
struct Io {
	bool button[3] = {};
	bool led[5] = {};
	int calls = 0;            /* "count" and "running" leaves */
	uint32_t last_state = 0;  /* "steps" leaf: *state seen on entry */
};

/*
 * Leaves registered under these names:
 *   button n      SUCCESS while button n is held
 *   click n       RUNNING until button n is pressed and released (docs/10_api.md)
 *   hold n        RUNNING while button n is held, else SUCCESS
 *   led_on/off/toggle n
 *   count         counts calls, SUCCESS
 *   fail          FAILURE
 *   running       counts calls, RUNNING forever
 *   steps n       RUNNING n times, keeping progress in *state, then SUCCESS
 *   bogus         returns a value that is not a status
 */
extern const orchard_leaf_def leaves[];
extern const size_t num_leaves;

class OrchardTest : public ::testing::Test {
protected:
	static constexpr size_t pool_size = 64;

	void SetUp() override;

	/* Load a tree, failing the test with the loader's message if it is invalid */
	void load(const char *json);

	/* Tick once, then advance the clock by tick_ms */
	orchard_status tick(uint32_t tick_ms = 10);

	/* Nodes in pre-order, as reports see them */
	std::vector<const orchard_node *> nodes() const;
	const orchard_node *node(size_t index) const { return nodes().at(index); }

	/*
	 * The last tick in the notation of the doc figures: per node in pre-order,
	 * "success", "failure", "running" or "-" if it was not ticked.
	 */
	std::string snapshot() const;

	Io io;
	orchard_node pool[pool_size];
	orchard_tree tree;
	orchard_json_error err;
};

} // namespace orchard_test

#endif /* ORCHARD_TEST_FIXTURE_H_ */
