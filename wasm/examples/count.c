/*
 * SPDX-License-Identifier: MIT
 *
 * RUNNING for "ticks" ticks, then SUCCESS. Writes the ticks so far to "out".
 * Needs no hardware: the protocol tests (tests/protocol) use it.
 */
#include "orchard_leaf.h"

static enum orchard_status count(int32_t arg, uint32_t *state)
{
	(void)arg;
	*state += 1;
	orchard_out_int((int32_t)*state);
	return *state >= (uint32_t)orchard_param(0) ? ORCHARD_SUCCESS : ORCHARD_RUNNING;
}

ORCHARD_LEAF_DEFINE(1000, "count", ORCHARD_ACTION, "RUNNING for a number of ticks, then SUCCESS.", count,
		    ORCHARD_ARG(ORCHARD_DEFAULT(0), ORCHARD_DOC("unused")),
		    ORCHARD_PARAM("ticks", ORCHARD_DEFAULT(10), ORCHARD_RANGE(1, 100000),
				  ORCHARD_DOC("ticks to run")),
		    ORCHARD_OUT(ORCHARD_DOC("ticks so far")))
