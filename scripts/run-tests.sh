#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Run the test suites, from the repository root or from anywhere:
#
#   scripts/run-tests.sh            # gtest and ztest
#   scripts/run-tests.sh gtest      # GoogleTest suite and the C++ example (CMake + ctest)
#   scripts/run-tests.sh ztest      # Ztest suite on native_sim (twister)
#
# The GoogleTest suite in other builds, run only when named:
#
#   scripts/run-tests.sh sanitize   # GCC with AddressSanitizer and UBSan
#   scripts/run-tests.sh clang      # Clang, warnings as errors
#   scripts/run-tests.sh m32        # 32-bit x86, with both clock widths
#
# gtest needs CMake, Ninja, a C++ compiler and GoogleTest (libgtest-dev); clang
# needs Clang; m32 needs gcc-multilib/g++-multilib and the GoogleTest sources
# (GTEST_SOURCE_DIR, default /usr/src/googletest).
# ztest needs ZEPHYR_BASE pointing to a Zephyr tree and its Python requirements;
# it builds with the host compiler, so no Zephyr SDK is needed. The container in
# docker/tests/Dockerfile has everything. Output goes to build/tests (and
# build/tests-time32, the same suite with a 32-bit clock), build/tests-<suite>
# and build/twister; each ctest build directory has a JUnit report, junit.xml.

set -eu

cd "$(dirname "$0")/.."

# gtest_build DIR [CMAKE_ARGS...]
gtest_build() {
	dir=$1
	shift
	cmake -S . -B "$dir" -G Ninja -DORCHARD_BUILD_TESTS=ON "$@"
	cmake --build "$dir"
	ctest --test-dir "$dir" --output-on-failure --output-junit junit.xml
}

# Both clock widths: the host's default (64-bit on 64-bit hosts), then 32-bit
run_gtest() {
	gtest_build build/tests
	gtest_build build/tests-time32 -DORCHARD_TIME_64BIT=OFF
}

# Stop at the first finding instead of printing it and going on
SANITIZE="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer"

run_sanitize() {
	gtest_build build/tests-sanitize -DCMAKE_BUILD_TYPE=Debug \
		"-DCMAKE_C_FLAGS=$SANITIZE" "-DCMAKE_CXX_FLAGS=$SANITIZE" \
		"-DCMAKE_EXE_LINKER_FLAGS=$SANITIZE"
}

run_clang() {
	gtest_build build/tests-clang -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
		-DCMAKE_C_FLAGS=-Werror -DCMAKE_CXX_FLAGS=-Werror
}

# A 32-bit CPU: 32-bit clock by default, then the 64-bit clock on it. The
# installed GoogleTest is 64-bit, so it is built from source.
# m32_build DIR [CMAKE_ARGS...]
m32_build() {
	dir=$1
	shift
	gtest_build "$dir" -DCMAKE_C_FLAGS=-m32 -DCMAKE_CXX_FLAGS=-m32 \
		-DORCHARD_GTEST_SOURCE_DIR="${GTEST_SOURCE_DIR:-/usr/src/googletest}" "$@"
}

run_m32() {
	m32_build build/tests-m32
	m32_build build/tests-m32-time64 -DORCHARD_TIME_64BIT=ON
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
	sanitize) run_sanitize ;;
	clang) run_clang ;;
	m32) run_m32 ;;
	*)
		echo "usage: $0 [gtest] [ztest] [sanitize] [clang] [m32]" >&2
		exit 2
		;;
	esac
done
