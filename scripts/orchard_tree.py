#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Draw an orchard tree file as a Graphviz figure.

    orchard_tree.py tree.json                  # DOT on stdout
    orchard_tree.py tree.json -o tree.svg      # also .png, .pdf, .dot
    orchard_tree.py tree.json --no-comments    # leave out the "comment" keys

Composites are green boxes, actions blue boxes, conditions blue ellipses and
waits grey. Children are drawn left to right in tick order. A composite with a
"comment" shows it under its type.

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
    "composite": 'shape=box, style="filled", fillcolor="#e9f5e9", color="#82b366"',
    "action": 'shape=box, style="rounded,filled", fillcolor="#e8f0fe", color="#6c8ebf"',
    "condition": 'shape=ellipse, style="filled", fillcolor="#e8f0fe", color="#6c8ebf"',
    "wait": 'shape=box, style="rounded,filled", fillcolor="#f2f2f2", color="#999999"',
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


def to_dot(tree, comments=True, name="orchard_tree"):
    """Return the DOT source for a parsed tree file (the object with "root")."""
    if not isinstance(tree, dict) or "root" not in tree:
        raise TreeError('missing "root"')

    nodes = []
    edges = []

    def visit(node, where):
        if not isinstance(node, dict):
            raise TreeError(f"{where}: node must be an object")
        style, label = _label(node, where, comments)
        ident = f"n{len(nodes)}"
        nodes.append(f"\t{ident} [{STYLES[style]}, label={_quote(label)}];")
        children = node.get("children", [])
        if not isinstance(children, list):
            raise TreeError(f"{where}: \"children\" must be an array")
        for i, child in enumerate(children):
            # One edge per line, in order: with ordering=out this keeps tick order
            edges.append(f"\t{ident} -> {visit(child, f'{where}.children[{i}]')};")
        return ident

    visit(tree["root"], "root")

    return "\n".join([
        f"digraph {name} {{",
        '\tgraph [rankdir=TB, ordering=out, nodesep=0.12, ranksep=0.35];',
        '\tnode  [fontname="Helvetica", fontsize=9, margin="0.06,0.04"];',
        '\tedge  [color="#555555", arrowhead=none];',
        "",
        *nodes,
        "",
        *edges,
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
