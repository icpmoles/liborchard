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
  "off":   <uint>,     // index of the first node in "nodes"
  "nodes": [
    {"d": 0, "l": "...", "t": "reactive_fallback"},
    {"a": 0, "d": 2, "l": "...", "n": "button", "t": "condition"},
    {"a": 100, "d": 3, "l": "...", "t": "wait"},
    ...
  ],
  "total": <uint>      // nodes in the tree
}
```

| key | meaning |
|-----|---------|
| `t` | node type as written in the tree file (`action` and `condition` are kept apart) |
| `d` | depth, 0 for the root |
| `n` | leaf name (actions and conditions only) |
| `a` | `"arg"` of a leaf, or `"ms"` of a wait (absent for other nodes) |
| `b` | instead of `a`: the blackboard entry the arg is bound to |
| `k` | the key, out or resource entry of the node |
| `l` | the node as one line of text, ready to show |

A response holds at most `CONFIG_ORCHARD_MCUMGR_TREE_CHUNK` nodes (16 by default). Ask
again with `off` = number of nodes received until you have `total`. If `gen` changes
between two requests, the tree was reloaded: start over.

The structure only changes on reload, so read it once and then poll the status.

### 1: status (read)

Request: `{}`.

Response:

```json
{
  "s":    <bstr>,   // one byte per node, in pre-order
  "gen":  <uint>,   // same as in the tree response
  "tick": <uint>    // orchard_tick() calls since the tree was loaded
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

### 3 to 8: the orchard device protocol

With `CONFIG_ORCHARD_STORE=y` the group also implements the device side of the orchard
device protocol (`protocol/docs/specification.md` in the parent project): a host reads
the firmware's catalog, lists, uploads, activates and deletes tree documents (`.obt`,
CBOR), and reads the blackboard values of the running tree.

| id | command | request | response |
|---:|---------|---------|----------|
| 3 | info (read) | `{}` | `{"v", "fs"?, "up", "cat": {"h", "len"}, "mem"?, "run"?, "last"?}` |
| 4 | catalog (read) | `{"off"}` | `{"len" (at 0), "off", "data"}`, `CONFIG_ORCHARD_MCUMGR_CATALOG_CHUNK` bytes |
| 5 | trees (read) | `{"off"?}` | `{"off", "total", "trees": [{"st", "fmt", "hdr"?, "path", "size"}]}` |
| 6 | activate (write) | `{"path", "persist"?}` | `{"gen"}`, after the tree loaded (waits up to 1 s) |
| 7 | delete (write) | `{"path"}` | `{}` |
| 8 | bb (read) | `{"off"?}` | `{"v": [...], "gen", "off"}` |
| 9 | leaves (read, write) | `{"delete"?}` | `{"cat", "dir", "heap", "leaves": [{"id"?, "rc", "msg"?, "file", "name"?, "size"}]}`; write scans first. Only with `CONFIG_ORCHARD_WASM`, see [Leaves in WebAssembly](70_wasm.md) |
| 10 | pvec (read, write) | `{"v"?, "seed"?, "persist"?, "restart"?}` | `{"v", "gen", "need"}`; a write sets the vector, seeds and restarts between two ticks. `CONFIG_ORCHARD_MCUMGR_PVEC_MAX`, needs `orchard_set_pvec()`; `persist` writes the running tree's NAME.opv, which the store loads with the tree on every activation |
| 11 | trace (read) | `{"max"?}` | `{"r": 8-byte records, "gen", "drop", "left"}`, taken out of the ring. `CONFIG_ORCHARD_MCUMGR_TRACE_CHUNK`, needs `orchard_set_trace()` |
| 12 | stats (read) | `{"off"?, "reset"?}` | `{"s": [[ticks, successes, failures, running, halts, running_ms]], "gen", "off", "total"}`. `CONFIG_ORCHARD_MCUMGR_STATS_PAGE`, needs `orchard_set_stats()` |

Commands 10 to 12 serve [tuning, tracing and reproducible runs](15_learning.md); without
the tree's storage they answer `not_supported`. With trace or stats built in, command 0
also gives each node's stable id, `"i"`.

Tree files are uploaded and downloaded with the MCUmgr file system group. The
application sets up the store once and lets the ticking thread run its requests:

