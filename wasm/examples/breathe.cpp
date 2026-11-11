/*
 * SPDX-License-Identifier: MIT
 *
 * A leaf in C++ for app/basic: LED `arg` (catalog hardware group 0) fades in and out,
 * "period" ms per breath, "breaths" times; then it goes off and the node succeeds.
 *
 * The brightness curve is a table the compiler computes (constexpr): the module only
 * carries the 33 numbers. Same header as C (orchard_leaf.h); no C++ library at run
 * time, so no new, exceptions or RTTI.
 */
#include "orchard_leaf.h"

namespace {

constexpr int32_t LEDS = 0; /* hardware group of the LEDs in app/basic's catalog */

template <int N> struct Curve {
	int16_t level[N + 1];
};

/* Perceived brightness grows with the square of the duty cycle: per mille, 0..1000 */
template <int N> constexpr Curve<N> square_curve()
{
	Curve<N> c{};
	for (int i = 0; i <= N; i++) {
		c.level[i] = static_cast<int16_t>(i * i * 1000 / (N * N));
	}
	return c;
}

constexpr int STEPS = 32;
constexpr auto curve = square_curve<STEPS>();
static_assert(curve.level[0] == 0 && curve.level[STEPS] == 1000);

/* app/basic: 0 off, 1 on, 2..1000 brightness in per mille */
void set_level(int32_t led, int32_t per_mille)
{
	orchard_hw_set(LEDS, led, per_mille < 2 ? 0 : per_mille);
}

/* state: when the node started, in ms, plus one (0: not started yet) */
enum orchard_status breathe(int32_t led, uint32_t *state)
{
	const auto period = static_cast<uint32_t>(orchard_param(0));
	const auto breaths = static_cast<uint32_t>(orchard_param(1));
	const uint32_t now = orchard_now_ms();

	if (*state == 0U) {
		*state = now + 1U;
	}
	const uint32_t elapsed = now - (*state - 1U);
	if (elapsed >= period * breaths) {
		set_level(led, 0);
		return ORCHARD_SUCCESS;
	}
	/* up for half a period, down for the other half */
	const uint32_t phase = elapsed % period;
	const uint32_t half = period / 2U;
	const uint32_t up = phase < half ? phase : period - phase;
	set_level(led, curve.level[up * STEPS / half]);
	return ORCHARD_RUNNING;
}

} // namespace

ORCHARD_LEAF_DEFINE(1004, "breathe", ORCHARD_ACTION,
		    "LED arg fades in and out, period ms per breath, breaths times.", breathe,
		    ORCHARD_ARG(ORCHARD_DEFAULT(0), ORCHARD_RANGE(0, 4), ORCHARD_HW(LEDS),
				ORCHARD_DOC("LED")),
		    ORCHARD_PARAM("period", ORCHARD_DEFAULT(2000), ORCHARD_RANGE(200, 10000),
				  ORCHARD_UNIT("ms"), ORCHARD_DOC("time of one breath")),
		    ORCHARD_PARAM("breaths", ORCHARD_DEFAULT(3), ORCHARD_RANGE(1, 100),
				  ORCHARD_DOC("breaths before success")))
