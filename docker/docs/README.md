# Documentation image

Builds the documentation: the guide pages, the API reference from the headers and the
examples' source, as HTML and as a PDF.

```sh
git submodule update --init          # the HTML theme, once
docker build -t orchard-docs docker/docs
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-docs
```

The output is `public/index.html` and `public/orchard.pdf`. To publish it, see
`scripts/publish-docs.sh` in the [scripts](../../scripts/README.md).

## What it contains

| tool | package | used for |
|------|---------|----------|
| Doxygen 1.15 | `doxygen` | HTML and LaTeX from the pages and headers |
| Graphviz | `graphviz` | figures, include graphs |
| Python 3 | `python3` | the input filter that draws tree files (`scripts/doxygen_orchard.py`) |
| LaTeX | `texlive-*`, `ghostscript`, `make` | the PDF |
| git | `git` | the version printed in the docs (`git describe`) |

The default command runs `docs/build-docs.sh`, which runs Doxygen, builds the PDF and
copies both, with `LICENSE`, into `public/`. The version comes from `git describe`; set
`ORCHARD_VERSION` to use another one:

```sh
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" -e ORCHARD_VERSION=v0.1.0 orchard-docs
```

## Notes

- The Doxygen version matters: the layout file (`docs/DoxygenLayout.xml`) and some
  Markdown in the pages need 1.15. Ubuntu 24.04's 1.9.8, for example, renders bold code at
  the start of a list item as raw `**`. A local build only matches this image if it uses
  the same Doxygen.
- If the PDF fails, the script prints the LaTeX errors it finds in
  `build/doxygen/latex/refman.log`, where the full log is.
- Without Docker, the same packages and `docs/build-docs.sh` give the same result.
