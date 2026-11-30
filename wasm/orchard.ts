/*
 * SPDX-License-Identifier: MIT
 *
 * Write an orchard leaf in AssemblyScript (https://www.assemblyscript.org): the
 * counterpart of orchard_leaf.h. The compiler reads this file with --lib, so what
 * it exports is global in the leaf: no import is needed.
 *
 *     // RUNNING for "ticks" ticks, then SUCCESS; writes the ticks so far to "out"
 *     export function orchard_leaf_info(): Leaf {
 *       return defineLeaf(1000, "count", Kind.Action, "Counts ticks.")
 *         .arg().default(0)
 *         .param("ticks").default(10).range(1, 1000)
 *         .out().doc("ticks so far");
 *     }
 *
 *     export function orchard_tick(arg: i32, state: u32): i64 {
 *       state += 1;
 *       orchard_out_int(state);
 *       return result(state >= <u32>orchard_param(0) ? Status.Success : Status.Running, state);
 *     }
 *
 * Compile (assemblyscript 0.28, from the workspace root):
 *
 *     mage leaf external/orchard/wasm/examples/count.ts
 *
 * which runs manager/editor's asc with this file as --lib, orchard-asc.mjs as
 * --transform and the flags of ASC_FLAGS (manager/editor/src/app/protocol/wasmleaf.ts).
 *
 * The rules of orchard_leaf.h apply, and one more: a leaf must not allocate.
 * `new`, arrays, string concatenation and template strings bring in the
 * allocator, whose memory.grow keeps the device from shrinking the module's
 * memory below 64 KiB, more than app/basic has for all its leaves: the build
 * fails (orchard-asc.mjs). Keep data in globals, in memory.data() buffers or in
 * the node's `state`. String literals are fine: they are static.
 */

/** Result of a tick, as in orchard.h */
export enum Status {
  Success = 0,
  Failure = 1,
  Running = 2,
}

/** Leaf kinds (catalog leaf-model kind) */
export enum Kind {
  Action = 0,
  Condition = 1,
}

/** The tick's result for the device: the status, and the node's state for the next tick */
// @ts-ignore: decorator
@inline
export function result(status: Status, state: u32): i64 {
  return <i64>((<u64>state << 32) | <u64><u32>status);
}

// ---- functions of the device (import module "orchard")

/** Parameter `i` of the node being ticked: the tree's value, or the port's default */
// @ts-ignore: decorator
@external("orchard", "param")
export declare function orchard_param(i: i32): i32;

/** Milliseconds of the current tick (wraps around after 49.7 days), protocol §5.11 */
// @ts-ignore: decorator
@external("orchard", "now_ms")
export declare function orchard_now_ms(): u32;

/** 32 random bits from the tree's seeded generator, protocol §5.11 */
// @ts-ignore: decorator
@external("orchard", "random")
export declare function orchard_random(): u32;

/** Write the node's "out" entry, if the tree binds one */
// @ts-ignore: decorator
@external("orchard", "out_int")
export declare function orchard_out_int(v: i32): void;
// @ts-ignore: decorator
@external("orchard", "out_bool")
export declare function orchard_out_bool(v: bool): void;
// @ts-ignore: decorator
@external("orchard", "out_float")
export declare function orchard_out_float(v: f32): void;

/**
 * Read item `item` of hardware group `group` of the catalog (a button: 1 pressed).
 * Negative if the application does not support it.
 */
// @ts-ignore: decorator
@external("orchard", "hw_get")
export declare function orchard_hw_get(group: i32, item: i32): i32;

/** Set item `item` of hardware group `group` (an LED: 0 off, 1 on). 0 or negative. */
// @ts-ignore: decorator
@external("orchard", "hw_set")
export declare function orchard_hw_set(group: i32, item: i32, value: i32): i32;

// @ts-ignore: decorator
@external("orchard", "log")
declare function device_log(msg: usize): void;

const LOG_SIZE = 128;
const logBuffer = memory.data(LOG_SIZE);

