# C API

Headers:

- `orchard/orchard.h`: tree, nodes, tick and halt (needed by everything)
- `orchard/orchard_json.h`: `orchard_load_json()` from a buffer in memory
- `orchard/orchard_build.h`: build a tree in C instead of loading JSON
- `orchard/orchard_port.h`: clock and `orchard_load_json_file()`, implemented per platform
- `orchard/orchard_report.h`: walk the tree, read each node's last status, print it
- `orchard/orchard_mgmt.h`: Zephyr only, serve the tree over SMP ([smp.md](smp.md))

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

\dotfile init.dot "orchard_init() only stores pointers: the application owns all the memory."

- <b>`pool`</b> holds every node of the loaded tree. One JSON node object uses one pool
  entry. A node is 28 bytes on 32-bit targets. `orchard_node_count()` returns how many
  entries the current tree uses.
- <b>`leaves`</b> is the table of callbacks that tree files can name. Orchard keeps a
  pointer to it, so it must stay valid (a `static const` array is the usual choice).
- <b>`my_context`</b> is passed to every leaf as `user`. Pass `NULL` if the leaves use
  globals.
- <b>`now_ms`</b> is the clock for `wait` nodes. Use `orchard_port_now_ms` from the port, or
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

## Building a tree in code

When the tree is fixed at compile time, `orchard_build.h` builds it with C calls
instead. The nodes come from the same pool, leaf names are resolved the same way, and
the result ticks exactly like a loaded tree. The calls nest like the tree file:

```c
#include <orchard/orchard_build.h>

struct orchard_builder b;

orchard_build_begin(&b, &tree);
struct orchard_node *root = orchard_new_reactive_fallback(&b,
	orchard_new_reactive_sequence(&b,
		orchard_new_condition(&b, "button", 0),
		orchard_new_action(&b, "led_on", 1)),
	orchard_new_action(&b, "led_off", 1));

if (orchard_build_end(&b, root) != 0) {
	printf("%s %s\n", b.err, b.err_name ? b.err_name : "");
}
```

| call                                       | node                                   |
|--------------------------------------------|----------------------------------------|
| `orchard_new_sequence(&b, child, ...)`     | `sequence`, children in tick order     |
| `orchard_new_fallback(&b, child, ...)`     | `fallback`                             |
| `orchard_new_reactive_sequence(&b, ...)`   | `reactive_sequence`                    |
| `orchard_new_reactive_fallback(&b, ...)`   | `reactive_fallback`                    |
| `orchard_new_invert(&b, child)`            | `invert`                               |
| `orchard_new_wait(&b, ms)`                 | `wait`                                 |
| `orchard_new_action(&b, "name", arg)`      | `action`                               |
| `orchard_new_condition(&b, "name", arg)`   | `condition`                            |

The composite macros add the list terminator themselves, so do not end the list with
`NULL`.

Errors are sticky: a call that fails returns NULL and records the first error in
`b.err`, and every call that gets that NULL as a child returns NULL too. So only
`orchard_build_end()` needs checking. It returns -1 and leaves the tree empty if any call
failed, with the same messages as the loader (`unknown leaf name`, with the name in
`b.err_name`; `node pool exhausted`; `invert needs exactly one child`, ...). It also
catches mistakes that cannot happen in a JSON file:

| message                                  | cause                                          |
|------------------------------------------|------------------------------------------------|
| `node already has a parent`              | the same node used twice, which would corrupt the tree |
| `node created but not added to the tree` | a node that is not under the root              |
| `root is a child of another node`        | the root passed to `orchard_build_end()` is used elsewhere |
| `node is not from this tree`             | a node built with another tree's builder       |

`orchard_build_begin()` clears the tree, so building again replaces it, like
reloading. The C arguments are evaluated in an unspecified order, so the nodes may sit
in the pool in any order. That does not matter: the tree order is the order of the
arguments, and reports walk the tree, not the pool.

A tree built in code does not need `orchard_json.c`. If nothing calls
`orchard_load_json()`, the linker drops the parser: in the Zephyr example this saves
about 3 KB of flash. Both examples can build their tree this way
([examples/common/example_tree.c](../examples/common/example_tree.c)).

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

## Reporting

Every node remembers the status it returned the last time it ran, and whether it ran
during the last tick:

```c
enum orchard_status orchard_node_status(const struct orchard_node *node);
bool orchard_node_ticked(const struct orchard_node *node);
```

