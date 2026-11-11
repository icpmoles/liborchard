#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Run the test suites, from the repository root or from anywhere:
#
#   scripts/run-tests.sh            # gtest and ztest
#   scripts/run-tests.sh gtest      # GoogleTest suite and the C++ example (CMake + ctest)
#   scripts/run-tests.sh ztest      # Ztest suite on native_sim (twister)
#   scripts/run-tests.sh protocol   # the SMP group end to end on native_sim (tests/protocol)
#
# The GoogleTest suite in other builds, run only when named:
#
#   scripts/run-tests.sh sanitize   # GCC with AddressSanitizer and UBSan
#   scripts/run-tests.sh clang      # Clang, warnings as errors
#   scripts/run-tests.sh m32        # 32-bit x86, with both clock widths
#
# Long runs, for the weekly CI build:
#
#   scripts/run-tests.sh fuzz       # libFuzzer on the JSON loader, FUZZ_SECONDS (600)
#   scripts/run-tests.sh boards     # the Zephyr examples and tests/ztest built for boards
#
# gtest needs CMake, Ninja, a C++ compiler and GoogleTest (libgtest-dev); clang
# needs Clang; m32 needs gcc-multilib/g++-multilib and the GoogleTest sources
# (GTEST_SOURCE_DIR, default /usr/src/googletest); fuzz needs Clang with its
# compiler-rt (libclang-rt-dev); boards needs ZEPHYR_BASE, the Zephyr SDK with the
# arm-zephyr-eabi toolchain and ZEPHYR_MODULES listing cmsis_6, hal_rpi_pico and
# hal_stm32.
# ztest needs ZEPHYR_BASE pointing to a Zephyr tree and its Python requirements;
# it builds with the host compiler, so no Zephyr SDK is needed. The container in
# docker/tests/Dockerfile has everything. Output goes to build/tests (and
# build/tests-time32, the same suite with a 32-bit clock, and build/tests-minimal,
# without the optional features), build/tests-<suite> and build/twister; each
# ctest build directory has a JUnit report, junit.xml.

set -eu

cd "$(dirname "$0")/.."

# gtest_build DIR [CMAKE_ARGS...]
# A build directory configured from another path (the host's checkout, then the
# container's /src) makes CMake stop: start it over
fresh_cache() {
	# No local variables in sh: names the callers do not use
	fc_cache="$1/CMakeCache.txt"
	fc_src=$(cd "$2" && pwd -P)
	if [ -f "$fc_cache" ] &&
		! grep -qxF "CMAKE_HOME_DIRECTORY:INTERNAL=$fc_src" "$fc_cache"; then
		echo "$1 was configured for another source path, starting it over"
		rm -rf "$1"
	fi
}

gtest_build() {
	dir=$1
	shift
	fresh_cache "$dir" .
	cmake -S . -B "$dir" -G Ninja -DORCHARD_BUILD_TESTS=ON "$@"
	cmake --build "$dir"
	ctest --test-dir "$dir" --output-on-failure --output-junit junit.xml
}

