# Tree format

A tree file is a JSON object with a `"root"` node. Each node is an object with a
`"type"`, and depending on the type, `"children"`, `"name"`, `"arg"` or `"ms"`.
Keys can appear in any order. Unknown keys are ignored, so `"comment"` works as a
note anywhere, including at the top level.

```json
{
  "comment": "Hold button 0: LED 1 on, otherwise off",
  "root": {
    "type": "reactive_fallback",
    "children": [
      {
        "type": "reactive_sequence",
        "children": [
          { "type": "condition", "name": "button", "arg": 0 },
          { "type": "action", "name": "led_on", "arg": 1 }
        ]
      },
      { "type": "action", "name": "led_off", "arg": 1 }
    ]
  }
}
```

## Status

Every tick returns one of:

- `SUCCESS`: the node is done and it worked
- `FAILURE`: the node is done and it did not work (for a condition: "false")
- `RUNNING`: the node needs more ticks

The application ticks the root at a fixed rate (for example every 10 ms). A tree is not
a script that runs once: when the root returns SUCCESS or FAILURE, the next tick starts
it over.

## Node types

### Reading the figures

The figures below show small trees over a few ticks, one panel per tick:

- a **green** border is SUCCESS, **red** is FAILURE, **orange** is RUNNING
- a **dashed grey** node was not ticked in that tick
- a **dashed "halted"** node was RUNNING and was reset in that tick (see
  [Halting](#halting))

Most of them use two leaves: the condition `button` (SUCCESS while the button is held)
and the action `click`, which stays RUNNING until its button has been pressed and
released. `click` is the multi-tick leaf in the [C API](10_api.md#writing-leaves). The
figures are drawn from the files in `docs/figures/nodes/` and were checked against the
runtime.

### sequence

A sequence ticks its children in order, as long as they succeed:

- a child returns SUCCESS: go on to the next child
- a child returns FAILURE: stop, the sequence returns FAILURE
- a child returns RUNNING: stop, the sequence returns RUNNING
- all children returned SUCCESS: the sequence returns SUCCESS

On the tick after it returned RUNNING, the sequence **resumes at the child that was
running**. The children before it are not ticked again: they already succeeded, and the
sequence remembers that. Once the sequence returns SUCCESS or FAILURE it forgets, and the
next tick starts again from the first child.

\orchardtree figures/nodes/sequence.json "A sequence waits for a click while button 0 is held. In tick 2 button 0 is released, but the sequence does not look at it again and finishes the click."

Use a sequence for steps that happen one after another and must not be repeated, like
"LED on, wait, LED off, wait". A sequence of conditions only is a logical AND.

The memory is also the catch: a condition at the front is checked once, when the
sequence starts, and not while a later child is running. To keep checking it, use a
[reactive_sequence](#reactive_sequence).

```json
{ "type": "sequence", "children": [
  { "type": "condition", "name": "button", "arg": 0 },
  { "type": "action", "name": "click", "arg": 1 }
]}
```

### fallback

A fallback is the mirror of a sequence: it ticks its children in order, as long as they
**fail**:

- a child returns FAILURE: go on to the next child
- a child returns SUCCESS: stop, the fallback returns SUCCESS
- a child returns RUNNING: stop, the fallback returns RUNNING
- all children returned FAILURE: the fallback returns FAILURE

Like a sequence, it resumes at a running child on the next tick, and starts from the
first child again once it has returned SUCCESS or FAILURE.

\orchardtree figures/nodes/fallback.json "A fallback tries button 0 first. It fails, so the fallback runs the click. In tick 2 button 0 is pressed, but the fallback is busy with the click and does not check it."

Use a fallback for alternatives, in order of preference: "use A, otherwise B". A fallback
of conditions only is a logical OR. A common pattern puts a check before the action that
achieves it, `fallback(condition "door closed", action "close door")`, so the action
only runs when it is needed.

### reactive_sequence

A reactive sequence follows the sequence rules, but **starts from the first child on
every tick** instead of resuming. The children before the running one are ticked again
each time, so a condition at the front is re-checked for as long as the sequence runs.

When an earlier child stops the sequence (it returns FAILURE, or RUNNING), the child that
was running before is [halted](#halting).

\orchardtree figures/nodes/reactive_sequence.json "The same tree as a reactive sequence. In tick 2 button 0 is re-checked, it fails, and the click is halted."

Use it for "do this while that holds": the conditions in front guard the action at the
end. Everything in front of the running child runs on every tick, so put only
conditions there, or actions that can safely repeat, such as `led_on`.

### reactive_fallback

A reactive fallback follows the fallback rules, but starts from the first child on every
tick. When an earlier child returns SUCCESS (or RUNNING), the child that was running
before is halted.

\orchardtree figures/nodes/reactive_fallback.json "The same tree as a reactive fallback. In tick 2 button 0 is pressed, the first child succeeds, and the click is halted."

Use it to choose between behaviors by priority: the first child that does not fail wins,
and a higher-priority branch takes over as soon as its condition holds. The example
trees use a reactive fallback as their root for this reason (see the
[worked example](#worked-example)).

### Halting

When a reactive node moves to an earlier child, the child that was running is halted:
it and every RUNNING node under it go back to the state they had before their first
tick. Their status reads IDLE, composites forget which child was running, `wait` nodes
forget their start time and leaves get `*state` cleared. The next time they are ticked,
they start from scratch. Nodes that had already finished keep their status.

\orchardtree figures/nodes/halt.json "When button 0 is released, the running sequence and its running wait are halted. led_on had already succeeded and is not touched, led_off had not run yet."

`orchard_halt()` does the same for the whole tree.

Halting does not undo anything. If a halted branch had turned an LED on, the LED stays
on until another part of the tree turns it off. The example trees handle this with an
idle branch that starts by clearing the outputs. Leaves are not told when they are
halted: if an action must clean up (stop a motor), give the tree a branch that does it.

### invert

An invert has exactly one child, and returns the opposite of what the child returns:
SUCCESS becomes FAILURE and FAILURE becomes SUCCESS. RUNNING passes through unchanged.

\orchardtree figures/nodes/invert.json "invert around a condition: SUCCESS while button 2 is not pressed."

Use it to turn a condition around ("button 2 is **not** pressed") without writing a
second leaf. It works on any subtree, for example to make a fallback move on when a
branch succeeds.

```json
{ "type": "invert", "children": [{ "type": "condition", "name": "button", "arg": 2 }] }
```

### wait

A wait has no children. On the tick it starts, it records the time from the clock given
to `orchard_init()`. It then returns RUNNING until `"ms"` milliseconds have passed, and
SUCCESS on the first tick after that.

\orchardtree figures/nodes/wait.json "A wait of 500 ms in a sequence, ticked every 10 ms. It succeeds on tick 51, the sequence finishes, and on tick 52 the sequence and the wait start over."

- The resolution is the tick period: the wait succeeds on the first tick at or after
  its end. With 10 ms ticks, `"ms": 15` lasts 20 ms, and `"ms": 0` succeeds on its
  first tick.
- A wait starts over every time it starts again: after it succeeded, or after it was
  halted. While it is RUNNING it measures the time since it started, so if the
  application stops ticking for a while, the wait succeeds on the next tick after its
  end.
- A wait can run across the 49.7-day wrap of the 32-bit clock, as long as the tree is
  ticked at least once in that time. The 64-bit clock does not wrap
  ([Clock width](10_api.md#clock-width) explains both).

```json
{ "type": "wait", "ms": 500 }
```

### action, condition

Actions and conditions have no children. Both call a C function that the application
registers under `"name"`, passing `"arg"` (an integer, 0 if missing) and 32 bits of
storage that belong to the node. Orchard treats the two the same way. The two names
exist so the tree says what you mean:

- a **condition** checks something and returns SUCCESS or FAILURE right away
- an **action** does something, and may return RUNNING while it is in progress

\orchardtree figures/nodes/leaves.json "The condition answers in one tick. The click action stays RUNNING until button 1 has been pressed and released, then the sequence goes on to led_toggle."

An action that takes several ticks returns RUNNING and keeps its progress in its
storage, which is cleared whenever the node starts again or is halted. Keep each call
short: leaves run in the ticking thread, and a leaf that blocks delays the whole tree.
[Writing leaves](10_api.md#writing-leaves) shows both kinds in C.

```json
{ "type": "condition", "name": "button", "arg": 0 }
{ "type": "action", "name": "led_toggle", "arg": 3 }
```

The available names depend on the application. The examples register `button`,
`led_on`, `led_off` and `led_toggle`.

A leaf may also take **parameters**, named integers it declares besides `"arg"`. They
are keys of the node, each an integer or `"{entry}"`, and a node that leaves one out
gets the leaf's default. In app/basic of the parent project, `fade` has `"max"` (peak
brightness, percent) and `"period"` (one fade in and out, ms):

```json
{ "type": "threaded", "name": "fade", "arg": 4, "max": 40, "period": 600 }
```

Other keys are ignored, so a misspelled parameter keeps its default.

### math, math_condition

Small calculations on blackboard entries, in place of the scripting language other
behavior tree engines embed (BehaviorTree.CPP's `Script`): no interpreter, a few hundred
bytes of code, and nothing allocated. Neither has children.

`math` computes `"a" op "b"`, or `op("a")`, writes it to the entry `"out"` and succeeds.
`"a"` and `"b"` are numbers (`0.5` is allowed here) or `"{entry}"`, read on every tick:

```json
{ "type": "math", "op": "*", "a": "{speed}", "b": 0.5, "out": "{half}" }
{ "type": "math", "op": "atan2", "a": "{dy}", "b": "{dx}", "out": "{heading}" }
{ "type": "math", "op": "abs", "a": "{error}", "out": "{magnitude}" }
```

| ops of `"a"` and `"b"` | ops of `"a"` alone |
|---|---|
| `+` `-` `*` `/` `%` `min` `max` `pow` `atan2` `hypot` | `neg` `abs` `sqrt` `sin` `cos` `tan` `asin` `acos` `atan` `exp` `ln` `log10` `floor` `ceil` `round` |

`"op"` defaults to `+`; an op of `"a"` alone takes no `"b"`. The node works in int32 if
both operands and `"out"` are ints or bools (sums saturate, `/` truncates), and in float
as soon as one is a float, or the op is a float function such as `sin`. The result is
converted to the type of `"out"`; into an int it is rounded to the nearest. Division by
zero, or a result that is not a number (`sqrt` of a negative, `ln(0)`), fails the node and
leaves `"out"` alone. Angles are radians.

`math_condition` compares two integers, numbers or int or bool entries, with the ops of
`check` (`==` by default, `!=`, `<`, `<=`, `>`, `>=`), and succeeds if the comparison holds:

```json
{ "type": "math_condition", "op": "<", "a": "{count}", "b": 10 }
```

Both need the blackboard and `CONFIG_ORCHARD_MATH` (`-DORCHARD_MATH`). The float
functions (pow, atan2, hypot, trigonometry, exp, ln, log10) need
`CONFIG_ORCHARD_MATH_FUNCTIONS` too: they link about 15 KiB of the C library on a
Cortex-M0+. In C, `orchard_new_math()` and `orchard_new_math_condition()` in
`orchard_build.h` build them.

## Values

- `"arg"` and `"ms"` are integers in the int32 range. Fractions and exponents are
  rejected, except in `"a"` and `"b"` of `math` and in fixed-point leaf parameters.
  `"ms"` must be zero or more.
- `"$p3"` in place of an integer reads entry 3 of the parameter vector, loaded apart from
  the tree ([15_learning.md](15_learning.md#parameter-vector)): in `"arg"`, `"ms"`,
  `"n"`, `"value"`, leaf parameters and subtree input ports, not in math operands.
- `"uid"` on any node gives it a stable ID, an integer > 0 unique in the tree
  ([15_learning.md](15_learning.md#stable-node-ids)).
- `"name"` and `"type"` are compared byte by byte. Escape sequences are not decoded,
  so names should be plain ASCII.

## Errors

Loading stops at the first problem and reports a message with a line and column. For
problems with a whole node (missing type, wrong number of children), the position is
the node's opening `{`. For an unknown leaf name, it is the name itself.

| message                            | cause                                               |
|------------------------------------|-----------------------------------------------------|
| `unknown node type`                | `"type"` is not one of the names above               |
| `unknown leaf name`                | the application has no leaf registered with that name |
| `node needs a "type"`              | a node object without `"type"`                       |
| `leaf needs a "name"`              | an action/condition without `"name"`                  |
| `composite node needs children`    | a sequence/fallback with no children                  |
| `invert needs exactly one child`   | `invert` with zero or several children                |
| `wait needs "ms" >= 0`             | negative wait                                         |
| `expected integer, not a fraction` | `"arg": 1.5`                                          |
| `node pool exhausted`              | the tree has more nodes than the application's pool  |
| `nesting too deep`                 | more than `ORCHARD_JSON_MAX_DEPTH` (24) levels of `{` / `[` |
| `missing "root"`                   | no `"root"` key at the top level                      |

After an error the tree is empty: ticking it returns FAILURE and calls no leaves.

## Worked example

This is the tree the examples ship ([examples/zephyr/tree.json](../examples/zephyr/tree.json)),
written in short form:

```txt
reactive_fallback
├─ reactive_sequence                    "hold button 0: LED 1 blinks fast"
│  ├─ condition button 0
│  └─ sequence
│     ├─ led_on 1, wait 100, led_off 1, wait 100
├─ reactive_sequence                    "hold button 1 (not 2): LEDs 2 and 3 on"
│  ├─ condition button 1
│  ├─ invert ─ condition button 2
│  ├─ led_on 2
│  └─ led_on 3
└─ sequence                             "idle: clear outputs, heartbeat on LED 0"
   ├─ led_off 1, led_off 2, led_off 3
   └─ led_on 0, wait 500, led_off 0, wait 500
```

\orchardtree ../examples/zephyr/tree.json "The example tree. Composites in green, actions in blue boxes, conditions in blue ellipses, waits in grey. Children are ticked left to right."

- With no button pressed, the first two branches fail on their condition, and the idle
  sequence runs. It is a memory `sequence`, so it resumes in the middle of its waits
  instead of turning the LEDs off on every tick.
- When button 0 is pressed, the first branch's condition succeeds on the next tick. Its
  blink sequence returns RUNNING, so the root returns RUNNING and halts the idle branch.
  LED 0 stays as it was at that moment.
- When button 0 is released, the first branch fails and the idle branch starts over: it
  turns LED 1 off, so the blink does not leave it on.

## Drawing a tree

`scripts/orchard_tree.py` draws any tree file like the figure above. It needs only
Python 3, plus Graphviz to render images:

```sh
scripts/orchard_tree.py tree.json -o tree.svg     # or .png, .pdf
scripts/orchard_tree.py tree.json > tree.dot      # DOT source
```

`--no-comments` leaves out the `"comment"` keys. The script runs the same checks as
the loader, so it also works as a quick lint: an invalid file prints the error with the
path of the node (`root.children[1]: invert needs exactly one child`) and exits with
status 1. It does not know the application's leaf names, so an unknown leaf name is only
caught by the loader.

To show how a tree runs, give its nodes a `"status"` with one value per tick:
`"success"`, `"failure"`, `"running"`, `"halted"` or `"-"` (not ticked). The tree is then
drawn once per tick, side by side, like the figures under [Node types](#node-types). A
top-level `"ticks"` array names the ticks. The loader ignores both keys, so the file
still loads. The files in `docs/figures/nodes/` are examples.

### In Doxygen documentation

The figure above is drawn from `examples/zephyr/tree.json` on every documentation build,
so it always matches the file. To draw a tree in a Markdown page, put a line like this
on its own:

```txt
\orchardtree ../examples/zephyr/tree.json "Caption"
```

Doxygen then shows a figure of that tree in its place. The path is relative to the page
and the caption is optional. If the tree is invalid, the build prints a warning and the
page shows the error instead of the figure.

This is done by `scripts/doxygen_orchard.py`, a Doxygen input filter (`FILTER_PATTERNS`
in the Doxyfile) that needs `python3`. The container in `docker/docs/Dockerfile` installs it.

### In Sphinx documentation

`scripts/sphinx_orchard.py` is a Sphinx extension with an `orchard-tree` directive, for
projects that document their trees with Sphinx (for example next to Zephyr's docs). In
`conf.py`:

```python
sys.path.insert(0, "path/to/orchard/scripts")
extensions = ["sphinx_orchard"]
graphviz_output_format = "svg"
```

Then in a page:

```rst
.. orchard-tree:: ../app/tree.json
   :caption: Main behavior tree
   :align: center
```

The path is relative to the page (or to the source directory if it starts with `/`), and
the page is rebuilt when the tree file changes. The figure is drawn by
`sphinx.ext.graphviz`, which the extension loads, so it works in HTML and LaTeX output.
Options: `:caption:`, `:align:`, `:alt:`, `:name:`, `:class:` and `:no-comments:`. An
invalid tree is reported as a build warning with the same message as the script.
