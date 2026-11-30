/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief Orchard core: tree, nodes, tick and halt.
 *
 * Orchard is a small behavior tree runtime for constrained targets.
 *
 * The core (this header, orchard.c, orchard_json.c) is plain C99 with no OS
 * dependency and no dynamic allocation: nodes come from a pool the caller
 * owns. OS services (time, file loading) live in orchard_port.h.
 */

#ifndef ORCHARD_ORCHARD_H_
#define ORCHARD_ORCHARD_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @def ORCHARD_TIME_64BIT
 * @brief 1 if the clock is 64-bit, 0 if it is 32-bit.
 *
 * On Zephyr it follows Kconfig (CONFIG_ORCHARD_TIME_64BIT or
 * CONFIG_ORCHARD_TIME_32BIT, 64-bit by default on 64-bit CPUs). With CMake, the
 * ORCHARD_TIME_64BIT option defines it for the library and everything linking
 * it. Otherwise define it to 0 or 1 in the same way for the library and the
 * application: the two must agree, as it changes orchard_time_t and the size
 * of struct orchard_node.
 */
#ifndef ORCHARD_TIME_64BIT
#if defined(CONFIG_ORCHARD_TIME_64BIT)
#define ORCHARD_TIME_64BIT 1
#else
#define ORCHARD_TIME_64BIT 0
#endif
#endif

/**
 * @def ORCHARD_BLACKBOARD
 * @brief 1 to build in the blackboard (orchard_blackboard.h), 0 to leave it out.
 *
 * Without it there are no set, check and switch nodes, no "{name}" entries
 * and no leaf "out", and orchard_blackboard.c is not built: a tree that does
 * not use them is smaller, the float conversions included. On Zephyr it
 * follows CONFIG_ORCHARD_BLACKBOARD, elsewhere it is 1 unless defined (the
 * CMake option of the same name defines it), the same for the library and
 * the application.
 */
#ifndef ORCHARD_BLACKBOARD
#if defined(CONFIG_ORCHARD) && !defined(CONFIG_ORCHARD_BLACKBOARD)
#define ORCHARD_BLACKBOARD 0
#else
#define ORCHARD_BLACKBOARD 1
#endif
#endif

/**
 * @def ORCHARD_MATH
 * @brief 1 to build in the math and math_condition nodes, 0 to leave them out.
 *
 * They replace a scripting language for small calculations and comparisons on
 * blackboard entries. The float ops link the C library's math functions
 * (libm). Needs ORCHARD_BLACKBOARD. Defined like ORCHARD_BLACKBOARD, from
 * CONFIG_ORCHARD_MATH.
 */
#ifndef ORCHARD_MATH
#if (defined(CONFIG_ORCHARD) && !defined(CONFIG_ORCHARD_MATH)) || !ORCHARD_BLACKBOARD
#define ORCHARD_MATH 0
#else
#define ORCHARD_MATH 1
#endif
#endif

/**
 * @def ORCHARD_MATH_FUNCTIONS
 * @brief 1 for the math ops that need the C library's float functions: pow,
 * atan2, hypot, sin, cos, tan, asin, acos, atan, exp, ln and log10.
 *
 * They cost about 15 KiB of flash on a Cortex-M0+ (the argument reduction of
 * the trigonometric functions and powf() are most of it). Without them the
 * loaders refuse those ops; arithmetic, min, max, abs, sqrt and the roundings
 * stay. Defined like ORCHARD_MATH, from CONFIG_ORCHARD_MATH_FUNCTIONS.
 */
#ifndef ORCHARD_MATH_FUNCTIONS
#if (defined(CONFIG_ORCHARD) && !defined(CONFIG_ORCHARD_MATH_FUNCTIONS)) || !ORCHARD_MATH
#define ORCHARD_MATH_FUNCTIONS 0
#else
#define ORCHARD_MATH_FUNCTIONS 1
#endif
#endif

/**
 * @def ORCHARD_DEMAND
 * @brief 1 to build in demands (orchard_demand.h), 0 to leave them out.
 *
 * Without them there are no scope and renew nodes, and orchard_demand.c is
 * not built, so the tick needs no mutex. Needs ORCHARD_BLACKBOARD, which holds
 * the demands. Defined like ORCHARD_BLACKBOARD, from CONFIG_ORCHARD_DEMAND.
 */
#ifndef ORCHARD_DEMAND
#if (defined(CONFIG_ORCHARD) && !defined(CONFIG_ORCHARD_DEMAND)) || !ORCHARD_BLACKBOARD
#define ORCHARD_DEMAND 0
#else
#define ORCHARD_DEMAND 1
#endif
#endif

#if ORCHARD_DEMAND && !ORCHARD_BLACKBOARD
#error "ORCHARD_DEMAND needs ORCHARD_BLACKBOARD"
#endif

