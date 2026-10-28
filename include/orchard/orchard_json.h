/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief Load a tree from JSON.
 *
 * The document looks like:
 *
 * @code{.json}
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
 * @endcode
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

/** Maximum nesting of JSON objects/arrays, bounds the parser's stack use */
#ifndef ORCHARD_JSON_MAX_DEPTH
#define ORCHARD_JSON_MAX_DEPTH 24
#endif

/** @brief Where and why loading a tree failed. */
struct orchard_json_error {
	const char *msg;   /**< NULL on success */
	unsigned int line; /**< 1-based line of the error */
	unsigned int col;  /**< 1-based column of the error */
};

/**
 * @brief Replace the tree's contents with the one described by `json`.
 *
 * @param tree Tree set up with orchard_init().
 * @param json Tree document, need not be NUL-terminated.
 * @param len  Length of `json` in bytes.
 * @param err  Reason of the failure, may be NULL.
 * @return 0 on success, -1 on error; the tree is empty after an error.
 */
int orchard_load_json(struct orchard_tree *tree, const char *json, size_t len,
		      struct orchard_json_error *err);

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_JSON_H_ */
