#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""WebAssembly leaves end to end (orchard_wasm.h, protocol §7.11).

Starts the native_sim build of tests/protocol with wasm.conf, uploads the
modules of tests/data/wasm as leaf files (§4.9.1, with their sources) and as a
bare module, asks for a scan, and checks the scan results, the catalog the
device then serves, trees using the new leaves, the instruction limit, a leaf
written in AssemblyScript, refused leaf files (name, version), the source read
back from the device, deleting a leaf (§7.11), and that the leaves are loaded
again after a reboot.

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
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'scripts'))
import orchard_leaf  # noqa: E402
import run  # noqa: E402
from run import GROUP, OP_READ, OP_WRITE, Device, check, expect_error, info  # noqa: E402

MODULES = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data', 'wasm')
LEAVES = 9


def module(name):
    with open(os.path.join(MODULES, name), 'rb') as f:
        return f.read()


def leaf_file(name, leaf_id=None, src=None):
    """tests/data/wasm/<name>.wasm as a leaf file, with <src> as its source"""
    source = None
    if src:
        with open(os.path.join(MODULES, src), encoding='utf-8') as f:
            source = orchard_leaf.source_entry(f.read(), orchard_leaf.LANGUAGES[os.path.splitext(src)[1]],
                                               src, 'clang')
    return orchard_leaf.pack(module(f'{name}.wasm'), source, name, leaf_id, built=0)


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

        probe = leaf_file('probe', 1100, 'probe.c')
        smp.upload('/lfs1/leaves/probe.leaf', probe)
        smp.upload('/lfs1/leaves/spin.leaf', leaf_file('spin', 1101, 'spin.c'))
        smp.upload('/lfs1/leaves/dup.leaf', leaf_file('dup'))
        smp.upload('/lfs1/leaves/junk.wasm', module('junk.wasm'))
        # a leaf file named after another leaf, one of another version, one without the tag
        smp.upload('/lfs1/leaves/renamed.leaf', leaf_file('dup'))
        v2 = bytearray(leaf_file('dup'))
        check(v2[4:6] == b'\x00\x01', 'leaf file: the version is the map\'s first entry')
        v2[5] = 2
        smp.upload('/lfs1/leaves/v2.leaf', bytes(v2))
        smp.upload('/lfs1/leaves/untagged.leaf', probe[3:])
        rsp = smp.request(OP_WRITE, GROUP, LEAVES, timeout=10)
        res = {x['file']: x for x in rsp['leaves']}
        check([x['file'] for x in rsp['leaves']] == sorted(res), 'scan: files in name order')
        check(res['probe.leaf']['rc'] == 0 and res['probe.leaf']['name'] == 'probe' and
              res['probe.leaf']['id'] == 1100 and res['probe.leaf']['size'] == len(probe),
              'scan: probe.leaf loaded, size is the file\'s')
        check(res['spin.leaf']['rc'] == 0, 'scan: spin.leaf loaded')
        check(res['dup.leaf']['rc'] == 20 and 'id' in res['dup.leaf']['msg'],
              f'scan: dup refused, its id is the firmware\'s ({res["dup.leaf"].get("msg")})')
        check(res['junk.wasm']['rc'] == 6 and res['junk.wasm'].get('msg'),
              f'scan: junk refused as malformed ({res["junk.wasm"].get("msg")})')
        check(res['renamed.leaf']['rc'] == 20 and 'dup.leaf' in res['renamed.leaf']['msg'],
              f'leaf file: refused when not named after its leaf ({res["renamed.leaf"].get("msg")})')
        check(res['v2.leaf']['rc'] == 3,
              f'leaf file: version 2 refused with bad_version ({res["v2.leaf"].get("msg")})')
        check(res['untagged.leaf']['rc'] == 6,
              f'leaf file: refused without the tag ({res["untagged.leaf"].get("msg")})')
        # the refused files make room for the next ones (CONFIG_ORCHARD_WASM_MAX_LEAVES + 4)
        for f in ('renamed.leaf', 'v2.leaf', 'untagged.leaf', 'junk.wasm'):
            smp.request(OP_WRITE, GROUP, LEAVES, {'delete': f}, timeout=10)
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

        # The source comes back from the device, as it was sent
        got = orchard_leaf.unpack(smp.download('/lfs1/leaves/probe.leaf'))
        with open(os.path.join(MODULES, 'probe.c'), encoding='utf-8') as f:
            check(orchard_leaf.source_text(got[3]) == f.read() and got[3][2] == 'probe.c' and
                  got[2][0] == 'probe' and got[2][1] == 1100,
                  'leaf file: source and metadata read back from the device')

        # A leaf in AssemblyScript (probe_as.ts, orchard.ts), as a bare module: it loads like
        # a C one, and its memory is cut to its static data as for C (__heap_base), not a
        # 64 KiB page
        smp.upload('/lfs1/leaves/probe_as.wasm', module('probe_as.wasm'))
        rsp = smp.request(OP_WRITE, GROUP, LEAVES, timeout=10)
        res = {x['file']: x for x in rsp['leaves']}
        check(res['probe_as.wasm']['rc'] == 0 and res['probe_as.wasm']['name'] == 'probe_as' and
              res['probe_as.wasm']['id'] == 1102, f'AssemblyScript: probe_as loaded ({res["probe_as.wasm"]})')
        check(res['probe.leaf']['rc'] == 0 and res['spin.leaf']['rc'] == 0,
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

        # Delete (§7.11): bad names, a missing file, then spin
        expect_error(lambda: smp.request(OP_WRITE, GROUP, LEAVES, {'delete': '../tree.json'}),
                     12, 'delete: a path is bad_argument')
        expect_error(lambda: smp.request(OP_WRITE, GROUP, LEAVES, {'delete': 'probe.c'}),
                     12, 'delete: a file a scan does not load is bad_argument')
        g = info(dev)['run']['gen']
        expect_error(lambda: smp.request(OP_WRITE, GROUP, LEAVES, {'delete': 'nope.leaf'}),
                     17, 'delete: a missing file is io')
        check(info(dev)['run']['gen'] == g, 'delete: a missing file changes nothing')
        rsp = smp.request(OP_WRITE, GROUP, LEAVES, {'delete': 'spin.leaf'}, timeout=10)
        check(sorted(x['file'] for x in rsp['leaves']) == ['dup.leaf', 'probe.leaf', 'probe_as.wasm'],
              f'delete: spin.leaf is gone ({[x["file"] for x in rsp["leaves"]]})')
        h3, body3, _ = catalog(smp)
        check(rsp['cat']['h'] == h3 and 'spin' not in {x[1] for x in body3[5]},
              'delete: spin left the catalog')
        check(rsp['heap']['used'] < used, f'delete: heap {rsp["heap"]["used"]} < {used}')
        h1 = h3
    finally:
        print(dev.output(), end='')
        dev.stop()

    # Reboot: the leaves are loaded before the boot tree
    dev = Device(exe, flash)
    smp = dev.smp
    try:
        rsp = smp.request(OP_READ, GROUP, LEAVES)
        check(sorted(x['name'] for x in rsp['leaves'] if x['rc'] == 0) ==
              ['probe', 'probe_as'],
              'reboot: the modules are loaded at boot, the deleted one not')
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
