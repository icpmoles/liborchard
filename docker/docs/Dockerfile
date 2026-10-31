# SPDX-License-Identifier: MIT
#
# Documentation toolchain: Doxygen, Graphviz, Python (figures of tree files),
# m.css's requirements for the HTML (Jinja2, Pygments, dvisvgm) and LaTeX for the
# PDF. m.css itself is the external/m.css submodule.
#
#   docker build -t orchard-docs docker/docs
#   docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-docs
#
# Run from the repository root. Output goes to public/.

FROM ubuntu:26.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update \
 && apt-get install -y --no-install-recommends \
	doxygen \
	graphviz \
	make \
	git \
	python3 \
	python3-jinja2 \
	python3-pygments \
	dvisvgm \
	ghostscript \
	texlive-latex-base \
	texlive-latex-recommended \
	texlive-latex-extra \
	texlive-fonts-recommended \
	texlive-font-utils \
	texlive-plain-generic \
 && rm -rf /var/lib/apt/lists/*

# The source tree is mounted here and may be owned by another user
RUN git config --system --add safe.directory /src

ENV HOME=/tmp
WORKDIR /src
CMD ["sh", "docs/build-docs.sh"]
