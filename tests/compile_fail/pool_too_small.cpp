// SPDX-License-Identifier: MIT
// expect: does not fit in this Tree's pool
#include "common.h"

constexpr auto plan = compile(leaves, sequence(action("ok"), action("ok")));

void load()
{
	static Tree<2> tree(leaves);
	tree.load(plan); /* three nodes */
}