/**
 * @def ORCHARD_PVEC
 * @brief 1 to build in the parameter vector, 0 to leave it out.
 *
 * A tree file may then write `"$p3"` wherever it takes an integer literal
 * ("arg", "ms", "n", "value", leaf parameters, subtree input ports): the node
 * reads entry 3 of a vector the application owns and loads separately
 * (orchard_set_pvec(), orchard_load_pvec_json()). An optimiser tunes the
 * vector while the tree file, and so its structure, stays the same. Without
 * it, trees using `"$p..."` fail to load. Defined like ORCHARD_BLACKBOARD, from
 * CONFIG_ORCHARD_PVEC.
 */
#ifndef ORCHARD_PVEC
#if defined(CONFIG_ORCHARD) && !defined(CONFIG_ORCHARD_PVEC)
#define ORCHARD_PVEC 0
#else
#define ORCHARD_PVEC 1
#endif
#endif

/**
 * @def ORCHARD_TRACE
 * @brief 1 to build in the trace ring (orchard_trace.h), 0 to leave it out.
 *
 * Records (tick, node, new status) into a ring the application owns, for
 * status changes only or for every tick of every node, chosen at run time.
 * Off by default on Zephyr (CONFIG_ORCHARD_TRACE), on elsewhere.
 */
#ifndef ORCHARD_TRACE
#if defined(CONFIG_ORCHARD) && !defined(CONFIG_ORCHARD_TRACE)
#define ORCHARD_TRACE 0
#else
#define ORCHARD_TRACE 1
#endif
#endif

/**
 * @def ORCHARD_STATS
 * @brief 1 to build in per-node counters (orchard_trace.h), 0 to leave them out.
 *
 * Ticks, successes, failures, halts and time spent RUNNING per node, in an
 * array the application owns, so struct orchard_node keeps its size. Off by
 * default on Zephyr (CONFIG_ORCHARD_STATS), on elsewhere.
 */
#ifndef ORCHARD_STATS
#if defined(CONFIG_ORCHARD) && !defined(CONFIG_ORCHARD_STATS)
#define ORCHARD_STATS 0
#else
#define ORCHARD_STATS 1
#endif
#endif

/**
 * @def ORCHARD_NODE_IDS
 * @brief Stable node IDs (orchard_trace.h): built in with the trace or the stats.
 */
#ifndef ORCHARD_NODE_IDS
#define ORCHARD_NODE_IDS (ORCHARD_TRACE || ORCHARD_STATS)
#endif

/**
 * @brief Milliseconds of the clock passed to orchard_init().
 *
 * 32-bit: wraps around to 0 every 49.7 days (2^32 ms). Wait nodes compute
 * `now - start` in unsigned arithmetic, which gives the right elapsed time
 * across the wrap, as long as the clock wraps at exactly 2^32 and a running
 * wait is ticked at least once every 49.7 days. Comparing two values directly
 * (`now > saved`) is wrong across the wrap, so the values are no use as
 * timestamps.
 * 64-bit: does not wrap; costs 4 more bytes per node on 32-bit CPUs.
 */
#if ORCHARD_TIME_64BIT
typedef uint64_t orchard_time_t;
#else
typedef uint32_t orchard_time_t;
#endif

/** @brief Result of ticking a node. */
enum orchard_status {
	ORCHARD_SUCCESS, /**< The node finished and succeeded */
	ORCHARD_FAILURE, /**< The node finished and failed */
	ORCHARD_RUNNING, /**< The node needs more ticks */
	/** Only reported for nodes that never ran or were halted, leaves must not return it */
	ORCHARD_IDLE,
};

