// SPDX-License-Identifier: MIT
// expect: no matching function
#include "common.h"

constexpr auto plan = compile(leaves, invert(action("ok"), action("ok")));
