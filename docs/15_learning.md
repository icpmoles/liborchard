# Tuning, tracing and reproducible runs

Three features for search and learning loops (an optimiser tuning numbers, a generator
writing trees, a reward model scoring runs). Each is compiled in by a macro and keeps
its data in storage the application gives the tree, so `struct orchard_node` keeps
its size and a build without them pays nothing.

| feature                        | macro / Kconfig                 | default (Zephyr / elsewhere) |
|--------------------------------|---------------------------------|------------------------------|
| [Parameter vector](#parameter-vector) | `ORCHARD_PVEC` / `CONFIG_ORCHARD_PVEC` | on / on |
| [Trace ring](#trace-ring)      | `ORCHARD_TRACE` / `CONFIG_ORCHARD_TRACE` | off / on |
| [Per-node stats](#per-node-stats) | `ORCHARD_STATS` / `CONFIG_ORCHARD_STATS` | off / on |
| [Stable node IDs](#stable-node-ids) | with the trace or the stats | |
| [Determinism](#determinism)    | always                          | |

CMake: `-DORCHARD_PVEC=OFF`, `-DORCHARD_TRACE=OFF`, `-DORCHARD_STATS=OFF`.

## Parameter vector

A tree file writes `"$p3"` where it would write an integer: the node reads entry 3 of a
vector the application owns and loads separately. The tree file, and so its structure,
stays the same while an optimiser (CMA-ES, Bayesian optimisation) tunes only the
vector: scores can be cached per structure, and credit goes cleanly to the structure
search or to the tuning.

```json
{ "root": { "type": "reactive_sequence", "children": [
    { "type": "condition", "name": "obstacle_ahead", "fov": "$p0" },
    { "type": "action", "name": "turn", "speed": "$p1" },
    { "type": "wait", "ms": "$p2" } ] } }
```

```json
[60, 0.35, 400]
```

`"$pN"` works in `"arg"`, `"ms"`, `"n"`, `"value"` (of `set` and `check`), leaf
parameters and subtree input ports. It does not work in math operands (their node has
no bit left for it): copy the entry into the blackboard with a `set` node first. The
vector is read-only.

```c
static struct orchard_pv pvec[16];

orchard_set_pvec(&tree, pvec, ARRAY_SIZE(pvec)); /* before loading */
orchard_load_json(&tree, tree_json, tree_len, &err);
orchard_load_pvec_json(&tree, vec_json, vec_len, &err); /* or: */
orchard_pvec_set_float(&tree, 1, 0.35f);
```

- Entries are typed: `ORCHARD_PV_INT` or `ORCHARD_PV_FLOAT`. In the file, a number with
  a fraction or an exponent is a float, `true` / `false` are 1 / 0. A node that reads an
  int from a float entry gets it rounded to the nearest and saturated.
- `orchard_load_pvec_json()` takes `[...]` or `{"pvec": [...], ...}` (the other keys are
  ignored, for notes). It fails, and leaves the vector as it was, if there are more
  values than the storage or fewer than the loaded tree reads (`orchard_pvec_need()`).
- Nodes read entries when ticked: changing one between ticks takes effect at once,
  without reloading. Use `orchard_restart()` to start the next episode.
- The builder binds with `orchard_bind_pvec()` and `orchard_bind_param_pvec()`.

### Typed leaf parameters

A leaf parameter may be fixed-point, so a leaf can take real numbers without floats in
its code: give `orchard_param_def::frac_bits` (1 to 30, Q format).

```c
static const struct orchard_param_def turn_params[] = {
	ORCHARD_PARAM_Q("speed", 0.5, 16), /* Q16.16, 0.5 by default */
	ORCHARD_PARAM("max_ms", 2000),     /* an integer */
};
```

The tree file writes the value (`"speed": 0.35`, or `"speed": 1` for 1.0); entries of
the vector and of the blackboard are converted, rounded to the nearest and saturated.
The leaf reads the raw value (`0.35 × 65536 = 22938`) with `orchard_leaf_param()`, or
the real number with `orchard_leaf_param_float()`. Defaults and `orchard_with_param()`
take raw values: `ORCHARD_Q(0.35, 16)`.

## Determinism

Same tree, same vector, same seed and same leaf inputs give the same episode, on the
device, in the browser simulator and in a notebook. The core does its part:

- **One clock read per tick.** `orchard_tick()` reads the clock once and every node uses
  that time. Leaves read it with `orchard_now(tree)`, not from the OS.
- **Fixed step.** `orchard_set_fixed_step(&tree, 10)`: tick k (0 after loading or
  `orchard_restart()`) is at `k × 10` ms, and the clock is never read. For simulation
  faster or slower than real time.
- **Seeded random numbers.** `orchard_seed(&tree, seed)`, then `orchard_rand()`,
  `orchard_rand_below(tree, n)` (no bias) and `orchard_rand_float()` in leaves. The
  sequence starts over from the seed whenever a tree is loaded or cleared, and on
  `orchard_restart()`.
- **Restart.** `orchard_restart()` halts the tree and resets every node (`run_once`
  included), the tick count, the fixed-step time and the random numbers, as if the tree
  had just been loaded. Leaf contexts, the blackboard, the trace ring and the stats are
  kept.

What stays the application's job: leaves must take time and randomness only from the
tree, and their inputs (sensors, messages) must be replayed or simulated. Threaded
leaves and demand leases run on OS threads and the OS clock: keep them out of trees
that must be deterministic. WebAssembly leaves' `now_ms()` returns the tick's time.

The generator is xoshiro128\*\* 1.1, its four state words the first four outputs of
splitmix32 from `seed`, so other tools can reproduce the stream:

```python
M = 0xFFFFFFFF
def splitmix32(x):
    x = (x + 0x9E3779B9) & M
    z = ((x ^ (x >> 16)) * 0x85EBCA6B) & M
    z = ((z ^ (z >> 13)) * 0xC2B2AE35) & M
    return x, z ^ (z >> 16)

def rng(seed):
    s, x = [], seed
    for _ in range(4):
        x, z = splitmix32(x)
        s.append(z)
    rotl = lambda v, k: ((v << k) | (v >> (32 - k))) & M
    while True:
        r = (rotl((s[1] * 5) & M, 7) * 9) & M
        t = (s[1] << 9) & M
        s[2] ^= s[0]; s[3] ^= s[1]; s[1] ^= s[2]; s[0] ^= s[3]; s[2] ^= t
        s[3] = rotl(s[3], 11)
        yield r
# seed 42: 0xa91e1cac, 0x207b36e9, 0x1c987ffa
```

`orchard_rand_below(tree, n)` is Lemire's method: `m = rand × n` (64-bit); if the low
32 bits of `m` are below `(2^32 - n) mod n`, draw again; the result is `m >> 32`.
`orchard_rand_float()` is `(rand >> 8) / 2^24`.

## Stable node IDs

Traces from the simulator, the robot and the editor must name the same node. A node's ID
is:

- its `"uid"` in the tree file, if it has one: an integer > 0, unique in the tree (a
  `"uid"` on a `subtree` node names the root of that copy); or
- derived from its path: FNV-1a (32-bit) over the child indices from the root, each as
  two bytes, little-endian. The root's is the FNV offset basis, `0x811c9dc5`; a hash of
  0 becomes 1.

Path IDs do not depend on pool order: adding a node to one branch leaves the IDs of the
other branches, and of the nodes before it, as they were.

```c
static uint32_t ids[64]; /* one per pool node */

orchard_set_node_ids(&tree, ids, ARRAY_SIZE(ids)); /* before loading; needed for "uid" */
uint32_t id = orchard_node_id(&tree, node);
const struct orchard_node *n = orchard_node_by_id(&tree, id);
```

Without storage, `orchard_node_id()` computes path IDs when asked (it walks the tree),
and a tree with `"uid"` fails to load. The builder sets one with `orchard_with_uid()`.

```python
def child_id(parent, index):
    h = parent
    for b in (index & 0xFF, index >> 8):
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h
```

## Trace ring

Records `(tick, node, new status, previous status)`, 8 bytes each, into a ring the
application owns: the input for credit assignment, failure-driven prompts and episode
summaries.

```c
static struct orchard_trace_rec ring[256];

orchard_set_trace(&tree, ring, ARRAY_SIZE(ring), ORCHARD_TRACE_CHANGES);
...
struct orchard_trace_rec r;
while (orchard_trace_read(&tree, &r, 1) == 1) {
	printf("%u %08x %d->%d\n", r.tick, orchard_node_id(&tree, &tree.pool[r.node]),
	       r.prev, r.status);
}
```

- `ORCHARD_TRACE_CHANGES` records a node when its status differs from its last tick's,
  `ORCHARD_TRACE_ALL` every tick of every node. Both record halts: a running node set to
  `ORCHARD_IDLE` by a reactive parent, a timeout or `orchard_halt()`.
- Within a tick, children come before their parent (a node is recorded when its tick
  returns). `tick` is 1 for the first tick after loading or a restart, so drain the ring
  between episodes.
- When the ring is full the oldest record is overwritten: `orchard_trace_dropped()`
  counts them. Loading or clearing a tree empties the ring.
- `node` is the pool index, valid until the next load: map it with `orchard_node_id()`
  before keeping it.

## Per-node stats

```c
static struct orchard_node_stats stats[64]; /* one per pool node */

orchard_set_stats(&tree, stats, ARRAY_SIZE(stats));
const struct orchard_node_stats *s = orchard_stats_of(&tree, node);
```

Each node counts its ticks, successes, failures, ticks that returned RUNNING, halts
while running, and `running_ms`: for each tick that finds it still running, the time
since the previous tick. They show dead branches to prune, subtrees that never succeed,
and features for a reward model. Loading or clearing a tree zeroes them;
`orchard_restart()` keeps them, so they add up over episodes; `orchard_stats_reset()`
zeroes them.

## Over the device protocol

The protocol (`protocol/docs/specification.md`) carries all of this between a host and a
device, in CBOR:

- A tree document writes a vector entry as `[2, i]` (§5.4) and gives the entries it reads
  in tree-needs key 7; `orchard_load_cbor()` loads both. A float leaf port with
  constraint 6 is a fixed-point parameter (§4.5), and `orchard_catalog_check()` compares
  its fraction bits with the leaf table.
- A vector document (`55799({0: 3, 1: 1, 2: [values], ? 3: body crc})`, §5.9) is
  loaded with `orchard_load_pvec_doc()`; key 3 ties it to the tree body it was tuned for.
- The catalog publishes the storage (limits 15 to 17), from `limits.pvec`, `limits.trace`
  and `limits.stats` of the description (`scripts/orchard_catalog.py`), with
  `ORCHARD_APP_PVEC`, `ORCHARD_APP_TRACE` and `ORCHARD_APP_STATS` in `app_catalog.h`.
- SMP commands 10 (pvec), 11 (trace) and 12 (stats) tune and observe the running tree
  ([65_smp.md](65_smp.md)); command 0 gives path ids.
- The store (`orchard_store.h`) keeps a tree's vector as `NAME.opv` next to `NAME.obt`: it
  checks it against the tree's header before loading the tree (a refused vector leaves the
  old tree running) and loads it with the tree on every activation and at boot. Command
  10's `persist` writes it (`orchard_store_save_pvec()`); the file system hook protects it
  as it protects the tree. `CONFIG_ORCHARD_STORE_PVEC_FILE` sizes its buffer.
- WebAssembly and LLEXT leaves import `orchard_random()` (the tree's generator) and read
  the tick's time with `orchard_now_ms()`, so they are reproducible too.
- The browser simulator (`manager/sim`) has the vector, episodes (`episode {seed, step,
  reset}`), the trace in every state and the stats; the editor's **Tune** tab drives them,
  on the simulator or on a device.

## Cost

| | RAM | per tick |
|-|-----|----------|
| parameter vector | 8 bytes per entry, 24 in the tree | a flag test per value read |
| determinism | 24 bytes in the tree | none (one clock read instead of one per wait) |
| node IDs | 4 bytes per node if stored, 16 in the tree | none |
| trace | 8 bytes per record, 41 in the tree | a call and a compare per ticked node |
| stats | 24 bytes per node, 24 in the tree | a call and a few increments per ticked node |

The tree sizes are for a 64-bit target.
