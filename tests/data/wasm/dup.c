/*
 * SPDX-License-Identifier: MIT
 *
 * Test leaf: takes the id of the firmware's "fade" (5); the device must refuse it.
 */
#include "orchard_leaf.h"

static enum orchard_status dup(int32_t arg, uint32_t *state)
{
	(void)arg;
	(void)state;
	return ORCHARD_SUCCESS;
}

ORCHARD_LEAF_DEFINE(5, "dup", ORCHARD_ACTION, "Test leaf: id taken.", dup, ORCHARD_ARG())
