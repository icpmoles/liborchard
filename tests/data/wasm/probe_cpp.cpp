/*
 * SPDX-License-Identifier: MIT
 *
 * probe.c in C++: the same model with its own id and name, built by the C++ side of
 * orchard_leaf.h. A global object with a constructor checks that the constructors ran
 * (orchard_leaf_info calls them): the first tick fails if they did not.
 */
#include "orchard_leaf.h"

namespace {

volatile int32_t seed = 6; /* volatile: the compiler cannot fold the constructor */

struct Answer {
	int32_t value;
	Answer() : value(seed * 7) {}
};

Answer answer;

template <typename T> constexpr T clamp(T v, T lo, T hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

char line[] = "done at ....... ms, led ok";

enum orchard_status probe(int32_t led, uint32_t *state)
{
	uint32_t now = orchard_now_ms();

	if (answer.value != 42) {
		return ORCHARD_FAILURE;
	}
	*state += 1;
	orchard_out_int(static_cast<int32_t>(*state));
	orchard_hw_set(0, led, clamp<int32_t>(static_cast<int32_t>(*state), 0, 1000));
	if (orchard_hw_get(0, led) != static_cast<int32_t>(*state)) {
		return ORCHARD_FAILURE;
	}
	if (*state < static_cast<uint32_t>(orchard_param(0))) {
		return ORCHARD_RUNNING;
	}
	for (int i = 14; i >= 8; i--) {
		line[i] = static_cast<char>('0' + now % 10U);
		now /= 10U;
	}
	orchard_log(line);
	return ORCHARD_SUCCESS;
}

} // namespace

ORCHARD_LEAF_DEFINE(1103, "probe_cpp", ORCHARD_ACTION, "Test leaf: uses every device function.",
		    probe, ORCHARD_ARG(ORCHARD_DEFAULT(0), ORCHARD_RANGE(0, 4), ORCHARD_HW(0)),
		    ORCHARD_PARAM("limit", ORCHARD_DEFAULT(5), ORCHARD_RANGE(1, 1000),
				  ORCHARD_DOC("ticks before success")),
		    ORCHARD_PARAM_BOOL("flag", ORCHARD_DEFAULT(1)),
		    ORCHARD_OUT(ORCHARD_DOC("ticks so far")))
