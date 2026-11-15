/*
 * SPDX-License-Identifier: MIT
 *
 * MCUmgr group for orchard trees: structure, last-tick status, reload, and
 * with CONFIG_ORCHARD_STORE the orchard protocol's commands 3 to 8 (§7).
 */

#include <zephyr/kernel.h>
#include <zephyr/mgmt/mcumgr/mgmt/mgmt.h>
#include <zephyr/mgmt/mcumgr/mgmt/handlers.h>
#include <zephyr/mgmt/mcumgr/smp/smp.h>
#include <string.h>
#include <zcbor_decode.h>
#include <zcbor_encode.h>
#include <mgmt/mcumgr/util/zcbor_bulk.h>

#include <orchard/orchard_mgmt.h>
#include <orchard/orchard_report.h>

#if defined(CONFIG_ORCHARD_STORE)
#include <zephyr/fs/fs.h>
#include <zephyr/mgmt/mcumgr/smp/smp.h>
#include <zcbor_common.h>

#include <orchard/orchard_blackboard.h>
#include <orchard/orchard_cbor.h>
#include <orchard/orchard_demand.h>
#include <orchard/orchard_port.h>
#include <orchard/orchard_store.h>
#endif
#if defined(CONFIG_ORCHARD_WASM)
#include <orchard/orchard_wasm.h>
#endif

#define ORCHARD_MGMT_ID_TREE 0
#define ORCHARD_MGMT_ID_STATUS 1
#define ORCHARD_MGMT_ID_RELOAD 2
#define ORCHARD_MGMT_ID_INFO 3
#define ORCHARD_MGMT_ID_CATALOG 4
#define ORCHARD_MGMT_ID_TREES 5
#define ORCHARD_MGMT_ID_ACTIVATE 6
#define ORCHARD_MGMT_ID_DELETE 7
#define ORCHARD_MGMT_ID_BB 8
#define ORCHARD_MGMT_ID_LEAVES 9

/* Version of the orchard device protocol (§3.1) */
#define PROTOCOL_VERSION 1
/* How long activate waits for the ticking thread (§7.7) */
#define ACTIVATE_TIMEOUT K_MSEC(1000)

/* Status byte: bits 0-1 enum orchard_status, bit 2 ticked during the last tick */
#define STATUS_TICKED 0x04U

/* Keys per node map, at most: t, d, n, a or b, k, l */
#define NODE_KEYS 6
/* Longest label sent, a 16-node chunk must fit CONFIG_MCUMGR_TRANSPORT_NETBUF_SIZE */
#define LABEL_MAX 48

#define LOCK_TIMEOUT K_MSEC(100)

static struct orchard_tree *mgmt_tree;
static struct k_mutex *mgmt_lock;
static void (*mgmt_reload)(void);

void orchard_mgmt_attach(struct orchard_tree *tree, struct k_mutex *lock, void (*reload)(void))
{
	mgmt_tree = tree;
	mgmt_lock = lock;
	mgmt_reload = reload;
}

static int lock_tree(void)
{
	if (mgmt_tree == NULL || mgmt_lock == NULL) {
		return MGMT_ERR_EBADSTATE;
	}
	return (k_mutex_lock(mgmt_lock, LOCK_TIMEOUT) == 0) ? MGMT_ERR_EOK : MGMT_ERR_EBUSY;
}

struct tree_ctx {
	zcbor_state_t *zse;
	size_t off;
	size_t end;
	bool ok;
};

static void encode_node(void *ctx, const struct orchard_node *node, size_t index,
			unsigned int depth)
{
	struct tree_ctx *tc = ctx;
	const char *type = orchard_node_type_name(node);
	const char *leaf = orchard_node_leaf_name(node);
	zcbor_state_t *zse = tc->zse;

	if (!tc->ok || index < tc->off || index >= tc->end) {
		return;
	}

	tc->ok = zcbor_map_start_encode(zse, NODE_KEYS) &&
		 zcbor_tstr_put_lit(zse, "t") && 
		 zcbor_tstr_encode_ptr(zse, type, strlen(type)) &&
		 zcbor_tstr_put_lit(zse, "d") && 
		 zcbor_uint32_put(zse, depth);
		 
	if (tc->ok && leaf != NULL) {
		tc->ok = zcbor_tstr_put_lit(zse, "n") &&
			 zcbor_tstr_encode_ptr(zse, leaf, strlen(leaf));
	}
	if (tc->ok && orchard_node_has_arg(node)) {
		const char *ref = orchard_node_arg_ref(mgmt_tree, node);

		/* A bound arg is the entry's name, not its slot */
		tc->ok = (ref != NULL) ? zcbor_tstr_put_lit(zse, "b") &&
						 zcbor_tstr_encode_ptr(zse, ref, strlen(ref))
				       : zcbor_tstr_put_lit(zse, "a") && zcbor_int32_put(zse, node->arg);
	}
	if (tc->ok && orchard_node_slot_ref(mgmt_tree, node) != NULL) {
		const char *slot = orchard_node_slot_ref(mgmt_tree, node);

		tc->ok = zcbor_tstr_put_lit(zse, "k") && zcbor_tstr_encode_ptr(zse, slot, strlen(slot));
	}
	if (tc->ok) {
		/* Ready to show: hosts need not know every node type */
		char label[LABEL_MAX];
		size_t len = orchard_node_label(mgmt_tree, node, label, sizeof(label));

		tc->ok = zcbor_tstr_put_lit(zse, "l") && zcbor_tstr_encode_ptr(zse, label, len);
	}
	tc->ok = tc->ok && zcbor_map_end_encode(zse, NODE_KEYS);
}

