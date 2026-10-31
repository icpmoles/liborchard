# Documentation image

Builds the documentation: the guide pages, the API reference from the headers and the
examples' source, as HTML and as a PDF.

```sh
git submodule update --init          # m.css, which writes the HTML, once
docker build -t orchard-docs docker/docs
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-docs
```

The output is `public/index.html` and `public/orchard.pdf`. To publish it, see
`scripts/publish-docs.sh` in the [scripts](../../scripts/README.md).

## What it contains

| tool | package | used for |
|------|---------|----------|
| Doxygen 1.15 | `doxygen` | XML and LaTeX from the pages and headers |
| Graphviz | `graphviz` | figures, include graphs |
| Python 3 | `python3` | m.css, and the input filter that draws tree files (`scripts/doxygen_orchard.py`) |
| Jinja2, Pygments | `python3-jinja2`, `python3-pygments` | m.css: HTML templates, code highlighting |
| dvisvgm 3 | `dvisvgm` | m.css's formula support, which it loads even when no page uses it |
| LaTeX | `texlive-*`, `ghostscript`, `make` | the PDF |
| git | `git` | the version printed in the docs (`git describe`) |

The default command runs `docs/build-docs.sh`, which runs m.css (the `external/m.css`
submodule). m.css runs Doxygen, then writes the HTML from Doxygen's XML; the script then
builds the PDF from Doxygen's LaTeX and copies both, with `LICENSE`, into `public/`. The
version comes from `git describe`; set `ORCHARD_VERSION` to use another one:

```sh
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" -e ORCHARD_VERSION=v0.1.0 orchard-docs
```

## Notes

- The Doxygen version matters: some Markdown in the pages needs 1.15. Ubuntu 24.04's
  1.9.8, for example, renders bold code at the start of a list item as raw `**`. A local
  build only matches this image if it uses the same Doxygen.
- The pinned m.css (June 2025) handles Doxygen versions up to 1.11 by name in its code;
  with 1.15 it builds these docs without errors. Its warnings that remain are about the two board overlays and one
  `.unparsed` block, which have no syntax highlighting and are shown as plain text.
- If the PDF fails, the script prints the LaTeX errors it finds in
  `build/doxygen/latex/refman.log`, where the full log is.
- Without Docker, the same packages and `docs/build-docs.sh` give the same result.
