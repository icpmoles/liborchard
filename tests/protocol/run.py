#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The orchard SMP group end to end (protocol specification §7, §8).

Starts the native_sim build of tests/protocol, talks SMP to it over its
pseudo terminal, as the tree editor does over Web Serial, and checks every
command, the write protection of the files in use, refused trees, a reboot
and the JSON fallback.

  west build -b native_sim/native/64 tests/protocol -d build/protocol
  python3 tests/protocol/run.py build/protocol

Needs cbor2 (pip install cbor2).
"""

import base64
import io
import os
import re
import select
import struct
import subprocess
import sys
import tempfile
import termios
import time
import tty
import zlib

import cbor2

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(HERE, '..', 'data')
GROUP_FS = 8
GROUP = 64
OP_READ, OP_WRITE = 0, 2
TREES = '/lfs1/orchard/trees'

# ------------------------------------------------------------------ SMP over serial


def crc16(data):
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else crc << 1
            crc &= 0xFFFF
    return crc


def frame(pkt):
    raw = struct.pack('>H', len(pkt) + 2) + pkt + struct.pack('>H', crc16(pkt))
    b64 = base64.b64encode(raw)
    out, first = b'', True
    while b64 or first:
        out += b'\x06\x09' if first else b'\x04\x14'
        out += b64[:124] + b'\n'
        b64, first = b64[124:], False
    return out


def definite(b):
    """True if the CBOR item `b` uses definite lengths only (spec §3 rule 2)."""
    i, pending = 0, 1
    while pending:
        if i >= len(b):
            return False
        major, ai = b[i] >> 5, b[i] & 0x1F
        i += 1
        if ai == 31:
            return False
        n = ai
        if 24 <= ai <= 27:
            size = 1 << (ai - 24)
            n = int.from_bytes(b[i:i + size], 'big')
            i += size
        pending -= 1
        if major in (2, 3):
            i += n
        elif major == 4:
            pending += n
        elif major == 5:
            pending += 2 * n
        elif major == 6:
            pending += 1
    return i == len(b)


def canonical(b):
    """True if the CBOR item `b` has its map keys in ascending order (spec §3 rule 3) and
    its floats in their shortest form (rule 5). MCUmgr's own "err" map is exempt."""
    def item(i, exempt=False):
        major, ai = b[i] >> 5, b[i] & 0x1F
        i += 1
        n = ai
        if 24 <= ai <= 27:
            size = 1 << (ai - 24)
            n = int.from_bytes(b[i:i + size], 'big')
            if major == 7 and ai == 26:
                f = struct.unpack('>f', b[i:i + 4])[0]
                if f == f and struct.unpack('>e', struct.pack('>e', f))[0] == f:
                    raise ValueError('float32 that float16 holds')
            if major == 7 and ai == 27:
                raise ValueError('float64')
            i += size
        if major in (2, 3):
            return i + n
        if major == 4:
            for _ in range(n):
                i = item(i)
            return i
        if major == 5:
            last = None
            for _ in range(n):
                start = i
                i = item(i)
                key = b[start:i]
                if last is not None and key <= last and not exempt:
                    raise ValueError(f'key {key.hex()} after {last.hex()}')
                last = key
                i = item(i, exempt=key == b'\x63err')
            return i
        if major == 6:
            return item(i)
        return i
    try:
        return item(0) == len(b)
    except (ValueError, IndexError, struct.error):
        return False


class DeviceError(Exception):
    def __init__(self, rc, group, rsp):
        super().__init__(f'rc {rc} group {group}: {rsp}')
        self.rc, self.group, self.rsp = rc, group, rsp


