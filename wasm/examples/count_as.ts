// SPDX-License-Identifier: MIT
//
// count.c in AssemblyScript: RUNNING for "ticks" ticks, then SUCCESS. Writes the
// ticks so far to "out". The library (orchard.ts) is global: no import.

export function orchard_leaf_info(): Leaf {
  return defineLeaf(1002, "count_as", Kind.Action, "RUNNING for a number of ticks, then SUCCESS.")
    .arg().default(0).doc("unused")
    .param("ticks").default(10).range(1, 100000).doc("ticks to run")
    .out().doc("ticks so far");
}

// state: the node's 32 bits of scratch, zero when it starts. Returns the status and
// the state for the next tick.
export function orchard_tick(arg: i32, state: u32): i64 {
  state += 1;
  orchard_out_int(state);
  return result(state >= <u32>orchard_param(0) ? Status.Success : Status.Running, state);
}