/** @brief Node types, see the tree format page for the JSON names. */
enum orchard_node_type {
	/** Ticks children in order until one fails, resumes the running one */
	ORCHARD_SEQUENCE,
	/** Ticks children in order until one succeeds, resumes the running one */
	ORCHARD_FALLBACK,
	/** Like SEQUENCE, but re-checks earlier children on every tick */
	ORCHARD_REACTIVE_SEQUENCE,
	/** Like FALLBACK, but re-checks earlier children on every tick */
	ORCHARD_REACTIVE_FALLBACK,
	/** Swaps SUCCESS and FAILURE of its only child */
	ORCHARD_INVERT,
	/** RUNNING for `ms` milliseconds, then SUCCESS */
	ORCHARD_WAIT,
	/** User callback (action or condition), resolved by name at load time */
	ORCHARD_LEAF,
	/** User callback run in its own thread, see orchard_worker.h */
	ORCHARD_THREADED,
	/** Writes "value" to the blackboard entry "key", then SUCCESS */
	ORCHARD_SET,
	/** Compares the blackboard entry "key" with "value": SUCCESS or FAILURE */
	ORCHARD_CHECK,
	/** Ticks all children every tick; "success" / "failure" thresholds decide */
	ORCHARD_PARALLEL,
	/** Child 1 decides once, then runs child 2 (SUCCESS) or child 3 (FAILURE) */
	ORCHARD_IF_THEN_ELSE,
	/** Like IF_THEN_ELSE, but re-checks child 1 every tick and switches branch */
	ORCHARD_WHILE_DO_ELSE,
	/** Runs the child picked by the integer entry "key": 0, 1, ..., else the last */
	ORCHARD_SWITCH,
	/** RUNNING passes through, otherwise SUCCESS */
	ORCHARD_FORCE_SUCCESS,
	/** RUNNING passes through, otherwise FAILURE */
	ORCHARD_FORCE_FAILURE,
	/** Runs the child "n" times while it succeeds (-1: forever) */
	ORCHARD_REPEAT,
	/** Runs the child up to "n" times until it succeeds (-1: no limit) */
	ORCHARD_RETRY,
	/** Turns the child's SUCCESS into RUNNING, until it fails */
	ORCHARD_KEEP_RUNNING,
	/** Halts the child and fails after "ms" milliseconds */
	ORCHARD_TIMEOUT,
	/** RUNNING for "ms" milliseconds, then runs the child */
	ORCHARD_DELAY,
	/** Runs the child to completion once, then repeats its result without ticking it */
	ORCHARD_RUN_ONCE,
	/** Holds the demand "resource" while the child runs, see orchard_demand.h */
	ORCHARD_SCOPE,
	/** Renews the lease of the demand "resource", then SUCCESS */
	ORCHARD_RENEW,
	/** SUCCESS */
	ORCHARD_ALWAYS_SUCCESS,
	/** FAILURE */
	ORCHARD_ALWAYS_FAILURE,
	/** Writes "a" op "b" to the entry "out" (two-operand ops), see enum orchard_math_op */
	ORCHARD_MATH2,
	/** Writes op("a") to the entry "out" (one-operand ops); "math" in JSON too */
	ORCHARD_MATH1,
	/** Compares the integers "a" and "b" with "op": SUCCESS or FAILURE */
	ORCHARD_MATH_CONDITION,
};

/** @brief Comparison of a `check` node, its JSON "op". */
enum orchard_check_op {
	ORCHARD_OP_EQ, /**< "==" (the default) */
	ORCHARD_OP_NE, /**< "!=" */
	ORCHARD_OP_LT, /**< "<" */
	ORCHARD_OP_LE, /**< "<=" */
	ORCHARD_OP_GT, /**< ">" */
	ORCHARD_OP_GE, /**< ">=" */
};

/**
 * @brief Operation of a `math` node, its JSON "op" (in quotes). The values are the
 * tree document's codes (protocol specification §5.5): 0..15 take two operands,
 * "a" and "b"; 16..31 take one, "a".
 *
 * The node computes in int32 when both operands and "out" are int or bool, and in
 * float as soon as one of them is a float entry or a float literal, or the op is
 * one of the float-only ops (pow, atan2, hypot, sqrt and the trigonometric,
 * exponential and logarithmic ones). Ints saturate; integer division truncates.
 * The result is written converted to the type of "out" (to an int: rounded to the
 * nearest, saturated). A division or remainder by zero, or a result that is not a
 * finite number, makes the node FAILURE and leaves "out" as it was.
 */
enum orchard_math_op {
	ORCHARD_MATH_ADD = 0,   /**< "+" */
	ORCHARD_MATH_SUB = 1,   /**< "-" */
	ORCHARD_MATH_MUL = 2,   /**< "*" */
	ORCHARD_MATH_DIV = 3,   /**< "/" */
	ORCHARD_MATH_MOD = 4,   /**< "%", the sign of "a" (C fmod) */
	ORCHARD_MATH_MIN = 5,   /**< "min" */
	ORCHARD_MATH_MAX = 6,   /**< "max" */
	ORCHARD_MATH_POW = 7,   /**< "pow", float */
	ORCHARD_MATH_ATAN2 = 8, /**< "atan2": atan2(a, b), float, radians */
	ORCHARD_MATH_HYPOT = 9, /**< "hypot": sqrt(a² + b²), float */
	ORCHARD_MATH_NEG = 16,  /**< "neg": -a */
	ORCHARD_MATH_ABS = 17,  /**< "abs" */
	ORCHARD_MATH_SQRT = 18, /**< "sqrt", float */
	ORCHARD_MATH_SIN = 19,  /**< "sin", float, radians */
	ORCHARD_MATH_COS = 20,  /**< "cos", float */
	ORCHARD_MATH_TAN = 21,  /**< "tan", float */
	ORCHARD_MATH_ASIN = 22, /**< "asin", float */
	ORCHARD_MATH_ACOS = 23, /**< "acos", float */
	ORCHARD_MATH_ATAN = 24, /**< "atan", float */
	ORCHARD_MATH_EXP = 25,  /**< "exp", float */
	ORCHARD_MATH_LN = 26,   /**< "ln", float */
	ORCHARD_MATH_LOG10 = 27, /**< "log10", float */
	ORCHARD_MATH_FLOOR = 28, /**< "floor" (ints are left as they are) */
	ORCHARD_MATH_CEIL = 29,  /**< "ceil" */
	ORCHARD_MATH_ROUND = 30, /**< "round", halves away from zero */
};