The status is `ORCHARD_IDLE` for a node that never ran, or that was halted while it was
RUNNING. Nodes that did not run during the last tick keep their old status, so together
the two values show both the current path and what happened before. `tree->ticks` counts
ticks since the tree was loaded, and `tree->gen` changes whenever it is reloaded or
cleared.

`orchard_report.h` walks the tree and names its nodes:

```c
void orchard_visit(const struct orchard_tree *tree, orchard_visit_fn fn, void *ctx);
const char *orchard_node_type_name(const struct orchard_node *node); /* "wait", "condition", ... */
const char *orchard_node_leaf_name(const struct orchard_node *node); /* "button", or NULL */
const char *orchard_status_name(enum orchard_status status);         /* "RUNNING", ... */
```

`orchard_visit()` calls `fn` for every node in pre-order (parent before children), with
the node's position in that order and its depth.

`orchard_print()` uses it to print one line per node, through a callback so it works with
`puts`, the Zephyr shell or a log:

```c
static void print_line(void *ctx, const char *line)
{
	puts(line);
}

orchard_print(&tree, print_line, NULL);
```

```
* RUNNING reactive_fallback
* RUNNING   reactive_sequence
* SUCCESS     condition button 0
* RUNNING     sequence
  SUCCESS       action led_on 1
* RUNNING       wait 100ms
  FAILURE   reactive_sequence
  IDLE      sequence
```

`*` marks the nodes ticked during the last tick. In this example button 0 is held, so the
first branch is blinking LED 1 and waiting. The second branch failed on an earlier tick,
and the idle branch was halted.

`orchard_print()` uses `snprintf()` from `<stdio.h>`. The rest of the core does not need
stdio, and `orchard_visit()` is enough to build your own report.

## Threads

A tree is not thread-safe. Tick it, load it, halt it and read its status from one thread,
or protect all of these with one lock. The examples let the shell set flags or overrides
with atomics, and the tree thread acts on them. In `app/basic` of the parent project,
`bt reload` sets a flag and the tree thread reloads between two ticks, while `bt tree`
and the SMP group take the tree's mutex to read it.

Leaves run in the ticking thread. Keep them short: a leaf that blocks delays the whole
tree. For slow work, start it in the leaf, return RUNNING, and check for completion on
later ticks.

## Using from C++

Orchard is compiled as C, and every header declares its functions inside
`extern "C"`. A C++ program includes the headers and links against the library as it
is. The headers build without warnings as C++11, C++17 and C++20, with GCC and Clang.

- **Leaves are plain functions.** A leaf is an `orchard_leaf_fn`, so it can be a free
  function, a static member function or a lambda without captures. For per-object state,
  pass the object as the `user` pointer of `orchard_init()` and call its methods from an
  adapter. Lambdas that capture variables cannot be passed.
- **Exceptions must not leave a leaf.** `orchard_tick()` is C code: an exception thrown
  through it skips updating the node statuses and leaves the tree inconsistent. Catch
  everything in the leaf and return `ORCHARD_FAILURE`, and mark the leaf `noexcept`.
- **Linkage.** Strictly, the C++ standard gives C++ functions a different language
  linkage than the C function pointers orchard expects. GCC, Clang and MSVC (and QNX's
  `qcc`, which is GCC) treat them the same. For strict portability, define the leaves
  inside `extern "C"`.
- **Memory is still the application's.** `std::array<orchard_node, 64>` works as the
  pool, passed with `.data()` and `.size()`. Orchard never allocates, so it needs no
  allocator.
- **Zephyr.** The same headers work in a Zephyr C++ application (`CONFIG_CPP=y`).

[examples/cpp](../examples/cpp/README.md) puts these together: member functions as leaves
through a template adapter that catches exceptions, a simulated clock, and a scripted run
that CMake also uses as a test.

## Stack and memory

- No heap allocation, anywhere.
- RAM: `sizeof(struct orchard_node)` × pool size, plus one `struct orchard_tree`
  (40 bytes on 32-bit targets), plus the file buffer if you load from a file.
- Each tick first clears the "ticked" flag of every node, one byte write per node.
- Stack while loading: the parser recurses once per level of JSON nesting, capped at
  `ORCHARD_JSON_MAX_DEPTH` (24). 2 KiB of thread stack is plenty, even with `-Og`.
- Stack while ticking: one recursion per tree level, a few dozen bytes each.
