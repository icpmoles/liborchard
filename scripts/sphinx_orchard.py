# SPDX-License-Identifier: MIT
"""Sphinx extension: draw an orchard tree file in the documentation.

In conf.py:

    sys.path.insert(0, "path/to/orchard/scripts")
    extensions = ["sphinx_orchard"]

In a page:

    .. orchard-tree:: ../examples/zephyr/tree.json
       :caption: The example tree
       :align: center
       :no-comments:

The path is relative to the page, or to the source directory if it starts with
"/", like literalinclude. The page is rebuilt when the tree file changes. The
figure is drawn by sphinx.ext.graphviz, which this extension loads, so the
options and output formats are the same as for the graphviz directive
(graphviz_output_format in conf.py, "svg" looks best in HTML).
"""

from docutils.parsers.rst import directives
from sphinx.ext.graphviz import align_spec, figure_wrapper, graphviz
from sphinx.util.docutils import SphinxDirective

import orchard_tree

__version__ = "1.0"


class OrchardTree(SphinxDirective):
    """Insert the figure of an orchard tree file."""

    required_arguments = 1
    option_spec = {
        "alt": directives.unchanged,
        "align": align_spec,
        "caption": directives.unchanged,
        "name": directives.unchanged,
        "class": directives.class_option,
        "no-comments": directives.flag,
    }

    def run(self):
        rel_filename, filename = self.env.relfn2path(self.arguments[0])
        self.env.note_dependency(rel_filename)

        try:
            tree = orchard_tree.load(filename)
            dotcode = orchard_tree.to_dot(tree, comments="no-comments" not in self.options)
        except (OSError, orchard_tree.TreeError) as e:
            return [self.state.document.reporter.warning(
                f"orchard-tree: {rel_filename}: {e}", line=self.lineno)]

        # Sphinx 8.2 moved docname to current_document
        doc = getattr(self.env, "current_document", None)
        docname = doc.docname if doc is not None else self.env.docname

        node = graphviz()
        node["code"] = dotcode
        node["options"] = {"docname": docname}
        node["alt"] = self.options.get("alt", f"Behavior tree {self.arguments[0]}")
        if "align" in self.options:
            node["align"] = self.options["align"]
        if "class" in self.options:
            node["classes"] = self.options["class"]

        if "caption" not in self.options:
            self.add_name(node)
            return [node]
        figure = figure_wrapper(self, node, self.options["caption"])
        self.add_name(figure)
        return [figure]


def setup(app):
    app.setup_extension("sphinx.ext.graphviz")
    app.add_directive("orchard-tree", OrchardTree)
    return {"version": __version__, "parallel_read_safe": True, "parallel_write_safe": True}
