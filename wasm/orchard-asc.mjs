// SPDX-License-Identifier: MIT
/**
 * asc transform for leaves written in AssemblyScript (orchard.ts):
 *
 *     asc leaf.ts --lib orchard.ts --transform orchard-asc.mjs --runtime stub ...
 *
 * - exports `__data_end` and `__heap_base`, as wasm-ld does for a C leaf. The device
 *   (WAMR) then gives the module only the memory its static data needs instead of a
 *   64 KiB page. Both are the end of the static data, rounded up to 16 bytes: a leaf
 *   has no stack in linear memory and no heap.
 * - fails the build if the leaf allocates (`new`, arrays, string concatenation,
 *   template strings): the allocator grows the memory, which makes WAMR keep the
 *   whole page.
 *
 * A plain class without imports, so the editor's worker loads this file as it is;
 * asc sets `this.binaryen` before calling it.
 */
export default class OrchardLeafTransform {
  afterCompile(module) {
    for (const fn of ['~lib/rt/stub/__alloc', '~lib/rt/tlsf/__alloc'])
      if (module.getFunction(fn))
        throw new Error(
          'the leaf allocates memory (new, an array, a string built at run time): ' +
            'a leaf must not, so the device can run it in a few hundred bytes. ' +
            'Keep data in globals, memory.data() buffers or the node state.',
        );
    let end = 0;
    for (let i = 0, n = module.getNumDataSegments(); i < n; i++) {
      const s = module.getDataSegmentInfo(module.getDataSegmentByIndex(i));
      if (!s.passive) end = Math.max(end, s.offset + s.data.byteLength);
    }
    end = (end + 15) & ~15;
    for (const name of ['__data_end', '__heap_base']) {
      module.addGlobal(name, this.binaryen.i32, false, module.i32.const(end));
      module.addGlobalExport(name, name);
    }
  }
}
