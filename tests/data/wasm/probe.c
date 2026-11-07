/*
 * SPDX-License-Identifier: MIT
 *
 * Uses every function of the device: counts ticks in its state up to the
 * parameter "limit", writes the count to "out" and to LED `arg` (hardware
 * group 0), reads it back, and logs "done" with the time when it succeeds.
 */
#include "orchard_leaf.h"

static char line[] = "done at ....... ms, led ok";

static enum orchard_status probe(int32_t led, uint32_t *state)
{
	uint32_t now = orchard_now_ms();

	*state += 1;
	orchard_out_int((int32_t)*state);
	orchard_hw_set(0, led, (int32_t)*state);
	if (orchard_hw_get(0, led) != (int32_t)*state) {
		return ORCHARD_FAILURE;
	}
	if (*state < (uint32_t)orchard_param(0)) {
		return ORCHARD_RUNNING;
	}
	for (int i = 14; i >= 8; i--) {
		line[i] = (char)('0' + now % 10U);
		now /= 10U;
	}
	orchard_log(line);
	return ORCHARD_SUCCESS;
}

ORCHARD_LEAF_DEFINE(1100, "probe", ORCHARD_ACTION, "Test leaf: uses every device function.",
		    probe, ORCHARD_ARG(ORCHARD_DEFAULT(0), ORCHARD_RANGE(0, 4), ORCHARD_HW(0)),
		    ORCHARD_PARAM("limit", ORCHARD_DEFAULT(5), ORCHARD_RANGE(1, 1000),
				  ORCHARD_DOC("ticks before success")),
		    ORCHARD_PARAM_BOOL("flag", ORCHARD_DEFAULT(1)),
		    ORCHARD_OUT(ORCHARD_DOC("ticks so far")))
