/*
 * SPDX-License-Identifier: MIT
 *
 * Test leaf: never returns. The instruction limit must stop it.
 */
#include "orchard_leaf.h"

static volatile int32_t sink;

static enum orchard_status spin(int32_t arg, uint32_t *state)
{
	(void)state;
	for (;;) {
		sink += arg;
	}
	return ORCHARD_SUCCESS;
}

ORCHARD_LEAF_DEFINE(1101, "spin", ORCHARD_CONDITION, "Test leaf: loops forever.", spin,
		    ORCHARD_ARG(ORCHARD_DEFAULT(1)))