/** Print a line on the device console (at most 127 bytes of UTF-8; longer is cut) */
export function orchard_log(msg: string): void {
  utf8(logBuffer, LOG_SIZE, msg);
  device_log(logBuffer);
}

/** Print `msg`, a space and `v` in decimal: strings built with + would allocate */
export function orchard_log_int(msg: string, v: i32): void {
  let n = <usize>utf8(logBuffer, LOG_SIZE - 13, msg);
  store<u8>(logBuffer + n++, 0x20);
  if (v < 0) store<u8>(logBuffer + n++, 0x2d);
  let u = v < 0 ? <u32>-v : <u32>v;
  let digits: usize = 1;
  for (let t = u; t >= 10; t /= 10) digits++;
  for (let i = digits; i > 0; i--) {
    store<u8>(logBuffer + n + i - 1, 0x30 + u % 10);
    u /= 10;
  }
  store<u8>(logBuffer + n + digits, 0);
  device_log(logBuffer);
}

// ---- the leaf's model: struct orchard_leaf_info of orchard_leaf.h, byte for byte

const INFO_SIZE = 772;
const MAX_PORTS: usize = 8;
const PORTS_AT: usize = 132;
const PORT_SIZE: usize = 80;
const info = memory.data(INFO_SIZE);

const DIR_IN: u8 = 0;
const DIR_OUT: u8 = 1;
const TYPE_INT: u8 = 0;
const TYPE_BOOL: u8 = 2;
const TYPE_SCALAR: u8 = 5;
const BIND_LITERAL: u8 = 1;
const BIND_REF: u8 = 2;

/**
 * Start the leaf's model, in the module's one static buffer. Then declare its ports:
 * arg() first, then param() / paramBool() and out(); each constraint applies to the
 * port declared last.
 *
 * id:   stable id, 0 to 65535
 * name: [a-z0-9_], at most 23 characters, as trees and the editor use it
 * kind: Kind.Action or Kind.Condition
 * doc:  documentation shown by the editor
 */
export function defineLeaf(id: u16, name: string, kind: Kind, doc: string): Leaf {
  memory.fill(info, 0, INFO_SIZE);
  store<u32>(info, 0x314c574f); // "OWL1"
  store<u16>(info, 1, 4); // layout version
  store<u16>(info, id, 6);
  store<u8>(info, <u8>kind, 8);
  name24(info + 12, 24, name);
  utf8(info + 36, 96, doc);
  return changetype<Leaf>(info);
}

/** The leaf's model being declared; orchard_leaf_info returns it */
// @ts-ignore: decorator
@unmanaged
export class Leaf {
  // Every method is inlined, so orchard_leaf_info calls nothing but utf8(): the device
  // runs a leaf on a small stack (1 KiB in app/basic), and each call takes a frame of it.

  /** The argument: an int, literal or entry. Always the first port. */
  // @ts-ignore: decorator
  @inline
  arg(): Leaf {
    return this.port("arg", DIR_IN, TYPE_INT, BIND_LITERAL | BIND_REF);
  }

  /** An int parameter, literal or entry; orchard_param(i) reads it, in declaration order */
  // @ts-ignore: decorator
  @inline
  param(name: string): Leaf {
    return this.port(name, DIR_IN, TYPE_INT, BIND_LITERAL | BIND_REF);
  }

  /** A bool parameter (default as 0 or 1) */
  // @ts-ignore: decorator
  @inline
  paramBool(name: string): Leaf {
    return this.port(name, DIR_IN, TYPE_BOOL, BIND_LITERAL | BIND_REF);
  }

  /** The output: a blackboard entry the tree binds, written with orchard_out_*() */
  // @ts-ignore: decorator
  @inline
  out(): Leaf {
    return this.port("out", DIR_OUT, TYPE_SCALAR, BIND_REF);
  }

  /** Default value of the port */
  // @ts-ignore: decorator
  @inline
  default(v: i32): Leaf {
    return this.set(3, 64, v);
  }

  /** Inclusive range of the port */
  // @ts-ignore: decorator
  @inline
  range(lo: i32, hi: i32): Leaf {
    return this.min(lo).max(hi);
  }