/** @brief First one-operand op of enum orchard_math_op */
#define ORCHARD_MATH_UNARY 16

/**
 * @brief Leaf callback.
 *
 * Parameters:
 * - `user`: the `user` pointer given to orchard_init().
 * - `arg`: the node's "arg" value from the tree file.
 * - `state`: per-node scratch storage, zeroed whenever the node starts (first
 *   tick, after it finished, or after it was halted by a reactive parent).
 *
 * Returns ORCHARD_SUCCESS, ORCHARD_FAILURE or ORCHARD_RUNNING.
 */
typedef enum orchard_status (*orchard_leaf_fn)(void *user, int32_t arg, uint32_t *state);

/**
 * @brief Per-node init hook, run for every node of the leaf when a tree is loaded.
 *
 * Runs in the loading thread, before the first tick, so it may block (open a
 * device, run a handshake). `*ctx` starts NULL; whatever the hook stores there
 * is the node's context, for the leaf (orchard_leaf_ctx()), the run function
 * of a threaded leaf (orchard_worker_ctx()) and the deinit hook.
 *
 * Parameters: `user` as for leaves, `arg` the node's arg (an entry's current
 * value if bound), `ctx` the node's context.
 *
 * @return 0, or a negative value: the load fails ("leaf init failed"), and the
 *         nodes initialized so far are deinitialized.
 */
typedef int (*orchard_node_init_fn)(void *user, int32_t arg, void **ctx);

/** @brief Per-node deinit hook, run when the tree is replaced or cleared. */
typedef void (*orchard_node_deinit_fn)(void *user, void *ctx);

/** @brief Most parameters of one leaf, see struct orchard_param_def */
#define ORCHARD_PARAMS_MAX 6

/**
 * @brief A leaf parameter: an integer in port after the leaf's "arg".
 *
 * A tree sets it per node, by name: `"period": 2000` or `"period":
 * "{fade_ms}"` in JSON, a port of the leaf model in a CBOR tree. A node that
 * does not set it gets `def`. The leaf reads it with orchard_leaf_param() or,
 * threaded, orchard_worker_param(). The catalog lists the parameters as the
 * leaf's in ports after "arg", with the same names, in the same order, and
 * with `def` as their default if they have one (orchard_catalog_check()).
 */
struct orchard_param_def {
	const char *name; /**< Key in the tree file, port name in the catalog */
	int32_t def;      /**< Value for nodes that do not set it, raw (ORCHARD_Q() if fixed-point) */
	/**
	 * 0: an integer. 1..30: a fixed-point number with that many fraction bits
	 * (Q format): the leaf reads `value * 2^frac_bits` with orchard_leaf_param(),
	 * or the value itself with orchard_leaf_param_float(). The tree file writes
	 * the value (`"gain": 0.25`); blackboard entries and the parameter vector
	 * are converted. Rounded to the nearest, saturated.
	 */
	uint8_t frac_bits;
};

/**
 * @brief Raw value of `x` in fixed point with `q` fraction bits, for
 * orchard_param_def::def. A constant expression: `ORCHARD_Q(0.25, 16)`.
 */
#define ORCHARD_Q(x, q) ((int32_t)((x) * (double)(1L << (q)) + ((x) < 0 ? -0.5 : 0.5)))

/** @brief Most fraction bits of a fixed-point leaf parameter */
#define ORCHARD_Q_MAX 30

/** @brief Integer leaf parameter `name`, `def` for nodes that do not set it. */
#define ORCHARD_PARAM(name, def) {(name), (def), 0}

/**
 * @brief Fixed-point leaf parameter `name` with `q` fraction bits, the real
 * number `value` (a constant) for nodes that do not set it.
 */
#define ORCHARD_PARAM_Q(name, value, q) {(name), ORCHARD_Q((value), (q)), (q)}

/**
 * @brief Entry of the table that maps leaf names in the tree file to callbacks.
 *
 * Write entries with ORCHARD_LEAF(), ORCHARD_LEAF_HOOKS() or ORCHARD_LEAF_PARAMS().
 */
struct orchard_leaf_def {
	const char *name;              /**< Name used in the tree file's "name" key */
	orchard_leaf_fn fn;            /**< Callback run when the leaf is ticked */
	orchard_node_init_fn init;     /**< Per node, at load; may be NULL */
	orchard_node_deinit_fn deinit; /**< Per node, at clear; may be NULL */
	/** Parameters after "arg", NULL if none; at most #ORCHARD_PARAMS_MAX */
	const struct orchard_param_def *params;
	size_t num_params; /**< Entries in `params` */
};

