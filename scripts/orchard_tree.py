#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Draw an orchard tree file as a Graphviz figure.

    orchard_tree.py tree.json                  # DOT on stdout
    orchard_tree.py tree.json -o tree.svg      # also .png, .pdf, .dot
    orchard_tree.py tree.json --no-comments    # leave out the "comment" keys

Composites are green boxes, actions blue boxes, conditions blue ellipses and
waits grey. Children are drawn left to right in tick order. A composite with a
"comment" shows it under its type.

Figures that explain how a tree runs can give nodes a "status", one value per
tick: "success", "failure", "running", "halted" or "-" (not ticked). The tree
is then drawn once per tick, side by side, with the status on every node, and
an optional top-level "ticks" array names the ticks. The C loader ignores both
keys, so such a file still loads:

    {"ticks": ["tick 1", "tick 2"],
     "root": {"type": "invert", "status": ["failure", "success"], "children": [
       {"type": "condition", "name": "button", "arg": 2,
        "status": ["success", "failure"]}]}}

Only the Python standard library is needed to produce DOT; rendering to an
image needs Graphviz's `dot` on the PATH. The checks match the C loader, so a
file that draws also loads. Import it to use to_dot() from other tools, as
sphinx_orchard.py does.
"""

import argparse
import json
import os
import subprocess
import sys
import textwrap

COMPOSITES = ("sequence", "fallback", "reactive_sequence", "reactive_fallback")
LEAVES = ("action", "condition")

COMMENT_WIDTH = 24

STYLES = {
    "composite": {"shape": "box", "style": "filled", "fillcolor": "#e9f5e9", "color": "#82b366"},
    "action": {"shape": "box", "style": "rounded,filled", "fillcolor": "#e8f0fe",
               "color": "#6c8ebf"},
    "condition": {"shape": "ellipse", "style": "filled", "fillcolor": "#e8f0fe",
                  "color": "#6c8ebf"},
    "wait": {"shape": "box", "style": "rounded,filled", "fillcolor": "#f2f2f2",
             "color": "#999999"},
}

# CSS classes in SVG output, for HTML themes that drop Graphviz's colours: the
# m.css documentation (docs/mcss-figures.css) styles them. m-flat tells m.css
# to draw outlines only.
KIND_CLASSES = {"composite": "orchard-composite", "action": "orchard-leaf",
                "condition": "orchard-leaf", "wait": "orchard-wait"}
STATUS_CLASSES = {"success": "orchard-success", "failure": "orchard-failure",
                  "running": "orchard-running", "halted": "orchard-dim", "-": "orchard-dim"}

# Border colour and the line added to the label, per status
STATUSES = {
    "success": ("#2e7d32", "SUCCESS"),
    "failure": ("#c62828", "FAILURE"),
    "running": ("#e65100", "RUNNING"),
    "halted": ("#757575", "halted"),
    "-": ("#bdbdbd", None),
}


class TreeError(ValueError):
    """The tree file is not a valid orchard tree. The message names the node."""


def load(path):
    """Read a tree file and return the parsed JSON object."""
    with open(path, encoding="utf-8") as f:
        try:
            return json.load(f)
        except json.JSONDecodeError as e:
            raise TreeError(f"{path}:{e.lineno}:{e.colno}: {e.msg}") from None


def _quote(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def _int(node, key, where):
    value = node.get(key, 0)
    # bool is an int in Python, but not in the tree format
    if not isinstance(value, int) or isinstance(value, bool):
        raise TreeError(f"{where}: expected integer for \"{key}\"")
    if not -2**31 <= value < 2**31:
        raise TreeError(f"{where}: \"{key}\" out of int32 range")
    return value


def _label(node, where, comments):
    kind = node.get("type")
    if kind is None:
        raise TreeError(f"{where}: node needs a \"type\"")
    children = node.get("children", [])

    if kind in COMPOSITES:
        if not children:
            raise TreeError(f"{where}: composite node needs children")
        label = kind
        comment = node.get("comment")
        if comments and isinstance(comment, str):
            label += "\n" + "\n".join(textwrap.wrap(comment, COMMENT_WIDTH))
        return "composite", label
    if kind == "invert":
        if len(children) != 1:
            raise TreeError(f"{where}: invert needs exactly one child")
        return "composite", "invert"
    if kind == "wait":
        ms = _int(node, "ms", where)
        if ms < 0:
            raise TreeError(f"{where}: wait needs \"ms\" >= 0")
        return "wait", f"wait {ms} ms"
    if kind in LEAVES:
        name = node.get("name")
        if not isinstance(name, str):
            raise TreeError(f"{where}: leaf needs a \"name\"")
        return kind, f"{name} {_int(node, 'arg', where)}"
    raise TreeError(f"{where}: unknown node type \"{kind}\"")


def _statuses(node, where):
    """The node's "status" as a list, one entry per tick ([] if it has none)."""
    status = node.get("status", [])
    if isinstance(status, str):
        status = [status]
    if not isinstance(status, list):
        raise TreeError(f"{where}: \"status\" must be a string or an array")
    for s in status:
        if s not in STATUSES:
            raise TreeError(f"{where}: unknown status \"{s}\", use one of "
                            + ", ".join(STATUSES))
    return status


