/*
 * SPDX-License-Identifier: MIT
 *
 * orchard_wasm_leaf_file(): finding the module in a leaf file (protocol §4.9.1) from the
 * first bytes of the file, as the device does before it reads the module.
 */

#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

#include <orchard/orchard_wasm.h>

namespace {

using Bytes = std::vector<uint8_t>;

/* 55799({0: version, 1: h'<module>', 2: {0: "x"}}), as a host writes it */
Bytes leaf_file(uint32_t module_len, uint8_t version = 1)
{
	Bytes b = {0xD9, 0xD9, 0xF7, 0xA3, 0x00, version, 0x01};
	if (module_len < 24) {
		b.push_back(static_cast<uint8_t>(0x40 + module_len));
	} else if (module_len < 256) {
		b.insert(b.end(), {0x58, static_cast<uint8_t>(module_len)});
	} else {
		b.insert(b.end(), {0x59, static_cast<uint8_t>(module_len >> 8),
				   static_cast<uint8_t>(module_len)});
	}
	for (uint32_t i = 0; i < module_len; i++) {
		b.push_back(static_cast<uint8_t>(i));
	}
	b.insert(b.end(), {0x02, 0xA1, 0x00, 0x61, 'x'});
	return b;
}

int parse(const Bytes &file, uint32_t *off, uint32_t *len, const char **msg,
	  size_t head = ORCHARD_WASM_LEAF_HEAD)
{
	return orchard_wasm_leaf_file(file.data(), head < file.size() ? head : file.size(),
				      static_cast<uint32_t>(file.size()), off, len, msg);
}

TEST(WasmLeafFile, FindsTheModule)
{
	const char *msg = nullptr;
	uint32_t off = 0, len = 0;

	for (uint32_t n : {1U, 23U, 24U, 255U, 256U, 1352U, 16384U}) {
		Bytes f = leaf_file(n);
		ASSERT_EQ(parse(f, &off, &len, &msg), ORCHARD_RC_OK) << n << ": " << msg;
		EXPECT_EQ(len, n);
		EXPECT_EQ(off, n < 24 ? 8U : n < 256 ? 9U : 10U);
		EXPECT_EQ(f[off], 0) << "the module's first byte";
		EXPECT_EQ(f[off + len - 1], static_cast<uint8_t>(n - 1)) << "the module's last byte";
	}
}

TEST(WasmLeafFile, A32BitLengthFitsTheHead)
{
	/* 0x5A: the longest header, ending at byte 12 */
	Bytes f = {0xD9, 0xD9, 0xF7, 0xA2, 0x00, 0x01, 0x01, 0x5A, 0x00, 0x00, 0x00, 0x02, 0xAA, 0xBB};
	const char *msg = nullptr;
	uint32_t off = 0, len = 0;

	ASSERT_EQ(parse(f, &off, &len, &msg), ORCHARD_RC_OK) << msg;
	EXPECT_EQ(off, 12U);
	EXPECT_EQ(len, 2U);
}

TEST(WasmLeafFile, Refused)
{
	const char *msg = nullptr;
	uint32_t off = 0, len = 0;
	Bytes good = leaf_file(100);

	Bytes untagged(good.begin() + 3, good.end());
	EXPECT_EQ(parse(untagged, &off, &len, &msg), ORCHARD_RC_MALFORMED);

	Bytes wasm = {0x00, 'a', 's', 'm', 0x01, 0x00, 0x00, 0x00};
	EXPECT_EQ(parse(wasm, &off, &len, &msg), ORCHARD_RC_MALFORMED) << "a bare module";

	EXPECT_EQ(parse(leaf_file(100, 2), &off, &len, &msg), ORCHARD_RC_BAD_VERSION);

	Bytes array = good;
	array[3] = 0x83;
	EXPECT_EQ(parse(array, &off, &len, &msg), ORCHARD_RC_MALFORMED) << "not a map";

	Bytes no_module = good;
	no_module[6] = 0x02;
	EXPECT_EQ(parse(no_module, &off, &len, &msg), ORCHARD_RC_MALFORMED) << "key 2 first";

	Bytes text = good;
	text[7] = 0x78; /* tstr instead of bstr */
	EXPECT_EQ(parse(text, &off, &len, &msg), ORCHARD_RC_MALFORMED);

	Bytes cut(good.begin(), good.begin() + 50);
	EXPECT_EQ(parse(cut, &off, &len, &msg), ORCHARD_RC_MALFORMED) << "module past the end";

	Bytes empty = leaf_file(0);
	EXPECT_EQ(parse(empty, &off, &len, &msg), ORCHARD_RC_MALFORMED) << "empty module";

	Bytes indefinite = good;
	indefinite[3] = 0xBF;
	EXPECT_EQ(parse(indefinite, &off, &len, &msg), ORCHARD_RC_MALFORMED);

	EXPECT_EQ(parse(good, &off, &len, &msg, 7), ORCHARD_RC_MALFORMED) << "head too short";
	EXPECT_EQ(parse(Bytes{}, &off, &len, &msg), ORCHARD_RC_MALFORMED) << "empty file";
}

} // namespace
