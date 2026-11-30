/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief Write an orchard leaf in C or C++ and compile it to WebAssembly.
 *
 * The device loads `.wasm` files from its leaves directory (`/lfs1/leaves` in
 * app/basic) with WAMR, and adds each one to its catalog as a new leaf type
 * (protocol specification §4.5). One file is one leaf:
 *
 * @code{.c}
 * #include "orchard_leaf.h"
 *
 * // RUNNING for "ticks" ticks, then SUCCESS; writes the ticks so far to "out"
 * static enum orchard_status count(int32_t arg, uint32_t *state)
 * {
 *	*state += 1;
 *	orchard_out_int((int32_t)*state);
 *	return *state >= (uint32_t)orchard_param(0) ? ORCHARD_SUCCESS : ORCHARD_RUNNING;
 * }
 *
 * ORCHARD_LEAF_DEFINE(1000, "count", ORCHARD_ACTION, "Counts ticks.", count,
 *		       ORCHARD_ARG(ORCHARD_DEFAULT(0)),
 *		       ORCHARD_PARAM("ticks", ORCHARD_DEFAULT(10), ORCHARD_RANGE(1, 1000)),
 *		       ORCHARD_OUT(ORCHARD_DOC("ticks so far")));
 * @endcode
 *
 * Compile (clang 16 or later, no C library):
 *
 *     clang --target=wasm32 -mcpu=mvp -mbulk-memory -msign-ext -O2 -nostdlib \
 *           -Wl,--no-entry -Wl,--strip-all -Wl,--export=__heap_base \
 *           -Wl,--export=__data_end -z stack-size=1024 -o count.wasm count.c
 *
 * C++ (C++20, clang++ with -fno-exceptions -fno-rtti -fno-threadsafe-statics) uses the
 * same macros: the model is built at compile time by constexpr functions instead of C
 * initializers. There is no C++ library at run time: no new, exceptions or RTTI, but
 * classes, templates, constexpr and lambdas. Constructors of global objects run when the
 * device first calls orchard_leaf_info.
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

/*
 * One source, two builds: a WebAssembly module (clang --target=wasm32, for the interpreter
 * or wamrc), or machine code for the firmware's CPU, a Zephyr loadable extension built with
 * the firmware's LLEXT flags (LL_EXTENSION_BUILD; orchard_llext_leaf() in CMake). In an
 * extension the device functions are the firmware's (EXPORT_SYMBOL), the leaf exports its
 * two functions with LL_EXTENSION_SYMBOL, and llext_bringup() runs C++ constructors.
 */
#if defined(__wasm__)
#define ORCHARD_EXPORT_(n) __attribute__((export_name(n)))
#define ORCHARD_IMPORT_(n) __attribute__((import_module("orchard"), import_name(n)))
#define ORCHARD_CALL_CTORS_() __wasm_call_ctors()
#define ORCHARD_EXPORT_SYMBOLS_ typedef int orchard_leaf_exports_;
#else
#define ORCHARD_EXPORT_(n)
#define ORCHARD_IMPORT_(n)
#define ORCHARD_CALL_CTORS_() ((void)0)
#if defined(LL_EXTENSION_BUILD)
#include <zephyr/llext/symbol.h>
#define ORCHARD_EXPORT_SYMBOLS_                                                                    \
	LL_EXTENSION_SYMBOL(orchard_leaf_info);                                                    \
	LL_EXTENSION_SYMBOL(orchard_tick);
#else
#define ORCHARD_EXPORT_SYMBOLS_ typedef int orchard_leaf_exports_;
#endif
#endif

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

