#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Doxygen input filter: draw orchard tree files in Markdown pages.

In the Doxyfile:

    FILTER_PATTERNS = *.md=scripts/doxygen_orchard.py

In a page, on a line of its own:

    \\orchardtree ../examples/zephyr/tree.json "Caption"

The path is relative to the page. The line is replaced by a \\dot block with the
tree drawn by orchard_tree.py, on a single line so that Doxygen's warnings
keep pointing at the right line. The caption is optional. Every other line is
copied unchanged. An invalid tree is reported on stderr and as a warning box in
the page.
"""

import os
import re
import sys

import orchard_tree

COMMAND = re.compile(r'^\s*\\orchardtree\s+(\S+)(?:\s+("[^"]*"))?\s*$')
FENCE = re.compile(r"^\s*(```+|~~~+)")


def expand(page, line_no, path, caption):
    full = os.path.join(os.path.dirname(page), path)
    try:
        dot_source = orchard_tree.to_dot(orchard_tree.load(full))
    except (OSError, orchard_tree.TreeError) as e:
        print(f"{page}:{line_no}: warning: \\orchardtree {path}: {e}", file=sys.stderr)
        return f"\\warning orchardtree {path}: {e}\n"
    # DOT does not care about newlines, and to_dot() emits no // comments
    dot_line = " ".join(part.strip() for part in dot_source.splitlines())
    return f"\\dot {caption or ''} {dot_line} \\enddot\n"


def main():
    page = sys.argv[1]
    fence = None
    with open(page, encoding="utf-8") as f:
        for line_no, line in enumerate(f, 1):
            # Leave \orchardtree alone inside ``` and ~~~ blocks, so pages can show it
            marker = FENCE.match(line)
            if marker and (fence is None or marker.group(1).startswith(fence)):
                fence = marker.group(1) if fence is None else None
            match = COMMAND.match(line) if fence is None else None
            sys.stdout.write(expand(page, line_no, *match.groups()) if match else line)


if __name__ == "__main__":
    main()
