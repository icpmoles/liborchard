/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Load a tree from JSON. The document looks like:
 *
 *   {
 *     "root": {
 *       "type": "reactive_fallback",
 *       "children": [
 *         { "type": "sequence", "children": [
 *             { "type": "condition", "name": "button", "arg": 0 },
 *             { "type": "action", "name": "led_on", "arg": 1 },
 *             { "type": "wait", "ms": 200 }
 *         ] },
 *         { "type": "action", "name": "led_off", "arg": 1 }
 *       ]
 *     }
 *   }
 *
 * Node types: sequence, fallback, reactive_sequence, reactive_fallback,
 * invert (one child), wait ("ms"), action / condition ("name", "arg").
 * Unknown keys are ignored, so "comment" can be used for notes.
 *
 * The parser works in place on the caller's buffer, stores no strings and
 * allocates only from the tree's node pool.
 */

#ifndef ORCHARD_ORCHARD_JSON_H_
#define ORCHARD_ORCHARD_JSON_H_

#include <orchard/orchard.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Maximum nesting of JSON objects/arrays, bounds the parser's stack use */
#ifndef ORCHARD_JSON_MAX_DEPTH
#define ORCHARD_JSON_MAX_DEPTH 24
#endif

struct orchard_json_error {
	const char *msg; /* NULL on success */
	unsigned int line;
	unsigned int col;
};

/*
 * Replace the tree's contents with the one described by `json` (`len`
 * bytes, need not be NUL-terminated). Returns 0 on success, -1 on error with
 * the reason in `err` (may be NULL); the tree is empty after an error.
 */
int orchard_load_json(struct orchard_tree *tree, const char *json, size_t len,
		      struct orchard_json_error *err);

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_JSON_H_ */