```c
#include <orchard/orchard_store.h>
#include <app_catalog.h>             /* generated, see below */

static const struct orchard_store_config store = {
	.tree = &tree, .lock = &tree_lock, .catalog = &orchard_app_catalog,
	.buf = buf, .buf_size = sizeof(buf),
	.dir = "/lfs1/orchard",          /* state.cbor and trees/ */
	.fallback = "/lfs1/tree.json",   /* JSON tree when no document loads, may be NULL */
	.before_load = outputs_off,
};

orchard_store_init(&store);
orchard_mgmt_attach(&tree, &tree_lock, orchard_store_reload);

for (;;) {
	k_mutex_lock(&tree_lock, K_FOREVER);
	orchard_store_poll();            /* boot load, reload, activate: between two ticks */
	orchard_tick(&tree);
	k_mutex_unlock(&tree_lock);
	k_msleep(10);
}
```

At boot the store loads the active tree, else the last good one, else the fallback. A
refused document leaves the running tree in place: the loader checks the whole tree
before it clears the old one (`orchard_cbor.h`). With
`CONFIG_MCUMGR_GRP_FS_FILE_ACCESS_HOOK`, file system group writes to `state.cbor` and to
the active, running and last good documents are refused (rc 11), so a host always
downloads the file that runs. JSON trees stay writable, to be edited and reloaded.

The protocol's payloads use definite lengths: `CONFIG_ORCHARD_MCUMGR` implies
`CONFIG_ZCBOR_CANONICAL`, which makes MCUmgr encode them so.

## Payload code

Every request and response is a rule of the protocol's `orchard.cddl` (protocol
§7.1.1), and zcbor generates the code that decodes the requests and encodes the
responses (`src/smp/`). It is committed: building needs neither zcbor's Python package
nor the CDDL. The handlers in `orchard_mgmt.c` fill a response struct and call the
generated encoder, which writes the keys in the protocol's order (§3 rule 3).

Requests must follow that order too, and carry only the keys the CDDL gives: others are
refused with rc 3 (invalid value). The editor, `smpmgr` and `tests/protocol/run.py` send
them so; `run.py` also checks the order of every response.

After changing the SMP rules of `orchard.cddl`, generate the code again:

```sh
python3 scripts/orchard_smp_codegen.py        # writes src/smp/
python3 scripts/orchard_smp_codegen.py --check
```

The script finds the CDDL in the parent project (`protocol/cddl/`) and zcbor in the
west workspace (`modules/lib/zcbor`); `--cddl` and `--zcbor` override them. A new list
in a response needs its maximum: add it to `LISTS` in the script and to
`src/smp/orchard_smp_limits.h`.

With the UART transport (also USB CDC ACM), give MCUmgr a receive buffer per line of
a request: `CONFIG_UART_MCUMGR_RX_BUF_COUNT=32` for a 2304-byte
`CONFIG_MCUMGR_TRANSPORT_NETBUF_SIZE`. A request arrives as up to 26 lines, often all
at once, and with the default of 2 buffers any request over about 3 lines is dropped
without an answer: file uploads time out while small commands work.

**The catalog** is generated at build time from a description of the application's
leaves and blackboard entries, the devicetree (hardware groups, memory) and Kconfig
(limits), and linked in as a constant array:

```cmake
orchard_catalog(catalog.yaml)      # after find_package(Zephyr)
```

It adds `app_catalog.c` (`orchard_app_catalog`, and build assertions that the limits it
publishes are the compiled ones) and `app_catalog.h` (the application limits of the
description) to the app, and writes `zephyr/catalog.cbor` next to the image. The format
of the description is in `scripts/orchard_catalog.py`. Call `orchard_catalog_check()`
at startup to catch a description that does not match the leaf and blackboard tables.

## Errors

Commands 3 to 8 report the protocol's own errors (`enum orchard_rc` in
`orchard_cbor.h`, spec §6.3) as SMP version 2 group errors,
`{"err": {"group": 64, "rc": ...}}`, with the location of a load error in `"at"`:
`{"sec", "def", "node", "port", "off"}`. Clients of the original SMP version get an
MCUmgr code instead (invalid value, no entry, busy, access denied, bad state).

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
- the tree editor (`manager/editor`) uses commands 3 to 8 to read the catalog, deploy
  and retrieve tree documents, and watch the blackboard

`tests/protocol` checks the commands end to end on `native_sim`, over a pseudo terminal
(`scripts/run-tests.sh protocol`).
