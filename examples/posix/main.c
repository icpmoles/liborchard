/*
 * SPDX-License-Identifier: MIT
 *
 * POSIX demo: simulated buttons and LEDs driven by a tree loaded from JSON.
 *
 *   orchard_demo [tree.json]
 *   orchard_demo --code       same tree, built in C (examples/common/example_tree.c)
 *
 * Type a button number and Enter to toggle it (pressed/released), "t" to
 * print the tree with the status of the last tick, "r" to reload the tree
 * file (or build it again), "q" to quit. LED states are printed when they change.
 */

#define _POSIX_C_SOURCE 200809L

#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <orchard/orchard.h>
#include <orchard/orchard_port.h>
#include <orchard/orchard_report.h>

#include "example_tree.h"

#define NUM_BUTTONS 3
#define NUM_LEDS 5
#define TICK_MS 10

struct io {
	bool button[NUM_BUTTONS];
	bool led[NUM_LEDS];
};

static enum orchard_status button(void *user, int32_t arg, uint32_t *state)
{
	struct io *io = user;

	(void)state;
	if (arg < 0 || arg >= NUM_BUTTONS) {
		return ORCHARD_FAILURE;
	}
	return io->button[arg] ? ORCHARD_SUCCESS : ORCHARD_FAILURE;
}

static enum orchard_status set_led(void *user, int32_t arg, int value)
{
	struct io *io = user;

	if (arg < 0 || arg >= NUM_LEDS) {
		return ORCHARD_FAILURE;
	}
	io->led[arg] = (value < 0) ? !io->led[arg] : (value != 0);
	return ORCHARD_SUCCESS;
}

static enum orchard_status led_on(void *user, int32_t arg, uint32_t *state)
{
	(void)state;
	return set_led(user, arg, 1);
}

static enum orchard_status led_off(void *user, int32_t arg, uint32_t *state)
{
	(void)state;
	return set_led(user, arg, 0);
}

static enum orchard_status led_toggle(void *user, int32_t arg, uint32_t *state)
{
	(void)state;
	return set_led(user, arg, -1);
}

static const struct orchard_leaf_def leaves[] = {
	ORCHARD_LEAF("button", button),
	ORCHARD_LEAF("led_on", led_on),
	ORCHARD_LEAF("led_off", led_off),
	ORCHARD_LEAF("led_toggle", led_toggle),
};

static struct orchard_node pool[64];
static char file_buf[4096];

/* path NULL: build the tree in C instead of loading a file */
static bool load(struct orchard_tree *tree, const char *path)
{
	if (path == NULL) {
		struct orchard_builder b;

		if (example_tree_build(&b, tree) != 0) {
			fprintf(stderr, "example_tree_build: %s%s%s\n", b.err,
				b.err_name != NULL ? ": " : "", b.err_name != NULL ? b.err_name : "");
			return false;
		}
		path = "example_tree.c";
	} else {
		struct orchard_json_error err;
		int rc = orchard_load_json_file(tree, path, file_buf, sizeof(file_buf), &err);

		if (rc != 0) {
			fprintf(stderr, "%s:%u:%u: %s (%d)\n", path, err.line, err.col, err.msg,
				rc);
			return false;
		}
	}
	printf("loaded %s: %zu/%zu nodes\n", path, orchard_node_count(tree),
	       sizeof(pool) / sizeof(pool[0]));
	return true;
}

static void print_io(const struct io *io)
{
	printf("buttons ");
	for (int i = 0; i < NUM_BUTTONS; i++) {
		printf("%c", io->button[i] ? '#' : '.');
	}
	printf("  leds ");
	for (int i = 0; i < NUM_LEDS; i++) {
		printf("%c", io->led[i] ? '*' : '.');
	}
	printf("\n");
	fflush(stdout);
}

static void print_line(void *ctx, const char *line)
{
	(void)ctx;
	puts(line);
}

/* Handle one line of stdin, returns false on quit/EOF */
static bool handle_input(struct orchard_tree *tree, const char *path, struct io *io)
{
	char line[32];

	if (fgets(line, sizeof(line), stdin) == NULL || line[0] == 'q') {
		return false;
	}
	if (line[0] == 'r') {
		orchard_halt(tree);
		load(tree, path);
	} else if (line[0] == 't') {
		printf("tick %lu\n", (unsigned long)tree->ticks);
		orchard_print(tree, print_line, NULL);
		fflush(stdout);
	} else if (line[0] >= '0' && line[0] < '0' + NUM_BUTTONS) {
		io->button[line[0] - '0'] = !io->button[line[0] - '0'];
	}
	return true;
}

int main(int argc, char **argv)
{
	const char *path = (argc > 1) ? argv[1] : "examples/posix/tree.json";
	struct orchard_tree tree;
	struct io io = {0};
	struct io shown;

	if (strcmp(path, "--code") == 0) {
		path = NULL;
	}
	orchard_init(&tree, pool, sizeof(pool) / sizeof(pool[0]), leaves,
		     sizeof(leaves) / sizeof(leaves[0]), &io, orchard_port_now_ms);
	if (!load(&tree, path)) {
		return EXIT_FAILURE;
	}
	printf("type 0-%d + Enter to toggle a button, t to print the tree, r to reload, q to quit\n",
	       NUM_BUTTONS - 1);

	/* Force a first print */
	memset(&shown, 0xff, sizeof(shown));

	for (;;) {
		struct pollfd pfd = {.fd = STDIN_FILENO, .events = POLLIN};

		/* The poll timeout doubles as the tick period */
		if (poll(&pfd, 1, TICK_MS) > 0 && !handle_input(&tree, path, &io)) {
			break;
		}

		orchard_tick(&tree);

		if (memcmp(&io, &shown, sizeof(io)) != 0) {
			shown = io;
			print_io(&io);
		}
	}
	return EXIT_SUCCESS;
}
