#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Leaf files (protocol §4.9.1): a WebAssembly leaf module with metadata and its source.

  orchard_leaf.py pack chase.wasm --source chase.c [--name chase --id 1001] [-o chase.leaf]
  orchard_leaf.py pack chase.wasm --source chase.c --aot chase.aot --aot-target="--target=..."
  orchard_leaf.py pack chase.wasm --source chase.c \
      --wamrc="--target=thumbv6m --target-abi=eabi --cpu=cortex-m0plus"
  orchard_leaf.py show chase.leaf
  orchard_leaf.py source chase.leaf > chase.c
  orchard_leaf.py wasm chase.leaf > chase.wasm

  orchard_leaf.py pack chase.wasm --source chase.c --llext chase.llext --name chase

The file is 55799({0: 1, 1: module, ? 2: metadata, ? 3: source, ? 4: bytecode}), keys in
order, so a device finds the module in the first 16 bytes. The module is bytecode, or
machine code: an AOT module precompiled by WAMR's wamrc for the device's CPU (--aot, or
--wamrc to run $WAMRC, default wamrc), or a Zephyr loadable extension built for the
firmware (--llext, an ELF object). Key 4 then keeps the bytecode, for hosts; the module
argument may be left out for an extension without one. Name the file after the leaf
(`<name>.leaf`): the device refuses another name. Needs cbor2 (pip install cbor2).
"""

import argparse
from collections.abc import Mapping
import os
import shlex
import subprocess
import sys
import tempfile
import time
import zlib

import cbor2

VERSION = 1
LANGUAGES = {'.c': 0, '.cpp': 1, '.cc': 1, '.cxx': 1, '.ts': 2}
LANGUAGE_NAMES = {0: 'C', 1: 'C++', 2: 'AssemblyScript'}


def deflate_raw(data):
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    return c.compress(data) + c.flush()


def inflate_raw(data):
    return zlib.decompress(data, -15)


def source_entry(text, lang, file=None, tool=None):
    """leaf-source (§5.6.1): the text, deflated when that is smaller"""
    utf8 = text.encode()
    packed = deflate_raw(utf8)
    src = {0: lang, 1: packed if len(packed) < len(utf8) else text}
    if file:
        src[2] = file
    if tool:
        src[3] = tool
    return src


ELF_MACHINES = {3: 'x86', 40: 'ARM', 62: 'x86-64', 94: 'Xtensa', 183: 'AArch64', 195: 'ARC',
                243: 'RISC-V'}


def is_aot(module):
    return bytes(module[:4]) == b'\0aot'


def is_elf(module):
    return bytes(module[:4]) == b'\x7fELF'


def is_native(module):
    """Machine code: a WAMR AOT module or a Zephyr loadable extension (ELF), not bytecode"""
    return is_aot(module) or is_elf(module)


def describe(module):
    if is_aot(module):
        return 'AOT (wamrc)'
    if is_elf(module):
        machine = int.from_bytes(module[18:20], 'little') if len(module) >= 20 else 0
        return f'LLEXT, ELF for {ELF_MACHINES.get(machine, f"machine {machine}")}'
    return 'bytecode'


def wamrc(wasm, options, wamrc_path=None):
    """`wasm` compiled ahead of time by wamrc with `options` (a string, as on its command line)"""
    with tempfile.TemporaryDirectory() as tmp:
        src, out = os.path.join(tmp, 'leaf.wasm'), os.path.join(tmp, 'leaf.aot')
        with open(src, 'wb') as f:
            f.write(wasm)
        subprocess.run([wamrc_path or os.environ.get('WAMRC', 'wamrc'), *shlex.split(options),
                        '-o', out, src], check=True, stdout=subprocess.DEVNULL)
        with open(out, 'rb') as f:
            return f.read()


def pack(module, source=None, name=None, leaf_id=None, built=None, tool='orchard_leaf.py',
         native=None, target=None, aot=None, aot_target=None):
    """The bytes of a leaf file. `source`: a leaf-source map, or None. With `native` (an AOT
    module or an extension; `aot` is the same), the device runs it, and `module`, the
    bytecode of the same leaf (None if there is none), is kept for hosts. `target`: what the
    machine code is for."""
    native = native if native is not None else aot
    target = target if target is not None else aot_target
    if native is not None and not is_native(native):
        raise ValueError('not machine code (no \\0aot or ELF header)')
    if module is not None and is_native(module):
        raise ValueError('pass the bytecode as the module, and the machine code as native')
    if module is None and native is None:
        raise ValueError('nothing to pack')
    meta = {}
    if name is not None:
        meta[0] = name
    if leaf_id is not None:
        meta[1] = leaf_id
    meta[2] = int(time.time()) if built is None else built
    if tool:
        meta[3] = tool
    if native is not None and target:
        meta[4] = target
    doc = {0: VERSION, 1: bytes(native if native is not None else module), 2: meta}
    if source is not None:
        doc[3] = source
    if native is not None and module is not None:
        doc[4] = bytes(module)
    return cbor2.dumps(cbor2.CBORTag(55799, doc), canonical=True)


def bytecode(doc):
    """The leaf's WebAssembly bytecode: key 1, or key 4 when key 1 is machine code (None if
    missing)"""
    return doc.get(4) if is_native(doc[1]) else doc[1]


def unpack(data):
    """{0: version, 1: module, ...} of a leaf file"""
    # cbor2 drops the self-describe tag when it decodes: look at the bytes
    if data[:3] != b'\xd9\xd9\xf7':
        raise ValueError('not a leaf file (no tag 55799)')
    doc = cbor2.loads(data)
    if isinstance(doc, cbor2.CBORTag):
        doc = doc.value
    if not isinstance(doc, Mapping):
        raise ValueError('not a leaf file (no map)')
    if doc.get(0) != VERSION:
        raise ValueError(f'leaf file version {doc.get(0)} not supported')
    if not isinstance(doc.get(1), bytes):
        raise ValueError('no module (key 1)')
    return doc


def source_text(src):
    body = src[1]
    return inflate_raw(body).decode() if isinstance(body, bytes) else body


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    sub = ap.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('pack', help='write a leaf file from a module and its source')
    p.add_argument('module', nargs='?', help='the .wasm (optional with --llext)')
    p.add_argument('--source', help='what it was compiled from (.c, .cpp, .ts)')
    p.add_argument('--compiler', help='compiler the module was built with')
    p.add_argument('--name', help="the leaf's name (metadata)")
    p.add_argument('--id', type=int, help="the leaf's id (metadata)")
    p.add_argument('--aot', '--native', dest='native',
                   help='machine code of the leaf, an AOT module (wamrc) or an extension: '
                        'the device runs it')
    p.add_argument('--llext', dest='native', help='a Zephyr loadable extension of the leaf')
    p.add_argument('--aot-target', '--target', dest='target',
                   help='what the machine code is for (wamrc options, board)')
    p.add_argument('--wamrc', metavar='OPTIONS',
                   help='compile it ahead of time with $WAMRC (default wamrc) and these options '
                        '(--wamrc="--target=...": they start with --)')
    p.add_argument('-o', '--output', help='default: the module with .leaf')
    p = sub.add_parser('show', help='print what a leaf file holds')
    p.add_argument('file')
    p = sub.add_parser('source', help='print the source of a leaf file')
    p.add_argument('file')
    p = sub.add_parser('wasm', help="write a leaf file's bytecode to stdout")
    p.add_argument('file')
    a = ap.parse_args()

    if a.cmd == 'pack':
        module = None
        if a.module:
            with open(a.module, 'rb') as f:
                module = f.read()
        elif not a.native:
            sys.exit('pack: the .wasm, or --llext')
        src = None
        if a.source:
            ext = os.path.splitext(a.source)[1]
            if ext not in LANGUAGES:
                sys.exit(f'{a.source}: language of {ext} unknown (.c, .cpp, .ts)')
            with open(a.source, encoding='utf-8') as f:
                src = source_entry(f.read(), LANGUAGES[ext], os.path.basename(a.source), a.compiler)
        native, target = None, a.target
        if a.native and a.wamrc:
            sys.exit('--aot/--llext or --wamrc, not both')
        if a.native:
            with open(a.native, 'rb') as f:
                native = f.read()
        elif a.wamrc:
            if module is None:
                sys.exit('--wamrc compiles the .wasm: give it')
            native, target = wamrc(module, a.wamrc), a.wamrc
        out = a.output or os.path.splitext(a.module or a.native)[0] + '.leaf'
        data = pack(module, src, a.name, a.id, native=native, target=target)
        with open(out, 'wb') as f:
            f.write(data)
        kind = (f'{len(native)} bytes {describe(native)}'
                + (f', {len(module)} bytecode' if module else '') if native
                else f'{len(module)} module')
        print(f'{out}: {len(data)} bytes ({kind})')
        return

    with open(a.file, 'rb') as f:
        doc = unpack(f.read())
    if a.cmd == 'source':
        if 3 not in doc:
            sys.exit(f'{a.file}: no source')
        sys.stdout.write(source_text(doc[3]))
        return
    if a.cmd == 'wasm':
        wasm = bytecode(doc)
        if wasm is None:
            sys.exit(f'{a.file}: machine code without its bytecode')
        sys.stdout.buffer.write(wasm)
        return
    meta = doc.get(2, {})
    print(f'module:   {len(doc[1])} bytes, {describe(doc[1])}'
          + (f' ({meta[4]})' if 4 in meta and is_native(doc[1]) else ''))
    if is_native(doc[1]):
        print(f'bytecode: {len(doc[4])} bytes' if 4 in doc else 'bytecode: none')
    for k, label in ((0, 'name'), (1, 'id'), (3, 'tool')):
        if k in meta:
            print(f'{label + ":":9} {meta[k]}')
    if 2 in meta:
        print(f'built:    {time.strftime("%Y-%m-%d %H:%M:%S UTC", time.gmtime(meta[2]))}')
    if 3 in doc:
        s = doc[3]
        stored = len(s[1]) if isinstance(s[1], bytes) else len(s[1].encode())
        print(f'source:   {LANGUAGE_NAMES.get(s[0], s[0])}, {s.get(2, "?")}, '
              f'{len(source_text(s).encode())} bytes ({stored} stored)'
              + (f', {s[3]}' if 3 in s else ''))


if __name__ == '__main__':
    main()