/** @brief Table entry for a leaf without hooks. */
#define ORCHARD_LEAF(name, fn) {(name), (fn), NULL, NULL, NULL, 0}
/** @brief Table entry for a leaf with per-node init and deinit hooks (may be NULL). */
#define ORCHARD_LEAF_HOOKS(name, fn, init, deinit) {(name), (fn), (init), (deinit), NULL, 0}
/**
 * @brief Table entry for a leaf with parameters, and hooks (may be NULL).
 *
 * `params` is an array of struct orchard_param_def (not a pointer):
 *
 * @code{.c}
 * static const struct orchard_param_def fade_params[] = {
 *	ORCHARD_PARAM("max", 100), ORCHARD_PARAM("period", 2000), ORCHARD_PARAM_Q("gamma", 2.2, 16)};
 *
 * ORCHARD_LEAF_PARAMS("fade", NULL, fade_node_init, NULL, fade_params)
 * @endcode
 */
#define ORCHARD_LEAF_PARAMS(name, fn, init, deinit, params)                                        \
	{(name), (fn), (init), (deinit), (params), sizeof(params) / sizeof((params)[0])}

struct orchard_node;
struct orchard_tree;
struct orchard_worker;
struct orchard_blackboard;

/**
 * @brief Body of a threaded leaf, run in the leaf's worker thread.
 *
 * Parameters:
 * - `user`: the `user` pointer given to orchard_init().
 * - `arg`: the node's "arg" value from the tree file.
 * - `worker`: the thread running it, for orchard_worker_stopping() and
 *   orchard_worker_sleep().
 *
 * Returns ORCHARD_SUCCESS or ORCHARD_FAILURE when the work is done; the node
 * reports ORCHARD_RUNNING until then. When the node is halted, the function
 * is asked to stop (orchard_worker_stopping() turns true) and what it
 * returns is discarded.
 */
typedef enum orchard_status (*orchard_thread_fn)(void *user, int32_t arg,
						 struct orchard_worker *worker);

/**
 * @brief Init callback of a threaded leaf, run once by orchard_init_leaves().
 *
 * Once per leaf, unlike the per-node hooks in its `leaf` entry.
 *
 * @return 0 on success, a negative value on error: the leaf then fails when ticked.
 */
typedef int (*orchard_init_fn)(void *user);

/**
 * @brief Entry of the table of threaded leaves, given to orchard_init_leaves().
 *
 * @code{.c}
 * ORCHARD_WORKER_DEFINE(fade_worker, 1024, 7);
 *
 * static const struct orchard_thread_def threaded[] = {
 *	{ORCHARD_LEAF("fade", NULL), fade_run, fade_init, &fade_worker, 1},
 * };
 * @endcode
 */
struct orchard_thread_def {
	/** `name` is used in the tree file's "name" key, `fn` is unused (NULL), per-node hooks apply */
	struct orchard_leaf_def leaf;
	orchard_thread_fn run; /**< Runs in `worker`'s thread when the node starts */
	orchard_init_fn init;  /**< Run once by orchard_init_leaves(), may be NULL */
	/**
	 * Thread of this leaf, ORCHARD_WORKER_DEFINE(); or the first of
	 * `num_workers`, ORCHARD_WORKERS_DEFINE()
	 */
	struct orchard_worker *worker;
	/**
	 * Workers in `worker`: how many nodes of this leaf run at the same time,
	 * under a parallel node. 0 is 1. At most #ORCHARD_WORKERS_MAX.
	 */
	size_t num_workers;
};

/** @brief Hooks of the threaded leaves, set by orchard_init_leaves(). Internal. */
struct orchard_thread_ops {
	/** Tick a threaded node, `arg` is its argument for this tick */
	enum orchard_status (*tick)(struct orchard_tree *tree, struct orchard_node *node,
				    int32_t arg);
	/** Ask the worker of a RUNNING threaded node to stop */
	void (*halt)(struct orchard_node *node);
};

/**
 * @name Node flags
 * Bits of orchard_node::flags.
 * @{
 */
#define ORCHARD_FLAG_TICKED 0x01U    /**< ticked during the last orchard_tick() */
#define ORCHARD_FLAG_CONDITION 0x02U /**< leaf written as "condition" (else "action") */
/** `arg` is a blackboard slot: the node uses the entry's value, see orchard_blackboard.h */
#define ORCHARD_FLAG_ARG_BB 0x04U
#define ORCHARD_FLAG_INIT 0x08U      /**< the leaf's init hook ran for this node */
/**
 * Nodes with an "arg" / "ms" / "n" / "value" (not math): `arg` is an index in
 * the parameter vector, see #ORCHARD_PVEC
 */
