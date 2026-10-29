// SPDX-License-Identifier: MIT
// expect: children must be tree nodes
#include "common.h"

constexpr auto plan = compile(leaves, sequence(action("ok"), 42));
