#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Rebuild the test modules (*.wasm next to their sources) and the examples.
# Needs a clang with the WebAssembly target and wasm-ld, e.g. the Zephyr SDK's:
#   CLANG=clang WASM_LD=/opt/zephyr-sdk/llvm/bin/wasm-ld ./build.sh
set -e
here=$(cd "$(dirname "$0")" && pwd)
inc=$here/../../../wasm
CLANG=${CLANG:-clang}
WASM_LD=${WASM_LD:-wasm-ld}
for src in "$here"/*.c "$inc"/examples/*.c; do
	out=${src%.c}.wasm
	"$CLANG" --target=wasm32 -mcpu=mvp -mbulk-memory -msign-ext -O2 -Wall -Wextra -Werror \
		-I"$inc" -c -o "${out%.wasm}.o" "$src"
	"$WASM_LD" --no-entry --strip-all --export=__heap_base --export=__data_end \
		-z stack-size=1024 -o "$out" "${out%.wasm}.o"
	rm "${out%.wasm}.o"
	echo "$out: $(wc -c < "$out") bytes"
done