def _attrs(style, label, status):
    attrs = dict(STYLES[style])
    attrs["class"] = (KIND_CLASSES[style] if status is None else STATUS_CLASSES[status]) + " m-flat"
    if status is not None:
        color, text = STATUSES[status]
        attrs["color"] = color
        attrs["penwidth"] = "2"
        if text is not None:
            label += "\n" + text
        if status in ("-", "halted"):
            attrs["style"] += ",dashed"
            attrs["fillcolor"] = "#ffffff"
            attrs["fontcolor"] = "#757575"
            attrs["penwidth"] = "1"
    attrs["label"] = label
    return ", ".join(f"{k}={_quote(v)}" for k, v in attrs.items())


def to_dot(tree, comments=True, name="orchard_tree"):
    """Return the DOT source for a parsed tree file (the object with "root")."""
    if not isinstance(tree, dict) or "root" not in tree:
        raise TreeError('missing "root"')

    # Check the whole tree once, and flatten it: (style, label, statuses, parent index)
    flat = []

    def visit(node, where, parent):
        if not isinstance(node, dict):
            raise TreeError(f"{where}: node must be an object")
        style, label = _label(node, where, comments)
        index = len(flat)
        flat.append((style, label, _statuses(node, where), parent))
        children = node.get("children", [])
        if not isinstance(children, list):
            raise TreeError(f"{where}: \"children\" must be an array")
        for i, child in enumerate(children):
            visit(child, f"{where}.children[{i}]", index)

    visit(tree["root"], "root", None)

    ticks = max(len(statuses) for _, _, statuses, _ in flat)
    names = tree.get("ticks", [])
    if not isinstance(names, list) or not all(isinstance(n, str) for n in names):
        raise TreeError('"ticks" must be an array of strings')

    body = []
    for t in range(max(ticks, 1)):
        prefix = f"t{t}_" if ticks else ""
        lines = []
        for i, (style, label, statuses, _) in enumerate(flat):
            status = (statuses[t] if t < len(statuses) else "-") if ticks else None
            lines.append(f"\t{prefix}n{i} [{_attrs(style, label, status)}];")
        # One edge per line, in order: with ordering=out this keeps tick order
        lines.append("")
        lines += [f"\t{prefix}n{p} -> {prefix}n{i};"
                  for i, (_, _, _, p) in enumerate(flat) if p is not None]
        if ticks:
            title = names[t] if t < len(names) else f"tick {t + 1}"
            lines = [f"\tsubgraph cluster_{t} {{",
                     f'\t\tlabel={_quote(title)}; style="rounded"; color="#cccccc";',
                     *("\t" + line if line else line for line in lines),
                     "\t}"]
        body += lines + [""]

    return "\n".join([
        f"digraph {name} {{",
        '\tgraph [rankdir=TB, ordering=out, nodesep=0.12, ranksep=0.35, '
        'fontname="Helvetica", fontsize=10];',
        '\tnode  [fontname="Helvetica", fontsize=9, margin="0.06,0.04"];',
        '\tedge  [color="#555555", arrowhead=none];',
        "",
        *body,
        "}",
        "",
    ])


def render(dot_source, out_path):
    """Write DOT source to out_path, through `dot` unless it ends in .dot."""
    fmt = os.path.splitext(out_path)[1].lstrip(".").lower()
    if fmt == "dot":
        with open(out_path, "w", encoding="utf-8") as f:
            f.write(dot_source)
        return
    try:
        subprocess.run(["dot", f"-T{fmt}", "-o", out_path], input=dot_source.encode(),
                       check=True)
    except FileNotFoundError:
        raise SystemExit("orchard_tree.py: Graphviz 'dot' not found, install graphviz") from None
    except subprocess.CalledProcessError as e:
        raise SystemExit(f"orchard_tree.py: dot failed with status {e.returncode}") from None


def main(argv=None):
    parser = argparse.ArgumentParser(description="Draw an orchard tree file with Graphviz.")
    parser.add_argument("tree", help="tree file (JSON)")
    parser.add_argument("-o", "--output",
                        help="output file, format from the extension (.svg, .png, .pdf, .dot); "
                             "DOT on stdout if omitted")
    parser.add_argument("--no-comments", action="store_true",
                        help='do not show "comment" keys on composites')
    args = parser.parse_args(argv)

    try:
        dot_source = to_dot(load(args.tree), comments=not args.no_comments)
    except OSError as e:
        raise SystemExit(f"orchard_tree.py: {e}") from None
    except TreeError as e:
        raise SystemExit(f"orchard_tree.py: {args.tree}: {e}") from None

    dot_source = f"// Generated by orchard_tree.py from {args.tree}, do not edit\n" + dot_source
    if args.output:
        render(dot_source, args.output)
    else:
        sys.stdout.write(dot_source)


if __name__ == "__main__":
    main()
