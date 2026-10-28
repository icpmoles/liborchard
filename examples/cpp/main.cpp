/*
 * SPDX-License-Identifier: MIT
 *
 * C++ example: the example tree driving a simulated board, with the leaves as
 * member functions of a class.
 *
 *   orchard_cpp_demo [tree.json]
 *
 * Instead of reading the keyboard, it plays a fixed timeline of button presses
 * on a simulated clock, so a run takes no time and always prints the same
 * thing. Each line is a button event or a change of the LEDs.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

#include <orchard/orchard.h>
#include <orchard/orchard_port.h>
#include <orchard/orchard_report.h>

namespace {

constexpr uint32_t tick_ms = 10;

/* Simulated time. The clock passed to orchard_init() is a plain function, so it reads a global */
uint32_t sim_now_ms = 0;

uint32_t sim_clock() { return sim_now_ms; }

class Board {
public:
	/*
	 * The leaves. arg comes from the tree file, not from the compiler, so
	 * at() checks it: a bad index throws, and leaf() turns that into FAILURE.
	 */
	orchard_status button(int32_t arg, uint32_t *)
	{
		return buttons_.at(index(arg)) ? ORCHARD_SUCCESS : ORCHARD_FAILURE;
	}

	orchard_status led_on(int32_t arg, uint32_t *) { return set_led(arg, true); }

	orchard_status led_off(int32_t arg, uint32_t *) { return set_led(arg, false); }

	orchard_status led_toggle(int32_t arg, uint32_t *)
	{
		return set_led(arg, !leds_.at(index(arg)));
	}

	void press(std::size_t id, bool pressed) { buttons_.at(id) = pressed; }

	/* Print the LEDs if they changed since the last call */
	void show_leds(uint32_t now)
	{
		if (leds_ == shown_) {
			return;
		}
		shown_ = leds_;
		std::printf("%6lu ms  leds ", static_cast<unsigned long>(now));
		for (bool on : leds_) {
			std::putchar(on ? '*' : '.');
		}
		std::putchar('\n');
	}

private:
	static std::size_t index(int32_t arg)
	{
		if (arg < 0) {
			throw std::out_of_range("negative index");
		}
		return static_cast<std::size_t>(arg);
	}

	orchard_status set_led(int32_t arg, bool on)
	{
		leds_.at(index(arg)) = on;
		return ORCHARD_SUCCESS;
	}

	std::array<bool, 3> buttons_{};
	std::array<bool, 5> leds_{};
	std::array<bool, 5> shown_{{true, true, true, true, true}}; /* force a first print */
};

/*
 * Adapts a member function to orchard_leaf_fn: the tree's user pointer is the
 * Board. Exceptions must not travel through orchard's C code, so they stop
 * here and the leaf fails.
 */
template <orchard_status (Board::*Fn)(int32_t, uint32_t *)>
orchard_status leaf(void *user, int32_t arg, uint32_t *state) noexcept
{
	try {
		return (static_cast<Board *>(user)->*Fn)(arg, state);
	} catch (const std::exception &e) {
		std::fprintf(stderr, "leaf failed: %s\n", e.what());
		return ORCHARD_FAILURE;
	}
}

const orchard_leaf_def leaves[] = {
	{"button", leaf<&Board::button>},
	{"led_on", leaf<&Board::led_on>},
	{"led_off", leaf<&Board::led_off>},
	{"led_toggle", leaf<&Board::led_toggle>},
};

struct Event {
	uint32_t at_ms;
	std::size_t button;
	bool pressed;
};

/* Each branch of the tree in turn: blink, LEDs 2 and 3, blocked by button 2, idle */
const Event timeline[] = {
	{1200, 0, true},  {1700, 0, false},
	{2200, 1, true},  {2600, 2, true},
	{2900, 1, false}, {2900, 2, false},
};
constexpr uint32_t end_ms = 3500;

std::array<orchard_node, 64> pool;
std::array<char, 4096> file_buf;

} // namespace

int main(int argc, char **argv)
{
	const char *path = (argc > 1) ? argv[1] : "examples/posix/tree.json";
	Board board;
	orchard_tree tree;
	orchard_json_error err;

	orchard_init(&tree, pool.data(), pool.size(), leaves, sizeof(leaves) / sizeof(leaves[0]),
		     &board, sim_clock);
	int rc = orchard_load_json_file(&tree, path, file_buf.data(), file_buf.size(), &err);
	if (rc != 0) {
		std::fprintf(stderr, "%s:%u:%u: %s (%d)\n", path, err.line, err.col, err.msg, rc);
		return EXIT_FAILURE;
	}
	std::printf("loaded %s: %zu/%zu nodes\n", path, orchard_node_count(&tree), pool.size());

	const Event *next = timeline;
	const Event *const last = timeline + sizeof(timeline) / sizeof(timeline[0]);

	for (sim_now_ms = 0; sim_now_ms <= end_ms; sim_now_ms += tick_ms) {
		for (; next != last && next->at_ms <= sim_now_ms; ++next) {
			board.press(next->button, next->pressed);
			std::printf("%6lu ms  button %zu %s\n", static_cast<unsigned long>(sim_now_ms),
				    next->button, next->pressed ? "pressed" : "released");
		}
		orchard_tick(&tree);
		board.show_leds(sim_now_ms);
	}

	std::printf("\ntree after the last tick:\n");
	orchard_print(&tree, [](void *, const char *line) { std::puts(line); }, nullptr);
	return EXIT_SUCCESS;
}
