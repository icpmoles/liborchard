/*
 * SPDX-License-Identifier: MIT
 *
 * orchard.hpp in a Zephyr C++ application, built as Zephyr builds C++
 * (no exceptions, no RTTI): a plan computed by the compiler, Tree<N>, and
 * member functions as leaves.
 */

#include <zephyr/ztest.h>

#include <orchard/orchard.hpp>

namespace {

class Counter {
public:
	orchard_status count(int32_t arg, uint32_t *)
	{
		total += arg;
		return ORCHARD_SUCCESS;
	}

	int32_t total = 0;
};

constexpr orchard_leaf_def leaves[] = {
	{"count", orchard::member_leaf<Counter, &Counter::count>, nullptr, nullptr, nullptr, 0},
};

constexpr auto plan = orchard::compile(
	leaves, orchard::sequence(orchard::action("count", 2), orchard::wait(0),
				  orchard::invert(orchard::invert(orchard::action("count", 3)))));
static_assert(plan.size() == 6, "six nodes");

/*
 * Neither this nor the function-local Tree below needs static constructors or
 * __cxa_guard, which the minimal C++ library does not have: the constructor is
 * constexpr, so the compiler initializes them.
 */
Counter global_counter;
orchard::Tree<8> global_tree(leaves, &global_counter);

} // namespace

ZTEST(orchard_cpp, test_compiled_plan_ticks_on_zephyr)
{
	zassert_false(static_cast<bool>(global_tree.load(plan)));
	zassert_equal(global_tree.node_count(), 6);
	zassert_equal(global_tree.tick(), ORCHARD_SUCCESS);
	zassert_equal(global_counter.total, 5);
}

ZTEST(orchard_cpp, test_function_local_static_tree)
{
	static Counter counter;
	static orchard::Tree<8> tree(leaves, &counter);

	zassert_false(static_cast<bool>(tree.build(orchard::action("count", 7))));
	zassert_equal(tree.tick(), ORCHARD_SUCCESS);
	zassert_equal(counter.total, 7);
}

ZTEST_SUITE(orchard_cpp, NULL, NULL, NULL, NULL, NULL);
