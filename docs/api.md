# C API

Headers:

- `orchard/orchard.h`: tree, nodes, tick and halt (needed by everything)
- `orchard/orchard_json.h`: `orchard_load_json()` from a buffer in memory
- `orchard/orchard_port.h`: clock and `orchard_load_json_file()`, implemented per platform

## Setting up a tree

```c
#include <orchard/orchard.h>
#include <orchard/orchard_port.h>

static const struct orchard_leaf_def leaves[] = {
	{"button", leaf_button},
	{"led_on", leaf_led_on},
};

static struct orchard_node pool[64];
static struct orchard_tree tree;

orchard_init(&tree, pool, ARRAY_SIZE(pool), leaves, ARRAY_SIZE(leaves),
	     &my_context, orchard_port_now_ms);
```

- **`pool`** holds every node of the loaded tree. One JSON node object uses one pool
  entry. A node is 28 bytes on 32-bit targets. `orchard_node_count()` returns how many
  entries the current tree uses.
- **`leaves`** is the table of callbacks that tree files can name. Orchard keeps a
  pointer to it, so it must stay valid (a `static const` array is the usual choice).
- **`my_context`** is passed to every leaf as `user`. Pass `NULL` if the leaves use
  globals.
- **`now_ms`** is the clock for `wait` nodes. Use `orchard_port_now_ms` from the port, or
  your own function returning monotonic milliseconds (wraparound is handled).

## Loading

From memory (a buffer, a string compiled into the image, a flash region):

```c
struct orchard_json_error err;

if (orchard_load_json(&tree, json, json_len, &err) != 0) {
	printf("%u:%u: %s\n", err.line, err.col, err.msg);
}
```

From a file, through the port:

```c
static char buf[4096];

int rc = orchard_load_json_file(&tree, "/lfs1/tree.json", buf, sizeof(buf), &err);
```

`orchard_load_json_file()` returns 0, a negative errno if the file could not be read
(`-ENOENT`, `-EFBIG` if it is larger than `buf`, ...), or -1 if the JSON is not a valid
tree. In every error case `err.msg` says what went wrong.

The loader stores no strings, so `buf` (or `json`) can be reused or freed as soon as
loading returns. Leaf names are resolved to function pointers during loading, so ticks
never compare strings.

Loading replaces the previous tree. It does not halt it first: call `orchard_halt()`
before reloading if the old tree may be RUNNING and your leaves care (see below).

## Ticking

```c
for (;;) {
	orchard_tick(&tree);
	sleep_ms(10);
}
```

`orchard_tick()` returns the root's status. Most applications ignore it and tick
forever. It returns FAILURE when no tree is loaded.

`orchard_halt()` resets every RUNNING node, so the next tick starts the whole tree
over.

## Writing leaves

```c
typedef enum orchard_status (*orchard_leaf_fn)(void *user, int32_t arg, uint32_t *state);
```

- `user`: the pointer given to `orchard_init()`
- `arg`: the node's `"arg"` from the tree file (0 if missing)
- `state`: 32 bits of storage that belong to this node

`*state` is 0 whenever the node starts: on its first tick, on the tick after it
returned SUCCESS or FAILURE, and after it was halted. A leaf that returns RUNNING can
keep progress in it.

A condition:

```c
static enum orchard_status leaf_button(void *user, int32_t arg, uint32_t *state)
{
	if (arg < 0 || arg >= NUM_BUTTON) {
		return ORCHARD_FAILURE;
	}
	return button_pressed(arg) ? ORCHARD_SUCCESS : ORCHARD_FAILURE;
}
```

An action that takes several ticks and keeps its progress in `*state` (here: wait
until button `arg` has been pressed and released):

```c
static enum orchard_status leaf_click(void *user, int32_t arg, uint32_t *state)
{
	bool pressed = button_pressed(arg);

	if (*state == 0) {
		/* Waiting for the press */
		if (pressed) {
			*state = 1;
		}
		return ORCHARD_RUNNING;
	}
	/* Waiting for the release */
	return pressed ? ORCHARD_RUNNING : ORCHARD_SUCCESS;
}
```

Leaves are not told when they are halted: the node's state is reset, and the
callback is simply not called again. If an action must clean up (stop a motor), give
the tree a branch that does it, or check for it in the application.

Check `arg` in every leaf: it comes from a file, not from the compiler.

## Threads

A tree is not thread-safe. Tick it, load it and halt it from one thread. The examples
let the shell set flags or overrides with atomics, and the tree thread acts on them.
In `app/basic` of the parent project, `bt reload` sets a flag, and the tree thread
reloads between two ticks.

Leaves run in the ticking thread. Keep them short: a leaf that blocks delays the whole
tree. For slow work, start it in the leaf, return RUNNING, and check for completion on
later ticks.

## Stack and memory

- No heap allocation, anywhere.
- RAM: `sizeof(struct orchard_node)` × pool size, plus one `struct orchard_tree`
  (about 32 bytes), plus the file buffer if you load from a file.
- Stack while loading: the parser recurses once per level of JSON nesting, capped at
  `ORCHARD_JSON_MAX_DEPTH` (24). 2 KiB of thread stack is plenty, even with `-Og`.
- Stack while ticking: one recursion per tree level, a few dozen bytes each.
