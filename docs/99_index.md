# Orchard documentation

- [Introduction](05_introduction.md): repository layout, node types, a minimal program, quick start
- [Tree format](50_tree_format.md): the JSON file, every node type, how ticks flow, and
  drawing a tree file (script and Sphinx directive)
- [C API](10_api.md): setting up a tree, building one in code, writing leaves, ticking,
  reporting status
- [Tuning, tracing and reproducible runs](15_learning.md): the parameter vector
  (`"$pN"`), fixed-point leaf parameters, deterministic ticks and random numbers, stable
  node IDs, the trace ring and per-node stats
- [Platforms](60_porting.md): Zephyr, POSIX (Linux, QNX), and adding a new port
- [SMP group](65_smp.md): read the tree and its live status from a host over MCUmgr
- [Leaves in WebAssembly](70_wasm.md): leaf types written in C, compiled to WebAssembly
  and loaded at run time

## Examples

All the examples but one run the same tree: hold button 0 and LED 1 blinks fast, hold button 1
(but not button 2) and LEDs 2 and 3 turn on, otherwise LED 0 blinks slowly as a
heartbeat. The [worked example](50_tree_format.md#worked-example) explains it tick by tick.

- [examples/zephyr](../examples/zephyr/README.md): on a Raspberry Pi Pico, buttons on GPIO
  and LEDs on PWM or GPIO, with the tree compiled into the image and a shell to simulate buttons
- [examples/blink_naive](../examples/blink_naive/README.md): the exception, the smallest
  Zephyr build: `led0` blinks, with the library's optional features left out
- [examples/posix](../examples/posix/README.md): in a terminal on Linux or QNX, with
  simulated buttons and LEDs, the tree read from a file and reloadable while it runs
- [examples/cpp](../examples/cpp/README.md): the same tree from C++ with `orchard.hpp`:
  member functions as leaves, the tree compiled into the program, and a scripted run on a
  simulated clock
- [examples/common](../examples/common/README.md): the same tree built in C, used by both
  examples as an alternative to the JSON file

## Running the tests

Two suites, both run by `scripts/run-tests.sh` ([scripts](../scripts/README.md#run-testssh)):

- **GoogleTest** ([tests/gtest](../tests/gtest)) calls the C API from C++: every node type
  tick by tick, including the scenarios drawn in [Node types](50_tree_format.md#node-types),
  every loader error with its line and column, the builder, reporting, the POSIX port and
  the C++ interface. Next to it, [tests/compile_fail](../tests/compile_fail) holds trees
  that must not compile, each with the error the compiler must give.
- **Ztest** ([tests/ztest](../tests/ztest)) runs on Zephyr's `native_sim`: the Zephyr port
  and the runtime on the Zephyr kernel, with the example tree compiled into the image, and
  `orchard.hpp` with Zephyr's minimal C++ library and no exceptions.

Both also run with the [optional features](60_porting.md#leaving-out-features) left out.

The GoogleTest suite also runs in three other builds, which CI runs on every push:
under AddressSanitizer and UBSan, with Clang and warnings as errors, and on 32-bit x86
(`scripts/run-tests.sh sanitize clang m32`). Once a week, if there were commits, CI also
runs the Ztest suite, builds the Zephyr examples and the Ztest app for `rpi_pico` and
`stm32_min_dev@blue` (with `-Oz`), and
fuzzes the JSON loader for 10 minutes (`scripts/run-tests.sh ztest boards fuzz`).

The toolchain for both is a container, `docker/tests/Dockerfile`. From the repository
root:

```sh
docker build -t orchard-tests docker/tests
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-tests
```

Without the container, `scripts/run-tests.sh gtest` needs CMake, Ninja and GoogleTest
(`libgtest-dev`), and `scripts/run-tests.sh ztest` needs `ZEPHYR_BASE` set to a Zephyr
tree with its Python requirements. Ztest builds with the host compiler, so no Zephyr SDK
is needed.

## Building the documentation

These pages and the API reference from the headers are built with Doxygen, into HTML
(`public/index.html`) and PDF (`public/orchard.pdf`). The HTML is written by
[m.css](https://mcss.mosra.cz/documentation/doxygen/) from Doxygen's XML, the PDF by
LaTeX from Doxygen's LaTeX output. The toolchain is defined in `docker/docs/Dockerfile`;
m.css is a git submodule, `external/m.css`. From the repository root:

```sh
git submodule update --init
docker build -t orchard-docs docker/docs
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-docs
```

With `doxygen`, `graphviz`, `python3` (with Jinja2 and Pygments), `dvisvgm` and LaTeX
installed locally, `docs/build-docs.sh` does the same without the container. API comments in `include/orchard/` use `/** ... */` with
`@brief`, `@param` and `@return`.

Figures are Graphviz sources in `docs/figures/`, included in the pages with
`\dotfile name.dot "caption"`. m.css renders them to SVG in the HTML, with its own colours,
and Doxygen to PDF for the PDF; preview one with
`dot -Tsvg docs/figures/layers.dot -o layers.svg`. Tree figures keep their status colours in
the HTML through CSS classes that `scripts/orchard_tree.py` sets and
`docs/mcss-figures.css` styles.

Every Markdown page goes through `scripts/doxygen_orchard.py` before Doxygen reads it.
It draws `\orchardtree` lines as figures (see [Drawing a tree](50_tree_format.md#drawing-a-tree)),
and fixes links that work in the repository but not in Doxygen's output: links to a
section of another page (`10_api.md#building-a-tree-in-code`), to an example folder (its
README) and to an example source file (its page, linked from the example READMEs). Links to other files
of the repository have no page in the output, so they become code text there. So keep
writing plain Markdown links. Lines inside code blocks are left alone.

The source files of the examples are listed in `docs/examples.dox`, one `@example` block
each, and get a page with every orchard call linked to its reference: the HTML reaches
them through the example READMEs (the navbar's "Examples" menu), the PDF lists them
under "Examples". Add a
block there for a new example file. The example READMEs are pages of their own, listed in
`INPUT` in the Doxyfile.

The HTML's settings are in `docs/mcss_conf.py`: the navbar (with a "PDF" link, which
works in `public/`, where `build-docs.sh` puts the PDF next to the HTML), the favicon, the
stylesheets and the footer. `docs/mcss-templates/` overrides m.css templates where it
writes C as C++ (typedefs); m.css's own templates fill in the rest. m.css has a few limits
to keep in mind when writing docs:

- Headings are plain text: the input filter turns links in them into their text.
- Images must be files in the repository: the filter turns remote images, like the
  build badge, into raw HTML.
- `@param` and `@return` on a typedef are dropped: describe a callback typedef's
  parameters in a list.
- Code blocks need a language (`txt` for plain text), or they are highlighted as C++.
