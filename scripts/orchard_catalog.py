#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate an orchard catalog document (protocol specification §4).

Inputs:
  - a description of the application's leaves and blackboard entries (YAML),
  - the devicetree (edt.pickle) for hardware groups and memory: optional, for
    applications without one (POSIX, WASI), whose hardware groups then list no items,
  - the build's Kconfig (.config) for the loader limits and the built-ins; outside
    Zephyr, a file of the same CONFIG_ lines describing the library's build
    (CONFIG_ORCHARD_BLACKBOARD=y, CONFIG_ORCHARD_TIME_64BIT=y, CONFIG_64BIT=y, ...).

Outputs, in --out-dir:
  - app_catalog.c: the document as a constant array, `orchard_app_catalog`,
    with BUILD_ASSERTs that the limits it publishes are the compiled ones;
  - app_catalog.h: the application limits of the description, for the C code;
  - catalog.cbor: the same bytes, for hosts working without a device.

The CBOR is deterministic (preferred serialization, sorted keys), so the
catalog hash depends on the content only.

Description format:

  app: basic                  # optional, defaults to --app
  limits:
    pool_nodes: 64            # runtime nodes in the application's pool
    buffer: 6144              # load buffer, the largest tree body
    tick_ms: 10               # optional
    params: 16                # leaf parameters per tree, the orchard_set_params() storage
    pvec: 16                  # optional: parameter vector entries, orchard_set_pvec() (§4.2 key 15)
    trace: 256                # optional: trace ring records, orchard_set_trace() (key 16)
    stats: true               # optional: per-node stats, orchard_set_stats() (key 17)
  hardware:                   # groups, in the order ports and entries index them
    - name: leds
      class: pwm-led          # gpio-in gpio-out button led pwm-led pwm adc sensor input, or any text
      items: [pwm-led0, pwm-led1]   # devicetree aliases, node labels or paths
      doc: ...
  leaves:
    - id: 2                   # stable, never reused (§4.5)
      name: led_on
      kind: action            # action, condition or threaded
      doc: ...
      ports:                  # the first in port is the leaf's arg, the next in ports its
                              # parameters (int, bool, or float with frac_bits: fixed point;
                              # the leaf's orchard_param_def, same names and order); at most
                              # one out port
        - {name: arg, type: int, default: 0, min: 0, max: 4, hw: leds, doc: ...}
        - {name: out, dir: out, type: scalar}
        - {name: period, type: int, default: 2000, min: 100, unit: ms, doc: ...}
        - {name: gain, type: float, frac_bits: 16, default: 0.5, doc: ...}
  blackboard:
    - {id: 4, name: blink_ms, type: int, init: 100, doc: ...}
    - {id: 1, name: button0, type: bool, access: ro, init: false, hw: [buttons, 0]}
