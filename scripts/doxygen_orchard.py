#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Doxygen input filter for orchard's Markdown pages.

In the Doxyfile:

    FILTER_PATTERNS = *.md=scripts/doxygen_orchard.py

It does two things, so that the pages stay plain Markdown that also reads well
in a repository browser:

1. Draws tree files. A line of its own like

       \\orchardtree ../examples/zephyr/tree.json "Caption"

   is replaced by a \\dot block with the tree drawn by orchard_tree.py, on a
   single line so that Doxygen's warnings keep pointing at the right line. The
   path is relative to the page, the caption is optional. An invalid tree is
   reported on stderr and as a warning box in the page.

2. Makes links to sections of other pages work. Doxygen leaves
   [text](page.md#section) as it is, which is a dead link in the output. Every
   heading from ## down gets an explicit id made of the page path and the
   anchor a repository browser gives it (GitHub's rules), and such links become
   [text](@ref id). A link to a heading that does not exist is a Doxygen
   warning.

3. Makes links to example files and folders work. A link to a folder with a
   README.md goes to that README's page, and a link to a file under examples/
   goes to its page in "Examples" (listed in docs/examples.dox).

4. Leaves no dead links to the repository. A link to any other file or folder
   of the repository has no page in the output, so it becomes code text
   instead, if the whole [text](target) is on one line. Files that
   docs/build-docs.sh copies next to the HTML (PUBLISHED) stay links.

Lines inside ``` and ~~~ blocks are copied unchanged, and the line count is kept.
"""

import os
import re
import sys

import orchard_tree

COMMAND = re.compile(r'^\s*\\orchardtree\s+(\S+)(?:\s+("[^"]*"))?\s*$')
FENCE = re.compile(r"^\s*(```+|~~~+)")
# Level 1 is the page title: an id there would rename the page's output file
HEADING = re.compile(r"^(#{2,6})\s+(.*?)\s*#*\s*$")
SECTION_LINK = re.compile(r"\]\(([^()\s#]*)#([^()\s]+)\)")
FILE_LINK = re.compile(r"\]\(([^()\s#@:]+)\)")
WHOLE_FILE_LINK = re.compile(r"\[([^\[\]]*)\]\(([^()\s#@:]+)\)")
# Same as EXAMPLE_PATH in the Doxyfile
EXAMPLE_PATH = "examples"
# Copied into public/ by docs/build-docs.sh, so links to them work
PUBLISHED = ("LICENSE",)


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


def page_id(path):
    """Prefix for the section ids of a page, from its path: docs/api.md -> docs_api."""
    rel = os.path.relpath(os.path.abspath(path))
    return re.sub(r"[^A-Za-z0-9]", "_", os.path.splitext(rel)[0])


def slug(title):
    """The anchor GitHub gives a heading: lower case, punctuation dropped, - for spaces."""
    return re.sub(r"[^\w\- ]", "", title.lower()).replace(" ", "-")


def label_heading(line, prefix, seen):
    match = HEADING.match(line)
    if seen is None or match is None or match.group(2).endswith("}"):
        return line
    anchor = slug(match.group(2))
    # Repeated headings are numbered: name, name-1, name-2
    count = seen.get(anchor, 0)
    seen[anchor] = count + 1
    if count:
        anchor = f"{anchor}-{count}"
    return f"{match.group(1)} {match.group(2)} {{#{prefix}_{anchor}}}\n"


def link_sections(line, page):
    def ref(match):
        target, anchor = match.groups()
        if not target:
            target_page = page
        elif target.endswith(".md") and "://" not in target:
            target_page = os.path.join(os.path.dirname(page), target)
        else:
            return match.group(0)
        return f"](@ref {page_id(target_page)}_{anchor})"

    return SECTION_LINK.sub(ref, line)


def resolve(target, page):
    """Where a link to a repository path goes in the output.

    Returns the new target, the same target if Doxygen handles it (pages and
    files next to the HTML), or None if it has no page in the output.
    """
    full = os.path.relpath(os.path.join(os.path.dirname(os.path.abspath(page)), target))
    if target.endswith(".md") or full in PUBLISHED or not os.path.exists(full):
        return target
    if os.path.isfile(os.path.join(full, "README.md")):
        return f"{target.rstrip('/')}/README.md"
    if os.path.isfile(full) and full.startswith(EXAMPLE_PATH + os.sep):
        return f"@ref {os.path.relpath(full, EXAMPLE_PATH)}"
    return None


def link_files(line, page):
    def whole(match):
        text, target = match.groups()
        new = resolve(target, page)
        if new is not None:
            return f"[{text}]({new})"
        return text if "`" in text else f"`{text}`"

    def tail(match):
        new = resolve(match.group(1), page)
        return match.group(0) if new is None else f"]({new})"

    # Links whose text starts on an earlier line only show their ](target) part
    return FILE_LINK.sub(tail, WHOLE_FILE_LINK.sub(whole, line))


def main():
    page = sys.argv[1]
    prefix = page_id(page)
    # Doxygen rejects heading ids on the main page (USE_MDFILE_AS_MAINPAGE)
    seen = None if prefix == "README" else {}
    fence = None
    with open(page, encoding="utf-8") as f:
        for line_no, line in enumerate(f, 1):
            # Code blocks are copied as they are, so pages can show \orchardtree
            marker = FENCE.match(line)
            if marker and (fence is None or marker.group(1).startswith(fence)):
                fence = marker.group(1) if fence is None else None
                sys.stdout.write(line)
                continue
            if fence is not None:
                sys.stdout.write(line)
                continue
            match = COMMAND.match(line)
            if match:
                sys.stdout.write(expand(page, line_no, *match.groups()))
            else:
                line = label_heading(line, prefix, seen)
                sys.stdout.write(link_files(link_sections(line, page), page))


if __name__ == "__main__":
    main()
