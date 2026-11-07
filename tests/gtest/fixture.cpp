/*
 * SPDX-License-Identifier: MIT
 */

#include "fixture.h"

namespace orchard_test {

orchard_time_t now_ms;

orchard_time_t clock_ms() { return now_ms; }

namespace {

Io &io_of(void *user) { return *static_cast<Io *>(user); }

bool in_range(int32_t arg, int32_t n) { return arg >= 0 && arg < n; }

orchard_status button(void *user, int32_t arg, uint32_t *)
{
	return in_range(arg, 3) && io_of(user).button[arg] ? ORCHARD_SUCCESS : ORCHARD_FAILURE;
}

orchard_status click(void *user, int32_t arg, uint32_t *state)
{
	bool pressed = in_range(arg, 3) && io_of(user).button[arg];

	if (*state == 0) {
		if (pressed) {
			*state = 1;
		}
		return ORCHARD_RUNNING;
	}
	return pressed ? ORCHARD_RUNNING : ORCHARD_SUCCESS;
}

orchard_status hold(void *user, int32_t arg, uint32_t *)
{
	return in_range(arg, 3) && io_of(user).button[arg] ? ORCHARD_RUNNING : ORCHARD_SUCCESS;
}

orchard_status set_led(void *user, int32_t arg, int value)
{
	if (!in_range(arg, 5)) {
		return ORCHARD_FAILURE;
	}
	bool &led = io_of(user).led[arg];
	led = (value < 0) ? !led : value != 0;
	return ORCHARD_SUCCESS;
}

orchard_status led_on(void *user, int32_t arg, uint32_t *) { return set_led(user, arg, 1); }
orchard_status led_off(void *user, int32_t arg, uint32_t *) { return set_led(user, arg, 0); }
orchard_status led_toggle(void *user, int32_t arg, uint32_t *) { return set_led(user, arg, -1); }

orchard_status count(void *user, int32_t, uint32_t *)
{
	io_of(user).calls++;
	return ORCHARD_SUCCESS;
}

orchard_status fail(void *, int32_t, uint32_t *) { return ORCHARD_FAILURE; }

orchard_status running(void *user, int32_t, uint32_t *)
{
	io_of(user).calls++;
	return ORCHARD_RUNNING;
}

orchard_status steps(void *user, int32_t arg, uint32_t *state)
{
	io_of(user).last_state = *state;
	if (*state >= static_cast<uint32_t>(arg)) {
		return ORCHARD_SUCCESS;
	}
	(*state)++;
	return ORCHARD_RUNNING;
}

orchard_status bogus(void *, int32_t, uint32_t *) { return static_cast<orchard_status>(7); }

void collect(void *ctx, const orchard_node *node, size_t, unsigned int)
{
	static_cast<std::vector<const orchard_node *> *>(ctx)->push_back(node);
}

} // namespace

const orchard_leaf_def leaves[] = {
	{"button", button, nullptr, nullptr, nullptr, 0},
	{"click", click, nullptr, nullptr, nullptr, 0},
	{"hold", hold, nullptr, nullptr, nullptr, 0},
	{"led_on", led_on, nullptr, nullptr, nullptr, 0},
	{"led_off", led_off, nullptr, nullptr, nullptr, 0},
	{"led_toggle", led_toggle, nullptr, nullptr, nullptr, 0},
	{"count", count, nullptr, nullptr, nullptr, 0},
	{"fail", fail, nullptr, nullptr, nullptr, 0},
	{"running", running, nullptr, nullptr, nullptr, 0},
	{"steps", steps, nullptr, nullptr, nullptr, 0},
	{"bogus", bogus, nullptr, nullptr, nullptr, 0},
};
const size_t num_leaves = sizeof(leaves) / sizeof(leaves[0]);

void OrchardTest::SetUp()
{
	now_ms = 0;
	std::memset(&err, 0, sizeof(err));
	orchard_init(&tree, pool, pool_size, leaves, num_leaves, &io, clock_ms);
}

void OrchardTest::load(const char *json)
{
	ASSERT_EQ(orchard_load_json(&tree, json, std::strlen(json), &err), 0)
		<< err.line << ":" << err.col << ": " << err.msg;
}

orchard_status OrchardTest::tick(uint32_t tick_ms)
{
	orchard_status s = orchard_tick(&tree);

	now_ms += tick_ms;
	return s;
}

std::vector<const orchard_node *> OrchardTest::nodes() const
{
	std::vector<const orchard_node *> out;

	orchard_visit(&tree, collect, &out);
	return out;
}

std::string OrchardTest::snapshot() const
{
	std::string out;

	for (const orchard_node *n : nodes()) {
		if (!out.empty()) {
			out += ' ';
		}
		if (!orchard_node_ticked(n)) {
			out += '-';
			continue;
		}
		switch (orchard_node_status(n)) {
		case ORCHARD_SUCCESS:
			out += "success";
			break;
		case ORCHARD_FAILURE:
			out += "failure";
			break;
		case ORCHARD_RUNNING:
			out += "running";
			break;
		default:
			out += "idle";
			break;
		}
	}
	return out;
}

} // namespace orchard_test
