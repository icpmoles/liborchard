#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Build the documentation into public/: HTML at public/index.html, PDF at
# public/orchard.pdf. Needs doxygen, graphviz, python3 with Jinja2 and Pygments,
# dvisvgm (for m.css) and a LaTeX installation; the container in
# docker/docs/Dockerfile has all of them. m.css is the external/m.css submodule.

set -eu

cd "$(dirname "$0")/.."

: "${ORCHARD_VERSION:=$(git describe --tags --always --dirty 2>/dev/null || echo dev)}"
export ORCHARD_VERSION

if [ ! -f external/m.css/documentation/doxygen.py ]; then
	echo "m.css missing, run: git submodule update --init" >&2
	exit 1
fi

rm -rf build/doxygen public
mkdir -p build/doxygen public

# m.css runs Doxygen (XML and LaTeX), then writes the HTML from the XML. It
# skips the file entries Doxygen makes for the Markdown pages (the pages
# themselves are rendered) with one warning each: those are left out of the log.
# docs/mcss-templates overrides some of m.css's templates (C typedefs).
python3 external/m.css/documentation/doxygen.py --templates docs/mcss-templates \
	docs/mcss_conf.py 2>build/doxygen/mcss.log || {
	cat build/doxygen/mcss.log >&2
	exit 1
}
grep -v 'unsupported language Markdown, skipping whole file' build/doxygen/mcss.log >&2 || true

make -C build/doxygen/latex -s pdf >build/doxygen/latex.log 2>&1 || {
	# Batch mode keeps going after errors, so they are only in refman.log
	grep -a -A4 '^!' build/doxygen/latex/refman.log >&2 || tail -n 40 build/doxygen/latex.log >&2
	echo "PDF build failed, full log in build/doxygen/latex/refman.log" >&2
	exit 1
}

cp -R build/doxygen/html/. public/
cp build/doxygen/latex/refman.pdf public/orchard.pdf
# The main page links to ./LICENSE
cp LICENSE public/LICENSE

echo "HTML: public/index.html"
echo "PDF:  public/orchard.pdf"
