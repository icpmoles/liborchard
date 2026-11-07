/*
 * SPDX-License-Identifier: MIT
 *
 * LED chase for app/basic: one LED of the "leds" group (catalog hardware
 * group 0) lights after the other, "step" ms each, "laps" times; then all go
 * off and the node succeeds. Halting the node mid-chase leaves the current
 * LED on: put it under a sequence with led_off, or let the tree's next load
 * turn the outputs off.
 */
#include "orchard_leaf.h"

#define LEDS 0 /* hardware group of the LEDs in app/basic's catalog */

/* state: bits 0-15 position (laps * count), bits 16-31 the tick it moved, in steps of 8 ms */
static enum orchard_status chase(int32_t first, uint32_t *state)
{
	int32_t count = orchard_param(0);
	int32_t step = orchard_param(1);
	int32_t laps = orchard_param(2);
	uint32_t now = orchard_now_ms() >> 3;
	uint32_t pos = *state & 0xffffU;
	uint32_t at = *state >> 16;

	if (*state == 0U) {
		/* first tick: light the first LED */
		orchard_hw_set(LEDS, first, 1);
		*state = (now & 0xffffU) << 16 | 1U;
		return ORCHARD_RUNNING;
	}
	if ((uint16_t)(now - at) * 8 < step) {
		return ORCHARD_RUNNING;
	}
	orchard_hw_set(LEDS, first + (int32_t)((pos - 1U) % (uint32_t)count), 0);
	if (pos >= (uint32_t)(count * laps)) {
		return ORCHARD_SUCCESS;
	}
	orchard_hw_set(LEDS, first + (int32_t)(pos % (uint32_t)count), 1);
	*state = (now & 0xffffU) << 16 | (pos + 1U);
	return ORCHARD_RUNNING;
}

ORCHARD_LEAF_DEFINE(1001, "chase", ORCHARD_ACTION,
		    "Lights count LEDs one after the other, step ms each, laps times.", chase,
		    ORCHARD_ARG(ORCHARD_DEFAULT(0), ORCHARD_RANGE(0, 4), ORCHARD_HW(LEDS),
				ORCHARD_DOC("first LED")),
		    ORCHARD_PARAM("count", ORCHARD_DEFAULT(5), ORCHARD_RANGE(1, 5),
				  ORCHARD_DOC("LEDs in the chase")),
		    ORCHARD_PARAM("step", ORCHARD_DEFAULT(150), ORCHARD_RANGE(20, 5000),
				  ORCHARD_UNIT("ms"), ORCHARD_DOC("time on each LED")),
		    ORCHARD_PARAM("laps", ORCHARD_DEFAULT(3), ORCHARD_RANGE(1, 100),
				  ORCHARD_DOC("rounds before success")))
