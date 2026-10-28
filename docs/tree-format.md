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

### sequence

Ticks its children in order. It returns FAILURE as soon as one child fails, and SUCCESS
once all of them succeed. If a child returns RUNNING, the sequence returns RUNNING too,
and on the next tick it **resumes at that child**: the children before it are not ticked
again.

Use it for steps that happen one after another: "LED on, wait, LED off, wait".

### fallback

The mirror of `sequence`: it returns SUCCESS as soon as one child succeeds, and FAILURE
once all of them fail. It also resumes at a RUNNING child.

Use it for alternatives: "try A, otherwise B".

### reactive_sequence, reactive_fallback

Same rules, but they **start from the first child on every tick** instead of resuming.
This is how a tree reacts to inputs: the conditions at the front are checked again
every tick while a later child is RUNNING.

If an earlier child changes the result (a condition that becomes false in a reactive
sequence, or true in a reactive fallback), the child that was RUNNING is **halted**: it
and all of its descendants are reset, and will start from scratch the next time they
run.

Halting does not undo anything. If a halted branch had turned an LED on, the LED stays
on until another part of the tree turns it off. The example trees handle this with an
idle branch that starts by clearing the outputs.

### invert

Exactly one child. It turns SUCCESS into FAILURE and FAILURE into SUCCESS. RUNNING
passes through unchanged.

```json
{ "type": "invert", "children": [{ "type": "condition", "name": "button", "arg": 2 }] }
```

### wait

No children. It returns RUNNING for `"ms"` milliseconds after it starts, then SUCCESS.
The resolution is the tick period: with 10 ms ticks, `"ms": 15` lasts 20 ms.

```json
{ "type": "wait", "ms": 500 }
```

### action, condition

No children. Both call a C function that the application registers under `"name"`,
passing `"arg"` (an integer, 0 if missing). Orchard treats them the same way. The two
names exist so the tree says what you mean:

- a **condition** checks something and returns SUCCESS or FAILURE right away
- an **action** does something, and may return RUNNING while it is in progress

```json
{ "type": "condition", "name": "button", "arg": 0 }
{ "type": "action", "name": "led_toggle", "arg": 3 }
```

The available names depend on the application. The examples register `button`,
`led_on`, `led_off` and `led_toggle`.

## Values

- `"arg"` and `"ms"` are integers in the int32 range. Fractions and exponents are
  rejected. `"ms"` must be zero or more.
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

```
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

### In Doxygen documentation

The figure above is drawn from `examples/zephyr/tree.json` on every documentation build.
`scripts/doxygen_orchard.py` is a Doxygen input filter (`FILTER_PATTERNS` in the
Doxyfile) that replaces a line like this, in any Markdown page:

```
\orchardtree ../examples/zephyr/tree.json "Caption"
```

with a Graphviz figure of the tree. The path is relative to the page and the caption is
optional. Lines inside code blocks are left alone. An invalid tree is printed as a
Doxygen warning and shown as a warning box in the page. The filter needs `python3`,
which the container in `docs/Dockerfile` installs.

The same filter fixes links that work in the repository but not in Doxygen's output:
links to a section of another page (`api.md#building-a-tree-in-code`), to an example
folder (its README), and to an example source file (its page under "Examples"). The
pages keep plain Markdown links.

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
