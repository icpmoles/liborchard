/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief Load tree documents (`.obt`, CBOR) of the orchard device protocol.
 *
 * A tree document is a CBOR Sequence: a header, the body and an optional
 * editor section (protocol specification §5). The device reads the header,
 * then the body into a buffer, and never the editor section.
 *
 * Loading has two passes (§6.1). The check pass decodes the whole body,
 * resolves leaves and blackboard entries, expands the subtrees without
 * allocating, and checks every limit. It does not touch the running tree, so
 * a refused tree leaves the old one in place. The build pass then clears the
 * tree and builds the new one in the same expansion order (§5.8), runs the
 * leaves' init hooks and applies the blackboard initialization.
 *
 * Leaves and entries referenced by id need the firmware's catalog (§4), which
 * maps ids to names. Without a catalog, references by name still work: a leaf
 * then has the generic ports 0 `arg` (in) and 1 `out` (out), as in JSON trees.
 *
 * @code{.c}
 * struct orchard_load_error err;
 * struct orchard_cbor_opts opts = {.catalog = &app_catalog};
 *
 * if (orchard_load_doc(&tree, doc, len, &opts, NULL, &err) != 0) {
 *	printf("rc %d at def %d node %d: %s\n", err.rc, err.def, err.node, err.msg);
 * }
 * @endcode
 */