#ifndef __cplusplus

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
	ORCHARD_EXPORT_("orchard_leaf_info") const struct orchard_leaf_info *                      \
	orchard_leaf_info(void)                                                                    \
	{                                                                                          \
		return &orchard_leaf_info_;                                                        \
	}                                                                                          \
	/* Status in the low 32 bits, the node's new state in the high 32 bits */                \
	ORCHARD_EXPORT_("orchard_tick") int64_t orchard_tick(int32_t arg, int32_t state)          \
	{                                                                                          \
		uint32_t s = (uint32_t)state;                                                      \
		enum orchard_status r = fn_(arg, &s);                                              \
		return (int64_t)(((uint64_t)s << 32) | (uint32_t)r);                               \
	}                                                                                          \
	ORCHARD_EXPORT_SYMBOLS_
#else /* __cplusplus */

/*
 * C++: the same macros. Designated initializers out of declaration order and compound
 * literals are C only, so the model is built by constexpr functions instead, at compile
 * time, into the same struct. A string too long for its field fails the build in
 * string_too_long_for_its_field().
 */
#if defined(__wasm__)
void __wasm_call_ctors(void);
#endif

extern "C++" {
namespace orchard_detail {

struct constraint {
	enum what_t : uint8_t { DEF, MIN, MAX, HW, UNIT, DOC } what;
	int32_t v;
	const char *s;
};

/* Not constexpr, and never defined: reaching it while building the model fails the build */
void string_too_long_for_its_field();

template <decltype(sizeof 0) N> constexpr void put(char (&dst)[N], const char *s)
{
	for (decltype(N) i = 0; s[i] != '\0'; i++) {
		if (i + 1 >= N) {
			string_too_long_for_its_field();
		}
		dst[i] = s[i];
	}
}

constexpr void apply(struct orchard_leaf_port &p, constraint c)
{
	switch (c.what) {
	case constraint::DEF:
		p.has_default = 1;
		p.def = c.v;
		break;
	case constraint::MIN:
		p.has_min = 1;
		p.min = c.v;
		break;
	case constraint::MAX:
		p.has_max = 1;
		p.max = c.v;
		break;
	case constraint::HW:
		p.has_hw = 1;
		p.hw = c.v;
		break;
	case constraint::UNIT:
		put(p.unit, c.s);
		break;
	case constraint::DOC:
		put(p.doc, c.s);
		break;
	}
}

template <typename... C>
constexpr struct orchard_leaf_port port(const char *name, uint8_t dir, uint8_t type, uint8_t bind,
					C... cs)
{
	struct orchard_leaf_port p{};

	put(p.name, name);
	p.dir = dir;
	p.type = type;
	p.bind = bind;
	(apply(p, cs), ...);
	return p;
}

template <typename... P>
constexpr struct orchard_leaf_info leaf(uint16_t id, const char *name, uint8_t kind,
					const char *doc, P... ports)
{
	static_assert(sizeof...(P) >= 1 && sizeof...(P) <= ORCHARD_LEAF_MAX_PORTS,
		      "a leaf has 1 to 8 ports");
	struct orchard_leaf_info l{};
	const struct orchard_leaf_port ps[] = {ports...};

	l.magic[0] = 'O';
	l.magic[1] = 'W';
	l.magic[2] = 'L';
	l.magic[3] = '1';
	l.version = ORCHARD_LEAF_INFO_VERSION;
	l.id = id;
	l.kind = kind;
	l.num_ports = sizeof...(P);
	put(l.name, name);
	put(l.doc, doc);
	for (decltype(sizeof 0) i = 0; i < sizeof...(P); i++) {
		l.ports[i] = ps[i];
	}
	return l;
}

} /* namespace orchard_detail */
} /* extern "C++" */

#define ORCHARD_CONSTRAINT_(w, v, s) orchard_detail::constraint{orchard_detail::constraint::w, (v), s}
#define ORCHARD_DEFAULT(v)     ORCHARD_CONSTRAINT_(DEF, v, nullptr)
#define ORCHARD_MIN(lo)        ORCHARD_CONSTRAINT_(MIN, lo, nullptr)
#define ORCHARD_MAX(hi)        ORCHARD_CONSTRAINT_(MAX, hi, nullptr)
#define ORCHARD_RANGE(lo, hi)  ORCHARD_MIN(lo), ORCHARD_MAX(hi)
#define ORCHARD_HW(g)          ORCHARD_CONSTRAINT_(HW, g, nullptr)
#define ORCHARD_UNIT(u)        ORCHARD_CONSTRAINT_(UNIT, 0, u)
#define ORCHARD_DOC(d)         ORCHARD_CONSTRAINT_(DOC, 0, d)