#define ORCHARD_FLAG_ARG_PV 0x80U
#define ORCHARD_FLAG_OP_SHIFT 4U    /**< check nodes: enum orchard_check_op in bits 4..6 */
#define ORCHARD_FLAG_OP_MASK 0x70U  /**< check nodes: bits of the op */
#define ORCHARD_FLAG_DONE 0x10U     /**< run_once: the child finished */
#define ORCHARD_FLAG_PASSED 0x20U   /**< run_once: ... with SUCCESS */
/** math, math_condition: the second operand (in `ctx`) is a blackboard slot */
#define ORCHARD_FLAG_ARG2_BB 0x02U
/** math: computes in float; the literal operands hold float bits */
#define ORCHARD_FLAG_FLOAT 0x08U
#define ORCHARD_FLAG_MATH_OP_SHIFT 4U /**< math: the op in bits 4..7, minus 16 for ORCHARD_MATH1 */
#define ORCHARD_FLAG_MATH_OP_MASK 0xF0U
/** @} */

/**
 * @brief Value of one leaf parameter of one node, in the storage given to
 * orchard_set_params(). Kept sorted by node, then parameter.
 */
struct orchard_param {
	int32_t value; /**< literal (raw, scaled if fixed-point), slot or vector index, see `src` */
	uint16_t node; /**< pool index of the leaf node */
	uint8_t index; /**< parameter, index in the leaf's `params` */
	uint8_t src;   /**< what `value` is: ORCHARD_PARAM_LITERAL, _ENTRY or _PVEC */
};

/** @name Sources of a leaf parameter, orchard_param::src
 * @{
 */
#define ORCHARD_PARAM_LITERAL 0U /**< a literal */
#define ORCHARD_PARAM_ENTRY 1U   /**< a blackboard slot */
#define ORCHARD_PARAM_PVEC 2U    /**< an index in the parameter vector */
/** @} */

/** @brief Types of a parameter vector entry, orchard_pv::type */
enum orchard_pv_type {
	ORCHARD_PV_INT,   /**< `v.i` */
	ORCHARD_PV_FLOAT, /**< `v.f` */
};

/**
 * @brief One entry of the parameter vector, see #ORCHARD_PVEC.
 *
 * A node reading an int gets a float rounded to the nearest (halves away
 * from zero) and saturated; NaN reads 0.
 */
struct orchard_pv {
	union {
		int32_t i;
		float f;
	} v;
	uint8_t type; /**< enum orchard_pv_type */
};

struct orchard_trace_rec;
struct orchard_node_stats;

/** @brief One node of a loaded tree, allocated from the tree's pool. */
struct orchard_node {
	struct orchard_node *child; /**< first child */
	struct orchard_node *next;  /**< next sibling */
	struct orchard_node *cur;   /**< composites: child that returned RUNNING */
	/** leaves: resolved callback; threaded: the orchard_thread_def's `leaf` */
	const struct orchard_leaf_def *leaf;
	/**
	 * leaves: per-node context, set by the leaf's init hook; math and
	 * math_condition: the second operand (int32 stored as an intptr_t)
	 */
	void *ctx;
	/**
	 * Leaf argument, wait / timeout / delay ms, repeat / retry count, set /
	 * check value, or a blackboard slot with ORCHARD_FLAG_ARG_BB; parallel:
	 * success threshold (low 16 bits) and failure threshold (high 16 bits)
	 */
	int32_t arg;
	/**
	 * Leaf scratch, start time (low 32 bits) of wait / timeout / delay, threaded
	 * job number, repeat / retry count, parallel: children done (bit mask)
	 */
	uint32_t state;
#if ORCHARD_TIME_64BIT
	uint32_t state_hi; /**< wait start time, high 32 bits */
#endif
	uint8_t type;   /**< enum orchard_node_type */
	uint8_t status; /**< enum orchard_status of the last tick, ORCHARD_IDLE if none */
	uint8_t flags;  /**< ORCHARD_FLAG_* */
	/**
	 * Blackboard slot + 1, 0 for none: the "key" of set, check and switch,
	 * the "out" entry of leaves, the "resource" of scope and renew. Fits in
	 * padding.
	 */
	uint8_t slot;
};

