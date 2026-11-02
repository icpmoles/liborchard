# SPDX-License-Identifier: MIT
#
# m.css settings for the HTML documentation; the Doxygen settings are in
# ../Doxyfile. docs/build-docs.sh runs:
#
#   python3 external/m.css/documentation/doxygen.py docs/mcss_conf.py
#
# which runs Doxygen, then turns its XML into build/doxygen/html. File paths
# are relative to the repository root (the Doxyfile's directory), or to m.css's
# documentation/ directory for its own files.
# https://mcss.mosra.cz/documentation/doxygen/

import os

DOXYFILE = "../Doxyfile"

FAVICON = "docs/figures/favicon.ico"

# m.css's defaults, then the colours of the tree figures
STYLESHEETS = [
    "https://fonts.googleapis.com/css?family=Source+Sans+Pro:400,400i,600,600i%7CSource+Code+Pro:400,400i,600",
    "../css/m-dark+documentation.compiled.css",
    "docs/mcss-figures.css",
]

# Pages by compound ID, with their own titles, then the indexes. docs/build-docs.sh
# copies the PDF next to the HTML. m.css has no index of example files: the
# example READMEs link to them, so the Examples menu lists the READMEs.
LINKS_NAVBAR1 = [
    (None, "md_docs_205__introduction", []),
    (None, "md_docs_210__api", []),
    (None, "md_docs_250__tree__format", []),
    ('<a href="md_examples_2zephyr_2README.html">Examples</a>', [
        (None, "md_examples_2zephyr_2README"),
        (None, "md_examples_2blink__naive_2README"),
        (None, "md_examples_2posix_2README"),
        (None, "md_examples_2cpp_2README"),
        (None, "md_examples_2common_2README"),
    ]),
]
LINKS_NAVBAR2 = [
    ("Pages", "pages", []),
    ("Files", "files", []),
    ("Classes", "annotated", []),
    ('<a href="orchard.pdf">PDF</a>', []),
]

_version = os.environ.get("ORCHARD_VERSION", "")
FINE_PRINT = (
    f"<p>liborchard{' ' + _version if _version else ''}, MIT license. Created with "
    '<a href="https://doxygen.org/">Doxygen</a> {doxygen_version} and '
    '<a href="https://mcss.mosra.cz/">m.css</a>.</p>'
)
