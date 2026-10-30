#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Run the test suites, from the repository root or from anywhere:
#
#   scripts/run-tests.sh            # both suites
#   scripts/run-tests.sh gtest      # GoogleTest suite and the C++ example (CMake + ctest)
#   scripts/run-tests.sh ztest      # Ztest suite on native_sim (twister)
#
# gtest needs CMake, Ninja, a C++ compiler and GoogleTest (libgtest-dev).
# ztest needs ZEPHYR_BASE pointing to a Zephyr tree and its Python requirements;
# it builds with the host compiler, so no Zephyr SDK is needed. The container in
# docker/tests/Dockerfile has everything. Output goes to build/tests and
# build/twister; the ctest JUnit report is build/tests/junit.xml.

set -eu

cd "$(dirname "$0")/.."

run_gtest() {
	cmake -S . -B build/tests -G Ninja -DORCHARD_BUILD_TESTS=ON
	cmake --build build/tests
	ctest --test-dir build/tests --output-on-failure --output-junit junit.xml
}

run_ztest() {
	: "${ZEPHYR_BASE:?set ZEPHYR_BASE to a Zephyr tree}"
	ZEPHYR_TOOLCHAIN_VARIANT=${ZEPHYR_TOOLCHAIN_VARIANT:-host} \
		python3 "$ZEPHYR_BASE/scripts/twister" -T tests/ztest -p native_sim/native/64 \
		-O build/twister -x ZEPHYR_EXTRA_MODULES="$PWD" --inline-logs
}

for suite in ${*:-gtest ztest}; do
	case "$suite" in
	gtest) run_gtest ;;
	ztest) run_ztest ;;
	*)
		echo "usage: $0 [gtest] [ztest]" >&2
		exit 2
		;;
	esac
done
