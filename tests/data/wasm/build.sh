#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Rebuild the test modules (*.wasm next to their sources) and the examples.
# Needs a clang (and clang++, $CXX, for *.cpp) with the WebAssembly target and wasm-ld,
# e.g. the Zephyr SDK's:
#   CLANG=clang WASM_LD=/opt/zephyr-sdk/llvm/bin/wasm-ld ./build.sh
# and, for the leaves in AssemblyScript (*.ts), the editor's asc (npm ci in
# manager/editor of the workspace) or $ASC. The flags are the editor's
# (ASC_FLAGS, manager/editor/src/app/protocol/wasmleaf.ts).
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

CXX=${CXX:-clang++}
for src in "$here"/*.cpp "$inc"/examples/*.cpp; do
	out=${src%.cpp}.wasm
	"$CXX" --target=wasm32 -mcpu=mvp -mbulk-memory -msign-ext -O2 -Wall -Wextra -Werror \
		-nostdlib -std=c++20 -fno-exceptions -fno-rtti -fno-threadsafe-statics \
		-I"$inc" -c -o "${out%.wasm}.o" "$src"
	"$WASM_LD" --no-entry --strip-all --export=__heap_base --export=__data_end \
		-z stack-size=1024 -o "$out" "${out%.wasm}.o"
	rm "${out%.wasm}.o"
	echo "$out: $(wc -c < "$out") bytes"
done

ASC=${ASC:-$here/../../../../../manager/editor/node_modules/.bin/asc}
for src in "$here"/*.ts "$inc"/examples/*.ts; do
	out=${src%.ts}.wasm
	"$ASC" "$src" --lib "$inc/orchard.ts" --transform "$inc/orchard-asc.mjs" \
		--runtime stub --noAssert --use abort= -O3 --memoryBase 8 \
		--disable nontrapping-f2i -o "$out"
	echo "$out: $(wc -c < "$out") bytes"
done
