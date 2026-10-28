# Orchard documentation

- [Introduction](introduction.md): repository layout, node types, a minimal program, quick start
- [Tree format](tree-format.md): the JSON file, every node type, how ticks flow, and
  drawing a tree file (script and Sphinx directive)
- [C API](api.md): setting up a tree, writing leaves, ticking, reporting status
- [Platforms](porting.md): Zephyr, POSIX (Linux, QNX), and adding a new port
- [Serialization formats](serialization.md): why JSON, and what to use instead on small targets
- [SMP group](smp.md): read the tree and its live status from a host over MCUmgr

Examples:

- [examples/zephyr](../examples/zephyr): Raspberry Pi Pico, 3 buttons and 5 PWM LEDs,
  tree compiled into the image
- [examples/posix](../examples/posix): the same tree in a terminal, buttons simulated from stdin

## Building the documentation

These pages and the API reference from the headers are built with Doxygen, into HTML
(`public/index.html`) and PDF (`public/orchard.pdf`). The toolchain is defined in
`docs/Dockerfile`. The HTML theme, [doxygen-awesome-css](https://github.com/jothepro/doxygen-awesome-css),
is a git submodule pinned to v2.5.0. From the repository root:

```sh
git submodule update --init
docker build -t orchard-docs docs
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-docs
```

With `doxygen`, `graphviz`, `python3` and LaTeX installed locally, `docs/build-docs.sh` does the
same without the container. API comments in `include/orchard/` use `/** ... */` with
`@brief`, `@param` and `@return`.

Figures are Graphviz sources in `docs/figures/`, included in the pages with
`\dotfile name.dot "caption"`. Doxygen renders them to SVG for HTML and PDF for the PDF;
preview one with `dot -Tsvg docs/figures/layers.dot -o layers.svg`.

The HTML navigation has a "PDF version" entry, from `docs/DoxygenLayout.xml`. That file
is Doxygen's default layout (`doxygen -l`) plus that one line; regenerate it the same way
after a Doxygen upgrade if Doxygen warns about missing layout entries. The link works in
`public/`, where `build-docs.sh` puts the PDF next to the HTML.