  // @ts-ignore: decorator
  @inline
  min(v: i32): Leaf {
    return this.set(4, 68, v);
  }

  // @ts-ignore: decorator
  @inline
  max(v: i32): Leaf {
    return this.set(5, 72, v);
  }

  /** The value is an index in hardware group `g` of the catalog (an LED, a button) */
  // @ts-ignore: decorator
  @inline
  hw(g: i32): Leaf {
    return this.set(6, 76, g);
  }

  /** Unit, for display (e.g. "ms"), at most 7 bytes */
  // @ts-ignore: decorator
  @inline
  unit(u: string): Leaf {
    const p = this.last();
    if (p) utf8(p + 16, 8, u);
    return this;
  }

  /** One line of documentation, at most 31 bytes */
  // @ts-ignore: decorator
  @inline
  doc(d: string): Leaf {
    const p = this.last();
    if (p) utf8(p + 24, 32, d);
    return this;
  }

  // @ts-ignore: decorator
  @inline
  private port(name: string, dir: u8, type: u8, bind: u8): Leaf {
    const n = <usize>load<u8>(info, 9);
    // a ninth port is counted, so the device reports it, but not written
    if (n < 255) store<u8>(info, <u8>(n + 1), 9);
    if (n < MAX_PORTS) {
      const p = info + PORTS_AT + n * PORT_SIZE;
      name24(p, 16, name);
      store<u8>(p, dir, 56);
      store<u8>(p, type, 57);
      store<u8>(p, bind, 58);
    }
    return this;
  }

  /** the port declared last, or 0 */
  // @ts-ignore: decorator
  @inline
  private last(): usize {
    const n = <usize>load<u8>(info, 9);
    return n >= 1 && n <= MAX_PORTS ? info + PORTS_AT + (n - 1) * PORT_SIZE : 0;
  }

  // @ts-ignore: decorator
  @inline
  private set(flag: usize, at: usize, v: i32): Leaf {
    const p = this.last();
    if (p) {
      store<u8>(p + flag, 1, 56);
      store<i32>(p + at, v);
    }
    return this;
  }
}

/** A name: if it does not fit, no NUL at all, so the device refuses it as too long */
// @ts-ignore: decorator
@inline
function name24(dst: usize, cap: i32, s: string): void {
  utf8(dst, cap, s);
  if (utf8Cut) memory.fill(dst, 0x3f, cap);
}

/** the last utf8() had to cut its string */
let utf8Cut = false;

/**
 * Write `s` as UTF-8 at `dst`, NUL-terminated, in at most `cap` bytes; cut it (and set
 * utf8Cut) if it does not fit. Returns the bytes written, without the NUL. Characters
 * outside the BMP (emoji) become "?". Kept small: the device runs leaves on a 1 KiB stack.
 */
function utf8(dst: usize, cap: i32, s: string): i32 {
  const src = changetype<usize>(s);
  const end = src + (<usize>s.length << 1);
  let n = 0;
  utf8Cut = false;
  for (let at = src; at < end; at += 2) {
    let c = <u32>load<u16>(at);
    if (c - 0xd800 < 0x800) {
      // a surrogate pair is one character
      if (c < 0xdc00 && at + 2 < end && <u32>load<u16>(at, 2) - 0xdc00 < 0x400) at += 2;
      c = 0x3f;
    }
    const k = c < 0x80 ? 1 : c < 0x800 ? 2 : 3;
    if (n + k >= cap) {
      utf8Cut = true;
      break;
    }
    const p = dst + n;
    if (k == 1) store<u8>(p, c);
    else if (k == 2) {
      store<u8>(p, 0xc0 | (c >> 6));
      store<u8>(p, 0x80 | (c & 0x3f), 1);
    } else {
      store<u8>(p, 0xe0 | (c >> 12));
      store<u8>(p, 0x80 | ((c >> 6) & 0x3f), 1);
      store<u8>(p, 0x80 | (c & 0x3f), 2);
    }
    n += k;
  }
  store<u8>(dst + n, 0);
  return n;
}
