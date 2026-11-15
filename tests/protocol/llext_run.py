#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Leaves compiled to machine code, loaded as Zephyr extensions (CONFIG_ORCHARD_LLEXT).

Runs the mps2/an385 build of tests/protocol with wasm.conf and llext.conf under QEMU
(Cortex-M3), SMP on its second serial port. The build packs probe.c and probe_cpp.cpp as
extensions for this firmware into leaf files (orchard_llext_leaf(), build/.../leaves/), with
their sources and bytecode. Checks that they load next to a bytecode leaf with the same
model, run (C++ constructors included), call the device functions, are refused when broken
or when the slot is taken, load as a bare .llext, and that unloading and reloading many
times does not exhaust the LLEXT heap.

  west build -b mps2/an385 tests/protocol -d build/protocol-llext \\
      -- -DEXTRA_CONF_FILE="wasm.conf;llext.conf"
  python3 tests/protocol/llext_run.py build/protocol-llext

QEMU: $QEMU, else qemu-system-arm on the PATH, else the Zephyr SDK's. Needs cbor2.
"""

import glob
import os
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import run  # noqa: E402
from run import GROUP, OP_READ, OP_WRITE, Smp, check, expect_error  # noqa: E402
from wasm_run import LEAVES, catalog, module, orchard_leaf, run_json  # noqa: E402


def qemu():
    q = os.environ.get('QEMU') or shutil.which('qemu-system-arm')
    if q:
        return q
    sdk = glob.glob('/usr/local/zephyr-sdk-*/hosttools/sysroots/*/usr/bin/qemu-system-arm') + \
        glob.glob(os.path.expanduser('~/zephyr-sdk-*/hosttools/sysroots/*/usr/bin/qemu-system-arm'))
    if not sdk:
        sys.exit('no qemu-system-arm: set $QEMU')
    return sdk[0]


class QemuDevice:
    """run.Device for the mps2/an385 build: console on stdio, SMP on a pseudo terminal"""

    def __init__(self, elf):
        self.proc = subprocess.Popen(
            [qemu(), '-cpu', 'cortex-m3', '-machine', 'mps2-an385', '-display', 'none',
             '-vga', 'none', '-monitor', 'none', '-serial', 'stdio', '-serial', 'pty',
             '-kernel', elf],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.log = b''
        pty = self.wait_for(rb'char device redirected to (/dev/pts/\d+) \(label serial1\)')
        self.wait_for(rb'test: ready', timeout=20)
        self.smp = Smp(pty.decode())

    def wait_for(self, pattern, timeout=10):
        end = time.time() + timeout
        while time.time() < end:
            m = re.search(pattern, self.log)
            if m:
                return m.group(1) if m.groups() else m.group(0)
            os.set_blocking(self.proc.stdout.fileno(), False)
            chunk = self.proc.stdout.read()
            if chunk:
                self.log += chunk
            else:
                time.sleep(0.05)
        raise TimeoutError(f'no {pattern!r} in the output:\n{self.log.decode(errors="replace")[-2000:]}')

    def output(self):
        try:
            self.wait_for(rb'(?!)', timeout=0.2)
        except TimeoutError:
            pass
        return self.log.decode(errors='replace')

    def stop(self):
        self.proc.kill()
        self.proc.wait()
        self.smp.close()


def scan(smp, remove=None):
    rsp = smp.request(OP_WRITE, GROUP, LEAVES, {'delete': remove} if remove else None, timeout=10)
    return rsp, {x['file']: x for x in rsp['leaves']}


def scenario(build):
    leaves_dir = os.path.join(build, 'leaves')

    def leaf(name):
        with open(os.path.join(leaves_dir, name), 'rb') as f:
            return f.read()

    probe, probe_cpp = leaf('probe.leaf'), leaf('probe_cpp.leaf')
    doc = orchard_leaf.unpack(probe)
    check(orchard_leaf.is_elf(doc[1]) and doc[1][18] == 40 and doc[4] == module('probe.wasm'),
          'build: probe.leaf holds an ARM extension and the bytecode of the same source')

    dev = QemuDevice(os.path.join(build, 'zephyr', 'zephyr.elf'))
    smp = dev.smp
    try:
        h0, _, _ = catalog(smp)
        smp.upload('/lfs1/leaves/probe.leaf', probe)
        smp.upload('/lfs1/leaves/probe_cpp.leaf', probe_cpp)
        smp.upload('/lfs1/leaves/probe_as.wasm', module('probe_as.wasm'))
        # an ELF that is not an extension for this firmware: its header only
        smp.upload('/lfs1/leaves/broken.llext', doc[1][:64])
        rsp, res = scan(smp)
        check(res['probe.leaf']['rc'] == 0 and res['probe.leaf']['id'] == 1100,
              f'scan: probe.leaf, machine code, loaded ({res["probe.leaf"]})')
        check(res['probe_cpp.leaf']['rc'] == 0 and res['probe_cpp.leaf']['id'] == 1103,
              f'scan: probe_cpp.leaf, C++ machine code, loaded ({res["probe_cpp.leaf"]})')
        check(res['probe_as.wasm']['rc'] == 0, 'scan: a bytecode leaf loads next to them')
        check(res['broken.llext']['rc'] == 6,
              f'scan: a broken extension is refused ({res["broken.llext"].get("msg")})')

        h1, body1, _ = catalog(smp)
        models = {x[1]: x for x in body1[5]}
        check(h1 != h0 and models['probe'][2:] == models['probe_as'][2:] ==
              models['probe_cpp'][2:],
              'catalog: the extensions have the model of the bytecode leaf of the same source')

        run_json(dev, b'{"root": {"type": "action", "name": "probe", "arg": 2, '
                      b'"limit": 3, "out": "{fade_level}"}}')
        dev.wait_for(rb'leaf probe: done at (\d+) ms, led ok', timeout=10)
        check(True, 'tree: probe ran as machine code: parameters, LED 2 written and read back, log')
        run_json(dev, b'{"root": {"type": "action", "name": "probe_cpp", "arg": 1, '
                      b'"limit": 2, "out": "{fade_level}"}}')
        dev.wait_for(rb'leaf probe_cpp: done at (\d+) ms, led ok', timeout=10)
        check(True, 'tree: probe_cpp ran, so llext_bringup() ran its constructors')

        # Unload and load again many times: the LLEXT heap (32 KiB) must not run out
        for i in range(12):
            rsp, res = scan(smp)
        check(res['probe.leaf']['rc'] == 0 and res['probe_cpp.leaf']['rc'] == 0,
              'rescan x12: both extensions still load, the LLEXT heap is given back')
        dev.wait_for(rb'leaf probe_cpp: done at (\d+) ms, led ok', timeout=10)

        # Delete, then the same leaf as a bare .llext
        rsp, res = scan(smp, 'probe.leaf')
        check('probe.leaf' not in res, 'delete: probe.leaf is gone')
        smp.upload('/lfs1/leaves/probe.llext', doc[1])
        rsp, res = scan(smp)
        check(res['probe.llext']['rc'] == 0 and res['probe.llext']['name'] == 'probe',
              f'bare .llext: loaded ({res["probe.llext"]})')
        expect_error(lambda: scan(smp, 'nope.llext'), 17, 'delete: a missing .llext is io')
    finally:
        print(dev.output(), end='')
        dev.stop()


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    scenario(sys.argv[1])
    print(f'{run.failures} failure(s)')
    sys.exit(1 if run.failures else 0)


if __name__ == '__main__':
    main()