/** @brief A behavior tree and the resources it uses. Set up with orchard_init(). */
struct orchard_tree {
	struct orchard_node *pool; /**< node storage owned by the caller */
	size_t pool_size;          /**< number of nodes in `pool` */
	size_t used;               /**< nodes in use by the loaded tree */
	struct orchard_node *root; /**< root node, NULL if no tree is loaded */
	const struct orchard_leaf_def *leaves; /**< named leaf callbacks */
	size_t num_leaves;                     /**< entries in `leaves` */
	void *user; /**< passed to every leaf callback */
	orchard_time_t (*now_ms)(void); /**< monotonic clock used by wait nodes */
	uint32_t ticks; /**< orchard_tick() calls since the tree was loaded */
	uint32_t gen;   /**< incremented whenever the tree is replaced or cleared */
	const struct orchard_thread_def *threaded; /**< set by orchard_init_leaves() */
	size_t num_threaded;                       /**< entries in `threaded` */
	const struct orchard_thread_ops *threads;  /**< set by orchard_init_leaves() */
	struct orchard_blackboard *bb; /**< set by orchard_set_blackboard(), may be NULL */
	struct orchard_param *params;  /**< set by orchard_set_params(), may be NULL */
	size_t params_size;            /**< entries in `params` */
	size_t num_params;             /**< entries the loaded tree uses */
	/** The leaf whose callback or init hook runs, for orchard_leaf_param() */
	const struct orchard_node *leaf_node;
	/*
	 * Deterministic execution: the members below are set by the functions
	 * that use them and start at zero (orchard_init()).
	 */
	orchard_time_t now; /**< time of the current tick, orchard_now() */
	uint32_t step_ms;   /**< orchard_set_fixed_step(), 0: read `now_ms` */
	uint32_t seed;      /**< orchard_seed() */
	uint32_t rng[4];    /**< xoshiro128** state, see orchard_rand() */
#if ORCHARD_PVEC
	struct orchard_pv *pvec; /**< orchard_set_pvec(), may be NULL */
	size_t pvec_size;        /**< entries in `pvec` */
	size_t pvec_need;        /**< highest "$pN" of the loaded tree, plus 1 */
#endif
#if ORCHARD_NODE_IDS
	uint32_t *ids;   /**< orchard_set_node_ids(), may be NULL */
	size_t ids_size; /**< entries in `ids` */
#endif
#if ORCHARD_TRACE
	struct orchard_trace_rec *trace; /**< orchard_set_trace(), may be NULL */
	size_t trace_size;               /**< entries in `trace` */
	size_t trace_head;               /**< next entry written */
	size_t trace_count;              /**< entries not read yet */
	uint32_t trace_dropped;          /**< entries overwritten before being read */
	uint8_t trace_mode;              /**< enum orchard_trace_mode */
#endif
#if ORCHARD_STATS
	struct orchard_node_stats *stats; /**< orchard_set_stats(), may be NULL */
	size_t stats_size;                /**< entries in `stats` */
	orchard_time_t last_now;          /**< time of the previous tick */
#endif
};

/**
 * @brief Prepare a tree for loading.
 *
 * @param tree       Tree to initialize.
 * @param pool       Storage for the tree's nodes.
 * @param pool_size  Number of nodes in `pool`.
 * @param leaves     Table of named callbacks used by action and condition nodes.
 * @param num_leaves Number of entries in `leaves`.
 * @param user       Passed to every leaf callback.
 * @param now_ms     Monotonic clock used by wait nodes, orchard_port_now_ms()
 *                   from orchard_port.h on supported platforms. A 32-bit clock
 *                   may wrap around (see orchard_time_t).
 */
void orchard_init(struct orchard_tree *tree, struct orchard_node *pool, size_t pool_size,
		  const struct orchard_leaf_def *leaves, size_t num_leaves, void *user,
		  orchard_time_t (*now_ms)(void));

/**
 * @brief Drop the current tree, returning all nodes to the pool.
 *
 * Halts the tree first, so running threaded leaves are asked to stop.
 */
void orchard_clear(struct orchard_tree *tree);

/**
 * @brief Tick the whole tree once.
 *
 * @return Status of the root node, ORCHARD_FAILURE if no tree is loaded.
 */
enum orchard_status orchard_tick(struct orchard_tree *tree);

/**
 * @brief Stop a running tree: every node starts over on the next tick.
 *
 * Running threaded leaves are asked to stop; this does not wait for them.
 */
void orchard_halt(struct orchard_tree *tree);

/**
 * @brief Run the per-node init hooks of the loaded tree's leaves.
 *
 * The loaders call this after building a tree; call it only when filling the
 * pool by hand. On failure the nodes initialized so far are deinitialized.
 *
 * @return 0, or the failing hook's value; `*err_name` (may be NULL) is the leaf's name.
 */
int orchard_init_nodes(struct orchard_tree *tree, const char **err_name);

/**
 * @brief Give the tree storage for leaf parameters.
 *
 * One entry per parameter a node of the tree sets (parameters left to their
 * default take none). Without storage, or when it is full, a tree that sets
 * parameters fails to load. Call after orchard_init(), before loading.
 */
void orchard_set_params(struct orchard_tree *tree, struct orchard_param *params, size_t n);

/**
 * @brief Parameter `i` of a leaf node: the literal the tree set, the current
 * value of the blackboard entry it bound, or the leaf's default.
 *
 * @return The value, 0 if the leaf has no parameter `i`.
 */
int32_t orchard_node_param(const struct orchard_tree *tree, const struct orchard_node *node,
			   size_t i);

/**
 * @brief Parameter `i` of the leaf being ticked, or whose per-node init hook runs.
 *
 * Only from a leaf callback or init hook, in the thread that ticks or loads
 * the tree; threaded leaves use orchard_worker_param().
 *
 * @return As orchard_node_param(); 0 outside a leaf.
 */
int32_t orchard_leaf_param(const struct orchard_tree *tree, size_t i);

