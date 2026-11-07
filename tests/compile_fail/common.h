/*
 * SPDX-License-Identifier: MIT
 *
 * Shared by the files in this folder, each of which must fail to compile.
 */

#include <orchard/orchard.hpp>

inline orchard_status ok_leaf(void *, int32_t, uint32_t *) { return ORCHARD_SUCCESS; }

constexpr orchard_leaf_def leaves[] = {{"ok", ok_leaf, nullptr, nullptr, nullptr, 0}};

using namespace orchard;
