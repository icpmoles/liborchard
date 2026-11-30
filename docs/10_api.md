# C API

Headers:

- `orchard/orchard.h`: tree, nodes, tick and halt (needed by everything)
- `orchard/orchard_json.h`: `orchard_load_json()` from a buffer in memory
- `orchard/orchard_build.h`: build a tree in C instead of loading JSON
- `orchard/orchard_port.h`: clock and `orchard_load_json_file()`, implemented per platform
- `orchard/orchard_report.h`: walk the tree, read each node's last status, print it
- `orchard/orchard_trace.h`: stable node IDs, the trace ring, per-node stats
  ([15_learning.md](15_learning.md))
- `orchard/orchard_mgmt.h`: Zephyr only, serve the tree over SMP ([65_smp.md](65_smp.md))
- `orchard/orchard.hpp`: C++14 interface, trees checked by the compiler
  ([Using from C++](#using-from-c))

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
  entry. A node is 28 bytes on 32-bit targets, 32 with the 64-bit clock, and 48 on 64-bit
  targets. `orchard_node_count()` returns how many
  entries the current tree uses.
- <b>`leaves`</b> is the table of callbacks that tree files can name. Orchard keeps a
  pointer to it, so it must stay valid (a `static const` array is the usual choice).
- <b>`my_context`</b> is passed to every leaf as `user`. Pass `NULL` if the leaves use
  globals.
- <b>`now_ms`</b> is the clock for `wait` nodes. Use `orchard_port_now_ms` from the port, or
  your own function returning monotonic milliseconds as an `orchard_time_t` (wraparound is
  handled).

### Clock width

`orchard_time_t`, the type of the clock, is 32 or 64 bits:

| | 32-bit | 64-bit |
|---|---|---|
| Zephyr | `CONFIG_ORCHARD_TIME_32BIT` | `CONFIG_ORCHARD_TIME_64BIT` |
| CMake | `-DORCHARD_TIME_64BIT=OFF` | `-DORCHARD_TIME_64BIT=ON` |
| default | 32-bit CPUs | 64-bit CPUs |
| `orchard_port_now_ms()` | wraps every 49.7 days | does not wrap |
| node size on a 32-bit CPU | 28 bytes | 32 bytes |

A 32-bit clock goes back to 0 after 2^32 ms, 49.7 days. A `wait` still ends on time
across the wrap, because it never compares two clock values: it computes
`now - start` in unsigned arithmetic, which is modulo 2^32 and so gives the true
distance. A 100 ms wait that starts at 4,294,967,200, 96 ms before the wrap, sees
`4 - 4,294,967,200 = 100` when the clock reads 4, and succeeds. Comparing values instead,
or storing a deadline `start + ms`, would end such a wait at once or never.

This holds when:

- the wait is shorter than 2^32 ms, which `ms` being an `int32_t` (at most 24.8 days)
  guarantees;
- the clock wraps at exactly 2^32, as `orchard_port_now_ms()` does; a custom clock built
  on a 24-bit timer, or on a tick counter that wraps before the conversion to
  milliseconds, does not;
- a running wait is ticked at least once every 49.7 days; a longer pause loses whole
  multiples of 2^32 ms, and the wait runs on.

Code that compares clock values directly (`now > saved`, in a leaf or in the
application) is wrong across the wrap: use the same `now - start >= duration` pattern,
or the 64-bit clock, which does not wrap. Pick 64-bit when the application uses the clock
for timestamps, such as logs or uptime reports. On Zephyr both read the
same 64-bit kernel uptime (`k_uptime_get_32()` is its low half), so the 32-bit clock is not
faster, only smaller.

The width must be the same for the library and the code that includes its headers. Kconfig
and the CMake option see to that; when building the sources some other way, define
`ORCHARD_TIME_64BIT` to 0 or 1 for all of them. A custom clock must return `orchard_time_t`:
a `uint32_t` function does not convert to the 64-bit clock pointer.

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

### Parameters

A leaf that needs more than `arg` declares parameters: named integers, each with a
default, that a tree sets per node. Give them to the leaf's table entry with
`ORCHARD_LEAF_PARAMS()`, and give the tree storage for the values with
`orchard_set_params()`, one `struct orchard_param` per value a tree sets:

```c
enum { GLOW_MAX, GLOW_PERIOD };

static const struct orchard_param_def glow_params[] = {
	[GLOW_MAX] = ORCHARD_PARAM("max", 100),       /* peak brightness, percent */
	[GLOW_PERIOD] = ORCHARD_PARAM("period", 2000), /* ms */
};

static const struct orchard_leaf_def leaves[] = {
	ORCHARD_LEAF_PARAMS("glow", leaf_glow, NULL, NULL, glow_params),
};

static struct orchard_param params[16];

orchard_init(&tree, pool, ARRAY_SIZE(pool), leaves, ARRAY_SIZE(leaves), NULL, orchard_port_now_ms);
orchard_set_params(&tree, params, ARRAY_SIZE(params));
```

A tree sets them as keys of the node, a literal or an entry:

```json
{ "type": "action", "name": "glow", "arg": 2, "max": 60, "period": "{glow_ms}" }
```

The leaf reads them with `orchard_leaf_param()`, during its call or its init hook. A
parameter bound to an entry gives the entry's current value; one the node does not set
gives its default:

```c
static enum orchard_status leaf_glow(void *user, int32_t arg, uint32_t *state)
{
	int32_t max = CLAMP(orchard_leaf_param(&tree, GLOW_MAX), 0, 100);
	...
}
```

A threaded leaf reads them with `orchard_worker_param()`, as they were when its run
started. A leaf has at most `ORCHARD_PARAMS_MAX` (6) parameters. Each value a node sets
takes one entry of the storage; parameters left at their default take none. A tree that
sets more than the storage holds fails to load ("more leaf parameters than the parameter
storage"). The builder sets them with `orchard_with_param()` and `orchard_bind_param()`.

A parameter may be fixed-point (`ORCHARD_PARAM_Q()`), and any value may come from the
parameter vector (`"$p3"`): see [15_learning.md](15_learning.md#typed-leaf-parameters).

In the catalog of the device protocol, parameters are the leaf's in ports after `arg`,
with the same names, order and defaults; `orchard_catalog_check()` compares them.
Like `arg`, their values come from a file: check or clamp them.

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

```txt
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

Orchard is compiled as C, and every C header declares its functions inside
`extern "C"`. A C++ program can use the C API directly. `orchard/orchard.hpp` adds a C++
interface on top, header-only, for C++14 and later:

- trees written as nested calls, checked and laid out by the compiler
- `orchard::Tree<N>`, a tree that owns a pool of `N` nodes
- `orchard::member_leaf`, to use member functions as leaves

It allocates nothing, builds with and without exceptions and RTTI, and needs nothing from
the C++ standard library beyond `<cstddef>` and `<cstdint>`, so Zephyr's minimal C++
library is enough.

```cpp
#include <orchard/orchard.hpp>

class Board {
public:
	orchard_status button(int32_t arg, uint32_t *state);
	orchard_status led_on(int32_t arg, uint32_t *state);
	orchard_status led_off(int32_t arg, uint32_t *state);
};

constexpr orchard_leaf_def leaves[] = {
	{"button", orchard::member_leaf<Board, &Board::button>},
	{"led_on", orchard::member_leaf<Board, &Board::led_on>},
	{"led_off", orchard::member_leaf<Board, &Board::led_off>},
};

using namespace orchard;
constexpr auto plan = compile(leaves,
	reactive_fallback(reactive_sequence(condition("button", 0), action("led_on", 1)),
			  action("led_off", 1)));

Board board;
Tree<16> tree(leaves, &board);

int main()
{
	tree.load(plan);
	for (;;) {
		tree.tick();
		sleep_ms(10);
	}
}
```

### Trees checked by the compiler

`sequence()`, `fallback()`, `reactive_sequence()`, `reactive_fallback()`, `invert()`,
`wait()`, `action()` and `condition()` describe a tree, nested like the JSON file.
`compile(leaves, tree)` turns the description into a *plan*: the nodes in pre-order, with
links and leaf-table positions as indexes, and no pointers. In a `constexpr` variable, as
above, the compiler does all of it:

| mistake | the compiler says |
|---------|-------------------|
| a leaf name that is not in the table | `call to non-constexpr function ... unknown_leaf_name()` |
| a negative wait | `call to non-constexpr function ... wait_needs_ms_at_least_zero()` |
| `invert()` with no child or two, a composite with no children | `no matching function for call to 'invert(...)'` |
| something that is not a node as a child | `static assertion failed: children must be tree nodes` |
| a tree larger than the `Tree<N>` it is loaded into | `static assertion failed: the tree does not fit in this Tree's pool` |

`tree.load(plan)` then copies the plan into the pool and links the nodes, a loop that
cannot fail. The plan itself is read-only data, so it can stay in flash, and the same plan
can be loaded into several trees. No JSON parser and no C builder are linked.

The leaf table must be `constexpr` for the names to be checked at compile time. The
functions also work at run time: `tree.build(description)` resolves the names in the
tree's leaf table and returns an `orchard::Error`, true if something failed, with the
same messages as the C builder:

```cpp
if (orchard::Error err = tree.build(sequence(action(name_from_somewhere), wait(10)))) {
	printf("%s %s\n", err.msg, err.name ? err.name : "");
}
```

### The Tree class

`orchard::Tree<N>` holds the pool and the C tree. Its constructor takes the leaf table,
the `user` pointer and the clock (`orchard_port_now_ms` by default), and does what
`orchard_init()` does. It is `constexpr`, so a `Tree` at namespace scope or as a
function-local `static` is initialized by the compiler: it needs no static constructors
and no thread-safe-static guard, neither of which Zephyr's minimal C++ library has.

| member | does |
|--------|------|
| `load(plan)` | load a plan from `compile()` |
| `build(description)` | compile and load at run time |
| `load_json(json, len, &err)`, `load_json_file(path, buf, &err)` | the JSON loaders |
| `tick()`, `halt()`, `clear()` | `orchard_tick()`, `orchard_halt()`, `orchard_clear()` |
| `node_count()`, `capacity()` | nodes in use, and `N` |
| `get()` | the `orchard_tree *`, for the rest of the C API (`orchard_print()`, `orchard_mgmt_attach()`, ...) |

A `Tree` cannot be copied or moved: its nodes point into its own pool.

### Member functions as leaves

`orchard::member_leaf<T, &T::fn>` is a leaf that calls `fn` on the `T` given as the tree's
`user` pointer. The method takes `(int32_t arg, uint32_t *state)` and returns an
`orchard_status`. With C++17, `orchard::leaf<&T::fn>` is the same thing, shorter.

Exceptions must not travel through orchard's C code: thrown through `orchard_tick()`, an
exception would skip updating the node statuses. When exceptions are enabled,
`member_leaf` catches everything, passes `what()` to the handler set with
`orchard::set_exception_handler()` (none by default), and the leaf returns
`ORCHARD_FAILURE`. Without exceptions, it calls the method and nothing else.

### Without orchard.hpp

The C headers work from C++ as they are. Leaves are then plain functions: free functions,
static member functions or lambdas without captures, with state reached through the
`user` pointer. Catch exceptions inside them. Strictly, the C++ standard gives C++
functions a different language linkage than the C function pointers orchard expects. GCC,
Clang and MSVC (and QNX's `qcc`, which is GCC) treat them the same; for strict
portability, define such leaves inside `extern "C"`.

[examples/cpp](../examples/cpp/README.md) uses `orchard.hpp`: member functions as leaves,
the example tree loaded from its file or compiled into the program, and a scripted run
that CMake also uses as a test.

## Stack and memory

- No heap allocation, anywhere.
- RAM: `sizeof(struct orchard_node)` × pool size, plus one `struct orchard_tree`
  (on 32-bit targets: 72 bytes, with either clock width, plus what the features of
  [15_learning.md](15_learning.md#cost) add), plus 8 bytes per entry of the
  parameter storage if leaves have parameters, plus the file buffer if you load from a file.
- Each tick first clears the "ticked" flag of every node, one byte write per node.
- Stack while loading: the parser recurses once per level of JSON nesting, capped at
  `ORCHARD_JSON_MAX_DEPTH` (24). 2 KiB of thread stack is plenty, even with `-Og`.
- Stack while ticking: one recursion per tree level, a few dozen bytes each.
