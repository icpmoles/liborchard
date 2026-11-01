# SMP (MCUmgr) group

With `CONFIG_ORCHARD_MCUMGR=y`, orchard registers an MCUmgr group that lets a host read
the loaded tree and the status of its last tick, over any SMP transport (USB CDC ACM,
UART, Bluetooth, UDP).

```ini
CONFIG_ORCHARD=y
CONFIG_MCUMGR=y              # plus a transport, e.g. CONFIG_MCUMGR_TRANSPORT_UART
CONFIG_ORCHARD_MCUMGR=y
```

The application connects its tree once, after `orchard_init()`:

```c
#include <orchard/orchard_mgmt.h>

static K_MUTEX_DEFINE(tree_lock);

orchard_mgmt_attach(&tree, &tree_lock, request_reload);
```

- <b>`tree_lock`</b> must be held whenever the application ticks, loads or halts the tree.
  The SMP handlers take it while they read, so they never see a tree in the middle of a
  tick or a reload. They wait at most 100 ms for it and answer `busy` (rc 10) otherwise.
- <b>`request_reload`</b> is called by the reload command, from the SMP thread. It should
  only ask the ticking thread to reload, for example by setting a flag. Pass `NULL` to
  answer reload requests with `not supported`.

## Commands

Group ID: `CONFIG_ORCHARD_MCUMGR_GROUP_ID`, 64 by default (the first user group ID).

Node order is always **pre-order**: the root first, then each child followed by its own
subtree. The `index` of a node is its position in that order, and is the same in the
tree and status responses.

### 0: tree (read)

Request: `{"off": <uint>}`. `off` is optional and defaults to 0.

Response:

```json
{
  "gen":   <uint>,     // changes whenever the tree is reloaded
  "total": <uint>,     // nodes in the tree
  "off":   <uint>,     // index of the first node in "nodes"
  "nodes": [
    {"t": "reactive_fallback", "d": 0},
    {"t": "condition", "d": 2, "n": "button", "a": 0},
    {"t": "wait", "d": 3, "a": 100},
    ...
  ]
}
```

| key | meaning |
|-----|---------|
| `t` | node type as written in the tree file (`action` and `condition` are kept apart) |
| `d` | depth, 0 for the root |
| `n` | leaf name (actions and conditions only) |
| `a` | `"arg"` of a leaf, or `"ms"` of a wait (absent for other nodes) |

A response holds at most `CONFIG_ORCHARD_MCUMGR_TREE_CHUNK` nodes (16 by default). Ask
again with `off` = number of nodes received until you have `total`. If `gen` changes
between two requests, the tree was reloaded: start over.

The structure only changes on reload, so read it once and then poll the status.

### 1: status (read)

Request: `{}`.

Response:

```json
{
  "gen":  <uint>,   // same as in the tree response
  "tick": <uint>,   // orchard_tick() calls since the tree was loaded
  "s":    <bstr>    // one byte per node, in pre-order
}
```

Each status byte:

| bits | meaning |
|------|---------|
| 0-1  | 0 SUCCESS, 1 FAILURE, 2 RUNNING, 3 IDLE (never ran, or halted) |
| 2    | the node was ticked during the last tick |

Nodes not ticked during the last tick keep the status of the last time they ran. For a
tree of 22 nodes the response is about 40 bytes, so polling it a few times per second is
cheap.

If `gen` differs from the tree you have, read the tree again. Trees larger than
`CONFIG_ORCHARD_MCUMGR_MAX_NODES` (128) report only their first nodes.

### 2: reload (write)

Request: `{}`. Calls the `reload` callback given to `orchard_mgmt_attach()`. The
response comes before the reload happens: poll the status until `gen` changes.

## Errors

| rc | when |
|----|------|
| 6 (bad state) | `orchard_mgmt_attach()` was not called |
| 8 (not supported) | reload without a callback |
| 10 (busy) | the tree lock was held for more than 100 ms |
| 7 (message too large) | a tree chunk did not fit the SMP buffer: lower `CONFIG_ORCHARD_MCUMGR_TREE_CHUNK` |

## Host tools

The parent project's `manager/` implements this group in Go:

- `smpmgr tree` prints the tree once, `smpmgr tree -watch` redraws it every 250 ms, and
  `smpmgr tree reload` sends the reload command
- the web page (Web Serial) has a "Behavior tree" panel that shows the tree live
