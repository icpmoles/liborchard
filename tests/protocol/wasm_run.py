#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""WebAssembly leaves end to end (orchard_wasm.h, protocol §7.11).

Starts the native_sim build of tests/protocol with wasm.conf, uploads the
modules of tests/data/wasm, asks for a scan, and checks the scan results, the
catalog the device then serves, trees using the new leaves, the instruction
limit, a leaf written in AssemblyScript, and that the leaves are loaded again
after a reboot.

  west build -b native_sim/native/64 tests/protocol -d build/protocol-wasm \\
      -- -DEXTRA_CONF_FILE=wasm.conf
  python3 tests/protocol/wasm_run.py build/protocol-wasm

Needs cbor2 (pip install cbor2).
"""

import io
import os
import sys
import tempfile
import time
import zlib

import cbor2

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import run  # noqa: E402
from run import GROUP, OP_READ, OP_WRITE, Device, check, info  # noqa: E402

MODULES = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data', 'wasm')
LEAVES = 9


def module(name):
    with open(os.path.join(MODULES, name), 'rb') as f:
        return f.read()


def fnv1a64(b):
    h = 0xcbf29ce484222325
    for x in b:
        h = ((h ^ x) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return h.to_bytes(8, 'big')


def catalog(smp):
    data, total = b'', None
    while total is None or len(data) < total:
        rsp = smp.request(OP_READ, GROUP, 4, {'off': len(data)})
        total = rsp.get('len', total)
        data += rsp['data']
    f = io.BytesIO(data)
    hdr = cbor2.CBORDecoder(f).decode()
    start = f.tell()
    (blen, bcrc), (dlen, dcrc) = hdr[2]
    body = data[start:start + blen]
    docs = data[start + blen:start + blen + dlen]
    check(zlib.crc32(body) == bcrc and zlib.crc32(docs) == dcrc, 'catalog: section CRCs match')
    check(fnv1a64(body) == hdr[3], 'catalog: hash is FNV-1a 64 of the body')
    check(start + blen + dlen == len(data), 'catalog: header, body and docs fill the document')
    return hdr[3], cbor2.loads(body), cbor2.loads(docs)


def run_json(dev, tree):
    smp = dev.smp
    smp.upload('/lfs1/tree.json', tree)
    smp.request(OP_WRITE, GROUP, 6, {'path': '/lfs1/tree.json', 'persist': False})


def scenario(exe, flash):
    dev = Device(exe, flash)
    smp = dev.smp
    try:
        rsp = smp.request(OP_READ, GROUP, LEAVES)
        check(rsp['dir'] == '/lfs1/leaves' and rsp['leaves'] == [], 'leaves: none at first boot')
        h0, body0, _ = catalog(smp)
        check(info(dev)['cat']['h'] == h0, 'info: hash of the generated catalog')

        for name in ('probe.wasm', 'spin.wasm', 'dup.wasm', 'junk.wasm'):
            smp.upload(f'/lfs1/leaves/{name}', module(name))
        rsp = smp.request(OP_WRITE, GROUP, LEAVES, timeout=10)
        res = {x['file']: x for x in rsp['leaves']}
        check([x['file'] for x in rsp['leaves']] == sorted(res), 'scan: files in name order')
        check(res['probe.wasm']['rc'] == 0 and res['probe.wasm']['name'] == 'probe' and
              res['probe.wasm']['id'] == 1100, 'scan: probe loaded')
        check(res['spin.wasm']['rc'] == 0, 'scan: spin loaded')
        check(res['dup.wasm']['rc'] == 20 and 'id' in res['dup.wasm']['msg'],
              f'scan: dup refused, its id is the firmware\'s ({res["dup.wasm"].get("msg")})')
        check(res['junk.wasm']['rc'] == 6 and res['junk.wasm'].get('msg'),
              f'scan: junk refused as malformed ({res["junk.wasm"].get("msg")})')
        used, size = rsp['heap']['used'], rsp['heap']['size']
        check(0 < used < size, f'scan: runtime heap {used} of {size} bytes')
        print(f'     heap: {used} bytes for 2 modules')

        h1, body1, docs1 = catalog(smp)
        check(h1 != h0 and rsp['cat']['h'] == h1 and info(dev)['cat']['h'] == h1,
              'catalog: new hash, in the scan response and in info')
        leaves = {x[1]: x for x in body1[5]}
        check([x[1] for x in body1[5][:len(body0[5])]] == [x[1] for x in body0[5]],
              'catalog: the firmware\'s leaves first, unchanged')
        check(leaves.get('probe') == [1100, 'probe', 0, [
            ['arg', 0, 0, 3, {0: 0, 1: 0, 2: 4, 3: 0}],
            ['limit', 0, 0, 3, {0: 5, 1: 1, 2: 1000}],
            ['flag', 0, 2, 3, {0: True}],
            ['out', 1, 5, 2]]], f'catalog: probe\'s model ({leaves.get("probe")})')
        check(leaves.get('spin') == [1101, 'spin', 1, [['arg', 0, 0, 3, {0: 1}]]],
              'catalog: spin is a condition')
        check('dup' not in leaves, 'catalog: refused modules are not in it')
        docs = {x[0]: x for x in docs1[0]}
        check(docs.get(1100) == [1100, 'Test leaf: uses every device function.',
                                 [None, 'ticks before success', None, 'ticks so far']],
              'catalog docs: probe\'s doc and port docs')
        for k in (0, 1, 2, 3, 4, 6):
            check(body1[k] == body0[k], f'catalog: body key {k} unchanged')

        # A tree with the new leaf: parameters by name, out to an entry, hardware, log
        run_json(dev, b'{"root": {"type": "action", "name": "probe", "arg": 2, '
                      b'"limit": 3, "out": "{fade_level}"}}')
        dev.wait_for(rb'leaf probe: done at (\d+) ms, led ok', timeout=5)
        check(True, 'tree: probe ran to success, wrote LED 2 and read it back, and logged')
        t = smp.request(OP_READ, GROUP, 0, {'off': 0})
        check(t['total'] == 1 and t['nodes'][0]['t'] == 'action' and
              t['nodes'][0].get('n') == 'probe', f'tree: one action node probe ({t["nodes"][0]})')

        # A leaf that never returns: its ticks fail, the tree goes on
        run_json(dev, b'{"root": {"type": "fallback", "children": ['
                      b'{"type": "condition", "name": "spin"}, '
                      b'{"type": "action", "name": "probe", "limit": 1000}]}}')
        dev.wait_for(rb'leaf spin: (?:Exception: )?instruction limit exceeded', timeout=5)
        g = info(dev)['run']['ticks']
        time.sleep(0.3)
        check(info(dev)['run']['ticks'] > g, 'instruction limit: spin fails, the tree keeps ticking')
        st = smp.request(OP_READ, GROUP, 1, {})
        check(st['s'][1] & 3 == 1 and st['s'][2] & 3 == 2,
              f'instruction limit: spin FAILURE, probe RUNNING (status {list(st["s"])})')

        # A leaf in AssemblyScript (probe_as.ts, orchard.ts): it loads like a C one, and
        # its memory is cut to its static data as for C (__heap_base), not a 64 KiB page
        smp.upload('/lfs1/leaves/probe_as.wasm', module('probe_as.wasm'))
        rsp = smp.request(OP_WRITE, GROUP, LEAVES, timeout=10)
        res = {x['file']: x for x in rsp['leaves']}
        check(res['probe_as.wasm']['rc'] == 0 and res['probe_as.wasm']['name'] == 'probe_as' and
              res['probe_as.wasm']['id'] == 1102, f'AssemblyScript: probe_as loaded ({res["probe_as.wasm"]})')
        check(res['probe.wasm']['rc'] == 0 and res['spin.wasm']['rc'] == 0,
              'AssemblyScript: probe and spin are still loaded')
        used_as = rsp['heap']['used'] - used
        check(0 < used_as < used, f'AssemblyScript: probe_as takes {used_as} bytes of heap, '
              f'less than the two C modules ({used}): its memory is not a 64 KiB page')
        used = rsp['heap']['used']
        h1, body1, docs1 = catalog(smp)
        leaves = {x[1]: x for x in body1[5]}
        check(leaves.get('probe_as') == [1102, 'probe_as'] + leaves['probe'][2:],
              f'AssemblyScript: the same model as probe ({leaves.get("probe_as")})')
        docs = {x[0]: x for x in docs1[0]}
        check(docs.get(1102, [])[1:] == docs[1100][1:], 'AssemblyScript: the same docs as probe')
        run_json(dev, b'{"root": {"type": "action", "name": "probe_as", "arg": 2, '
                      b'"limit": 3, "out": "{fade_level}"}}')
        dev.wait_for(rb'leaf probe_as: done at ms (\d+)', timeout=5)
        check(True, 'AssemblyScript: probe_as ran to success, wrote LED 2 and read it back, and logged')

        # A second scan with the same files: the running tree is loaded again
        g = info(dev)['run']['gen']
        rsp = smp.request(OP_WRITE, GROUP, LEAVES, timeout=10)
        i = info(dev)
        check(i['run']['path'] == '/lfs1/tree.json' and i['run']['gen'] > g,
              'rescan: the running tree is reloaded')
        check(rsp['heap']['used'] == used, 'rescan: no heap leaked')
    finally:
        print(dev.output(), end='')
        dev.stop()

    # Reboot: the leaves are loaded before the boot tree
    dev = Device(exe, flash)
    smp = dev.smp
    try:
        rsp = smp.request(OP_READ, GROUP, LEAVES)
        check(sorted(x['name'] for x in rsp['leaves'] if x['rc'] == 0) ==
              ['probe', 'probe_as', 'spin'],
              'reboot: the modules are loaded at boot')
        h2, _, _ = catalog(smp)
        check(h2 == h1, 'reboot: same catalog hash for the same files')
    finally:
        print(dev.output(), end='')
        dev.stop()


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    exe = os.path.join(sys.argv[1], 'zephyr', 'zephyr.exe')
    with tempfile.TemporaryDirectory() as tmp:
        scenario(exe, os.path.join(tmp, 'flash.bin'))
    print(f'{run.failures} failure(s)')
    sys.exit(1 if run.failures else 0)


if __name__ == '__main__':
    main()