/**
 * @brief Parameter `i` of a leaf node as a real number: orchard_node_param()
 * divided by 2^frac_bits (see orchard_param_def::frac_bits).
 */
float orchard_node_param_float(const struct orchard_tree *tree, const struct orchard_node *node,
			       size_t i);

/** @brief Parameter `i` of the leaf being ticked as a real number, as orchard_leaf_param(). */
float orchard_leaf_param_float(const struct orchard_tree *tree, size_t i);

/**
 * @name Deterministic execution
 *
 * Same tree, same parameter vector, same seed, same leaf inputs: same
 * episode, on any target. For that, leaves read time with orchard_now() and
 * randomness with orchard_rand(), never from the OS. The tree's own nodes
 * read the clock once per tick. Threaded leaves and demand leases run on the
 * OS clock and threads, so they are not deterministic.
 * @{
 */

/**
 * @brief Time of the current tick: read once per orchard_tick(), or the fixed
 * step times the tick number. Before the first tick, the time of the load.
 */
static inline orchard_time_t orchard_now(const struct orchard_tree *tree)
{
	return tree->now;
}

/**
 * @brief Tick on a fixed step instead of the clock: tick k (0 for the first
 * after loading or orchard_restart()) is at `k * step_ms`. 0 goes back to the clock.
 */
void orchard_set_fixed_step(struct orchard_tree *tree, uint32_t step_ms);

/**
 * @brief Seed the tree's random numbers. The sequence starts over from the
 * seed whenever a tree is loaded or cleared, and on orchard_restart().
 *
 * The generator is xoshiro128**, its state the next four outputs of
 * splitmix32 started at `seed` (docs: Determinism), so other implementations
 * (a simulator in Python or the browser) can reproduce the stream.
 */
void orchard_seed(struct orchard_tree *tree, uint32_t seed);

/** @brief Next 32 random bits from the tree's generator. */
uint32_t orchard_rand(struct orchard_tree *tree);

/** @brief A random integer in [0, n), without bias; 0 if n is 0. */
uint32_t orchard_rand_below(struct orchard_tree *tree, uint32_t n);

/** @brief A random float in [0, 1), 24 bits. */
float orchard_rand_float(struct orchard_tree *tree);

/**
 * @brief Start a new episode with the loaded tree, as if it had just been loaded.
 *
 * Halts the tree, then resets every node (run_once included), the tick
 * count, the fixed-step time and the random numbers. Leaf contexts made by
 * init hooks, the blackboard, the trace ring and the stats are kept.
 */
void orchard_restart(struct orchard_tree *tree);
/** @} */

#if ORCHARD_PVEC
/**
 * @name Parameter vector
 * See #ORCHARD_PVEC. The application owns the storage and may change entries
 * between ticks; nodes read them when ticked.
 * @{
 */

/**
 * @brief Give the tree its parameter vector. A tree loaded afterwards may use
 * "$p0" to "$p<n-1>". Call before loading; `pv` is not cleared.
 */
void orchard_set_pvec(struct orchard_tree *tree, struct orchard_pv *pv, size_t n);

/** @brief Entries the loaded tree reads: its highest "$pN" plus 1, 0 if none. */
static inline size_t orchard_pvec_need(const struct orchard_tree *tree)
{
	return tree->pvec_need;
}

/** @brief Set entry `i` to an int. @return 0, -1 if out of range. */
int orchard_pvec_set_int(struct orchard_tree *tree, size_t i, int32_t v);

/** @brief Set entry `i` to a float. @return 0, -1 if out of range. */
int orchard_pvec_set_float(struct orchard_tree *tree, size_t i, float v);

/** @brief Entry `i` as an int (a float rounded and saturated), 0 if out of range. */
int32_t orchard_pvec_int(const struct orchard_tree *tree, size_t i);

/** @brief Entry `i` as a float, 0 if out of range. */
float orchard_pvec_float(const struct orchard_tree *tree, size_t i);
/** @} */
#endif

/**
 * @brief Per-node context of the leaf being ticked, from its `state` argument.
 *
 * `state` points into the node, so it identifies it.
 */
static inline void *orchard_leaf_ctx(uint32_t *state)
{
	return ((struct orchard_node *)(void *)((char *)state -
						offsetof(struct orchard_node, state)))->ctx;
}

/** @brief Number of nodes in use. */
static inline size_t orchard_node_count(const struct orchard_tree *tree)
{
	return tree->used;
}

/** @brief Status of the node's last tick, ORCHARD_IDLE if it never ran or was halted. */
static inline enum orchard_status orchard_node_status(const struct orchard_node *node)
{
	return (enum orchard_status)node->status;
}

/** @brief Whether the node was ticked during the last orchard_tick(). */
static inline bool orchard_node_ticked(const struct orchard_node *node)
{
	return (node->flags & ORCHARD_FLAG_TICKED) != 0U;
}

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_H_ */