# Both clock widths: the host's default (64-bit on 64-bit hosts), then 32-bit.
# Then without the optional features: trees that use them must fail to load.
run_gtest() {
	gtest_build build/tests
	gtest_build build/tests-time32 -DORCHARD_TIME_64BIT=OFF
	gtest_build build/tests-minimal -DORCHARD_BLACKBOARD=OFF -DORCHARD_DEMAND=OFF -DORCHARD_MATH=OFF \
		-DORCHARD_JSON_SUBTREES=OFF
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

# Seeds: every tree file in the repository. New inputs that reach new code are
# kept in build/fuzz/corpus, crashing ones in build/fuzz/crashes.
run_fuzz() {
	dir=build/fuzz
	fresh_cache $dir .
	cmake -S . -B $dir -G Ninja -DORCHARD_BUILD_FUZZ=ON -DORCHARD_BUILD_EXAMPLES=OFF \
		-DCMAKE_C_COMPILER=clang
	cmake --build $dir
	mkdir -p $dir/corpus $dir/crashes
	find examples docs/figures -name '*.json' -exec cp {} $dir/corpus/ \;
	$dir/tests/fuzz/orchard_fuzz_json -max_total_time="${FUZZ_SECONDS:-600}" -timeout=10 \
		-dict=tests/fuzz/json.dict -artifact_prefix=$dir/crashes/ -print_final_stats=1 \
		$dir/corpus
}

# board_build DIR BOARD SOURCE [CMAKE_ARGS...]: warnings are errors, the size
# report printed at link time is in the log
board_build() {
	dir=$1
	board=$2
	src=$3
	shift 3
	# USER_CACHE_DIR: Zephyr's default is in $HOME or ZEPHYR_BASE, which the
	# container's user may not be able to write
	fresh_cache "$dir" "$src"
	cmake -S "$src" -B "$dir" -G Ninja -DBOARD="$board" -DZEPHYR_EXTRA_MODULES="$PWD" \
		-DZEPHYR_MODULES="$ZEPHYR_MODULES" -DUSER_CACHE_DIR="$PWD/build/boards/.cache" \
		-DCONFIG_COMPILER_WARNINGS_AS_ERRORS=y "$@"
	cmake --build "$dir"
}

# Built, not run. rpi_pico (Cortex-M0+): the example with both clock widths,
# blink_naive and the Ztest app. stm32_min_dev@blue (STM32F103C8, Cortex-M3, 64 KB
# flash, 20 KB RAM): the example and the Ztest app, which their boards/*.conf
# build with -Oz, and blink_naive, to see that they fit a small part.
run_boards() {
	: "${ZEPHYR_BASE:?set ZEPHYR_BASE to a Zephyr tree}"
	: "${ZEPHYR_MODULES:?set ZEPHYR_MODULES to the cmsis_6, hal_rpi_pico and hal_stm32 modules}"
	board_build build/boards/example-time32 rpi_pico examples/zephyr \
		-DCONFIG_ORCHARD_TIME_32BIT=y
	board_build build/boards/example-time64 rpi_pico examples/zephyr \
		-DCONFIG_ORCHARD_TIME_64BIT=y
	board_build build/boards/blink_naive rpi_pico examples/blink_naive
	board_build build/boards/ztest rpi_pico tests/ztest
	board_build build/boards/example-stm32_min_dev stm32_min_dev@blue examples/zephyr
	board_build build/boards/blink_naive-stm32_min_dev stm32_min_dev@blue examples/blink_naive
	board_build build/boards/ztest-stm32_min_dev stm32_min_dev@blue tests/ztest
}

# ZEPHYR_MODULES, not ZEPHYR_EXTRA_MODULES: Zephyr ignores the extra modules
# outside a west workspace (as in docker/tests), and native_sim needs no other
# module. USER_CACHE_DIR as in board_build.
run_ztest() {
	: "${ZEPHYR_BASE:?set ZEPHYR_BASE to a Zephyr tree}"
	ZEPHYR_TOOLCHAIN_VARIANT=${ZEPHYR_TOOLCHAIN_VARIANT:-host} \
		python3 "$ZEPHYR_BASE/scripts/twister" -T tests/ztest -p native_sim/native/64 \
		-O build/twister -x ZEPHYR_MODULES="$PWD" \
		-x USER_CACHE_DIR="$PWD/build/twister/.cache" --inline-logs
}

# The orchard SMP group with the tree store, over a pseudo terminal: needs what
# ztest needs, Python's cbor2, and ZEPHYR_MODULES listing the littlefs and zcbor
# modules (separated by ";")
run_protocol() {
	: "${ZEPHYR_BASE:?set ZEPHYR_BASE to a Zephyr tree}"
	: "${ZEPHYR_MODULES:?set ZEPHYR_MODULES to the littlefs and zcbor modules}"
	fresh_cache build/protocol tests/protocol
	ZEPHYR_TOOLCHAIN_VARIANT=${ZEPHYR_TOOLCHAIN_VARIANT:-host} \
		cmake -S tests/protocol -B build/protocol -G Ninja -DBOARD=native_sim/native/64 \
		-DZEPHYR_MODULES="$PWD;$ZEPHYR_MODULES" -DUSER_CACHE_DIR="$PWD/build/protocol/.cache" \
		-DCONFIG_COMPILER_WARNINGS_AS_ERRORS=y
	cmake --build build/protocol
	python3 tests/protocol/run.py build/protocol
}

for suite in ${*:-gtest ztest}; do
	case "$suite" in
	gtest) run_gtest ;;
	ztest) run_ztest ;;
	protocol) run_protocol ;;
	sanitize) run_sanitize ;;
	clang) run_clang ;;
	m32) run_m32 ;;
	fuzz) run_fuzz ;;
	boards) run_boards ;;
	*)
		echo "usage: $0 [gtest] [ztest] [protocol] [sanitize] [clang] [m32] [fuzz] [boards]" >&2
		exit 2
		;;
	esac
done
