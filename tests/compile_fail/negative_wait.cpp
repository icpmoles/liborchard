// SPDX-License-Identifier: MIT
// expect: wait_needs_ms_at_least_zero
#include "common.h"

constexpr auto plan = compile(leaves, sequence(wait(-1), action("ok")));
