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
 * Node types:
 * - composites: sequence, fallback, reactive_sequence, reactive_fallback,
 *   parallel ("success", "failure"), if_then_else, while_do_else, switch ("key")
 * - decorators (one child): invert, force_success, force_failure, repeat ("n"),
 *   retry ("n"), keep_running_until_failure, timeout ("ms"), delay ("ms"),
 *   run_once, scope ("resource", see orchard_demand.h)
 * - leaves: action / condition / threaded ("name", "arg", "out"), wait ("ms"),
 *   set / check ("key", "op", "value", see orchard_blackboard.h), math ("op",
 *   "a", "b", "out") / math_condition ("op", "a", "b"), renew ("resource"),
 *   always_success, always_failure
 * - subtree ("id", "ports"): a copy of a tree defined in "trees"
 *
 * Subtrees:
 *
 * @code{.json}
 *   {
 *     "main": "patrol",
 *     "trees": {
 *       "blink": {
 *         "ports": { "led": "int", "period": { "type": "int", "default": 100 } },
 *         "root": { "type": "sequence", "children": [
 *           { "type": "action", "name": "led_toggle", "arg": "{led}" },
 *           { "type": "wait", "ms": "{period}" } ] }
 *       },
 *       "patrol": { "root": { "type": "subtree", "id": "blink", "ports": { "led": 1 } } }
 *     }
 *   }
 * @endcode
 *
 * The main tree is "root", or the definition named by "main". A port is
 * "int", "float" or "bool", optionally "in " (the default), "out " or
 * "inout ". Instances bind ports to literals (inputs only) or to "{entries}"
 * of the same type; ports with a "default" may be left out. Inside a
 * definition "{name}" is a port if it has one by that name, else a
 * blackboard entry. Subtrees are expanded when the tree is loaded: each
 * instance takes its own nodes.
 *
 * Parameter vector (#ORCHARD_PVEC): `"$p3"` in place of an integer ("arg",
 * "ms", "n", "value", a leaf parameter, a subtree input port) reads entry 3
 * of the vector loaded with orchard_load_pvec_json() or set in C. Not in
 * math operands: set an entry from the vector first.
 *
 * Node IDs (orchard_trace.h): `"uid": 17` gives a node a stable ID (> 0,
 * unique in the tree), needs orchard_set_node_ids().
 *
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

/**
 * @def ORCHARD_JSON_SUBTREES
 * @brief 1 to read subtrees ("trees", "main", "subtree" and ports), 0 to leave
 * them out of the loader.
 *
 * Without them a document has a "root" only, and the loader is nearly half the
 * size. Defined like ORCHARD_BLACKBOARD, from CONFIG_ORCHARD_JSON_SUBTREES.
 */
#ifndef ORCHARD_JSON_SUBTREES
#if defined(CONFIG_ORCHARD) && !defined(CONFIG_ORCHARD_JSON_SUBTREES)
#define ORCHARD_JSON_SUBTREES 0
#else
#define ORCHARD_JSON_SUBTREES 1
#endif
#endif

/** Maximum nesting of JSON objects/arrays, bounds the parser's stack use */
#ifndef ORCHARD_JSON_MAX_DEPTH
#define ORCHARD_JSON_MAX_DEPTH 24
#endif

/** Most definitions in "trees" (at most 32) */
#ifndef ORCHARD_JSON_MAX_TREES
#define ORCHARD_JSON_MAX_TREES 16
#endif

/** Most ports of one subtree definition; each nesting level keeps them on the stack */
#ifndef ORCHARD_JSON_MAX_PORTS
#define ORCHARD_JSON_MAX_PORTS 8
#endif

/** Most subtrees inside subtrees, bounds the parser's stack use */
#ifndef ORCHARD_JSON_MAX_SUBTREE_DEPTH
#define ORCHARD_JSON_MAX_SUBTREE_DEPTH 4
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

#if ORCHARD_PVEC
/**
 * @brief Load the parameter vector from `[100, 0.25, -3, true]`, or from an
 * object with that array as "pvec" (other keys are ignored).
 *
 * Integers are ORCHARD_PV_INT, numbers with a fraction or an exponent
 * ORCHARD_PV_FLOAT, true / false the ints 1 / 0. Entries after the last value
 * are zeroed. Fails, leaving the vector as it was, if there are more values
 * than the storage given to orchard_set_pvec() or fewer than the loaded tree
 * reads (orchard_pvec_need()). Call between ticks.
 *
 * @return 0 on success, -1 on error.
 */
int orchard_load_pvec_json(struct orchard_tree *tree, const char *json, size_t len,
			   struct orchard_json_error *err);
#endif

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_JSON_H_ */