class Smp:
    def __init__(self, path):
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
        tty.setraw(self.fd)
        termios.tcflush(self.fd, termios.TCIOFLUSH)
        self.buf = b''
        self.seq = 0

    def close(self):
        os.close(self.fd)

    def _packet(self, timeout):
        b64 = b''
        end = time.time() + timeout
        while True:
            while b'\n' in self.buf:
                line, self.buf = self.buf.split(b'\n', 1)
                if line.startswith(b'\x06\x09'):
                    b64 = line[2:]
                elif line.startswith(b'\x04\x14') and b64:
                    b64 += line[2:]
                else:
                    continue
                try:
                    raw = base64.b64decode(b64)
                except ValueError:
                    continue
                if len(raw) >= 2 and len(raw) - 2 >= struct.unpack('>H', raw[:2])[0]:
                    n = struct.unpack('>H', raw[:2])[0]
                    pkt, crc = raw[2:n], raw[n:n + 2]
                    if struct.pack('>H', crc16(pkt)) == crc:
                        return pkt
                    b64 = b''
            left = end - time.time()
            if left <= 0:
                raise TimeoutError('no response')
            r, _, _ = select.select([self.fd], [], [], left)
            if r:
                self.buf += os.read(self.fd, 4096)

    def raw(self, op, group, cmd, body, version=None, timeout=5.0):
        # As the editor's client: SMP version 2 for application groups, 1 for Zephyr's
        if version is None:
            version = 1 if group >= 64 else 0
        self.seq = (self.seq + 1) & 0xFF
        # Floats in their shortest form (§3 rule 5): canonical encoding does that, and also
        # sorts keys, which requests with floats already have in order
        payload = cbor2.dumps(body, canonical=has_float(body))
        hdr = struct.pack('>BBHHBB', (version << 3) | op, 0, len(payload), group, self.seq, cmd)
        os.write(self.fd, frame(hdr + payload))
        while True:
            pkt = self._packet(timeout)
            if pkt[6] == self.seq and pkt[7] == cmd and struct.unpack('>H', pkt[4:6])[0] == group:
                if group == GROUP and not definite(pkt[8:]):
                    raise ValueError(f'indefinite-length CBOR in the response to command {cmd}')
                if group == GROUP and len(pkt) > 8 and not canonical(pkt[8:]):
                    raise ValueError(f'map keys out of order or floats not in their shortest '
                                     f'form in the response to command {cmd}: {pkt[8:].hex()}')
                return cbor2.loads(pkt[8:]) if len(pkt) > 8 else {}

    def request(self, op, group, cmd, body=None, version=None, timeout=5.0):
        rsp = self.raw(op, group, cmd, body or {}, version, timeout)
        if 'err' in rsp and rsp['err'].get('rc', 0) != 0:
            raise DeviceError(rsp['err']['rc'], rsp['err']['group'], rsp)
        if rsp.get('rc', 0) != 0:
            raise DeviceError(rsp['rc'], group, rsp)
        return rsp

    def upload(self, path, data):
        off = 0
        while off < len(data) or off == 0:
            chunk = data[off:off + 512]
            body = {'name': path, 'off': off, 'data': chunk}
            if off == 0:
                body['len'] = len(data)
            self.request(OP_WRITE, GROUP_FS, 0, body)
            off += len(chunk)
            if not data:
                break

    def download(self, path):
        data, total = b'', None
        while total is None or len(data) < total:
            rsp = self.request(OP_READ, GROUP_FS, 0, {'name': path, 'off': len(data)})
            if total is None:
                total = rsp['len']
            if not rsp['data']:
                break
            data += rsp['data']
        return data


# ------------------------------------------------------------------ device


