#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Run scripts/run-tests.sh with the given suites in the gtest stage of
# docker/tests/Dockerfile:  .buildkite/test-image.sh sanitize

set -eu

# --load: hosted agents build on a remote BuildKit builder, which keeps the
# image in its cache unless told to load it into the local daemon
docker build --load --target gtest -t orchard-tests-gtest docker/tests
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-tests-gtest scripts/run-tests.sh "$@"
