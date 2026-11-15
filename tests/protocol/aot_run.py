#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""WebAssembly leaves compiled ahead of time by wamrc (CONFIG_ORCHARD_WASM_AOT).

Starts the native_sim build of tests/protocol with wasm.conf and aot.conf,
compiles modules of tests/data/wasm with wamrc for x86_64, uploads them as
.aot files and in leaf files (§4.9.1: the AOT module, the bytecode beside it)
and checks that they load next to bytecode modules, run, are refused when
built for another target or for XIP, leak nothing on a rescan, and are loaded
again after a reboot.

  west build -b native_sim/native/64 tests/protocol -d build/protocol-aot \\
      -- -DEXTRA_CONF_FILE="wasm.conf;aot.conf"
  WAMRC=/path/to/wamrc python3 tests/protocol/aot_run.py build/protocol-aot

wamrc is built from the WAMR module (wamr-compiler), see docs/70_wasm.md; it
must match the runtime's AOT version. Needs cbor2 (pip install cbor2).
"""

import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import run  # noqa: E402
from run import GROUP, OP_READ, OP_WRITE, Device, check, info  # noqa: E402
from wasm_run import LEAVES, MODULES, catalog, module, orchard_leaf, run_json  # noqa: E402

WAMRC = os.environ.get('WAMRC', 'wamrc')


def wamrc(tmp, name, *flags):
    """Compile tests/data/wasm/<name>.wasm, return the .aot file's bytes"""
    out = os.path.join(tmp, f'{name}-{len(flags)}.aot')
    subprocess.run([WAMRC, *flags, '-o', out, os.path.join(MODULES, f'{name}.wasm')],
                   check=True, stdout=subprocess.DEVNULL)
    with open(out, 'rb') as f:
        return f.read()


def scan(smp):
    rsp = smp.request(OP_WRITE, GROUP, LEAVES, timeout=10)
    return rsp, {x['file']: x for x in rsp['leaves']}


def scenario(exe, flash, tmp):
    x64 = ('--target=x86_64',)
    probe = wamrc(tmp, 'probe', *x64)
    dev = Device(exe, flash)
    smp = dev.smp
    try:
        h0, _, _ = catalog(smp)
        smp.upload('/lfs1/leaves/probe.aot', probe)
        smp.upload('/lfs1/leaves/probe_as.wasm', module('probe_as.wasm'))
        smp.upload('/lfs1/leaves/thumb.aot',
                   wamrc(tmp, 'spin', '--target=thumbv6m', '--target-abi=eabi',
                         '--cpu=cortex-m0plus'))
        smp.upload('/lfs1/leaves/xip.aot',
                   wamrc(tmp, 'spin', *x64, '--enable-indirect-mode', '--disable-llvm-intrinsics'))
        # leaf files with an AOT module: for this CPU, and for another
        cpp_leaf = orchard_leaf.pack(module('probe_cpp.wasm'), None, 'probe_cpp', 1103, built=0,
                                     aot=wamrc(tmp, 'probe_cpp', *x64), aot_target='--target=x86_64')
        smp.upload('/lfs1/leaves/probe_cpp.leaf', cpp_leaf)
        smp.upload('/lfs1/leaves/spin.leaf', orchard_leaf.pack(
            module('spin.wasm'), None, 'spin', 1101, built=0,
            aot=wamrc(tmp, 'spin', '--target=thumbv6m', '--target-abi=eabi', '--cpu=cortex-m0plus')))
        rsp, res = scan(smp)
        check(res['probe_cpp.leaf']['rc'] == 0 and res['probe_cpp.leaf']['id'] == 1103,
              f'leaf file with an AOT module: loaded ({res["probe_cpp.leaf"]})')
        check(res['spin.leaf']['rc'] == 6,
              f'leaf file with an AOT module for another CPU: refused ({res["spin.leaf"].get("msg")})')
        got = orchard_leaf.unpack(smp.download('/lfs1/leaves/probe_cpp.leaf'))
        check(orchard_leaf.is_aot(got[1]) and orchard_leaf.bytecode(got) == module('probe_cpp.wasm'),
              'leaf file with an AOT module: the bytecode travels beside it')
        check(res['probe.aot']['rc'] == 0 and res['probe.aot']['name'] == 'probe' and
              res['probe.aot']['id'] == 1100, f'scan: probe.aot loaded ({res["probe.aot"]})')
        check(res['probe_as.wasm']['rc'] == 0, 'scan: a bytecode module loads next to it')
        check(res['thumb.aot']['rc'] == 6,
              f'scan: an AOT module for another CPU is refused ({res["thumb.aot"].get("msg")})')
        check(res['xip.aot']['rc'] == 6 and 'XIP' in res['xip.aot'].get('msg', ''),
              f'scan: an XIP module is refused ({res["xip.aot"].get("msg")})')
        used = rsp['heap']['used']
        print(f'     heap: {used} bytes for probe.aot and probe_as.wasm')

        h1, body1, _ = catalog(smp)
        leaves = {x[1]: x for x in body1[5]}
        check(h1 != h0 and leaves.get('probe', [None, None, None])[2] == 0,
              'catalog: probe from the AOT module is in it')
        check(leaves['probe'][2:] == leaves['probe_as'][2:],
              'catalog: the same model as the bytecode probe_as')
        check(leaves.get('probe_cpp', [])[2:] == leaves['probe_as'][2:],
              'catalog: probe_cpp from its AOT leaf file has probe\'s model')

        run_json(dev, b'{"root": {"type": "action", "name": "probe", "arg": 2, '
                      b'"limit": 3, "out": "{fade_level}"}}')
        dev.wait_for(rb'leaf probe: done at (\d+) ms, led ok', timeout=5)
        check(True, 'tree: the AOT probe ran to success, wrote LED 2 and read it back, and logged')

        # A second scan: the AOT module is unloaded (its code unmapped) and loaded again
        g = info(dev)['run']['gen']
        rsp, res = scan(smp)
        check(res['probe.aot']['rc'] == 0 and info(dev)['run']['gen'] > g,
              'rescan: probe.aot loaded again, the running tree reloaded')
        check(rsp['heap']['used'] == used, f'rescan: no heap leaked ({rsp["heap"]["used"]} bytes)')
        dev.wait_for(rb'leaf probe: done at (\d+) ms, led ok', timeout=5)
        check(True, 'rescan: the AOT probe runs again')
    finally:
        print(dev.output(), end='')
        dev.stop()

    dev = Device(exe, flash)
    smp = dev.smp
    try:
        rsp = smp.request(OP_READ, GROUP, LEAVES)
        check(sorted(x['file'] for x in rsp['leaves'] if x['rc'] == 0) ==
              ['probe.aot', 'probe_as.wasm', 'probe_cpp.leaf'],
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
        scenario(exe, os.path.join(tmp, 'flash.bin'), tmp)
    print(f'{run.failures} failure(s)')
    sys.exit(1 if run.failures else 0)


if __name__ == '__main__':
    main()