class Device:
    def __init__(self, exe, flash):
        self.proc = subprocess.Popen([exe, f'--flash={flash}'], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.log = b''
        pty = self.wait_for(rb'uart_1 connected to pseudotty: (\S+)')
        self.wait_for(rb'test: ready')
        self.smp = Smp(pty.decode())

    def wait_for(self, pattern, timeout=10):
        end = time.time() + timeout
        while time.time() < end:
            m = re.search(pattern, self.log)
            if m:
                return m.group(1) if m.groups() else m.group(0)
            r, _, _ = select.select([self.proc.stdout], [], [], 0.1)
            if r:
                self.log += os.read(self.proc.stdout.fileno(), 4096)
        raise TimeoutError(f'no {pattern!r} in the device output:\n{self.log.decode(errors="replace")}')

    def output(self):
        while select.select([self.proc.stdout], [], [], 0)[0]:
            chunk = os.read(self.proc.stdout.fileno(), 4096)
            if not chunk:
                break
            self.log += chunk
        return self.log.decode(errors='replace')

    def stop(self):
        self.smp.close()
        self.proc.kill()
        self.proc.wait()


# ------------------------------------------------------------------ checks

failures = 0


def check(cond, what):
    global failures
    print(('ok   ' if cond else 'FAIL ') + what)
    if not cond:
        failures += 1


def expect_error(fn, rc, what):
    try:
        fn()
    except DeviceError as e:
        check(e.rc == rc, f'{what}: rc {e.rc}, expected {rc}')
        return e
    check(False, f'{what}: no error, expected rc {rc}')
    return None


def has_float(v):
    if isinstance(v, float):
        return True
    if isinstance(v, dict):
        return any(has_float(x) for x in v.values())
    if isinstance(v, (list, tuple)):
        return any(has_float(x) for x in v)
    return False


def split_doc(b):
    f = io.BytesIO(b)
    cbor2.CBORDecoder(f).decode()
    return b[:f.tell()]


def info(dev):
    return dev.smp.request(OP_READ, GROUP, 3, {})


def scenario(exe, build_dir, flash):
    catalog = open(os.path.join(build_dir, 'zephyr', 'catalog.cbor'), 'rb').read()
    ids = open(os.path.join(DATA, 'tree-ids.obt'), 'rb').read()
    names = open(os.path.join(DATA, 'tree-names.obt'), 'rb').read()
    json_tree = open(os.path.join(DATA, 'tree-basic.json'), 'rb').read()

    dev = Device(exe, flash)
    smp = dev.smp
    try:
        # §8.1 connect: info, catalog, trees
        i = info(dev)
        check(i['v'] == 1, 'info: protocol version 1')
        hdr = cbor2.loads(split_doc(catalog))
        hdr = hdr.value if hasattr(hdr, 'value') else hdr
        check(i['cat']['h'] == hdr[3] and i['cat']['len'] == len(catalog),
              'info: catalog hash and length of the build\'s catalog.cbor')
        check('run' not in i, 'info: no tree runs on an empty file system')
        check(i.get('last') == {'path': '/lfs1/tree.json', 'rc': 17},
              f'info: last load is the missing fallback, io ({i.get("last")})')
        check(i['fs']['size'] > 0 and 0 < i['fs']['free'] <= i['fs']['size'], 'info: fs space')
        check(i['up'] > 0, 'info: uptime')

        got, off, total = b'', 0, None
        while total is None or off < total:
            r = smp.request(OP_READ, GROUP, 4, {'off': off})
            if off == 0:
                total = r['len']
            check(r['off'] == off, f'catalog: chunk at {off}')
            got += r['data']
            off += len(r['data'])
        check(got == catalog, 'catalog: chunks give the whole document')

        r = smp.request(OP_READ, GROUP, 5, {})
        check(r['total'] == 0 and r['trees'] == [], 'trees: none yet')

        # §8.2 deploy: upload, activate
        smp.upload(f'{TREES}/demo.obt', ids)
        r = smp.request(OP_READ, GROUP, 5, {})
        t = r['trees'][0] if r['trees'] else {}
        check(r['total'] == 1 and t.get('path') == f'{TREES}/demo.obt' and t.get('size') == len(ids)
              and t.get('fmt') == 0 and t.get('st') == 0, 'trees: the uploaded file, not active')
        check(t.get('hdr') == split_doc(ids), 'trees: hdr is the header item verbatim')

        r = smp.request(OP_WRITE, GROUP, 6, {'path': f'{TREES}/demo.obt', 'persist': True})
        gen = r['gen']
        check(gen > 0, 'activate: gen returned')
        # §7.1.1: request keys in the order of §3 rule 3, and only the keys of the CDDL
        expect_error(lambda: smp.request(OP_WRITE, GROUP, 6, {'persist': True,
                                                              'path': f'{TREES}/demo.obt'}),
                     3, 'activate: keys out of order refused')
        expect_error(lambda: smp.request(OP_READ, GROUP, 0, {'off': 0, 'x': 1}), 3,
                     'tree: unknown key refused')
        expect_error(lambda: smp.request(OP_READ, GROUP, 0, {'off': 70000}), 3,
                     'tree: off beyond u16 refused')
        i = info(dev)
        run = i.get('run', {})
        doc_hdr = cbor2.loads(split_doc(ids))
        doc_hdr = doc_hdr.value if hasattr(doc_hdr, 'value') else doc_hdr
        check(run.get('path') == f'{TREES}/demo.obt' and run.get('fmt') == 0 and run.get('gen') == gen,
              'info: run is the activated document')
        check(run.get('crc') == doc_hdr[2][0][1] and run.get('rev') == 3 and
              run.get('uuid') == doc_hdr[5][0], 'info: run carries crc, uuid and rev of the header')
        check(i['last'] == {'path': f'{TREES}/demo.obt', 'rc': 0}, 'info: last load succeeded')

        t = smp.request(OP_READ, GROUP, 0, {'off': 0})
        check(t['total'] == 27 and t['gen'] == gen, 'tree: 27 runtime nodes')
        check(t['nodes'][0]['t'] == 'reactive_fallback' and t['nodes'][3]['t'] == 'sequence' and
              t['nodes'][4].get('n') == 'led_on' and t['nodes'][4].get('b') is None,
              'tree: expansion order of §5.8 (blink instance after its check)')
        time.sleep(0.3)
        st = smp.request(OP_READ, GROUP, 1, {})
        check(len(st['s']) == 27 and st['tick'] > 0, 'status: one byte per node, ticking')

        r = smp.request(OP_READ, GROUP, 5, {})
        check(r['trees'][0]['st'] == 7, 'trees: active, running and last good')

        bb = smp.request(OP_READ, GROUP, 8, {})
        check(bb['gen'] == gen and len(bb['v']) == 6 and bb['v'][3] == 100,
              'bb: the tree\'s table, blink_ms initialized to 100')

        # §7.9: what runs cannot be changed underneath
        expect_error(lambda: smp.upload(f'{TREES}/demo.obt', names), 11,
                     'fs upload over the running document refused')
        expect_error(lambda: smp.upload('/lfs1/orchard/state.cbor', b'\xa0'), 11,
                     'fs upload over state.cbor refused')
        check(smp.download(f'{TREES}/demo.obt') == ids, 'download: the running file is unchanged')
        expect_error(lambda: smp.request(OP_WRITE, GROUP, 7, {'path': f'{TREES}/demo.obt'}), 20,
                     'delete of the running tree refused')
        expect_error(lambda: smp.request(OP_WRITE, GROUP, 7, {'path': '/lfs1/orchard/state.cbor'}), 20,
                     'delete outside the tree directory refused')

        # A refused tree leaves the running one (§6.1)
        bad = bytearray(ids)
        h = len(split_doc(ids))
        bad[h + 10] ^= 0xFF
        smp.upload(f'{TREES}/bad.obt', bytes(bad))
        e = expect_error(lambda: smp.request(OP_WRITE, GROUP, 6, {'path': f'{TREES}/bad.obt'}), 4,
                         'activate a damaged document: bad_crc')
        check(e is not None and e.rsp.get('at', {}).get('sec') == 1, 'error location: body section')
        i = info(dev)
        check(i['run']['path'] == f'{TREES}/demo.obt' and i['run']['gen'] == gen,
              'the old tree still runs, same generation')
        check(i['last']['rc'] == 4 and i['last']['path'] == f'{TREES}/bad.obt',
              'info: last reports the refused load')

        # A semantic error with a node location: defs[1] instantiating defs[1]
        body = cbor2.dumps([[], [], [[[], [[23, 0, {0: 1}]]], [[], [[23, 0, {0: 1}]]]]])
        doc = cbor2.dumps(cbor2.CBORTag(55799, {0: 2, 1: 1, 2: [[len(body), zlib.crc32(body)]],
                                                5: {0: bytes(16), 1: 1}})) + body
        smp.upload(f'{TREES}/cycle.obt', doc)
        e = expect_error(lambda: smp.request(OP_WRITE, GROUP, 6, {'path': f'{TREES}/cycle.obt'}), 13,
                         'activate a subtree cycle: bad_subtree')
        at = e.rsp.get('at', {}) if e else {}
        check(at.get('sec') == 1 and at.get('def') == 1 and at.get('node') == 0 and at.get('off', 0) > 0,
              f'error location: def 1 node 0 ({at})')
        expect_error(lambda: smp.request(OP_WRITE, GROUP, 6, {'path': f'{TREES}/missing.obt'}), 17,
                     'activate a missing file: io')
        # SMP version 1 clients get an MCUmgr code instead
        try:
            smp.request(OP_WRITE, GROUP, 6, {'path': f'{TREES}/cycle.obt'}, version=0)
            check(False, 'SMP v1: activate error translated')
        except DeviceError as e1:
            check(e1.rc == 3, f'SMP v1: activate error translated to EINVAL (rc {e1.rc})')

        # Deploy a new revision under a new name, then delete the old one (§8.2 steps 4, 7)
        smp.upload(f'{TREES}/names.obt', names)
        r = smp.request(OP_WRITE, GROUP, 6, {'path': f'{TREES}/names.obt', 'persist': True})
        check(r['gen'] > gen, 'activate by name: new generation')
        smp.request(OP_WRITE, GROUP, 7, {'path': f'{TREES}/demo.obt'})
        for p in ('bad.obt', 'cycle.obt'):
            smp.request(OP_WRITE, GROUP, 7, {'path': f'{TREES}/{p}'})
        r = smp.request(OP_READ, GROUP, 5, {})
        check([x['path'] for x in r['trees']] == [f'{TREES}/names.obt'], 'delete: only names.obt left')

        # Activate without persist: runs, but boot stays on names.obt
        smp.upload(f'{TREES}/try.obt', ids)
        smp.request(OP_WRITE, GROUP, 6, {'path': f'{TREES}/try.obt', 'persist': False})
        r = {x['path']: x['st'] for x in smp.request(OP_READ, GROUP, 5, {})['trees']}
        check(r.get(f'{TREES}/names.obt') == 1 and r.get(f'{TREES}/try.obt') == 6,
              f'persist false: names.obt active, try.obt running and good ({r})')

        # Paging: more files than one page
        for k in range(4):
            smp.upload(f'{TREES}/page{k}.obt', ids)
        seen, off = [], 0
        while True:
            r = smp.request(OP_READ, GROUP, 5, {'off': off})
            seen += [x['path'] for x in r['trees']]
            off += len(r['trees'])
            if not r['trees'] or off >= r['total']:
                break
        check(len(seen) == 6 and len(set(seen)) == 6, f'trees: paged listing ({len(seen)} files)')

        # Stable node ids in tree (§5.10): the root's is the FNV offset basis
        t = smp.request(OP_READ, GROUP, 0, {'off': 0})
        check(t['nodes'][0].get('i') == 0x811c9dc5, 'tree: the root\'s stable id')

        # Parameter vector (§5.4, §7.13): a wait reading [2, 0]
        body = cbor2.dumps([[], [], [[[], [[18, 0, {0: [2, 0]}]]]]])
        doc = cbor2.dumps(cbor2.CBORTag(55799, {0: 2, 1: 1, 2: [[len(body), zlib.crc32(body)]],
                                                4: {7: 1}, 5: {0: bytes(16), 1: 1}})) + body
        smp.upload(f'{TREES}/pvec.obt', doc)
        smp.request(OP_WRITE, GROUP, 6, {'path': f'{TREES}/pvec.obt', 'persist': False})
        r = smp.request(OP_READ, GROUP, 10, {})
        check(r['need'] == 1 and len(r['v']) == 4, f'pvec: 4 entries, the tree reads 1 ({r})')
        r = smp.request(OP_WRITE, GROUP, 10, {'v': [500, 0.25], 'seed': 7, 'restart': True})
        check(r['v'] == [500, 0.25, 0, 0], f'pvec: written, the rest zeroed ({r["v"]})')
        expect_error(lambda: smp.request(OP_WRITE, GROUP, 10, {'v': []}), 12,
                     'pvec: fewer values than the tree reads')
        expect_error(lambda: smp.request(OP_WRITE, GROUP, 10, {'v': [1, 2, 3, 4, 5]}), 5,
                     'pvec: more values than the vector')
        # persist: pvec.opv next to the tree, loaded with it on every activation (§7.9)
        r = smp.request(OP_WRITE, GROUP, 10, {'v': [300, 1.5], 'persist': True})
        opv = cbor2.loads(smp.download(f'{TREES}/pvec.opv'))
        opv = opv.value if hasattr(opv, 'value') else opv
        check(opv[0] == 3 and list(opv[2]) == [300, 1.5, 0, 0] and opv[3] == zlib.crc32(body),
              f'pvec persist: the vector document, tied to the body ({opv})')
        expect_error(lambda: smp.upload(f'{TREES}/pvec.opv', b''), 11,
                     'fs upload over the running tree\'s vector refused')
        expect_error(lambda: smp.request(OP_WRITE, GROUP, 7, {'path': f'{TREES}/pvec.opv'}), 20,
                     'delete of the running tree\'s vector refused')
        smp.request(OP_WRITE, GROUP, 10, {'v': [7]})
        smp.request(OP_WRITE, GROUP, 6, {'path': f'{TREES}/pvec.obt', 'persist': False})
        r = smp.request(OP_READ, GROUP, 10, {})
        check(r['v'] == [300, 1.5, 0, 0], f'activate: the stored vector is loaded ({r["v"]})')
        # A vector for another body refuses the activation; the tree runs on
        smp.upload(f'{TREES}/try.opv', cbor2.dumps(cbor2.CBORTag(55799, {0: 3, 1: 1, 2: [1],
                                                                          3: 12345})))
        g = info(dev)['run']['gen']
        expect_error(lambda: smp.request(OP_WRITE, GROUP, 6, {'path': f'{TREES}/try.obt'}), 22,
                     'activate with a vector for another body: pvec_mismatch')
        check(info(dev)['run']['gen'] == g, 'the tree with the good vector still runs')
        smp.request(OP_WRITE, GROUP, 7, {'path': f'{TREES}/try.opv'})
        # A vector entry where a literal is refused: a parallel threshold
        body = cbor2.dumps([[], [], [[[], [[4, 1, {0: [2, 0]}], [22, 0]]]]])
        doc = cbor2.dumps(cbor2.CBORTag(55799, {0: 2, 1: 1, 2: [[len(body), zlib.crc32(body)]],
                                                5: {0: bytes(16), 1: 1}})) + body
        smp.upload(f'{TREES}/pvbad.obt', doc)
        expect_error(lambda: smp.request(OP_WRITE, GROUP, 6, {'path': f'{TREES}/pvbad.obt'}), 12,
                     'activate: [2, i] on a literal-only port refused')

        # Trace (§7.14) and stats (§7.15)
        time.sleep(0.3)
        r = smp.request(OP_READ, GROUP, 11, {})
        recs = [struct.unpack('<IHBB', r['r'][k:k + 8]) for k in range(0, len(r['r']), 8)]
        check(len(r['r']) % 8 == 0 and any(x[1] == 0 and x[2] == 2 for x in recs),
              f'trace: 8-byte records, the wait started running ({recs[:4]})')
        r2 = smp.request(OP_READ, GROUP, 11, {'max': 1})
        check(len(r2['r']) <= 8, 'trace: max bounds the response')
        r = smp.request(OP_READ, GROUP, 12, {})
        check(r['total'] == 1 and r['s'][0][0] > 0 and r['s'][0][3] > 0,
              f'stats: the wait ticked and ran ({r["s"]})')
        before = smp.request(OP_READ, GROUP, 12, {'reset': True})['s'][0][0]
        r = smp.request(OP_READ, GROUP, 12, {})
        check(r['s'][0][0] < before, f'stats: reset ({before} ticks, then {r["s"][0][0]})')
    finally:
        print(dev.output(), end='')
        dev.stop()

    # Reboot: the active tree is loaded at boot (§7.9)
    dev = Device(exe, flash)
    smp = dev.smp
    try:
        i = info(dev)
        check(i.get('run', {}).get('path') == f'{TREES}/names.obt',
              'reboot: the active tree is loaded')
        check(smp.request(OP_READ, GROUP, 0, {'off': 0})['total'] == 27, 'reboot: 27 nodes')

        # JSON trees: listed with fmt 1, activated, reloaded
        smp.upload('/lfs1/tree.json', json_tree)
        trees = []
        off = 0
        while True:
            page = smp.request(OP_READ, GROUP, 5, {'off': off})
            trees += page['trees']
            off += len(page['trees'])
            if not page['trees'] or off >= page['total']:
                break
        js = [x for x in trees if x['path'] == '/lfs1/tree.json']
        check(js and js[0]['fmt'] == 1 and 'hdr' not in js[0], 'trees: tree.json listed as fmt 1')
        smp.request(OP_WRITE, GROUP, 6, {'path': '/lfs1/tree.json', 'persist': False})
        i = info(dev)
        check(i['run']['path'] == '/lfs1/tree.json' and i['run']['fmt'] == 1 and 'crc' not in i['run'],
              'activate tree.json: runs as fmt 1')
        g = i['run']['gen']
        smp.request(OP_WRITE, GROUP, 2, {})
        time.sleep(0.3)
        check(info(dev)['run']['gen'] > g, 'reload: tree.json loaded again')
        # Leaf parameters: by name in JSON, shown in the node's label
        smp.upload('/lfs1/tree.json', b'{"root": {"type": "threaded", "name": "fade", "arg": 1, '
                   b'"max": 30, "period": "{blink_ms}"}}')
        smp.request(OP_WRITE, GROUP, 2, {})
        time.sleep(0.3)
        t = smp.request(OP_READ, GROUP, 0, {'off': 0})
        check(t['total'] == 1 and t['nodes'][0]['l'] == 'threaded fade 1 max=30 period={blink_ms}',
              f'leaf parameters: in the label ({t["nodes"][0].get("l")})')
        smp.upload('/lfs1/tree.json', b'{"root": {"type": "nope"}}')
        smp.request(OP_WRITE, GROUP, 2, {})
        time.sleep(0.3)
        i = info(dev)
        check(i['last']['rc'] == 6 and i.get('run', {}).get('path') == f'{TREES}/names.obt',
              f'reload of a broken tree.json: falls back to a good tree ({i.get("run", {}).get("path")})')
    finally:
        print(dev.output(), end='')
        dev.stop()


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    build_dir = sys.argv[1]
    exe = os.path.join(build_dir, 'zephyr', 'zephyr.exe')
    with tempfile.TemporaryDirectory() as tmp:
        scenario(exe, build_dir, os.path.join(tmp, 'flash.bin'))
    print(f'{failures} failure(s)')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