#define ORCHARD_PORT_(nm, dir, type, bind, ...)                                                    \
	orchard_detail::port(nm, dir, type, bind __VA_OPT__(, ) __VA_ARGS__)
#define ORCHARD_ARG(...)                                                                           \
	ORCHARD_PORT_("arg", ORCHARD_DIR_IN, ORCHARD_TYPE_INT,                                     \
		      ORCHARD_BIND_LITERAL | ORCHARD_BIND_REF __VA_OPT__(, ) __VA_ARGS__)
#define ORCHARD_PARAM(nm, ...)                                                                     \
	ORCHARD_PORT_(nm, ORCHARD_DIR_IN, ORCHARD_TYPE_INT,                                        \
		      ORCHARD_BIND_LITERAL | ORCHARD_BIND_REF __VA_OPT__(, ) __VA_ARGS__)
#define ORCHARD_PARAM_BOOL(nm, ...)                                                                \
	ORCHARD_PORT_(nm, ORCHARD_DIR_IN, ORCHARD_TYPE_BOOL,                                       \
		      ORCHARD_BIND_LITERAL | ORCHARD_BIND_REF __VA_OPT__(, ) __VA_ARGS__)
#define ORCHARD_OUT(...)                                                                           \
	ORCHARD_PORT_("out", ORCHARD_DIR_OUT, ORCHARD_TYPE_SCALAR,                                 \
		      ORCHARD_BIND_REF __VA_OPT__(, ) __VA_ARGS__)

/*
 * orchard_leaf_info also runs the constructors of global objects: a module without an entry
 * point has nobody else to call them, and the device calls orchard_leaf_info once, first.
 */
#define ORCHARD_LEAF_DEFINE(id_, name_, kind_, doc_, fn_, ...)                                     \
	static constexpr struct orchard_leaf_info orchard_leaf_info_ =                             \
		orchard_detail::leaf((id_), name_, (kind_), doc_, __VA_ARGS__);                    \
	extern "C" ORCHARD_EXPORT_("orchard_leaf_info") const struct orchard_leaf_info            \
		*orchard_leaf_info(void)                                                           \
	{                                                                                          \
		ORCHARD_CALL_CTORS_();                                                             \
		return &orchard_leaf_info_;                                                        \
	}                                                                                          \
	extern "C" ORCHARD_EXPORT_("orchard_tick") int64_t orchard_tick(int32_t arg,               \
									int32_t state)             \
	{                                                                                          \
		uint32_t s = static_cast<uint32_t>(state);                                         \
		enum orchard_status r = fn_(arg, &s);                                              \
		return static_cast<int64_t>((static_cast<uint64_t>(s) << 32) |                    \
					    static_cast<uint32_t>(r));                             \
	}                                                                                          \
	ORCHARD_EXPORT_SYMBOLS_

#endif /* __cplusplus */

/** @name Functions of the device (import module "orchard"; in an extension, the firmware's) @{ */

/** @brief Parameter `i` of the node being ticked: the tree's value, or the port's default */
ORCHARD_IMPORT_("param") int32_t orchard_param(int32_t i);
/**
 * @brief Milliseconds of the current tick (wraps around after 49.7 days): the clock
 * read once per tick, or the fixed step (protocol §5.11)
 */
ORCHARD_IMPORT_("now_ms") uint32_t orchard_now_ms(void);
/**
 * @brief 32 random bits from the tree's seeded generator (protocol §5.11). Take
 * randomness only from here, so a seeded run can be repeated.
 */
ORCHARD_IMPORT_("random") uint32_t orchard_random(void);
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
