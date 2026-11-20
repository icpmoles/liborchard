/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief Leaves written in C, compiled to WebAssembly and loaded at run time.
 *
 * Needs CONFIG_ORCHARD_WASM (Zephyr, WAMR). Each leaf file (`<leaf name>.leaf`,
 * protocol §4.9.1: a WebAssembly module written with `wasm/orchard_leaf.h`, with
 * metadata and the source for hosts) in a directory of the device is one leaf type.
 * Bare modules load too: `.wasm` files and, with CONFIG_ORCHARD_WASM_AOT, `.aot`
 * files (compiled ahead of time by wamrc for the device's CPU). With CONFIG_ORCHARD_LLEXT
 * the module can also be machine code for the firmware, a Zephyr loadable extension (an
 * ELF object, or a bare `.llext`). Scanning the
 * directory loads the modules with WAMR, adds the leaves to the tree's leaf
 * table after the application's own, and rebuilds the catalog the device serves
 * (protocol §4): the application's generated catalog plus one leaf model per
 * module, with a new catalog hash. A host uploads a module with the file system
 * group, then asks for a scan with the SMP command `leaves` (§7.11), and reads
 * the new catalog.
 *
 * @code{.c}
 * static const struct orchard_wasm_config wasm_cfg = {
 *	.tree = &bt_tree,
 *	.leaves = bt_leaves,
 *	.num_leaves = ARRAY_SIZE(bt_leaves),
 *	.base = &orchard_app_catalog,
 *	.dir = "/lfs1/leaves",
 *	.hw_get = board_hw_get,
 *	.hw_set = board_hw_set,
 * };
 * // the store serves orchard_wasm_catalog instead of the generated catalog
 * static const struct orchard_store_config store = {.catalog = &orchard_wasm_catalog, ...};
 *
 * // in the ticking thread, with the tree lock held:
 * orchard_init(&bt_tree, ...);
 * orchard_init_leaves(&bt_tree, ...);
 * orchard_wasm_init(&wasm_cfg);       // first scan, before the store loads a tree
 * orchard_store_init(&store);
 * for (;;) {
 *	orchard_wasm_poll();             // scans asked for over SMP, then reloads the tree
 *	orchard_store_poll();
 *	orchard_tick(&bt_tree);
 * }
 * @endcode
 *
 * Leaves are actions and conditions, ticked in the tree's thread. A tick runs
 * at most CONFIG_ORCHARD_WASM_INSTRUCTION_LIMIT instructions (if WAMR is built
 * with instruction metering); a trap or the limit makes the node fail.
 */

#ifndef ORCHARD_ORCHARD_WASM_H_
#define ORCHARD_ORCHARD_WASM_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <orchard/orchard.h>
#include <orchard/orchard_cbor.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Most ports of a WebAssembly leaf (`ORCHARD_LEAF_MAX_PORTS` in orchard_leaf.h) */
#define ORCHARD_WASM_MAX_PORTS 8
/** @brief Size of `struct orchard_leaf_info` in the module's memory */
#define ORCHARD_WASM_INFO_SIZE 772U

/** @brief A port of a WebAssembly leaf, decoded from its module */
struct orchard_wasm_port {
	char name[16];
	char unit[8];
	char doc[32];
	uint8_t dir;  /**< 0 in, 1 out */
	uint8_t type; /**< catalog port type */
	uint8_t bind; /**< catalog bind bits */
	bool has_default, has_min, has_max, has_hw;
	int32_t def, min, max, hw;
};

/** @brief The model of a WebAssembly leaf, decoded from its module (`orchard_leaf_info`) */
struct orchard_wasm_leaf {
	uint16_t id;
	uint8_t kind; /**< 0 action, 1 condition */
	uint8_t num_ports;
	char name[24];
	char doc[96];
	struct orchard_wasm_port ports[ORCHARD_WASM_MAX_PORTS];
};

/** @brief Configuration of orchard_wasm_init() */
struct orchard_wasm_config {
	/** The tree whose leaf table gets the modules' leaves */
	struct orchard_tree *tree;
	/** The application's leaves (as given to orchard_init()), copied first */
	const struct orchard_leaf_def *leaves;
	size_t num_leaves;
	/** The generated catalog: orchard_wasm_catalog is this plus the modules' leaves */
	const struct orchard_catalog *base;
	/** Directory of the modules, e.g. "/lfs1/leaves" */
	const char *dir;
	/**
	 * Hardware access for orchard_hw_get() and orchard_hw_set() in leaves:
	 * `group` and `item` index the catalog's hardware groups. May be NULL:
	 * the leaves then get -1.
	 */
	int32_t (*hw_get)(void *user, int32_t group, int32_t item);
	int32_t (*hw_set)(void *user, int32_t group, int32_t item, int32_t value);
	void *user; /**< passed to hw_get and hw_set */
};

#if defined(CONFIG_ORCHARD_WASM_MAX_LEAVES)
/** Most files a scan reports (orchard_wasm_results()): the loaded leaves and a few refused */
#define ORCHARD_WASM_MAX_FILES (CONFIG_ORCHARD_WASM_MAX_LEAVES + 4)
#endif

/** @brief What became of one file of the last scan */
struct orchard_wasm_status {
	char file[32];      /**< file name in the directory */
	char leaf[24];      /**< leaf name, empty if the model was not read */
	uint16_t id;        /**< leaf id, if read */
	uint8_t rc;         /**< enum orchard_rc: ORCHARD_RC_OK if the leaf is in the catalog */
	uint32_t size;      /**< file size */
	char msg[64];       /**< why not, empty if loaded */
};

/**
 * @brief The catalog to serve: the generated one plus the WebAssembly leaves.
 * Point orchard_store_config::catalog at it. Before orchard_wasm_init(), and if
 * the runtime fails to start, it is empty.
 */
extern struct orchard_catalog orchard_wasm_catalog;

/**
 * @brief Start the runtime and load the modules of `cfg->dir`.
 * Call from the thread that ticks the tree, with the tree lock held, after
 * orchard_init() and orchard_init_leaves() and before a tree is loaded.
 * @return Number of leaves loaded, or a negative errno if the runtime did not
 *         start (the tree then has the application's leaves only).
 */
int orchard_wasm_init(const struct orchard_wasm_config *cfg);

/**
 * @brief Load the directory again: unload every module, clear the tree, load
 * the files there now and rebuild the catalog.
 * Same thread and lock as orchard_wasm_init(). The tree is empty afterwards:
 * reload it (orchard_wasm_poll() asks the store to).
 * @return Number of leaves loaded, or a negative errno.
 */
int orchard_wasm_scan(void);

/**
 * @brief Ask the ticking thread for a scan, and wait until it is done.
 * From another thread (the SMP handler), without the tree lock.
 * @param timeout_ms how long to wait
 * @return 0 when the scan ran, -EAGAIN if it did not in time.
 */
int orchard_wasm_request_scan(int32_t timeout_ms);

/**
 * @brief Ask the ticking thread to delete a file of the leaves directory and scan
 * again, and wait until it is done (protocol §7.11 `delete`). The file goes while no
 * module is loaded. From another thread, without the tree lock.
 * @param file a file name of the directory (no `/`) that a scan would load
 * @param timeout_ms how long to wait
 * @return 0 when the file was deleted and the scan ran, -EINVAL for a bad name,
 *         -ENOENT if there is no such file (nothing is scanned), -EAGAIN if it did
 *         not run in time, or another negative errno if the file could not be removed
 *         (the scan ran).
 */
int orchard_wasm_request_delete(const char *file, int32_t timeout_ms);

/** @brief Whether the leaves directory's scan would load a file of this name */
bool orchard_wasm_is_leaf_file(const char *name);

/**
 * @brief Run a scan asked for with orchard_wasm_request_scan(), then ask the
 * store to reload the running tree. Call between ticks, with the tree lock held.
 * @return true if a scan ran.
 */
bool orchard_wasm_poll(void);

/**
 * @brief Results of the last scan, one per `.leaf`, `.wasm` or `.aot` file.
 * Read with the tree lock held.
 * @return Number of entries in `*out`.
 */
size_t orchard_wasm_results(const struct orchard_wasm_status **out);

/** @brief The directory of the modules, NULL before orchard_wasm_init() */
const char *orchard_wasm_dir(void);

/** @brief Bytes of the runtime's heap in use and in all, for reports */
void orchard_wasm_heap(uint32_t *used, uint32_t *total);

/**
 * @name Platform-neutral parts (orchard_wasm_catalog.c)
 * @{
 */

/**
 * @brief Decode and check a leaf model read from a module's memory.
 * @param raw ORCHARD_WASM_INFO_SIZE bytes, `struct orchard_leaf_info` of orchard_leaf.h
 * @param msg why it is refused
 * @return ORCHARD_RC_OK, or ORCHARD_RC_MALFORMED with `*msg`.
 */
int orchard_wasm_leaf_decode(const uint8_t *raw, size_t len, struct orchard_wasm_leaf *leaf,
			     const char **msg);

/** @brief Bytes of a leaf file's start that orchard_wasm_leaf_file() needs at most */
#define ORCHARD_WASM_LEAF_HEAD 16

/**
 * @brief Find the module in a leaf file (protocol §4.9.1) from the file's first bytes.
 * @param head the file's first min(ORCHARD_WASM_LEAF_HEAD, file size) bytes
 * @param file_size the whole file's size
 * @param off, len where the module's bytes are in the file
 * @param msg why it is refused
 * @return ORCHARD_RC_OK, ORCHARD_RC_BAD_VERSION, or ORCHARD_RC_MALFORMED with `*msg`.
 */
int orchard_wasm_leaf_file(const uint8_t *head, size_t head_len, uint32_t file_size,
			   uint32_t *off, uint32_t *len, const char **msg);

/**
 * @brief Whether the catalog has a leaf with this id or this name.
 * @return 1 id taken, 2 name taken, 0 neither, negative if the catalog is malformed.
 */
int orchard_wasm_catalog_has(const struct orchard_catalog *base, uint16_t id, const char *name);

/**
 * @brief Write `base` with `leaves` added to its leaf models (body key 5) and
 * their documentation (docs key 0), a new body CRC and catalog hash.
 * @param buf  output, at least base->len plus the size of the new models
 * @param len  set to the length written
 * @return ORCHARD_RC_OK, ORCHARD_RC_TOO_LARGE if `buf` is too small, or
 *         ORCHARD_RC_MALFORMED if `base` cannot be read.
 */
int orchard_wasm_catalog_build(const struct orchard_catalog *base,
			       const struct orchard_wasm_leaf *leaves, size_t num_leaves,
			       uint8_t *buf, size_t cap, size_t *len);

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_WASM_H_ */
