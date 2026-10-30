/*
 * SPDX-License-Identifier: MIT
 *
 * The POSIX port: reading files and the monotonic clock.
 */

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <string>

#include <time.h>
#include <unistd.h>

#include <orchard/orchard_port.h>

#include "fixture.h"

namespace orchard_test {
namespace {

class PortTest : public OrchardTest {
protected:
	void SetUp() override
	{
		OrchardTest::SetUp();
		char tmpl[] = "/tmp/orchard_test_XXXXXX";
		ASSERT_NE(mkdtemp(tmpl), nullptr);
		dir = tmpl;
	}

	void TearDown() override
	{
		for (const std::string &f : files) {
			std::remove(f.c_str());
		}
		rmdir(dir.c_str());
	}

	std::string write(const std::string &name, const std::string &content)
	{
		const std::string path = dir + "/" + name;
		FILE *f = std::fopen(path.c_str(), "wb");
		EXPECT_NE(f, nullptr);
		std::fwrite(content.data(), 1, content.size(), f);
		std::fclose(f);
		files.push_back(path);
		return path;
	}

	std::string dir;
	std::vector<std::string> files;
	char buf[64];
};

TEST_F(PortTest, ReadsAWholeFile)
{
	const std::string path = write("a.txt", "hello");
	EXPECT_EQ(orchard_port_read_file(path.c_str(), buf, sizeof(buf)), 5);
	EXPECT_EQ(std::string(buf, 5), "hello");
}

TEST_F(PortTest, FileOfExactlyTheBufferSize)
{
	const std::string path = write("a.txt", std::string(sizeof(buf), 'x'));
	EXPECT_EQ(orchard_port_read_file(path.c_str(), buf, sizeof(buf)),
		  static_cast<long>(sizeof(buf)));
}

TEST_F(PortTest, FileLargerThanTheBufferIsAnError)
{
	const std::string path = write("a.txt", std::string(sizeof(buf) + 1, 'x'));
	EXPECT_EQ(orchard_port_read_file(path.c_str(), buf, sizeof(buf)), -EFBIG);
}

TEST_F(PortTest, EmptyFile)
{
	const std::string path = write("a.txt", "");
	EXPECT_EQ(orchard_port_read_file(path.c_str(), buf, sizeof(buf)), 0);
}

TEST_F(PortTest, MissingFile)
{
	EXPECT_EQ(orchard_port_read_file((dir + "/nope").c_str(), buf, sizeof(buf)), -ENOENT);
}

TEST_F(PortTest, LoadJsonFile)
{
	const std::string path = write("tree.json", R"({"root": {"type": "action", "name": "count"}})");
	ASSERT_EQ(orchard_load_json_file(&tree, path.c_str(), buf, sizeof(buf), &err), 0) << err.msg;
	EXPECT_EQ(tick(), ORCHARD_SUCCESS);
	EXPECT_EQ(io.calls, 1);
}

TEST_F(PortTest, LoadJsonFileErrors)
{
	load(R"({"root": {"type": "action", "name": "count"}})");

	EXPECT_EQ(orchard_load_json_file(&tree, (dir + "/nope").c_str(), buf, sizeof(buf), &err),
		  -ENOENT);
	EXPECT_STREQ(err.msg, "cannot read file");
	EXPECT_EQ(tree.root, nullptr); /* the old tree is gone */

	const std::string big = write("big.json", std::string(sizeof(buf) + 1, ' '));
	EXPECT_EQ(orchard_load_json_file(&tree, big.c_str(), buf, sizeof(buf), &err), -EFBIG);
	EXPECT_STREQ(err.msg, "file larger than buffer");

	const std::string bad = write("bad.json", R"({"root": {"type": "bogus"}})");
	EXPECT_EQ(orchard_load_json_file(&tree, bad.c_str(), buf, sizeof(buf), &err), -1);
	EXPECT_STREQ(err.msg, "unknown node type");
}

TEST_F(PortTest, ClockIsMonotonicMilliseconds)
{
	const orchard_time_t start = orchard_port_now_ms();
	const timespec pause = {0, 50 * 1000 * 1000};
	nanosleep(&pause, nullptr);
	const orchard_time_t elapsed = orchard_port_now_ms() - start;

	EXPECT_GE(elapsed, 50u);
	EXPECT_LT(elapsed, 1000u);
}

} // namespace
} // namespace orchard_test
