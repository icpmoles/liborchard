#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Build the documentation into public/: HTML at public/index.html, PDF at
# public/orchard.pdf. Needs doxygen, graphviz, python3 and a LaTeX installation; the
# container in docker/docs/Dockerfile has all of them.

set -eu

cd "$(dirname "$0")/.."

: "${ORCHARD_VERSION:=$(git describe --tags --always --dirty 2>/dev/null || echo dev)}"
export ORCHARD_VERSION

if [ ! -f external/doxygen-awesome-css/doxygen-awesome.css ]; then
	echo "HTML theme missing, run: git submodule update --init" >&2
	exit 1
fi

rm -rf build/doxygen public
mkdir -p build/doxygen public

doxygen Doxyfile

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
