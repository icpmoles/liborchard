#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Leaf files (protocol §4.9.1): a WebAssembly leaf module with metadata and its source.

  orchard_leaf.py pack chase.wasm --source chase.c [--name chase --id 1001] [-o chase.leaf]
  orchard_leaf.py show chase.leaf
  orchard_leaf.py source chase.leaf > chase.c

The file is 55799({0: 1, 1: module, ? 2: metadata, ? 3: source}), keys in order, so a
device finds the module in the first 16 bytes. Name it after the leaf (`<name>.leaf`): the
device refuses another name. Needs cbor2 (pip install cbor2).
"""

import argparse
from collections.abc import Mapping
import os
import sys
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


def pack(module, source=None, name=None, leaf_id=None, built=None, tool='orchard_leaf.py'):
    """The bytes of a leaf file. `source`: a leaf-source map, or None."""
    meta = {}
    if name is not None:
        meta[0] = name
    if leaf_id is not None:
        meta[1] = leaf_id
    meta[2] = int(time.time()) if built is None else built
    if tool:
        meta[3] = tool
    doc = {0: VERSION, 1: bytes(module), 2: meta}
    if source is not None:
        doc[3] = source
    return cbor2.dumps(cbor2.CBORTag(55799, doc), canonical=True)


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
    p.add_argument('module', help='the .wasm')
    p.add_argument('--source', help='what it was compiled from (.c, .cpp, .ts)')
    p.add_argument('--compiler', help='compiler the module was built with')
    p.add_argument('--name', help="the leaf's name (metadata)")
    p.add_argument('--id', type=int, help="the leaf's id (metadata)")
    p.add_argument('-o', '--output', help='default: the module with .leaf')
    p = sub.add_parser('show', help='print what a leaf file holds')
    p.add_argument('file')
    p = sub.add_parser('source', help='print the source of a leaf file')
    p.add_argument('file')
    a = ap.parse_args()

    if a.cmd == 'pack':
        with open(a.module, 'rb') as f:
            module = f.read()
        src = None
        if a.source:
            ext = os.path.splitext(a.source)[1]
            if ext not in LANGUAGES:
                sys.exit(f'{a.source}: language of {ext} unknown (.c, .cpp, .ts)')
            with open(a.source, encoding='utf-8') as f:
                src = source_entry(f.read(), LANGUAGES[ext], os.path.basename(a.source), a.compiler)
        out = a.output or os.path.splitext(a.module)[0] + '.leaf'
        data = pack(module, src, a.name, a.id)
        with open(out, 'wb') as f:
            f.write(data)
        print(f'{out}: {len(data)} bytes ({len(module)} module)')
        return

    with open(a.file, 'rb') as f:
        doc = unpack(f.read())
    if a.cmd == 'source':
        if 3 not in doc:
            sys.exit(f'{a.file}: no source')
        sys.stdout.write(source_text(doc[3]))
        return
    meta = doc.get(2, {})
    print(f'module:   {len(doc[1])} bytes')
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
