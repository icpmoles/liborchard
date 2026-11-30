/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief Tree files, activation and boot fallback (Zephyr only).
 *
 * Needs CONFIG_ORCHARD_STORE. Implements the storage part of the orchard
 * device protocol (§7.9):
 *
 * @code{.unparsed}
 *   <dir>/state.cbor      {"active": path, "good": path}, written by the device only
 *   <dir>/trees/NAME.obt  tree documents, uploaded with the MCUmgr file system group
 *   <dir>/trees/NAME.opv  parameter vector of NAME.obt, optional (§5.9)
 * @endcode
 *
 * At boot the store loads `active`; if that fails, `good`; if that fails too,
 * the fallback JSON tree. Every successful load becomes `good`. Activations
 * and reloads are requested from any thread and run in the ticking thread,
 * between two ticks, when it calls orchard_store_poll().
 *
 * With CONFIG_MCUMGR_GRP_FS_FILE_ACCESS_HOOK, the store refuses SMP writes to
 * the state file and to the documents that are active, running or last good,
 * so a host downloading the running file gets what runs. JSON trees are not
 * protected: they are edited in place and reloaded.
 */

#ifndef ORCHARD_ORCHARD_STORE_H_
#define ORCHARD_ORCHARD_STORE_H_

#include <zephyr/kernel.h>

#include <orchard/orchard.h>
#include <orchard/orchard_cbor.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Longest path the store keeps */
#define ORCHARD_STORE_PATH_LEN CONFIG_ORCHARD_STORE_PATH_LEN

/** @brief Tree formats (catalog limit 10, `fmt` in the SMP responses) */
enum orchard_tree_format {
	ORCHARD_FMT_CBOR = 0, /**< tree document, format version 1 */
	ORCHARD_FMT_JSON = 1, /**< legacy JSON tree */
};

/** @brief Bits of orchard_store_flags(), `st` of the trees command */
#define ORCHARD_ST_ACTIVE 0x01U  /**< loaded at boot */
#define ORCHARD_ST_RUNNING 0x02U /**< running now */
#define ORCHARD_ST_GOOD 0x04U    /**< last tree that loaded */
#define ORCHARD_ST_INVALID 0x08U /**< header could not be read */

/** @brief What the store works with. Must outlive the store. */
struct orchard_store_config {
	struct orchard_tree *tree; /**< the tree, set up with its leaves and blackboard */
	/** Held by the ticking thread while it ticks; the SMP handlers take it to read */
	struct k_mutex *lock;
	const struct orchard_catalog *catalog; /**< resolves ids, may be NULL */
	char *buf;       /**< load buffer: the largest tree body (or JSON file) */
	size_t buf_size; /**< its size, catalog limit 6 */
	/** Directory of state.cbor and trees/, e.g. "/lfs1/orchard" */
	const char *dir;
	/** JSON tree loaded when no document loads, may be NULL */
	const char *fallback;
	/** Called after the old tree is halted, before a new one is built: outputs off */
	void (*before_load)(void *user);
	void *user; /**< passed to `before_load` */
};

/** @brief Outcome of a load, as reported in `info.last`. */
struct orchard_store_result {
	char path[ORCHARD_STORE_PATH_LEN]; /**< the file, empty if none was tried */
	int rc;                            /**< enum orchard_rc */
	struct orchard_load_error err;     /**< location; `name` is NULL, see `name_buf` */
	char name_buf[24];                 /**< leaf or entry the error is about, or "" */
	uint32_t gen;                      /**< the tree's generation after the load */
};

/** @brief State of the store, copied by orchard_store_status(). */
struct orchard_store_status {
	bool running;                         /**< a tree is loaded */
	char path[ORCHARD_STORE_PATH_LEN];    /**< the running tree's file */
	uint8_t fmt;                          /**< enum orchard_tree_format */
	bool has_header;                      /**< the fields below are set (documents) */
	uint32_t crc;                         /**< body CRC from the header */
	bool has_uuid;                        /**< `uuid` is set */
	uint8_t uuid[16];                     /**< document UUID */
	uint32_t rev;                         /**< revision */
	struct orchard_cbor_table table;      /**< the running tree's blackboard table */
	char active[ORCHARD_STORE_PATH_LEN];  /**< loaded at boot */
	char good[ORCHARD_STORE_PATH_LEN];    /**< last tree that loaded */
	struct orchard_store_result last;     /**< most recent load */
};

/**
 * @brief Set up the store and ask for the boot load.
 *
 * Creates `dir` and `dir`/trees if needed and reads the state file. The
 * first orchard_store_poll() loads the boot tree.
 *
 * @retval 0 Success.
 * @retval -EINVAL A path in `cfg` is too long.
 */
int orchard_store_init(const struct orchard_store_config *cfg);

/**
 * @brief Run a pending activation or reload. Call from the ticking thread,
 * with the tree lock held, before ticking.
 *
 * @return true if a tree was loaded or refused.
 */
bool orchard_store_poll(void);

/** @brief Ask for a reload of the running tree (the boot sequence if none). */
void orchard_store_reload(void);

/**
 * @brief Load a tree file and make it the running tree (SMP activate).
 *
 * Not from the ticking thread: it waits for orchard_store_poll().
 *
 * @param path    Tree document or JSON tree.
 * @param persist Also make it the tree loaded at boot.
 * @param timeout How long to wait for the load.
 * @param res     Outcome, may be NULL.
 * @return ORCHARD_RC_OK, ORCHARD_RC_BUSY if another request is pending,
 *         ORCHARD_RC_IN_PROGRESS on timeout (the outcome then shows in
 *         orchard_store_status()), or the load's error.
 */
int orchard_store_activate(const char *path, bool persist, k_timeout_t timeout,
			   struct orchard_store_result *res);

/**
 * @brief Delete a tree document from the tree directory.
 * @return ORCHARD_RC_OK, ORCHARD_RC_REFUSED for the active, running or last
 *         good tree and for files outside the tree directory, ORCHARD_RC_IO.
 */
int orchard_store_delete(const char *path);

/** @brief Copy the store's state. */
void orchard_store_status(struct orchard_store_status *st);

/** @brief ORCHARD_ST_ACTIVE, _RUNNING and _GOOD bits of a path. */
uint8_t orchard_store_flags(const char *path);

/** @brief The tree directory, `dir`/trees. */
const char *orchard_store_trees_dir(void);

/** @brief The fallback JSON tree, NULL if none. */
const char *orchard_store_fallback(void);

#if ORCHARD_PVEC
/**
 * @brief Write the tree's parameter vector as the running tree's NAME.opv
 * (SMP command 10, "persist"), through a temporary file and a rename.
 *
 * Call with the tree lock held, not from the ticking thread.
 * @return ORCHARD_RC_OK; ORCHARD_RC_NO_TREE; ORCHARD_RC_REFUSED for a JSON
 *         tree or a tree without a vector; ORCHARD_RC_TOO_LARGE if the
 *         document exceeds CONFIG_ORCHARD_STORE_PVEC_FILE; ORCHARD_RC_IO.
 */
int orchard_store_save_pvec(void);
#endif

/** @brief The configuration given to orchard_store_init(), NULL before. */
const struct orchard_store_config *orchard_store_config(void);

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_STORE_H_ */