/*
 * Read: {"off": n} -> {"gen", "total", "off", "nodes": [{"t", "d", "n"?, "a"? or "b"?, "k"?, "l"}, ...]}
 * "a": literal arg; "b": blackboard entry the arg is bound to; "k": key / out / resource entry;
 * "l": the node as `bt tree` shows it, e.g. "check {button0} == true"
 */
static int orchard_mgmt_tree(struct smp_streamer *ctxt)
{
	zcbor_state_t *zse = ctxt->writer->zs;
	zcbor_state_t *zsd = ctxt->reader->zs;
	uint32_t off = 0;
	size_t decoded;
	struct zcbor_map_decode_key_val decode[] = {
		ZCBOR_MAP_DECODE_KEY_DECODER("off", zcbor_uint32_decode, &off),
	};
	struct tree_ctx tc = {.zse = zse, .ok = true};
	size_t total;
	int rc;

	if (zcbor_map_decode_bulk(zsd, decode, ARRAY_SIZE(decode), &decoded) != 0) {
		return MGMT_ERR_EINVAL;
	}

	rc = lock_tree();
	if (rc != MGMT_ERR_EOK) {
		return rc;
	}

	total = orchard_node_count(mgmt_tree);
	tc.off = MIN(off, total);
	tc.end = MIN(tc.off + CONFIG_ORCHARD_MCUMGR_TREE_CHUNK, total);

	tc.ok = 
		zcbor_tstr_put_lit(zse, "gen") && zcbor_uint32_put(zse, mgmt_tree->gen) &&
		zcbor_tstr_put_lit(zse, "total") && zcbor_uint32_put(zse, total) &&
		zcbor_tstr_put_lit(zse, "off") && zcbor_uint32_put(zse, tc.off) &&
		zcbor_tstr_put_lit(zse, "nodes") &&
		zcbor_list_start_encode(zse, CONFIG_ORCHARD_MCUMGR_TREE_CHUNK);
	orchard_visit(mgmt_tree, encode_node, &tc);
	tc.ok = tc.ok && zcbor_list_end_encode(zse, CONFIG_ORCHARD_MCUMGR_TREE_CHUNK);

	k_mutex_unlock(mgmt_lock);
	return tc.ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

struct status_ctx {
	uint8_t *buf;
	size_t cap;
};

static void collect_status(void *ctx, const struct orchard_node *node, size_t index,
			   unsigned int depth)
{
	struct status_ctx *sc = ctx;

	ARG_UNUSED(depth);
	if (index < sc->cap) {
		sc->buf[index] = (uint8_t)(orchard_node_status(node) |
					   (orchard_node_ticked(node) ? STATUS_TICKED : 0U));
	}
}

/* Read: {} -> {"gen", "tick", "s": bstr, one status byte per node in pre-order} */
static int orchard_mgmt_status(struct smp_streamer *ctxt)
{
	/* Only used under the SMP thread, and filled under the tree lock */
	static uint8_t status[CONFIG_ORCHARD_MCUMGR_MAX_NODES];
	zcbor_state_t *zse = ctxt->writer->zs;
	struct status_ctx sc = {.buf = status, .cap = ARRAY_SIZE(status)};
	uint32_t gen, ticks;
	size_t n;
	bool ok;
	int rc;

	rc = lock_tree();
	if (rc != MGMT_ERR_EOK) {
		return rc;
	}
	orchard_visit(mgmt_tree, collect_status, &sc);
	n = MIN(orchard_node_count(mgmt_tree), ARRAY_SIZE(status));
	gen = mgmt_tree->gen;
	ticks = mgmt_tree->ticks;
	k_mutex_unlock(mgmt_lock);

	ok = zcbor_tstr_put_lit(zse, "gen") && zcbor_uint32_put(zse, gen) &&
	     zcbor_tstr_put_lit(zse, "tick") && zcbor_uint32_put(zse, ticks) &&
	     zcbor_tstr_put_lit(zse, "s") && zcbor_bstr_encode_ptr(zse, (const char *)status, n);

	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

/* Write: {} -> {}, asks the application to reload the tree */
static int orchard_mgmt_reload(struct smp_streamer *ctxt)
{
	ARG_UNUSED(ctxt);

	if (mgmt_reload == NULL) {
		return MGMT_ERR_ENOTSUP;
	}
	mgmt_reload();
	return MGMT_ERR_EOK;
}


#if defined(CONFIG_ORCHARD_STORE)
/* Only used from the SMP thread */
static struct orchard_store_status mgmt_st;

/*
 * What the image uses, from the linker script: flash (text, rodata, data
 * initializers) and RAM (data, bss, noinit). Weak, as not every
 * architecture's script defines them; 0 then. They are absolute symbols:
 * their address is the value.
 */
extern char _flash_used[] __attribute__((weak));
extern char _image_ram_size[] __attribute__((weak));

static bool put_str(zcbor_state_t *zse, const char *s)
{
	return zcbor_tstr_encode_ptr(zse, s, strlen(s));
}

/* "at": where a load failed, the fields the loader knows (err-loc) */
static bool put_at(zcbor_state_t *zse, const struct orchard_load_error *e)
{
	bool ok;

	if (e->sec < 0 && e->def < 0 && e->node < 0 && e->port < 0 && e->off < 0) {
		return true;
	}
	ok = zcbor_tstr_put_lit(zse, "at") && zcbor_map_start_encode(zse, 5);
	if (ok && e->sec >= 0) {
		ok = zcbor_tstr_put_lit(zse, "sec") && zcbor_uint32_put(zse, (uint32_t)e->sec);
	}
	if (ok && e->def >= 0) {
		ok = zcbor_tstr_put_lit(zse, "def") && zcbor_uint32_put(zse, (uint32_t)e->def);
	}
	if (ok && e->node >= 0) {
		ok = zcbor_tstr_put_lit(zse, "node") && zcbor_uint32_put(zse, (uint32_t)e->node);
	}
	if (ok && e->port >= 0) {
		ok = zcbor_tstr_put_lit(zse, "port") && zcbor_uint32_put(zse, (uint32_t)e->port);
	}
	if (ok && e->off >= 0) {
		ok = zcbor_tstr_put_lit(zse, "off") && zcbor_uint32_put(zse, (uint32_t)e->off);
	}
	return ok && zcbor_map_end_encode(zse, 5);
}

/* An orchard error (§6.3) as an SMP version 2 group error, with its location */
static int group_error(zcbor_state_t *zse, int rc, const struct orchard_load_error *e)
{
	bool ok = smp_add_cmd_err(zse, CONFIG_ORCHARD_MCUMGR_GROUP_ID, (uint16_t)rc);

	if (ok && e != NULL) {
		ok = put_at(zse, e);
	}
	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

static bool decode_off(zcbor_state_t *zsd, uint32_t *off)
{
	size_t decoded;
	struct zcbor_map_decode_key_val decode[] = {
		ZCBOR_MAP_DECODE_KEY_DECODER("off", zcbor_uint32_decode, off),
	};

	*off = 0;
	return zcbor_map_decode_bulk(zsd, decode, ARRAY_SIZE(decode), &decoded) == 0;
}

/* {"path": tstr, ...} into a C string */
static bool decode_path(zcbor_state_t *zsd, char *path, bool *persist)
{
	struct zcbor_string zpath = {0};
	size_t decoded;
	struct zcbor_map_decode_key_val decode[] = {
		ZCBOR_MAP_DECODE_KEY_DECODER("path", zcbor_tstr_decode, &zpath),
		ZCBOR_MAP_DECODE_KEY_DECODER("persist", zcbor_bool_decode, persist),
	};

	if (zcbor_map_decode_bulk(zsd, decode, persist != NULL ? 2 : 1, &decoded) != 0 ||
	    zpath.value == NULL || zpath.len == 0U || zpath.len >= ORCHARD_STORE_PATH_LEN) {
		return false;
	}
	memcpy(path, zpath.value, zpath.len);
	path[zpath.len] = '\0';
	return true;
}

/* Read: {} -> {"v", "cat", ? "run", ? "last", ? "fs", ? "mem", "up"} */
static int orchard_mgmt_info(struct smp_streamer *ctxt)
{
	zcbor_state_t *zse = ctxt->writer->zs;
	const struct orchard_store_config *cfg = orchard_store_config();
	struct orchard_store_status *st = &mgmt_st;
	struct orchard_store_result *last = &st->last;
	struct fs_statvfs sv;
	uint8_t hash[8] = {0};
	uint32_t gen, ticks;
	bool ok;
	int rc;

	if (cfg == NULL) {
		return MGMT_ERR_EBADSTATE;
	}
	rc = lock_tree();
	if (rc != MGMT_ERR_EOK) {
		return rc;
	}
	gen = mgmt_tree->gen;
	ticks = mgmt_tree->ticks;
	orchard_store_status(st);
	k_mutex_unlock(mgmt_lock);
	(void)orchard_catalog_hash(cfg->catalog, hash);

	ok = zcbor_tstr_put_lit(zse, "v") && zcbor_uint32_put(zse, PROTOCOL_VERSION) &&
	     zcbor_tstr_put_lit(zse, "cat") && zcbor_map_start_encode(zse, 2) &&
	     zcbor_tstr_put_lit(zse, "h") && zcbor_bstr_encode_ptr(zse, hash, sizeof(hash)) &&
	     zcbor_tstr_put_lit(zse, "len") &&
	     zcbor_uint32_put(zse, (cfg->catalog != NULL) ? (uint32_t)cfg->catalog->len : 0U) &&
	     zcbor_map_end_encode(zse, 2);

	if (ok && st->running) {
		ok = zcbor_tstr_put_lit(zse, "run") && zcbor_map_start_encode(zse, 7) &&
		     zcbor_tstr_put_lit(zse, "path") && put_str(zse, st->path) &&
		     zcbor_tstr_put_lit(zse, "gen") && zcbor_uint32_put(zse, gen) &&
		     zcbor_tstr_put_lit(zse, "ticks") && zcbor_uint32_put(zse, ticks) &&
		     zcbor_tstr_put_lit(zse, "fmt") && zcbor_uint32_put(zse, st->fmt);
		if (ok && st->has_header) {
			ok = zcbor_tstr_put_lit(zse, "crc") && zcbor_uint32_put(zse, st->crc) &&
			     zcbor_tstr_put_lit(zse, "rev") && zcbor_uint32_put(zse, st->rev);
		}
		if (ok && st->has_uuid) {
			ok = zcbor_tstr_put_lit(zse, "uuid") &&
			     zcbor_bstr_encode_ptr(zse, st->uuid, sizeof(st->uuid));
		}
		ok = ok && zcbor_map_end_encode(zse, 7);
	}
	if (ok && (last->path[0] != '\0' || last->rc != 0)) {
		ok = zcbor_tstr_put_lit(zse, "last") && zcbor_map_start_encode(zse, 3) &&
		     zcbor_tstr_put_lit(zse, "path") && put_str(zse, last->path) &&
		     zcbor_tstr_put_lit(zse, "rc") && zcbor_int32_put(zse, last->rc) &&
		     (last->rc == 0 || put_at(zse, &last->err)) && zcbor_map_end_encode(zse, 3);
	}
	if (ok && fs_statvfs(cfg->dir, &sv) == 0) {
		ok = zcbor_tstr_put_lit(zse, "fs") && zcbor_map_start_encode(zse, 2) &&
		     zcbor_tstr_put_lit(zse, "size") &&
		     zcbor_uint32_put(zse, (uint32_t)(sv.f_frsize * sv.f_blocks)) &&
		     zcbor_tstr_put_lit(zse, "free") &&
		     zcbor_uint32_put(zse, (uint32_t)(sv.f_frsize * sv.f_bfree)) &&
		     zcbor_map_end_encode(zse, 2);
	}
	if (ok && ((uintptr_t)_flash_used != 0U || (uintptr_t)_image_ram_size != 0U)) {
		/* Not in the catalog: it would change the catalog hash with every build */
		ok = zcbor_tstr_put_lit(zse, "mem") && zcbor_map_start_encode(zse, 2);
		if (ok && (uintptr_t)_flash_used != 0U) {
			ok = zcbor_tstr_put_lit(zse, "flash") &&
			     zcbor_uint32_put(zse, (uint32_t)(uintptr_t)_flash_used);
		}
		if (ok && (uintptr_t)_image_ram_size != 0U) {
			ok = zcbor_tstr_put_lit(zse, "ram") &&
			     zcbor_uint32_put(zse, (uint32_t)(uintptr_t)_image_ram_size);
		}
		ok = ok && zcbor_map_end_encode(zse, 2);
	}
	ok = ok && zcbor_tstr_put_lit(zse, "up") && zcbor_uint64_put(zse, (uint64_t)k_uptime_get());

	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

/* Read: {"off"} -> {"off", "len" (off 0 only), "data"}: the catalog document in chunks */
static int orchard_mgmt_catalog(struct smp_streamer *ctxt)
{
	zcbor_state_t *zse = ctxt->writer->zs;
	const struct orchard_store_config *cfg = orchard_store_config();
	const struct orchard_catalog *cat = (cfg != NULL) ? cfg->catalog : NULL;
	uint32_t off;
	size_t n;
	bool ok;

	if (!decode_off(ctxt->reader->zs, &off)) {
		return MGMT_ERR_EINVAL;
	}
	if (cat == NULL) {
		return MGMT_ERR_ENOTSUP;
	}
	if (off > cat->len) {
		return MGMT_ERR_EINVAL;
	}
	n = MIN(cat->len - off, (size_t)CONFIG_ORCHARD_MCUMGR_CATALOG_CHUNK);
	ok = zcbor_tstr_put_lit(zse, "off") && zcbor_uint32_put(zse, off);
	if (ok && off == 0U) {
		ok = zcbor_tstr_put_lit(zse, "len") && zcbor_uint32_put(zse, (uint32_t)cat->len);
	}
	ok = ok && zcbor_tstr_put_lit(zse, "data") && zcbor_bstr_encode_ptr(zse, cat->doc + off, n);
	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

static bool ends_with(const char *s, const char *suffix)
{
	size_t a = strlen(s), b = strlen(suffix);

	return a >= b && strcmp(s + a - b, suffix) == 0;
}

/* One tree-entry; documents carry their header item verbatim */
static bool put_tree_entry(zcbor_state_t *zse, const char *path, uint32_t size, uint8_t fmt)
{
	/* Only used from the SMP thread */
	static uint8_t hdr[ORCHARD_DOC_HEADER_MAX];
	struct orchard_doc_header h;
	uint8_t st = orchard_store_flags(path);
	size_t hdr_len = 0;
	bool ok;

	if (fmt == ORCHARD_FMT_CBOR) {
		long n = orchard_port_read_file_at(path, 0, (char *)hdr, sizeof(hdr));

		if (n > 0 && orchard_doc_read_header(hdr, (size_t)n, &h) == ORCHARD_RC_OK) {
			hdr_len = h.len;
		} else {
			st |= ORCHARD_ST_INVALID;
		}
	}
	ok = zcbor_map_start_encode(zse, 5) && zcbor_tstr_put_lit(zse, "path") &&
	     put_str(zse, path) && zcbor_tstr_put_lit(zse, "size") && zcbor_uint32_put(zse, size) &&
	     zcbor_tstr_put_lit(zse, "st") && zcbor_uint32_put(zse, st) &&
	     zcbor_tstr_put_lit(zse, "fmt") && zcbor_uint32_put(zse, fmt);
	if (ok && hdr_len > 0U) {
		ok = zcbor_tstr_put_lit(zse, "hdr") && zcbor_bstr_encode_ptr(zse, hdr, hdr_len);
	}
	return ok && zcbor_map_end_encode(zse, 5);
}

/* Read: {"off"} -> {"trees": [tree-entry...], "total", "off"} */
static int orchard_mgmt_trees(struct smp_streamer *ctxt)
{
	/* Only used from the SMP thread */
	static char path[ORCHARD_STORE_PATH_LEN];
	static struct fs_dirent ent;
	zcbor_state_t *zse = ctxt->writer->zs;
	const char *dir = orchard_store_trees_dir();
	const char *fallback = orchard_store_fallback();
	struct fs_dir_t d;
	uint32_t off, index = 0, sent = 0;
	bool ok;

	if (!decode_off(ctxt->reader->zs, &off)) {
		return MGMT_ERR_EINVAL;
	}
	if (orchard_store_config() == NULL) {
		return MGMT_ERR_EBADSTATE;
	}
	ok = zcbor_tstr_put_lit(zse, "trees") &&
	     zcbor_list_start_encode(zse, CONFIG_ORCHARD_MCUMGR_TREES_PAGE);

	fs_dir_t_init(&d);
	if (ok && fs_opendir(&d, dir) == 0) {
		while (ok && fs_readdir(&d, &ent) == 0 && ent.name[0] != '\0') {
			size_t a = strlen(dir), b = strlen(ent.name);

			if (ent.type != FS_DIR_ENTRY_FILE || !ends_with(ent.name, ".obt") ||
			    a + 1U + b >= sizeof(path)) {
				continue;
			}
			if (index++ < off || sent >= CONFIG_ORCHARD_MCUMGR_TREES_PAGE) {
				continue;
			}
			memcpy(path, dir, a);
			path[a] = '/';
			memcpy(path + a + 1U, ent.name, b + 1U);
			ok = put_tree_entry(zse, path, (uint32_t)ent.size, ORCHARD_FMT_CBOR);
			sent++;
		}
		fs_closedir(&d);
	}
	if (ok && fallback != NULL && fs_stat(fallback, &ent) == 0) {
		if (index++ >= off && sent < CONFIG_ORCHARD_MCUMGR_TREES_PAGE) {
			ok = put_tree_entry(zse, fallback, (uint32_t)ent.size, ORCHARD_FMT_JSON);
			sent++;
		}
	}
	ok = ok && zcbor_list_end_encode(zse, CONFIG_ORCHARD_MCUMGR_TREES_PAGE) &&
	     zcbor_tstr_put_lit(zse, "total") && zcbor_uint32_put(zse, index) &&
	     zcbor_tstr_put_lit(zse, "off") && zcbor_uint32_put(zse, off);
	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

/* Write: {"path", ? "persist"} -> {"gen"}, or an error with its location */
static int orchard_mgmt_activate(struct smp_streamer *ctxt)
{
	/* Only used from the SMP thread */
	static char path[ORCHARD_STORE_PATH_LEN];
	static struct orchard_store_result res;
	zcbor_state_t *zse = ctxt->writer->zs;
	bool persist = true;
	int rc;

	if (!decode_path(ctxt->reader->zs, path, &persist)) {
		return MGMT_ERR_EINVAL;
	}
	rc = orchard_store_activate(path, persist, ACTIVATE_TIMEOUT, &res);
	if (rc != ORCHARD_RC_OK) {
		return group_error(zse, rc,
				   (rc == ORCHARD_RC_BUSY || rc == ORCHARD_RC_IN_PROGRESS) ? NULL
											   : &res.err);
	}
	return (zcbor_tstr_put_lit(zse, "gen") && zcbor_uint32_put(zse, res.gen))
		       ? MGMT_ERR_EOK
		       : MGMT_ERR_EMSGSIZE;
}

/* Write: {"path"} -> {} */
static int orchard_mgmt_delete(struct smp_streamer *ctxt)
{
	/* Only used from the SMP thread */
	static char path[ORCHARD_STORE_PATH_LEN];
	int rc;

	if (!decode_path(ctxt->reader->zs, path, NULL)) {
		return MGMT_ERR_EINVAL;
	}
	rc = orchard_store_delete(path);
	return (rc == ORCHARD_RC_OK) ? MGMT_ERR_EOK : group_error(ctxt->writer->zs, rc, NULL);
}

#if defined(CONFIG_ORCHARD_MCUMGR_BB)
/* A float in its shortest form: float16 if that keeps the value (§3 rule 5) */
static bool put_float(zcbor_state_t *zse, float f)
{
	uint16_t h = zcbor_float32_to_16(f);

	if (zcbor_float16_to_32(h) == f) {
		return zcbor_float16_bytes_put(zse, h);
	}
	return zcbor_float32_put(zse, f);
}

/* Read: {"off"} -> {"gen", "off", "v": [...]}: the running tree's blackboard table */
static int orchard_mgmt_bb(struct smp_streamer *ctxt)
{
	zcbor_state_t *zse = ctxt->writer->zs;
	const struct orchard_cbor_table *t = &mgmt_st.table;
	struct orchard_blackboard *bb;
	uint32_t off, gen;
	bool ok;
	int rc;

	if (!decode_off(ctxt->reader->zs, &off)) {
		return MGMT_ERR_EINVAL;
	}
	rc = lock_tree();
	if (rc != MGMT_ERR_EOK) {
		return rc;
	}
	gen = mgmt_tree->gen;
	bb = mgmt_tree->bb;
	orchard_store_status(&mgmt_st);
	k_mutex_unlock(mgmt_lock);
	if (!mgmt_st.running) {
		return group_error(zse, ORCHARD_RC_NO_TREE, NULL);
	}

	ok = zcbor_tstr_put_lit(zse, "gen") && zcbor_uint32_put(zse, gen) &&
	     zcbor_tstr_put_lit(zse, "off") && zcbor_uint32_put(zse, off) &&
	     zcbor_tstr_put_lit(zse, "v") && zcbor_list_start_encode(zse, ORCHARD_CBOR_MAX_BB);
	for (uint32_t i = off; ok && bb != NULL && i < t->num; i++) {
		int slot = t->slot[i];

		switch (bb->entries[slot].type) {
		case ORCHARD_BB_TYPE_BOOL:
			ok = zcbor_bool_put(zse, orchard_bb_get_bool(bb, slot));
			break;
		case ORCHARD_BB_TYPE_FLOAT:
			ok = put_float(zse, orchard_bb_get_float(bb, slot));
			break;
#if ORCHARD_DEMAND
		case ORCHARD_BB_TYPE_DEMAND:
			ok = zcbor_bool_put(zse, orchard_demand_live(orchard_bb_get_ptr(bb, slot)));
			break;
#endif
		default:
			ok = zcbor_int32_put(zse, orchard_bb_get_int(bb, slot));
			break;
		}
	}
	ok = ok && zcbor_list_end_encode(zse, ORCHARD_CBOR_MAX_BB);
	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}
#endif /* CONFIG_ORCHARD_MCUMGR_BB */

#if defined(CONFIG_ORCHARD_WASM)
/* How long a scan may take: loading every module and reloading the tree */
#define SCAN_TIMEOUT_MS 5000

/*
 * Read: {} -> {"dir", "leaves": [...], "cat": {"h", "len"}, "heap": {"used", "size"}}
 * Write: {} -> the same, after a scan of the directory and a reload of the tree;
 * {"delete": file} removes that file of the directory first (§7.11)
 */
static int leaves_report(struct smp_streamer *ctxt)
{
	zcbor_state_t *zse = ctxt->writer->zs;
	const struct orchard_wasm_status *res;
	uint8_t hash[8] = {0};
	uint32_t used, size;
	size_t n;
	bool ok;
	int rc = lock_tree();

	if (rc != MGMT_ERR_EOK) {
		return rc;
	}
	n = orchard_wasm_results(&res);
	ok = zcbor_tstr_put_lit(zse, "dir") && put_str(zse, orchard_wasm_dir()) &&
	     zcbor_tstr_put_lit(zse, "leaves") && zcbor_list_start_encode(zse, n);
	for (size_t i = 0; ok && i < n; i++) {
		const struct orchard_wasm_status *st = &res[i];

		ok = zcbor_map_start_encode(zse, 6) && zcbor_tstr_put_lit(zse, "file") &&
		     put_str(zse, st->file) && zcbor_tstr_put_lit(zse, "size") &&
		     zcbor_uint32_put(zse, st->size) && zcbor_tstr_put_lit(zse, "rc") &&
		     zcbor_uint32_put(zse, st->rc);
		if (ok && st->leaf[0] != '\0') {
			ok = zcbor_tstr_put_lit(zse, "name") && put_str(zse, st->leaf) &&
			     zcbor_tstr_put_lit(zse, "id") && zcbor_uint32_put(zse, st->id);
		}
		if (ok && st->msg[0] != '\0') {
			ok = zcbor_tstr_put_lit(zse, "msg") && put_str(zse, st->msg);
		}
		ok = ok && zcbor_map_end_encode(zse, 6);
	}
	ok = ok && zcbor_list_end_encode(zse, n);
	k_mutex_unlock(mgmt_lock);

	(void)orchard_catalog_hash(&orchard_wasm_catalog, hash);
	orchard_wasm_heap(&used, &size);
	ok = ok && zcbor_tstr_put_lit(zse, "cat") && zcbor_map_start_encode(zse, 2) &&
	     zcbor_tstr_put_lit(zse, "h") && zcbor_bstr_encode_ptr(zse, hash, sizeof(hash)) &&
	     zcbor_tstr_put_lit(zse, "len") && zcbor_uint32_put(zse, orchard_wasm_catalog.len) &&
	     zcbor_map_end_encode(zse, 2) && zcbor_tstr_put_lit(zse, "heap") &&
	     zcbor_map_start_encode(zse, 2) && zcbor_tstr_put_lit(zse, "used") &&
	     zcbor_uint32_put(zse, used) && zcbor_tstr_put_lit(zse, "size") &&
	     zcbor_uint32_put(zse, size) && zcbor_map_end_encode(zse, 2);
	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

/* Write: {? "delete": file name} -> the report, after the delete and a scan */
static int orchard_mgmt_leaves_scan(struct smp_streamer *ctxt)
{
	/* Only used from the SMP thread */
	static char file[sizeof(((struct orchard_wasm_status *)0)->file)];
	struct zcbor_string zfile = {0};
	size_t decoded;
	struct zcbor_map_decode_key_val decode[] = {
		ZCBOR_MAP_DECODE_KEY_DECODER("delete", zcbor_tstr_decode, &zfile),
	};
	int rc;

	if (orchard_wasm_dir() == NULL) {
		return MGMT_ERR_ENOTSUP;
	}
	if (zcbor_map_decode_bulk(ctxt->reader->zs, decode, ARRAY_SIZE(decode), &decoded) != 0) {
		return MGMT_ERR_EINVAL;
	}
	if (zfile.value == NULL) {
		rc = orchard_wasm_request_scan(SCAN_TIMEOUT_MS);
	} else {
		if (zfile.len == 0U || zfile.len >= sizeof(file)) {
			return group_error(ctxt->writer->zs, ORCHARD_RC_BAD_ARGUMENT, NULL);
		}
		memcpy(file, zfile.value, zfile.len);
		file[zfile.len] = '\0';
		rc = orchard_wasm_request_delete(file, SCAN_TIMEOUT_MS);
	}
	switch (rc) {
	case 0:
		return leaves_report(ctxt);
	case -EAGAIN:
		return group_error(ctxt->writer->zs, ORCHARD_RC_BUSY, NULL);
	case -EINVAL:
		return group_error(ctxt->writer->zs, ORCHARD_RC_BAD_ARGUMENT, NULL);
	default:
		/* no such file, or it could not be removed */
		return group_error(ctxt->writer->zs, ORCHARD_RC_IO, NULL);
	}
}

static int orchard_mgmt_leaves(struct smp_streamer *ctxt)
{
	return orchard_wasm_dir() != NULL ? leaves_report(ctxt) : MGMT_ERR_ENOTSUP;
}
#endif /* CONFIG_ORCHARD_WASM */

#if defined(CONFIG_MCUMGR_SMP_SUPPORT_ORIGINAL_PROTOCOL)
/* Orchard errors for SMP version 1 clients, which only get an MCUmgr code */
static int orchard_mgmt_translate_error(uint16_t err)
{
	switch (err) {
	case ORCHARD_RC_IO:
		return MGMT_ERR_ENOENT;
	case ORCHARD_RC_BUSY:
	case ORCHARD_RC_IN_PROGRESS:
		return MGMT_ERR_EBUSY;
	case ORCHARD_RC_REFUSED:
		return MGMT_ERR_EACCESSDENIED;
	case ORCHARD_RC_NO_TREE:
		return MGMT_ERR_EBADSTATE;
	case ORCHARD_RC_UNKNOWN:
		return MGMT_ERR_EUNKNOWN;
	default:
		return MGMT_ERR_EINVAL;
	}
}
#endif
#endif /* CONFIG_ORCHARD_STORE */

static const struct mgmt_handler orchard_mgmt_handlers[] = {
	[ORCHARD_MGMT_ID_TREE] = {.mh_read = orchard_mgmt_tree},
	[ORCHARD_MGMT_ID_STATUS] = {.mh_read = orchard_mgmt_status},
	[ORCHARD_MGMT_ID_RELOAD] = {.mh_write = orchard_mgmt_reload},
#if defined(CONFIG_ORCHARD_STORE)
	[ORCHARD_MGMT_ID_INFO] = {.mh_read = orchard_mgmt_info},
	[ORCHARD_MGMT_ID_CATALOG] = {.mh_read = orchard_mgmt_catalog},
	[ORCHARD_MGMT_ID_TREES] = {.mh_read = orchard_mgmt_trees},
	[ORCHARD_MGMT_ID_ACTIVATE] = {.mh_write = orchard_mgmt_activate},
	[ORCHARD_MGMT_ID_DELETE] = {.mh_write = orchard_mgmt_delete},
#if defined(CONFIG_ORCHARD_MCUMGR_BB)
	[ORCHARD_MGMT_ID_BB] = {.mh_read = orchard_mgmt_bb},
#endif
#if defined(CONFIG_ORCHARD_WASM)
	[ORCHARD_MGMT_ID_LEAVES] = {.mh_read = orchard_mgmt_leaves,
				    .mh_write = orchard_mgmt_leaves_scan},
#endif
#endif
};

static struct mgmt_group orchard_mgmt_group = {
	.mg_handlers = orchard_mgmt_handlers,
	.mg_handlers_count = ARRAY_SIZE(orchard_mgmt_handlers),
	.mg_group_id = CONFIG_ORCHARD_MCUMGR_GROUP_ID,
#if IS_ENABLED(CONFIG_MCUMGR_GRP_ENUM_DETAILS_NAME)
	.mg_group_name = "orchard",
#endif
#if defined(CONFIG_ORCHARD_STORE) && defined(CONFIG_MCUMGR_SMP_SUPPORT_ORIGINAL_PROTOCOL)
	.mg_translate_error = orchard_mgmt_translate_error,
#endif
};

static void orchard_mgmt_register_group(void)
{
	mgmt_register_group(&orchard_mgmt_group);
}

MCUMGR_HANDLER_DEFINE(orchard_mgmt, orchard_mgmt_register_group);
