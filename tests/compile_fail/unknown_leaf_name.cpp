// SPDX-License-Identifier: MIT
// expect: unknown_leaf_name
#include "common.h"

constexpr auto plan = compile(leaves, sequence(action("ok"), action("typo")));
