#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Run scripts/run-tests.sh with the given suites in a stage of
# docker/tests/Dockerfile (gtest unless -t names another):
#
#   .buildkite/test-image.sh sanitize
#   .buildkite/test-image.sh -t boards boards

set -eu

stage=gtest
if [ "${1:-}" = -t ]; then
	stage=$2
	shift 2
fi

# --load: hosted agents build on a remote BuildKit builder, which keeps the
# image in its cache unless told to load it into the local daemon
docker build --load --target "$stage" -t "orchard-tests-$stage" docker/tests
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" -e FUZZ_SECONDS \
	"orchard-tests-$stage" scripts/run-tests.sh "$@"