"""

import argparse
import os
import pickle
import struct
import sys
import zlib

import yaml

# ---------------------------------------------------------------- CBOR


class Tag:
    def __init__(self, tag, value):
        self.tag = tag
        self.value = value


def _head(major, n):
    if n < 24:
        return bytes([major << 5 | n])
    if n < 0x100:
        return bytes([major << 5 | 24, n])
    if n < 0x10000:
        return bytes([major << 5 | 25]) + n.to_bytes(2, 'big')
    if n < 0x100000000:
        return bytes([major << 5 | 26]) + n.to_bytes(4, 'big')
    return bytes([major << 5 | 27]) + n.to_bytes(8, 'big')


def _float(f):
    # float16 if it keeps the float32 value, else float32 (§3 rule 5)
    single = struct.unpack('>f', struct.pack('>f', f))[0]
    try:
        half = struct.pack('>e', single)
        if struct.unpack('>e', half)[0] == single:
            return b'\xf9' + half
    except OverflowError:
        pass
    return b'\xfa' + struct.pack('>f', single)


def cbor(v):
    """Preferred serialization, definite lengths, map keys sorted bytewise (RFC 8949 §4.2.1)."""
    if v is None:
        return b'\xf6'
    if v is True:
        return b'\xf5'
    if v is False:
        return b'\xf4'
    if isinstance(v, int):
        return _head(0, v) if v >= 0 else _head(1, -1 - v)
    if isinstance(v, float):
        return _float(v)
    if isinstance(v, str):
        b = v.encode()
        return _head(3, len(b)) + b
    if isinstance(v, (bytes, bytearray)):
        return _head(2, len(v)) + bytes(v)
    if isinstance(v, (list, tuple)):
        return _head(4, len(v)) + b''.join(cbor(x) for x in v)
    if isinstance(v, dict):
        items = sorted((cbor(k), cbor(x)) for k, x in v.items())
        return _head(5, len(items)) + b''.join(k + x for k, x in items)
    if isinstance(v, Tag):
        return _head(6, v.tag) + cbor(v.value)
    raise TypeError(f'cannot encode {v!r}')


def fnv1a64(b):
    h = 0xCBF29CE484222325
    for x in b:
        h = ((h ^ x) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h.to_bytes(8, 'big')


# ---------------------------------------------------------------- inputs

HW_CLASSES = {'gpio-in': 0, 'gpio-out': 1, 'button': 2, 'led': 3, 'pwm-led': 4, 'pwm': 5,
              'adc': 6, 'sensor': 7, 'input': 8}
TYPES = {'int': 0, 'float': 1, 'bool': 2, 'demand': 4, 'scalar': 5}
DIRS = {'in': 0, 'out': 1, 'inout': 2}
# ORCHARD_PARAMS_MAX, and the keys JSON nodes use for other things than leaf parameters
PARAMS_MAX = 6
JSON_KEYS = {'type', 'name', 'children', 'comment', 'arg', 'ms', 'n', 'value', 'key', 'out',
             'resource', 'op', 'success', 'failure', 'id', 'ports'}
KINDS = {'action': 0, 'condition': 1, 'threaded': 2}
# firmware os (§4.1): 4 is WASI preview 1
OS_CODES = {'zephyr': 0, 'linux': 1, 'qnx': 2, 'posix': 3, 'wasi': 4}
ACCESS = {'rw': 0, 'ro': 1}


class CatalogError(Exception):
    pass


def read_config(path):
    cfg = {}
    with open(path) as f:
        for line in f:
            line = line.strip()
            if not line.startswith('CONFIG_') or '=' not in line:
                continue
            k, v = line.split('=', 1)
            v = v.strip('"')
            cfg[k[len('CONFIG_'):]] = v
    return cfg


def cfg_int(cfg, name, default):
    v = cfg.get(name)
    return int(v, 0) if v is not None else default


def cfg_bool(cfg, name):
    return cfg.get(name) == 'y'


def find_node(edt, ref):
    try:
        return edt.get_node(ref)
    except Exception:
        pass
    node = edt.label2node.get(ref)
    if node is None:
        raise CatalogError(f'devicetree has no alias, label or path "{ref}"')
    return node


def ctl_name(node):
    return node.labels[0] if node.labels else node.name


def hw_item(node):
    item = {0: node.props['label'].val if 'label' in node.props else node.name}
    item[1] = node.labels[0] if node.labels else node.name
    for prop, key in (('gpios', 'pin'), ('pwms', 'channel')):
        if prop in node.props and node.props[prop].val:
            spec = node.props[prop].val[0]
            item[2] = [ctl_name(spec.controller), int(spec.data.get(key, 0)),
                       int(spec.data.get('flags', 0))]
            break
    if 'zephyr,code' in node.props:
        item[4] = int(node.props['zephyr,code'].val)
    return item


def memory(edt):
    mem = {}
    if edt is None:
        return mem
    flash = edt.chosen_nodes.get('zephyr,flash')
    base = 0
    if flash is not None and flash.regs:
        base = flash.regs[0].addr or 0
        mem[0] = flash.regs[0].size
    sram = edt.chosen_nodes.get('zephyr,sram')
    if sram is not None and sram.regs:
        mem[2] = sram.regs[0].size
    parts = []
    for node in edt.nodes:
        parent = node.parent
        mapped = 'zephyr,mapped-partition' in node.compats
        fixed = parent is not None and 'fixed-partitions' in parent.compats
        if (mapped or fixed) and node.regs:
            label = node.props['label'].val if 'label' in node.props else \
                (node.labels[0] if node.labels else node.name)
            addr = node.regs[0].addr or 0
            off = addr - base if mapped and addr >= base else addr
            parts.append([label, off, node.regs[0].size])
    if parts:
        mem[4] = sorted(parts, key=lambda p: p[1])
    fs = []
    for compat, nodes in edt.compat2nodes.items():
        if not compat.startswith('zephyr,fstab,'):
            continue
        for node in nodes:
            part = node.props['partition'].val if 'partition' in node.props else None
            if 'mount-point' in node.props and part is not None and part.regs:
                fs.append([node.props['mount-point'].val, part.regs[0].size])
    if fs:
        mem[5] = sorted(fs)
    return mem


def literal(v, where):
    if isinstance(v, bool) or isinstance(v, int) or isinstance(v, float):
        return v
    raise CatalogError(f'{where}: not a literal: {v!r}')


def build(desc, cfg, edt, args):
    errors = []

    def check(cond, msg):
        if not cond:
            errors.append(msg)
        return cond

    # hardware
    hw, hw_index, hw_docs = [], {}, []
    for i, g in enumerate(desc.get('hardware') or []):
        cls = g.get('class', 'input')
        refs = g.get('items') or []
        if edt is None and refs:
            check(False, f'hardware {g["name"]}: items need the devicetree (--edt-pickle)')
            refs = []
        items = [hw_item(find_node(edt, ref)) for ref in refs]
        hw.append([g['name'], HW_CLASSES.get(cls, cls), items])
        hw_index[g['name']] = (i, len(items))
        if g.get('doc'):
            hw_docs.append([i, g['doc']])

    def hw_ref(name, where):
        check(name in hw_index, f'{where}: unknown hardware group "{name}"')
        return hw_index.get(name, (0, 0))

    # leaves
    leaves, leaf_docs, seen_ids, seen_names = [], [], set(), set()
    num_params = 0
    for leaf in desc.get('leaves') or []:
        where = f'leaf {leaf.get("name")}'
        check(isinstance(leaf.get('id'), int) and 0 <= leaf['id'] <= 0xFFFF, f'{where}: id 0..65535')
        check(leaf['id'] not in seen_ids, f'{where}: id {leaf["id"]} used twice')
        check(leaf['name'] not in seen_names, f'{where}: name used twice')
        seen_ids.add(leaf['id'])
        seen_names.add(leaf['name'])
        kind = KINDS.get(leaf.get('kind', 'action'))
        check(kind is not None, f'{where}: kind is action, condition or threaded')
        ports, port_docs, ins, outs = [], [], 0, 0
        for p in leaf.get('ports') or []:
            pw = f'{where} port {p.get("name")}'
            d = DIRS.get(p.get('dir', 'in'))
            t = TYPES.get(p.get('type', 'int'))
            check(d is not None and t is not None, f'{pw}: bad dir or type')
            ins += d == 0
            outs += d != 0
            bind = p.get('bind', ['literal', 'ref'] if d == 0 else ['ref'])
            bind = (1 if 'literal' in bind else 0) | (2 if 'ref' in bind else 0)
            check(d == 0 or bind == 2, f'{pw}: out and inout ports take references only')
            cons = {}
            if 'default' in p:
                cons[0] = literal(p['default'], pw)
            if 'min' in p:
                cons[1] = literal(p['min'], pw)
            if 'max' in p:
                cons[2] = literal(p['max'], pw)
            if 'hw' in p:
                gi, n = hw_ref(p['hw'], pw)
                cons[3] = gi
                if 'max' not in p and n:
                    cons[2] = n - 1
                if 'min' not in p:
                    cons[1] = 0
            if 'enum' in p:
                cons[4] = list(p['enum'])
            if 'unit' in p:
                cons[5] = p['unit']
            if 'frac_bits' in p:
                q = p['frac_bits']
                check(isinstance(q, int) and 1 <= q <= 30 and t == 1 and d == 0,
                      f'{pw}: frac_bits is 1..30, on a float in port')
                cons[6] = q
            model = [p['name'], d, t, bind]
            if cons:
                model.append(cons)
            ports.append(model)
            port_docs.append(p.get('doc'))
        # The runtime gives a leaf one integer argument, parameters and one output entry (§4.5)
        params = [p for p in ports if p[1] == 0][1:]
        check(outs <= 1, f'{where}: the runtime supports one out port')
        check(len(params) <= PARAMS_MAX,
              f'{where}: the runtime supports {PARAMS_MAX} parameters after the arg')
        for p in params:
            fixed = p[2] == 1 and len(p) > 4 and 6 in p[4]
            check(p[2] in (0, 2) or fixed,
                  f'{where} port {p[0]}: parameters are int, bool, or float with frac_bits')
            check(p[0] not in JSON_KEYS, f'{where} port {p[0]}: the name is a key of JSON nodes')
        num_params += len(params) > 0
        leaves.append([leaf['id'], leaf['name'], kind, ports])
        if leaf.get('doc') or any(port_docs):
            entry = [leaf['id'], leaf.get('doc', '')]
            if any(port_docs):
                entry.append(port_docs)
            leaf_docs.append(entry)

    # blackboard
    bb, bb_docs, seen_ids, seen_names = [], [], set(), set()
    for e in desc.get('blackboard') or []:
        where = f'entry {e.get("name")}'
        check(isinstance(e.get('id'), int) and 0 <= e['id'] <= 0xFFFF, f'{where}: id 0..65535')
        check(e['id'] not in seen_ids, f'{where}: id {e["id"]} used twice')
        check(e['name'] not in seen_names, f'{where}: name used twice')
        seen_ids.add(e['id'])
        seen_names.add(e['name'])
        t = TYPES.get(e.get('type'))
        check(t in (0, 1, 2, 4), f'{where}: type is int, float, bool or demand')
        access = ACCESS.get(e.get('access', 'rw'))
        check(access is not None, f'{where}: access is rw or ro')
        entry = [e['id'], e['name'], t, access]
        if t == 4:
            entry.append(None)
        elif 'init' in e:
            entry.append(literal(e['init'], where))
        if 'hw' in e:
            check(len(entry) == 5, f'{where}: give init before hw')
            gi, n = hw_ref(e['hw'][0], where)
            check(0 <= e['hw'][1] < max(n, 1), f'{where}: hardware item out of range')
            entry.append([gi, e['hw'][1]])
        bb.append(entry)
        if e.get('doc'):
            bb_docs.append([e['id'], e['doc']])

    if errors:
        raise CatalogError('\n'.join(errors))

    # limits (§4.2): the application's from the description, the loader's from Kconfig
    app_limits = desc.get('limits') or {}
    ptr = 8 if cfg_bool(cfg, '64BIT') else 4
    time64 = cfg_bool(cfg, 'ORCHARD_TIME_64BIT')
    node_bytes = 5 * ptr + 4 + 4 + (4 if time64 else 0) + 4
    node_bytes = (node_bytes + ptr - 1) // ptr * ptr
    lim = {
        0: int(app_limits['pool_nodes']),
        1: node_bytes,
        2: cfg_int(cfg, 'ORCHARD_CBOR_MAX_DEPTH', 24),
        3: cfg_int(cfg, 'ORCHARD_CBOR_MAX_DEFS', 16),
        4: cfg_int(cfg, 'ORCHARD_CBOR_MAX_NESTING', 4),
        5: cfg_int(cfg, 'ORCHARD_CBOR_MAX_PORTS', 8),
        6: int(app_limits['buffer']),
        7: cfg_int(cfg, 'ORCHARD_CBOR_MAX_BB', 32),
        8: 0,
        9: cfg_int(cfg, 'ORCHARD_CBOR_MAX_IMPORTS', 32),
        10: [0, 1],
        11: 64 if time64 else 32,
    }
    if 'tick_ms' in app_limits:
        lim[12] = int(app_limits['tick_ms'])
    lim[13] = int(app_limits.get('params', 0))
    if num_params and not lim[13]:
        raise CatalogError('leaves have parameters: give limits.params, the parameter storage')
    # Learning support (§4.2 keys 15 to 17): what the application gives the tree
    if app_limits.get('pvec'):
        if not cfg_bool(cfg, 'ORCHARD_PVEC'):
            raise CatalogError('limits.pvec needs CONFIG_ORCHARD_PVEC')
        lim[15] = int(app_limits['pvec'])
    if app_limits.get('trace'):
        if not cfg_bool(cfg, 'ORCHARD_TRACE'):
            raise CatalogError('limits.trace needs CONFIG_ORCHARD_TRACE')
        lim[16] = int(app_limits['trace'])
    if app_limits.get('stats'):
        if not cfg_bool(cfg, 'ORCHARD_STATS'):
            raise CatalogError('limits.stats needs CONFIG_ORCHARD_STATS')
        lim[17] = True

    builtins = list(range(25))
    if not cfg_bool(cfg, 'ORCHARD_BLACKBOARD'):
        builtins = [c for c in builtins if c not in (7, 19, 20)]
    if not cfg_bool(cfg, 'ORCHARD_DEMAND'):
        builtins = [c for c in builtins if c not in (17, 21)]
    if cfg_bool(cfg, 'ORCHARD_MATH'):
        builtins += [25, 26]  # math, math_condition
        if not cfg_bool(cfg, 'ORCHARD_MATH_FUNCTIONS'):
            # + - * / % min max, neg abs sqrt, floor ceil round (orchard.h)
            lim[14] = sum(1 << op for op in (0, 1, 2, 3, 4, 5, 6, 16, 17, 18, 28, 29, 30))

    fw = {0: desc.get('app', args.app), 1: args.version or '0.0.0', 3: OS_CODES[args.os]}
    for key, val in ((4, args.os_version), (5, args.board), (6, cfg.get('SOC')),
                     (7, cfg.get('ARCH'))):
        if val:
            fw[key] = val

    body = {0: fw, 1: lim, 2: memory(edt), 3: hw, 4: builtins, 5: leaves, 6: bb}
    docs = {}
    if leaf_docs:
        docs[0] = leaf_docs
    if bb_docs:
        docs[1] = bb_docs
    if hw_docs:
        docs[2] = hw_docs

    body_b = cbor(body)
    sections = [[len(body_b), zlib.crc32(body_b)]]
    docs_b = b''
    if cfg_bool(cfg, 'ORCHARD_CATALOG_DOCS'):
        docs_b = cbor(docs)
        sections.append([len(docs_b), zlib.crc32(docs_b)])
    header = cbor(Tag(55799, {0: 1, 1: 1, 2: sections, 3: fnv1a64(body_b)}))
    return header + body_b + docs_b, lim, fnv1a64(body_b)


# ---------------------------------------------------------------- outputs


def write_if_changed(path, data):
    mode = 'wb' if isinstance(data, bytes) else 'w'
    try:
        with open(path, 'rb' if mode == 'wb' else 'r') as f:
            if f.read() == data:
                return
    except OSError:
        pass
    with open(path, mode) as f:
        f.write(data)


def c_source(doc, lim, hash_, description):
    rows = []
    for i in range(0, len(doc), 12):
        rows.append('\t' + ' '.join(f'0x{b:02x},' for b in doc[i:i + 12]))
    asserts = [
        ('ORCHARD_CBOR_MAX_DEPTH', 2), ('ORCHARD_CBOR_MAX_DEFS', 3),
        ('ORCHARD_CBOR_MAX_NESTING', 4), ('ORCHARD_CBOR_MAX_PORTS', 5),
        ('ORCHARD_CBOR_MAX_BB', 7), ('ORCHARD_CBOR_MAX_IMPORTS', 9),
    ]
    lines = [
        '/*',
        f' * Generated by orchard_catalog.py from {os.path.basename(description)}. Do not edit.',
        f' * Catalog hash {hash_.hex().upper()}, {len(doc)} bytes.',
        ' */',
        '',
        '#ifdef __ZEPHYR__',
        '#include <zephyr/sys/util.h>',
        '#else',
        '#define BUILD_ASSERT(cond, msg) _Static_assert(cond, msg)',
        '#endif',
        '',
        '#include <orchard/orchard_cbor.h>',
        '',
        '#include "app_catalog.h"',
        '',
        'static const uint8_t catalog_doc[] = {',
        *rows,
        '};',
        '',
        'const struct orchard_catalog orchard_app_catalog = {catalog_doc, sizeof(catalog_doc)};',
        '',
        '/* The limits the catalog publishes are the ones compiled in */',
        *[f'BUILD_ASSERT({m} == {lim[k]}, "catalog limit {k} differs from {m}");'
          for m, k in asserts],
        f'BUILD_ASSERT(sizeof(struct orchard_node) == {lim[1]}, '
        '"catalog limit 1 differs from the node size");',
        '',
    ]
    return '\n'.join(lines)


def c_header(lim, description):
    tick = f'#define ORCHARD_APP_TICK_MS {lim[12]}\n' if 12 in lim else ''
    tick += f'#define ORCHARD_APP_PARAMS {lim[13]}\n' if lim[13] else ''
    tick += f'#define ORCHARD_APP_PVEC {lim[15]}\n' if 15 in lim else ''
    tick += f'#define ORCHARD_APP_TRACE {lim[16]}\n' if 16 in lim else ''
    tick += '#define ORCHARD_APP_STATS 1\n' if 17 in lim else ''
    return f'''/*
 * Generated by orchard_catalog.py from {os.path.basename(description)}. Do not edit.
 */

#ifndef ORCHARD_APP_CATALOG_H_
#define ORCHARD_APP_CATALOG_H_

#include <orchard/orchard_cbor.h>

/* Application limits published in the catalog (§4.2) */
#define ORCHARD_APP_POOL_NODES {lim[0]}
#define ORCHARD_APP_BUFFER_SIZE {lim[6]}
{tick}
/* The catalog document (§4), header included */
extern const struct orchard_catalog orchard_app_catalog;

#endif /* ORCHARD_APP_CATALOG_H_ */
'''


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--description', required=True, help='leaf and blackboard description (YAML)')
    ap.add_argument('--edt-pickle', help="the build's edt.pickle; without it, no hardware items")
    ap.add_argument('--config', required=True, help="the build's .config")
    ap.add_argument('--app', default='app', help='application name, if the description has none')
    ap.add_argument('--version', default='0.0.0', help='application version')
    ap.add_argument('--os', default='zephyr', choices=sorted(OS_CODES), help='operating system')
    ap.add_argument('--os-version', default='', help='Zephyr version')
    ap.add_argument('--board', default='', help='board target')
    ap.add_argument('--out-dir', required=True, help='for app_catalog.c and app_catalog.h')
    ap.add_argument('--out-cbor', required=True, help='where to write catalog.cbor')
    args = ap.parse_args()

    with open(args.description) as f:
        desc = yaml.safe_load(f)
    edt = None
    if args.edt_pickle:
        with open(args.edt_pickle, 'rb') as f:
            edt = pickle.load(f)
    cfg = read_config(args.config)
    try:
        doc, lim, hash_ = build(desc, cfg, edt, args)
    except CatalogError as e:
        sys.exit(f'{args.description}: {e}')

    os.makedirs(args.out_dir, exist_ok=True)
    write_if_changed(os.path.join(args.out_dir, 'app_catalog.c'),
                     c_source(doc, lim, hash_, args.description))
    write_if_changed(os.path.join(args.out_dir, 'app_catalog.h'), c_header(lim, args.description))
    write_if_changed(args.out_cbor, doc)
    print(f'orchard catalog: {len(doc)} bytes, hash {hash_.hex().upper()}')


if __name__ == '__main__':
    main()
