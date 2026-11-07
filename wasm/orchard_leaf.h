/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief Write an orchard leaf in C and compile it to WebAssembly.
 *
 * The device loads `.wasm` files from its leaves directory (`/lfs1/leaves` in
 * app/basic) with WAMR, and adds each one to its catalog as a new leaf type
 * (protocol specification §4.5). One file is one leaf:
 *
 * @code{.c}
 * #include "orchard_leaf.h"
 *
 * // RUNNING for "n" ticks, then SUCCESS; writes the ticks so far to "out"
 * static enum orchard_status count(int32_t arg, uint32_t *state)
 * {
 *	*state += 1;
 *	orchard_out_int((int32_t)*state);
 *	return *state >= (uint32_t)orchard_param(0) ? ORCHARD_SUCCESS : ORCHARD_RUNNING;
 * }
 *
 * ORCHARD_LEAF_DEFINE(1000, "count", ORCHARD_ACTION, "Counts ticks up to n.", count,
 *		       ORCHARD_ARG(ORCHARD_DEFAULT(0)),
 *		       ORCHARD_PARAM("n", ORCHARD_DEFAULT(10), ORCHARD_RANGE(1, 1000)),
 *		       ORCHARD_OUT(ORCHARD_DOC("ticks so far")));
 * @endcode
 *
 * Compile (clang 16 or later, no C library):
 *
 *     clang --target=wasm32 -mcpu=mvp -mbulk-memory -msign-ext -O2 -nostdlib \
 *           -Wl,--no-entry -Wl,--strip-all -Wl,--export=__heap_base \
 *           -Wl,--export=__data_end -z stack-size=1024 -o count.wasm count.c
 *
 * The callback has the signature of a C leaf (orchard.h): `arg` is the node's
 * argument (a blackboard entry's value if the tree binds it), `state` is the
 * node's 32-bit scratch, zeroed when the node starts. Global variables are
 * shared by every node of the leaf: keep per-node data in `state`.
 *
 * Rules the device checks when it loads the file:
 * - `id` is 0 to 65535 and `name` is [a-z0-9_], at most 23 characters; neither
 *   may be used by another leaf of the firmware or another file;
 * - `kind` is ORCHARD_ACTION or ORCHARD_CONDITION (threaded leaves stay in C);
 * - ports: the first is the argument (ORCHARD_ARG), then up to 6 parameters
 *   (ORCHARD_PARAM, ORCHARD_PARAM_BOOL) and at most one ORCHARD_OUT, 8 in all.
 *   Parameter `i` is read with orchard_param(i), in declaration order;
 * - a tick runs at most a fixed number of instructions (Kconfig
 *   CONFIG_ORCHARD_WASM_INSTRUCTION_LIMIT): a leaf that loops forever fails
 *   instead of stopping the tree. Do not wait inside a tick, return
 *   ORCHARD_RUNNING and look again on the next one.
 */

#ifndef ORCHARD_LEAF_H_
#define ORCHARD_LEAF_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Result of a tick, as in orchard.h */
enum orchard_status {
	ORCHARD_SUCCESS = 0,
	ORCHARD_FAILURE = 1,
	ORCHARD_RUNNING = 2,
};

/** @name Leaf kinds (catalog leaf-model kind) @{ */
#define ORCHARD_ACTION    0
#define ORCHARD_CONDITION 1
/** @} */

/** @name Port directions and types (catalog port-model) @{ */
#define ORCHARD_DIR_IN  0
#define ORCHARD_DIR_OUT 1
#define ORCHARD_TYPE_INT    0
#define ORCHARD_TYPE_FLOAT  1
#define ORCHARD_TYPE_BOOL   2
#define ORCHARD_TYPE_SCALAR 5
#define ORCHARD_BIND_LITERAL 1
#define ORCHARD_BIND_REF     2
/** @} */

/** @brief Layout version of struct orchard_leaf_info */
#define ORCHARD_LEAF_INFO_VERSION 1
/** @brief Most ports of a leaf */
#define ORCHARD_LEAF_MAX_PORTS 8

/**
 * @brief One port, as the device reads it from the module's memory.
 * Fixed layout: the device decodes it byte by byte (little-endian).
 */
struct orchard_leaf_port {
	char name[16];       /**< NUL-terminated */
	char unit[8];        /**< for display, e.g. "ms" */
	char doc[32];        /**< one line */
	uint8_t dir;         /**< ORCHARD_DIR_* */
	uint8_t type;        /**< ORCHARD_TYPE_* */
	uint8_t bind;        /**< ORCHARD_BIND_* bits */
	uint8_t has_default; /**< `def` is set */
	uint8_t has_min;     /**< `min` is set */
	uint8_t has_max;     /**< `max` is set */
	uint8_t has_hw;      /**< `hw` is set */
	uint8_t reserved;
	int32_t def;         /**< default value (bool: 0 or 1) */
	int32_t min;         /**< inclusive */
	int32_t max;         /**< inclusive */
	int32_t hw;          /**< catalog hardware group the value indexes */
};

/** @brief The leaf's model, returned by the export `orchard_leaf_info`. */
struct orchard_leaf_info {
	char magic[4];       /**< "OWL1" */
	uint16_t version;    /**< ORCHARD_LEAF_INFO_VERSION */
	uint16_t id;         /**< stable leaf id, catalog rules */
	uint8_t kind;        /**< ORCHARD_ACTION or ORCHARD_CONDITION */
	uint8_t num_ports;   /**< entries used in `ports` */
	uint8_t reserved[2];
	char name[24];       /**< NUL-terminated, [a-z0-9_] */
	char doc[96];        /**< one paragraph */
	struct orchard_leaf_port ports[ORCHARD_LEAF_MAX_PORTS];
};

/** @name Port constraints, inside ORCHARD_ARG(), ORCHARD_PARAM() and ORCHARD_OUT() @{ */
#define ORCHARD_DEFAULT(v)     .has_default = 1, .def = (v)
#define ORCHARD_RANGE(lo, hi)  .has_min = 1, .min = (lo), .has_max = 1, .max = (hi)
#define ORCHARD_MIN(lo)        .has_min = 1, .min = (lo)
#define ORCHARD_MAX(hi)        .has_max = 1, .max = (hi)
/** The value is an index in hardware group `g` of the catalog (an LED, a button) */
#define ORCHARD_HW(g)          .has_hw = 1, .hw = (g)
#define ORCHARD_UNIT(u)        .unit = u
#define ORCHARD_DOC(d)         .doc = d
/** @} */

/** @brief The leaf's argument: int, literal or entry. Always the first port. */
#define ORCHARD_ARG(...)                                                                           \
	{.name = "arg", .dir = ORCHARD_DIR_IN, .type = ORCHARD_TYPE_INT,                          \
	 .bind = ORCHARD_BIND_LITERAL | ORCHARD_BIND_REF, __VA_ARGS__}
/** @brief An int parameter, literal or entry. orchard_param(i) reads it. */
#define ORCHARD_PARAM(nm, ...)                                                                     \
	{.name = nm, .dir = ORCHARD_DIR_IN, .type = ORCHARD_TYPE_INT,                             \
	 .bind = ORCHARD_BIND_LITERAL | ORCHARD_BIND_REF, __VA_ARGS__}
/** @brief A bool parameter (default as 0 or 1) */
#define ORCHARD_PARAM_BOOL(nm, ...)                                                                \
	{.name = nm, .dir = ORCHARD_DIR_IN, .type = ORCHARD_TYPE_BOOL,                            \
	 .bind = ORCHARD_BIND_LITERAL | ORCHARD_BIND_REF, __VA_ARGS__}
/** @brief The output: a blackboard entry the tree binds, written with orchard_out_*() */
#define ORCHARD_OUT(...)                                                                           \
	{.name = "out", .dir = ORCHARD_DIR_OUT, .type = ORCHARD_TYPE_SCALAR,                      \
	 .bind = ORCHARD_BIND_REF, __VA_ARGS__}

/**
 * @brief Define the leaf: its model, and the exports the device calls.
 * @param id_   stable id, 0 to 65535
 * @param name_ name, as trees and the editor use it
 * @param kind_ ORCHARD_ACTION or ORCHARD_CONDITION
 * @param doc_  documentation shown by the editor
 * @param fn_   enum orchard_status fn(int32_t arg, uint32_t *state)
 * @param ...   ports: ORCHARD_ARG(), then ORCHARD_PARAM() and ORCHARD_OUT()
 */
#define ORCHARD_LEAF_DEFINE(id_, name_, kind_, doc_, fn_, ...)                                     \
	static const struct orchard_leaf_info orchard_leaf_info_ = {                               \
		.magic = {'O', 'W', 'L', '1'},                                                     \
		.version = ORCHARD_LEAF_INFO_VERSION,                                              \
		.id = (id_),                                                                       \
		.kind = (kind_),                                                                   \
		.num_ports = sizeof((struct orchard_leaf_port[]){__VA_ARGS__}) /                   \
			     sizeof(struct orchard_leaf_port),                                     \
		.name = name_,                                                                     \
		.doc = doc_,                                                                       \
		.ports = {__VA_ARGS__},                                                            \
	};                                                                                         \
	__attribute__((export_name("orchard_leaf_info"))) const struct orchard_leaf_info *         \
	orchard_leaf_info(void)                                                                    \
	{                                                                                          \
		return &orchard_leaf_info_;                                                        \
	}                                                                                          \
	/* Status in the low 32 bits, the node's new state in the high 32 bits */                \
	__attribute__((export_name("orchard_tick"))) int64_t orchard_tick(int32_t arg,           \
									   int32_t state)         \
	{                                                                                          \
		uint32_t s = (uint32_t)state;                                                      \
		enum orchard_status r = fn_(arg, &s);                                              \
		return (int64_t)(((uint64_t)s << 32) | (uint32_t)r);                               \
	}

/** @name Functions of the device (import module "orchard") @{ */
#define ORCHARD_IMPORT_(n) __attribute__((import_module("orchard"), import_name(n)))

/** @brief Parameter `i` of the node being ticked: the tree's value, or the port's default */
ORCHARD_IMPORT_("param") int32_t orchard_param(int32_t i);
/** @brief Milliseconds since boot (wraps around after 49.7 days) */
ORCHARD_IMPORT_("now_ms") uint32_t orchard_now_ms(void);
/** @brief Print a line on the device console */
ORCHARD_IMPORT_("log") void orchard_log(const char *msg);
/** @brief Write the node's "out" entry, if the tree binds one */
ORCHARD_IMPORT_("out_int") void orchard_out_int(int32_t v);
ORCHARD_IMPORT_("out_bool") void orchard_out_bool(int32_t v);
ORCHARD_IMPORT_("out_float") void orchard_out_float(float v);
/**
 * @brief Read item `item` of hardware group `group` of the catalog (a button: 1
 * pressed). What a value means is up to the application; negative if the
 * application does not support it.
 */
ORCHARD_IMPORT_("hw_get") int32_t orchard_hw_get(int32_t group, int32_t item);
/** @brief Set item `item` of hardware group `group` (an LED: 0 off, 1 on). 0 or negative. */
ORCHARD_IMPORT_("hw_set") int32_t orchard_hw_set(int32_t group, int32_t item, int32_t value);
/** @} */

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_LEAF_H_ */
