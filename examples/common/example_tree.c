/*
 * SPDX-License-Identifier: MIT
 *
 * The same tree as examples/zephyr/tree.json and examples/posix/tree.json,
 * built with orchard_build.h. Earlier branches win, re-checked every tick.
 */

#include "example_tree.h"

int example_tree_build(struct orchard_builder *b, struct orchard_tree *tree)
{
	orchard_build_begin(b, tree);

	struct orchard_node *root = orchard_new_reactive_fallback(b,
		/* Hold button 0: LED 1 blinks fast */
		orchard_new_reactive_sequence(b,
			orchard_new_condition(b, "button", 0),
			orchard_new_sequence(b,
				orchard_new_action(b, "led_on", 1),
				orchard_new_wait(b, 100),
				orchard_new_action(b, "led_off", 1),
				orchard_new_wait(b, 100))),

		/* Hold button 1 (but not button 2): LEDs 2 and 3 on */
		orchard_new_reactive_sequence(b,
			orchard_new_condition(b, "button", 1),
			orchard_new_invert(b, orchard_new_condition(b, "button", 2)),
			orchard_new_action(b, "led_on", 2),
			orchard_new_action(b, "led_on", 3)),

		/* Idle: clear the outputs, heartbeat on LED 0 */
		orchard_new_sequence(b,
			orchard_new_action(b, "led_off", 1),
			orchard_new_action(b, "led_off", 2),
			orchard_new_action(b, "led_off", 3),
			orchard_new_action(b, "led_on", 0),
			orchard_new_wait(b, 500),
			orchard_new_action(b, "led_off", 0),
			orchard_new_wait(b, 500)));

	return orchard_build_end(b, root);
}
