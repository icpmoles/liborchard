/*
 * SPDX-License-Identifier: MIT
 *
 * Threaded leaves (orchard_worker.h): nodes of one leaf under a parallel node
 * run side by side with a pool of workers, and take turns with one.
 */

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

#include <orchard/orchard_worker.h>

#include "fixture.h"

namespace orchard_test {
namespace {

std::atomic<int> running{0};
std::atomic<int> most{0};
std::atomic<int> runs{0};

/* Busy for 30 ms, counting how many runs overlap */
orchard_status spin(void *, int32_t, orchard_worker *w)
{
	int now = ++running;
	int seen = most.load();

	while (now > seen && !most.compare_exchange_weak(seen, now)) {
	}
	bool full = orchard_worker_sleep(w, 30);
	--running;
	++runs;
	return full ? ORCHARD_SUCCESS : ORCHARD_FAILURE;
}

class WorkerTest : public OrchardTest {
protected:
	void SetUp() override
	{
		OrchardTest::SetUp();
		running = 0;
		most = 0;
		runs = 0;
	}

	void TearDown() override
	{
		orchard_clear(&tree);
		orchard_deinit_leaves(&tree);
	}

	void start(size_t num_workers)
	{
		def = {{"spin", nullptr, nullptr, nullptr, nullptr, 0}, spin, nullptr, workers, num_workers};
		ASSERT_EQ(orchard_init_leaves(&tree, &def, 1), 0);
	}

	/* A parallel node over n "spin" nodes, ticked until it finishes */
	orchard_status run_parallel(int n)
	{
		std::string json = R"({"root": {"type": "parallel", "children": [)";

		for (int i = 0; i < n; i++) {
			json += std::string(i ? "," : "") + R"({"type": "threaded", "name": "spin"})";
		}
		load((json + "]}}").c_str());
		for (int i = 0; i < 2000; i++) {
			orchard_status s = orchard_tick(&tree);

			if (s != ORCHARD_RUNNING) {
				return s;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return ORCHARD_RUNNING;
	}

	orchard_worker workers[3]{};
	orchard_thread_def def{};
};

TEST_F(WorkerTest, APoolRunsNodesSideBySide)
{
	start(2);
	EXPECT_EQ(run_parallel(2), ORCHARD_SUCCESS);
	EXPECT_EQ(most.load(), 2);
	EXPECT_EQ(runs.load(), 2);
}

TEST_F(WorkerTest, OneWorkerTakesTurns)
{
	start(1);
	EXPECT_EQ(run_parallel(2), ORCHARD_SUCCESS);
	EXPECT_EQ(most.load(), 1);
	EXPECT_EQ(runs.load(), 2);
}

TEST_F(WorkerTest, MoreNodesThanWorkersWait)
{
	start(2);
	EXPECT_EQ(run_parallel(3), ORCHARD_SUCCESS);
	EXPECT_EQ(most.load(), 2);
	EXPECT_EQ(runs.load(), 3);
}

TEST_F(WorkerTest, ZeroWorkersMeansOne)
{
	start(0);
	EXPECT_EQ(run_parallel(2), ORCHARD_SUCCESS);
	EXPECT_EQ(most.load(), 1);
}

TEST_F(WorkerTest, HaltStopsEveryRunOfThePool)
{
	start(3);
	load(R"({"root": {"type": "parallel", "children": [
		{"type": "threaded", "name": "spin"}, {"type": "threaded", "name": "spin"},
		{"type": "threaded", "name": "spin"}]}})");
	EXPECT_EQ(orchard_tick(&tree), ORCHARD_RUNNING);
	for (int i = 0; i < 200 && running.load() < 3; i++) {
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	EXPECT_EQ(running.load(), 3);
	orchard_halt(&tree);
	for (int i = 0; i < 200 && running.load() > 0; i++) {
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	EXPECT_EQ(running.load(), 0);
	/* Ticked again, every node starts a new run on a free worker */
	EXPECT_EQ(orchard_tick(&tree), ORCHARD_RUNNING);
	for (int i = 0; i < 200 && running.load() < 3; i++) {
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	EXPECT_EQ(running.load(), 3);
}

TEST_F(WorkerTest, TooManyWorkers)
{
	def = {{"spin", nullptr, nullptr, nullptr, nullptr, 0}, spin, nullptr, workers, ORCHARD_WORKERS_MAX + 1};
	EXPECT_EQ(orchard_init_leaves(&tree, &def, 1), -EINVAL);
}

} // namespace
} // namespace orchard_test