#ifndef ORCHARD_ORCHARD_CBOR_H_
#define ORCHARD_ORCHARD_CBOR_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <orchard/orchard.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @name Loader limits
 * Published in the catalog (§4.2). On Zephyr they follow Kconfig.
 * @{
 */
#ifndef ORCHARD_CBOR_MAX_DEPTH
#ifdef CONFIG_ORCHARD_CBOR_MAX_DEPTH
#define ORCHARD_CBOR_MAX_DEPTH CONFIG_ORCHARD_CBOR_MAX_DEPTH
#else
/** Deepest runtime node after expansion, root = 1 (catalog limit 2) */
#define ORCHARD_CBOR_MAX_DEPTH 24
#endif
#endif

#ifndef ORCHARD_CBOR_MAX_DEFS
#ifdef CONFIG_ORCHARD_CBOR_MAX_DEFS
#define ORCHARD_CBOR_MAX_DEFS CONFIG_ORCHARD_CBOR_MAX_DEFS
#else
/** Most definitions, main tree included (catalog limit 3) */
#define ORCHARD_CBOR_MAX_DEFS 16
#endif
#endif

#ifndef ORCHARD_CBOR_MAX_NESTING
#ifdef CONFIG_ORCHARD_CBOR_MAX_NESTING
#define ORCHARD_CBOR_MAX_NESTING CONFIG_ORCHARD_CBOR_MAX_NESTING
#else
/** Most subtrees inside subtrees (catalog limit 4) */
#define ORCHARD_CBOR_MAX_NESTING 4
#endif
#endif

#ifndef ORCHARD_CBOR_MAX_PORTS
#ifdef CONFIG_ORCHARD_CBOR_MAX_PORTS
#define ORCHARD_CBOR_MAX_PORTS CONFIG_ORCHARD_CBOR_MAX_PORTS
#else
/** Most ports of one definition (catalog limit 5) */
#define ORCHARD_CBOR_MAX_PORTS 8
#endif
#endif

#ifndef ORCHARD_CBOR_MAX_BB
#ifdef CONFIG_ORCHARD_CBOR_MAX_BB
#define ORCHARD_CBOR_MAX_BB CONFIG_ORCHARD_CBOR_MAX_BB
#else
/** Most blackboard declarations of a tree (catalog limit 7) */
#define ORCHARD_CBOR_MAX_BB 32
#endif
#endif

#ifndef ORCHARD_CBOR_MAX_IMPORTS
#ifdef CONFIG_ORCHARD_CBOR_MAX_IMPORTS
#define ORCHARD_CBOR_MAX_IMPORTS CONFIG_ORCHARD_CBOR_MAX_IMPORTS
#else
/** Most leaf imports of a tree (catalog limit 9) */
#define ORCHARD_CBOR_MAX_IMPORTS 32
#endif
#endif

/** Longest header the device reads (§5.1) */
#define ORCHARD_DOC_HEADER_MAX 512U
/** @} */

/**
 * @def ORCHARD_CBOR_STRICT_CATALOG
 * @brief 1 to refuse trees validated against another catalog (§6.2).
 */
#ifndef ORCHARD_CBOR_STRICT_CATALOG
#ifdef CONFIG_ORCHARD_CBOR_STRICT_CATALOG
#define ORCHARD_CBOR_STRICT_CATALOG 1
#else
#define ORCHARD_CBOR_STRICT_CATALOG 0
#endif
#endif

/** @brief Result codes of loading and of the SMP group 64 commands (§6.3). */
enum orchard_rc {
	ORCHARD_RC_OK = 0,
	ORCHARD_RC_UNKNOWN = 1,           /**< other error */
	ORCHARD_RC_BAD_DOCUMENT = 2,      /**< not a tree document (tag, type) */
	ORCHARD_RC_BAD_VERSION = 3,       /**< format version not supported */
	ORCHARD_RC_BAD_CRC = 4,           /**< a section's CRC does not match */
	ORCHARD_RC_TOO_LARGE = 5,         /**< larger than the buffer, or a limit exceeded */
	ORCHARD_RC_MALFORMED = 6,         /**< not well-formed, or not as in the CDDL */
	ORCHARD_RC_UNKNOWN_MODEL = 7,     /**< built-in code unknown or not compiled in */
	ORCHARD_RC_UNKNOWN_LEAF = 8,      /**< leaf id or name not in the firmware */
	ORCHARD_RC_UNKNOWN_ENTRY = 9,     /**< blackboard id or name not in the firmware */
	ORCHARD_RC_TYPE_MISMATCH = 10,    /**< declared type differs, or a demand misused */
	ORCHARD_RC_BAD_CHILDREN = 11,     /**< child count, or the list is not one tree */
	ORCHARD_RC_BAD_ARGUMENT = 12,     /**< port index, required port, binding */
	ORCHARD_RC_BAD_SUBTREE = 13,      /**< subtree index breaks the order rule */
	ORCHARD_RC_NO_LOCAL_ENTRIES = 14, /**< tree-local entries are not supported */
	ORCHARD_RC_INIT_FAILED = 15,      /**< a leaf's init hook failed */
	ORCHARD_RC_CATALOG_MISMATCH = 16, /**< strict mode, and the catalog hash differs */
	ORCHARD_RC_IO = 17,               /**< file not found or not readable */
	ORCHARD_RC_BUSY = 18,             /**< the tree lock was not available in time */
	ORCHARD_RC_IN_PROGRESS = 19,      /**< activation not finished */
	ORCHARD_RC_REFUSED = 20,          /**< the file is the active or last good tree */
	ORCHARD_RC_NO_TREE = 21,          /**< no tree is running */
	/** a parameter vector document was tuned for another tree body */
	ORCHARD_RC_PVEC_MISMATCH = 22,
};

/** @brief Where and why loading failed. Fields the loader does not know are -1. */
struct orchard_load_error {
	uint8_t rc;       /**< enum orchard_rc, ORCHARD_RC_OK on success */
	int8_t sec;       /**< section: 0 header, 1 body, -1 none */
	int16_t def;      /**< definition index */
	int16_t node;     /**< node index in the definition's `nodes` */
	int16_t port;     /**< port index of the node */
	int32_t off;      /**< byte offset in the section */
	const char *msg;  /**< short description, NULL on success */
	/**
	 * Leaf or entry the error is about, else NULL. Not NUL-terminated (it
	 * may point into the document): print it with "%.*s" and `name_len`.
	 */
	const char *name;
	size_t name_len; /**< length of `name` */
};

/** @brief The firmware's catalog document (§4), header included. */
struct orchard_catalog {
	const uint8_t *doc; /**< the whole document, as served by the catalog command */
	size_t len;         /**< its length in bytes */
};

/** @brief What the device keeps of a tree document's header (§5.2). */
/** @brief Needs a tree header can give (§5.2), keys 0 to 7 */
#define ORCHARD_DOC_NEEDS 8

struct orchard_doc_header {
	size_t len;          /**< bytes of the header item, magic included */
	uint32_t type;       /**< document type: 1 catalog, 2 tree */
	uint32_t version;    /**< format version */
	uint8_t num_sections; /**< sections described, at most 2 kept */
	uint32_t body_len;   /**< length of the body */
	uint32_t body_crc;   /**< CRC-32 of the body */
	uint32_t extra_len;  /**< length of the editor (or docs) section, 0 if none */
	bool has_hash;       /**< `hash` is set */
	uint8_t hash[8];     /**< catalog hash */
	uint32_t needs[ORCHARD_DOC_NEEDS]; /**< needs, 0 where not given */
	bool has_uuid;       /**< `uuid` is set */
	uint8_t uuid[16];    /**< document UUID */
	uint32_t rev;        /**< revision */
};

/**
 * @brief Blackboard table of the loaded tree: index in the tree's table to
 * firmware slot. Used to report the table's values (SMP command bb).
 */
struct orchard_cbor_table {
	uint8_t num;                         /**< declarations */
	uint8_t slot[ORCHARD_CBOR_MAX_BB];  /**< firmware slot of each */
};

/** @brief Options of orchard_load_cbor(), all optional. */
struct orchard_cbor_opts {
	/** Resolves leaf and entry ids, gives leaf ports and read-only entries */
	const struct orchard_catalog *catalog;
	/** Called after the check pass succeeded, before the old tree is cleared */
	void (*before_build)(void *user);
	void *user; /**< passed to `before_build` */
	/** Filled with the tree's blackboard table on success */
	struct orchard_cbor_table *table;
};

/**
 * @brief CRC-32/ISO-HDLC (zlib's crc32()), continued from `crc` (0 to start).
 */
uint32_t orchard_crc32(uint32_t crc, const void *data, size_t len);

/**
 * @brief Decode the header at the start of a document.
 *
 * Checks only the magic and the CBOR structure, not the type or version.
 *
 * @param buf At least the header; ORCHARD_DOC_HEADER_MAX bytes always suffice.
 * @param len Bytes in `buf`.
 * @param hdr Decoded header.
 * @return ORCHARD_RC_OK, ORCHARD_RC_BAD_DOCUMENT without the magic, or
 *         ORCHARD_RC_MALFORMED.
 */
int orchard_doc_read_header(const uint8_t *buf, size_t len, struct orchard_doc_header *hdr);

/**
 * @brief Load a tree body (§5.3, §5.4) into `tree`.
 *
 * @param tree Tree set up with orchard_init(), with its blackboard and threaded
 *             leaves set up as for JSON trees.
 * @param body The body, with no header.
 * @param len  Its length.
 * @param opts Options, may be NULL.
 * @param err  Error location, may be NULL.
 * @return ORCHARD_RC_OK, or an enum orchard_rc. On ORCHARD_RC_INIT_FAILED the
 *         tree is empty; on any other error it is unchanged.
 */
int orchard_load_cbor(struct orchard_tree *tree, const uint8_t *body, size_t len,
		      const struct orchard_cbor_opts *opts, struct orchard_load_error *err);

/**
 * @brief Check a decoded header against the loader's limits, check the body's
 * CRC, then load the body.
 *
 * @param body `hdr->body_len` bytes.
 * @return As orchard_load_cbor(), plus the header errors.
 */
int orchard_load_doc_body(struct orchard_tree *tree, const struct orchard_doc_header *hdr,
			  const uint8_t *body, const struct orchard_cbor_opts *opts,
			  struct orchard_load_error *err);

/**
 * @brief Load a whole tree document held in memory.
 *
 * @param hdr Decoded header on return, may be NULL.
 * @return As orchard_load_doc_body().
 */
int orchard_load_doc(struct orchard_tree *tree, const uint8_t *doc, size_t len,
		     const struct orchard_cbor_opts *opts, struct orchard_doc_header *hdr,
		     struct orchard_load_error *err);

/**
 * @brief The catalog hash (§3 rule 8), from the catalog's header.
 * @param hash Set to the 8 bytes of the hash.
 * @return false if the catalog is not valid or has no hash.
 */
bool orchard_catalog_hash(const struct orchard_catalog *cat, uint8_t hash[8]);

/**
 * @brief Check that every leaf and blackboard entry of the catalog exists in
 * the tree's tables, with the same kind and type.
 *
 * Run it once at startup: a catalog generated from a description that does
 * not match the C tables would make trees fail to load.
 *
 * @return ORCHARD_RC_OK, or the first mismatch (`err->msg`, `err->name`).
 */
int orchard_catalog_check(const struct orchard_catalog *cat, const struct orchard_tree *tree,
			  struct orchard_load_error *err);

#if ORCHARD_PVEC
/**
 * @brief Load a parameter vector document (§5.9) into the tree's vector.
 *
 * `55799({0: 3, 1: 1, 2: [values], ? 3: tree body CRC, ...})`: ints and bools
 * become ORCHARD_PV_INT, floats ORCHARD_PV_FLOAT; entries after the last value
 * are zeroed. The vector is left as it was on any error.
 *
 * @param body_crc CRC of the loaded tree's body, 0 not to check: a document
 *                 that names another body fails with ORCHARD_RC_PVEC_MISMATCH.
 * @return ORCHARD_RC_OK; ORCHARD_RC_BAD_DOCUMENT, _BAD_VERSION, _MALFORMED;
 *         ORCHARD_RC_TOO_LARGE for more values than the storage;
 *         ORCHARD_RC_BAD_ARGUMENT for fewer than the tree reads.
 */
int orchard_load_pvec_doc(struct orchard_tree *tree, const uint8_t *doc, size_t len,
			  uint32_t body_crc, struct orchard_load_error *err);

/**
 * @brief Check a parameter vector document without loading it: for a tree
 * not loaded yet, whose header gives `need` (needs key 7) and `body_crc`.
 *
 * @param size Entries of the vector storage.
 * @return As orchard_load_pvec_doc().
 */
int orchard_check_pvec_doc(const uint8_t *doc, size_t len, size_t size, size_t need,
			   uint32_t body_crc, struct orchard_load_error *err);

/**
 * @brief Write the tree's whole vector as a parameter vector document (§5.9),
 * in preferred serialization (floats as float16 when that keeps them).
 *
 * @param body_crc Key 3, the body the vector belongs to; 0 to leave it out.
 * @return Bytes of the document; if more than `cap`, only `cap` were written.
 */
size_t orchard_encode_pvec_doc(const struct orchard_tree *tree, uint32_t body_crc, uint8_t *buf,
			       size_t cap);
#endif

/** @brief Name of a result code, e.g. "unknown_leaf". */
const char *orchard_rc_name(int rc);

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_CBOR_H_ */
