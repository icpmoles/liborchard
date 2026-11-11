// SPDX-License-Identifier: MIT
//
// probe.c in AssemblyScript (orchard.ts): the same model with its own id and
// name, and the same calls to the device. Logs "done at ms <now>" when it
// succeeds, with orchard_log_int.

export function orchard_leaf_info(): Leaf {
  return defineLeaf(1102, "probe_as", Kind.Action, "Test leaf: uses every device function.")
    .arg().default(0).range(0, 4).hw(0)
    .param("limit").default(5).range(1, 1000).doc("ticks before success")
    .paramBool("flag").default(1)
    .out().doc("ticks so far");
}

export function orchard_tick(led: i32, state: u32): i64 {
  const now = orchard_now_ms();
  state += 1;
  orchard_out_int(state);
  orchard_hw_set(0, led, state);
  if (orchard_hw_get(0, led) != <i32>state) return result(Status.Failure, state);
  if (state < <u32>orchard_param(0)) return result(Status.Running, state);
  orchard_log_int("done at ms", now);
  return result(Status.Success, state);
}
