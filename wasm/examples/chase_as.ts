// SPDX-License-Identifier: MIT
//
// chase.c in AssemblyScript. LED chase for app/basic: one LED of the "leds"
// group (catalog hardware group 0) lights after the other, "step" ms each,
// "laps" times; then all go off and the node succeeds.

const LEDS = 0; // hardware group of the LEDs in app/basic's catalog

export function orchard_leaf_info(): Leaf {
  return defineLeaf(1003, "chase_as", Kind.Action,
    "Lights count LEDs one after the other, step ms each, laps times.")
    .arg().default(0).range(0, 4).hw(LEDS).doc("first LED")
    .param("count").default(5).range(1, 5).doc("LEDs in the chase")
    .param("step").default(150).range(20, 5000).unit("ms").doc("time on each LED")
    .param("laps").default(3).range(1, 100).doc("rounds before success");
}

// state: bits 0-15 position (laps * count), bits 16-31 the tick it moved, in steps of 8 ms
export function orchard_tick(first: i32, state: u32): i64 {
  const count = orchard_param(0);
  const step = orchard_param(1);
  const laps = orchard_param(2);
  const now = orchard_now_ms() >> 3;
  const pos = state & 0xffff;
  const at = state >> 16;

  if (state == 0) {
    // first tick: light the first LED
    orchard_hw_set(LEDS, first, 1);
    return result(Status.Running, ((now & 0xffff) << 16) | 1);
  }
  if (<i32>(<u16>(now - at)) * 8 < step) return result(Status.Running, state);
  orchard_hw_set(LEDS, first + <i32>((pos - 1) % <u32>count), 0);
  if (pos >= <u32>(count * laps)) return result(Status.Success, state);
  orchard_hw_set(LEDS, first + <i32>(pos % <u32>count), 1);
  return result(Status.Running, ((now & 0xffff) << 16) | (pos + 1));
}
