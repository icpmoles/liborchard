# Protocol test vectors

Written by the tree editor's reference generator (`manager/editor/scripts/gen_vectors.py`,
Python `cbor2`), independently of the C loader:

- `catalog-basic.cbor`: the app/basic catalog of the protocol specification (§4), hash
  `E50875B2ADCA16E7`.
- `tree-ids.obt`, `tree-names.obt`: the app/basic tree of the specification's appendix
  (§14), leaves and entries by id and by name.
- `tree-basic.json`: the same tree in the JSON format, for comparing the two loaders.
