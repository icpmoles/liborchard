# SPDX-License-Identifier: MIT
#
# Test toolchain: GoogleTest for the core and the POSIX port, and a Zephyr tree
# for the Ztest suite on native_sim. native_sim builds with the host compiler,
# so the image needs no Zephyr SDK and no Zephyr modules.
#
#   docker build -t orchard-tests docker/tests
#   docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-tests
#   docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-tests scripts/run-tests.sh ztest
#
# Run from the repository root. Results go to build/tests and build/twister.

FROM ubuntu:26.04

# Keep in step with the Zephyr the application is built with
ARG ZEPHYR_VERSION=v4.5.0-rc2

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update \
 && apt-get install -y --no-install-recommends \
	ca-certificates \
	cmake \
	device-tree-compiler \
	file \
	g++ \
	gcc \
	git \
	libgtest-dev \
	make \
	ninja-build \
	python3 \
	python3-venv \
 && rm -rf /var/lib/apt/lists/*

RUN git clone --depth 1 --branch "$ZEPHYR_VERSION" \
	https://github.com/zephyrproject-rtos/zephyr.git /opt/zephyr

# Only what building and twister need: the run-test requirements add tools for
# real hardware (pyOCD, OpenCV) that native_sim does not use
RUN python3 -m venv /opt/venv \
 && /opt/venv/bin/pip install --no-cache-dir \
	-r /opt/zephyr/scripts/requirements-base.txt \
	-r /opt/zephyr/scripts/requirements-build-test.txt \
	natsort

ENV ZEPHYR_BASE=/opt/zephyr \
    ZEPHYR_TOOLCHAIN_VARIANT=host \
    PATH=/opt/venv/bin:$PATH \
    HOME=/tmp

# The source tree is mounted here and may be owned by another user
RUN git config --system --add safe.directory '*'

WORKDIR /src
CMD ["scripts/run-tests.sh"]
