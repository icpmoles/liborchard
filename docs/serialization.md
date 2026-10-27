# Serialization formats

JSON is the prototype format. It is easy to write and every editor understands it, but
it is not the best format to ship to a small device. This page compares the options.

## What JSON costs today

- **Load time**: one pass over the text, no allocation. For a tree of a few dozen nodes
  this takes a few milliseconds on a Cortex-M0+, once, at load.
- **RAM**: a buffer for the whole file during loading. The example tree is 1.7 KB of
  JSON for 22 nodes (616 bytes of nodes).
- **Code**: the parser is a few KB of flash.
- **Ticking**: no cost. Names are resolved to function pointers at load time, so a
  tick never touches the text.

So JSON only costs something while loading. That matters if trees are large, reloaded
often, or flash/RAM is tight.

## Options

| format | human-readable | device cost | runtime reload | notes |
|--------|----------------|-------------|----------------|-------|
| JSON (now) | yes | text parser, buffer ≈ 3× node size | yes | verbose, no comments in the standard |
| JSON/YAML on the host → **CBOR** on the device | source yes, file no | small binary parser, ~3× smaller files | yes | zcbor is already in Zephyr (MCUmgr uses it) |
| JSON/YAML on the host → **flat binary** | source yes, file no | near zero: nodes are an array, names are indices | yes | can be read straight from flash, needs a version field |
| **C table** generated at build time | source yes | zero: the tree is `const` data | no | fastest, but every change needs a reflash |
| compact text DSL, e.g. `fallback(seq(button 0, led_on 1), led_off 1)` | yes | small hand-written parser | yes | about half the size of JSON, one more format to maintain |
| XML (BehaviorTree.CPP style) | yes | heavy parser | yes | not a good fit for MCUs |

## Recommendation

Keep a readable format for people, and convert it on the host:

1. Author trees in JSON (or YAML, which allows comments) and keep them in git.
2. A small host script validates the tree and writes a compact binary: either CBOR, or a
   flat array of nodes with leaf names replaced by indices into the leaf table.
3. The device loads the binary. Loading is a copy and a range check, and the file is
   several times smaller.

The JSON loader can stay for development: same tree, same leaf names, loaded straight
from a file you just edited.

If trees never change in the field, generating a `const` C table at build time is
simpler still, and costs no RAM at all.
