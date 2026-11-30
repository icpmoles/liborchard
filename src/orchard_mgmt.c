/*
 * SPDX-License-Identifier: MIT
 *
 * MCUmgr group for orchard trees: structure, last-tick status, reload, and
 * with CONFIG_ORCHARD_STORE the orchard protocol's commands 3 to 9 (§7).
 *
 * The payloads are decoded and encoded by code that zcbor generates from the
 * protocol's CDDL (smp/orchard_smp.h, scripts/orchard_smp_codegen.py): each
 * handler fills a response struct, and the generated encoder writes it, keys
 * in the protocol's order (§3 rule 3), into the map MCUmgr opened.
 */

#include <zephyr/kernel.h>
#include <zephyr/mgmt/mcumgr/mgmt/mgmt.h>
#include <zephyr/mgmt/mcumgr/mgmt/handlers.h>
#include <zephyr/mgmt/mcumgr/smp/smp.h>
#include <zephyr/sys/byteorder.h>
#include <string.h>
#include <zcbor_common.h>

#include <orchard/orchard_mgmt.h>
#include <orchard/orchard_report.h>
#include <orchard/orchard_trace.h>

#include "blackboard.h"
#include "smp/orchard_smp.h"

#if defined(CONFIG_ORCHARD_STORE)
#include <zephyr/fs/fs.h>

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
#define ORCHARD_MGMT_ID_PVEC 10
#define ORCHARD_MGMT_ID_TRACE 11
#define ORCHARD_MGMT_ID_STATS 12

/* Version of the orchard device protocol (§3.1) */
#define PROTOCOL_VERSION 1
/* How long activate waits for the ticking thread (§7.7) */
#define ACTIVATE_TIMEOUT K_MSEC(1000)

/* Status byte: bits 0-1 enum orchard_status, bit 2 ticked during the last tick */
#define STATUS_TICKED 0x04U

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

static struct zcbor_string zstr(const char *s)
{
	return (struct zcbor_string){.value = (const uint8_t *)s, .len = strlen(s)};
}

static struct zcbor_string zbytes(const void *p, size_t n)
{
	return (struct zcbor_string){.value = p, .len = n};
}

/*
 * The response being built. The SMP thread runs one handler at a time, and
 * the response is encoded before the handler returns.
 */
static union {
	struct tree_rsp_body_r tree;
	struct status_rsp_body_r status;
#if defined(CONFIG_ORCHARD_STORE)
	struct info_rsp_body_r info;
	struct catalog_rsp_body_r catalog;
	struct trees_rsp_body_r trees;
	struct activate_rsp_body_gen activate;
	struct bb_rsp_body_r bb;
	struct leaves_rsp_body_r leaves;
#if defined(CONFIG_ORCHARD_MCUMGR_PVEC_MAX)
	struct pvec_rsp_body_r pvec;
#endif
#if defined(CONFIG_ORCHARD_MCUMGR_TRACE_CHUNK)
	struct trace_rsp_body_r trace;
#endif
#if defined(CONFIG_ORCHARD_MCUMGR_STATS_PAGE)
	struct stats_rsp_body_r stats;
#endif
#endif
} rsp;

/* Only used from the SMP thread: the strings of the node descriptions */
static char labels[ORCHARD_SMP_MAX_NODES][LABEL_MAX];

struct tree_ctx {
	size_t off;
	size_t end;
};

static void describe_node(void *ctx, const struct orchard_node *node, size_t index,
			  unsigned int depth)
{
	struct tree_ctx *tc = ctx;
	struct tree_rsp_body_r *r = &rsp.tree;
	struct node_desc *nd;
	const char *leaf = orchard_node_leaf_name(node);
	const char *slot = orchard_node_slot_ref(mgmt_tree, node);
	size_t i = r->tree_rsp_body_nodes_node_desc_m_count;
	size_t len;

	if (index < tc->off || index >= tc->end || i >= ORCHARD_SMP_MAX_NODES) {
		return;
	}
	nd = &r->tree_rsp_body_nodes_node_desc_m[i];
	*nd = (struct node_desc){0};
	nd->node_desc_t = zstr(orchard_node_type_name(node));
	nd->node_desc_d = depth;
#if ORCHARD_NODE_IDS
	/* Stable across loads of the same tree (spec 5.10); computed if there is no storage */
	nd->node_desc_i.node_desc_i = orchard_node_id(mgmt_tree, node);
	nd->node_desc_i_present = true;
#endif
	if (leaf != NULL) {
		nd->node_desc_n.node_desc_n = zstr(leaf);
		nd->node_desc_n_present = true;
	}
	if (orchard_node_has_arg(node)) {
		const char *ref = orchard_node_arg_ref(mgmt_tree, node);

		/* A bound arg is the entry's name, not its slot */
		if (ref != NULL) {
			nd->node_desc_b.node_desc_b = zstr(ref);
			nd->node_desc_b_present = true;
		} else {
			/* A "$pN" arg is reported as its current value */
			nd->node_desc_a.node_desc_a = orchard_node_arg(mgmt_tree, node);
			nd->node_desc_a_present = true;
		}
	}
	if (slot != NULL) {
		nd->node_desc_k.node_desc_k = zstr(slot);
		nd->node_desc_k_present = true;
	}
	/* Ready to show: hosts need not know every node type */
	len = orchard_node_label(mgmt_tree, node, labels[i], sizeof(labels[i]));
	nd->node_desc_l = zbytes(labels[i], len);
	r->tree_rsp_body_nodes_node_desc_m_count = i + 1;
}

/*
 * Read: {"off"?} -> {"gen", "off", "nodes": [node-desc...], "total"}
 * node-desc: {"a"? or "b"?, "d", "k"?, "l", "n"?, "t"}: "a" literal arg, "b" the
 * blackboard entry the arg is bound to, "k" key / out / resource entry, "l" the
 * node as `bt tree` shows it, e.g. "check {button0} == true"
 */
static int orchard_mgmt_tree(struct smp_streamer *ctxt)
{
	struct tree_req req;
	struct tree_ctx tc;
	struct tree_rsp_body_r *r = &rsp.tree;
	size_t total;
	bool ok;
	int rc;

	if (!orchard_smp_req_tree(ctxt->reader->zs, &req)) {
		return MGMT_ERR_EINVAL;
	}

	rc = lock_tree();
	if (rc != MGMT_ERR_EOK) {
		return rc;
	}

	total = orchard_node_count(mgmt_tree);
	tc.off = MIN(req.tree_req_off_present ? req.tree_req_off.tree_req_off : 0U, total);
	tc.end = MIN(tc.off + ORCHARD_SMP_MAX_NODES, total);
	r->tree_rsp_body_gen = mgmt_tree->gen;
	r->tree_rsp_body_off = tc.off;
	r->tree_rsp_body_total = total;
	r->tree_rsp_body_nodes_node_desc_m_count = 0;
	orchard_visit(mgmt_tree, describe_node, &tc);
	/* The names point into the tree: encode before letting go of it */
	ok = orchard_smp_rsp_tree(ctxt->writer->zs, r);

	k_mutex_unlock(mgmt_lock);
	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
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

/* Read: {} -> {"s": bstr, one status byte per node in pre-order, "gen", "tick"} */
static int orchard_mgmt_status(struct smp_streamer *ctxt)
{
	/* Only used under the SMP thread, and filled under the tree lock */
	static uint8_t status[CONFIG_ORCHARD_MCUMGR_MAX_NODES];
	struct status_ctx sc = {.buf = status, .cap = ARRAY_SIZE(status)};
	struct status_rsp_body_r *r = &rsp.status;
	int rc;

	rc = lock_tree();
	if (rc != MGMT_ERR_EOK) {
		return rc;
	}
	orchard_visit(mgmt_tree, collect_status, &sc);
	r->status_rsp_body_s =
		zbytes(status, MIN(orchard_node_count(mgmt_tree), ARRAY_SIZE(status)));
	r->status_rsp_body_gen = mgmt_tree->gen;
	r->status_rsp_body_tick = mgmt_tree->ticks;
	k_mutex_unlock(mgmt_lock);

	return orchard_smp_rsp_status(ctxt->writer->zs, r) ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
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

/* Where a load failed, the fields the loader knows; false if it knows none */
static bool err_loc(struct err_loc *loc, const struct orchard_load_error *e)
{
	*loc = (struct err_loc){
		.err_loc_def = {(uint32_t)e->def},
		.err_loc_def_present = e->def >= 0,
		.err_loc_off = {(uint32_t)e->off},
		.err_loc_off_present = e->off >= 0,
		.err_loc_sec = {(uint32_t)e->sec},
		.err_loc_sec_present = e->sec >= 0,
		.err_loc_node = {(uint32_t)e->node},
		.err_loc_node_present = e->node >= 0,
		.err_loc_port = {(uint32_t)e->port},
		.err_loc_port_present = e->port >= 0,
	};
	return loc->err_loc_def_present || loc->err_loc_off_present ||
	       loc->err_loc_sec_present || loc->err_loc_node_present ||
	       loc->err_loc_port_present;
}

/*
 * An orchard error (§6.3) as an SMP version 2 group error, after its location
 * ("at" sorts before MCUmgr's "err")
 */
static int group_error(zcbor_state_t *zse, int rc, const struct orchard_load_error *e)
{
	struct err_at_at at;
	bool ok = true;

	if (e != NULL && err_loc(&at.err_at_at, e)) {
		ok = orchard_smp_rsp_err_at(zse, &at);
	}
	ok = ok && smp_add_cmd_err(zse, CONFIG_ORCHARD_MCUMGR_GROUP_ID, (uint16_t)rc);
	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

/* A path of a request into a C string */
static bool copy_path(char *path, const struct zcbor_string *zpath)
{
	if (zpath->len == 0U || zpath->len >= ORCHARD_STORE_PATH_LEN) {
		return false;
	}
	memcpy(path, zpath->value, zpath->len);
	path[zpath->len] = '\0';
	return true;
}

static struct cat_info cat_info(const struct orchard_catalog *cat, uint8_t hash[8])
{
	(void)orchard_catalog_hash(cat, hash);
	return (struct cat_info){
		.cat_info_h = zbytes(hash, 8),
		.cat_info_len = (cat != NULL) ? (uint32_t)cat->len : 0U,
	};
}

/* Read: {} -> {"v", "fs"?, "up", "cat", "mem"?, "run"?, "last"?} */
static int orchard_mgmt_info(struct smp_streamer *ctxt)
{
	/* Only used from the SMP thread */
	static uint8_t hash[8];
	const struct orchard_store_config *cfg = orchard_store_config();
	struct orchard_store_status *st = &mgmt_st;
	struct orchard_store_result *last = &st->last;
	struct info_rsp_body_r *r = &rsp.info;
	struct fs_statvfs sv;
	uint32_t gen, ticks;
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

	*r = (struct info_rsp_body_r){
		.info_rsp_body_v = PROTOCOL_VERSION,
		.info_rsp_body_up = {(uint64_t)k_uptime_get()},
		.info_rsp_body_up_present = true,
		.info_rsp_body_cat = cat_info(cfg->catalog, hash),
	};
	if (st->running) {
		struct run_info *run = &r->info_rsp_body_run.info_rsp_body_run;

		r->info_rsp_body_run_present = true;
		run->run_info_path = zstr(st->path);
		run->run_info_gen = gen;
		run->run_info_ticks = ticks;
		run->run_info_fmt.tree_format_choice = st->fmt;
		if (st->has_header) {
			run->run_info_crc = (struct run_info_crc){st->crc};
			run->run_info_crc_present = true;
			run->run_info_rev = (struct run_info_rev){st->rev};
			run->run_info_rev_present = true;
		}
		if (st->has_uuid) {
			run->run_info_uuid.run_info_uuid = zbytes(st->uuid, sizeof(st->uuid));
			run->run_info_uuid_present = true;
		}
	}
	if (last->path[0] != '\0' || last->rc != 0) {
		struct load_result *lr = &r->info_rsp_body_last.info_rsp_body_last;

		r->info_rsp_body_last_present = true;
		lr->load_result_path = zstr(last->path);
		lr->load_result_rc = last->rc;
		lr->load_result_at_present =
			last->rc != 0 && err_loc(&lr->load_result_at.load_result_at, &last->err);
	}
	if (fs_statvfs(cfg->dir, &sv) == 0) {
		r->info_rsp_body_fs_present = true;
		r->info_rsp_body_fs.fs_size = (uint32_t)(sv.f_frsize * sv.f_blocks);
		r->info_rsp_body_fs.fs_free = (uint32_t)(sv.f_frsize * sv.f_bfree);
	}
	/* Not in the catalog: it would change the catalog hash with every build */
	if ((uintptr_t)_flash_used != 0U || (uintptr_t)_image_ram_size != 0U) {
		struct info_rsp_body_mem_r *mem = &r->info_rsp_body_mem;

		r->info_rsp_body_mem_present = true;
		mem->mem_flash = (struct mem_flash){(uint32_t)(uintptr_t)_flash_used};
		mem->mem_flash_present = (uintptr_t)_flash_used != 0U;
		mem->mem_ram = (struct mem_ram){(uint32_t)(uintptr_t)_image_ram_size};
		mem->mem_ram_present = (uintptr_t)_image_ram_size != 0U;
	}

	return orchard_smp_rsp_info(ctxt->writer->zs, r) ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

/* Read: {"off"} -> {"len" (off 0 only), "off", "data"}: the catalog document in chunks */
static int orchard_mgmt_catalog(struct smp_streamer *ctxt)
{
	const struct orchard_store_config *cfg = orchard_store_config();
	const struct orchard_catalog *cat = (cfg != NULL) ? cfg->catalog : NULL;
	struct catalog_rsp_body_r *r = &rsp.catalog;
	struct catalog_req req;
	uint32_t off;

	if (!orchard_smp_req_catalog(ctxt->reader->zs, &req)) {
		return MGMT_ERR_EINVAL;
	}
	if (cat == NULL) {
		return MGMT_ERR_ENOTSUP;
	}
	off = req.catalog_req_off;
	if (off > cat->len) {
		return MGMT_ERR_EINVAL;
	}
	*r = (struct catalog_rsp_body_r){
		.catalog_rsp_body_len = {(uint32_t)cat->len},
		.catalog_rsp_body_len_present = off == 0U,
		.catalog_rsp_body_off = off,
		.catalog_rsp_body_data = zbytes(cat->doc + off, MIN(cat->len - off,
				(size_t)CONFIG_ORCHARD_MCUMGR_CATALOG_CHUNK)),
	};
	return orchard_smp_rsp_catalog(ctxt->writer->zs, r) ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

static bool ends_with(const char *s, const char *suffix)
{
	size_t a = strlen(s), b = strlen(suffix);

	return a >= b && strcmp(s + a - b, suffix) == 0;
}

/* Only used from the SMP thread: the strings of a page of tree entries */
static char tree_paths[ORCHARD_SMP_MAX_TREES][ORCHARD_STORE_PATH_LEN];
static uint8_t tree_hdrs[ORCHARD_SMP_MAX_TREES][ORCHARD_DOC_HEADER_MAX];

/* The next tree-entry of the page; documents carry their header item verbatim */
static void add_tree_entry(const char *dir, const char *name, uint32_t size, uint8_t fmt)
{
	struct trees_rsp_body_r *r = &rsp.trees;
	size_t i = r->trees_rsp_body_trees_tree_entry_m_count;
	struct tree_entry *te = &r->trees_rsp_body_trees_tree_entry_m[i];
	char *path = tree_paths[i];
	struct orchard_doc_header h;
	uint8_t st;

	if (dir != NULL) {
		size_t a = strlen(dir);

		memcpy(path, dir, a);
		path[a] = '/';
		strcpy(path + a + 1U, name);
	} else {
		strcpy(path, name);
	}
	st = orchard_store_flags(path);
	*te = (struct tree_entry){
		.tree_entry_fmt = {.tree_format_choice = fmt},
		.tree_entry_path = zstr(path),
		.tree_entry_size = size,
	};
	if (fmt == ORCHARD_FMT_CBOR) {
		long n = orchard_port_read_file_at(path, 0, (char *)tree_hdrs[i],
						   sizeof(tree_hdrs[i]));

		if (n > 0 &&
		    orchard_doc_read_header(tree_hdrs[i], (size_t)n, &h) == ORCHARD_RC_OK) {
			te->tree_entry_hdr.tree_entry_hdr = zbytes(tree_hdrs[i], h.len);
			te->tree_entry_hdr_present = h.len > 0U;
		} else {
			st |= ORCHARD_ST_INVALID;
		}
	}
	te->tree_entry_st = st;
	r->trees_rsp_body_trees_tree_entry_m_count = i + 1;
}

/* Read: {"off"?} -> {"off", "total", "trees": [tree-entry...]} */
static int orchard_mgmt_trees(struct smp_streamer *ctxt)
{
	/* Only used from the SMP thread */
	static struct fs_dirent ent;
	const char *dir = orchard_store_trees_dir();
	const char *fallback = orchard_store_fallback();
	struct trees_rsp_body_r *r = &rsp.trees;
	struct trees_req req;
	struct fs_dir_t d;
	uint32_t off, index = 0;

	if (!orchard_smp_req_trees(ctxt->reader->zs, &req)) {
		return MGMT_ERR_EINVAL;
	}
	if (orchard_store_config() == NULL) {
		return MGMT_ERR_EBADSTATE;
	}
	off = req.trees_req_off_present ? req.trees_req_off.trees_req_off : 0U;
	r->trees_rsp_body_trees_tree_entry_m_count = 0;

	fs_dir_t_init(&d);
	if (fs_opendir(&d, dir) == 0) {
		while (fs_readdir(&d, &ent) == 0 && ent.name[0] != '\0') {
			if (ent.type != FS_DIR_ENTRY_FILE || !ends_with(ent.name, ".obt") ||
			    strlen(dir) + 1U + strlen(ent.name) >= ORCHARD_STORE_PATH_LEN) {
				continue;
			}
			if (index++ < off ||
			    r->trees_rsp_body_trees_tree_entry_m_count >= ORCHARD_SMP_MAX_TREES) {
				continue;
			}
			add_tree_entry(dir, ent.name, (uint32_t)ent.size, ORCHARD_FMT_CBOR);
		}
		fs_closedir(&d);
	}
	if (fallback != NULL && strlen(fallback) < ORCHARD_STORE_PATH_LEN &&
	    fs_stat(fallback, &ent) == 0) {
		if (index++ >= off &&
		    r->trees_rsp_body_trees_tree_entry_m_count < ORCHARD_SMP_MAX_TREES) {
			add_tree_entry(NULL, fallback, (uint32_t)ent.size, ORCHARD_FMT_JSON);
		}
	}
	r->trees_rsp_body_off = off;
	r->trees_rsp_body_total = index;
	return orchard_smp_rsp_trees(ctxt->writer->zs, r) ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

/* Write: {"path", ? "persist"} -> {"gen"}, or an error with its location */
static int orchard_mgmt_activate(struct smp_streamer *ctxt)
{
	/* Only used from the SMP thread */
	static char path[ORCHARD_STORE_PATH_LEN];
	static struct orchard_store_result res;
	zcbor_state_t *zse = ctxt->writer->zs;
	struct activate_req req;
	bool persist;
	int rc;

	if (!orchard_smp_req_activate(ctxt->reader->zs, &req) ||
	    !copy_path(path, &req.activate_req_path)) {
		return MGMT_ERR_EINVAL;
	}
	persist = !req.activate_req_persist_present ||
		  req.activate_req_persist.activate_req_persist;
	rc = orchard_store_activate(path, persist, ACTIVATE_TIMEOUT, &res);
	if (rc != ORCHARD_RC_OK) {
		return group_error(zse, rc,
				   (rc == ORCHARD_RC_BUSY || rc == ORCHARD_RC_IN_PROGRESS) ? NULL
											   : &res.err);
	}
	rsp.activate.activate_rsp_body_gen = res.gen;
	return orchard_smp_rsp_activate(zse, &rsp.activate) ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

/* Write: {"path"} -> {} */
static int orchard_mgmt_delete(struct smp_streamer *ctxt)
{
	/* Only used from the SMP thread */
	static char path[ORCHARD_STORE_PATH_LEN];
	struct delete_req req;
	int rc;

	if (!orchard_smp_req_delete(ctxt->reader->zs, &req) ||
	    !copy_path(path, &req.delete_req_path)) {
		return MGMT_ERR_EINVAL;
	}
	rc = orchard_store_delete(path);
	return (rc == ORCHARD_RC_OK) ? MGMT_ERR_EOK : group_error(ctxt->writer->zs, rc, NULL);
}

#if defined(CONFIG_ORCHARD_MCUMGR_BB) || defined(CONFIG_ORCHARD_MCUMGR_PVEC_MAX)
/* A float in its shortest form: float16 if that keeps the value (§3 rule 5) */
static struct literal_r float_literal(float f)
{
	if (zcbor_float16_to_32(zcbor_float32_to_16(f)) == f) {
		return (struct literal_r){.literal_float16 = f, .literal_choice = literal_float16_c};
	}
	return (struct literal_r){.literal_float32 = f, .literal_choice = literal_float32_c};
}
#endif

#if defined(CONFIG_ORCHARD_MCUMGR_BB)
/* Read: {"off"?} -> {"v": [...], "gen", "off"}: the running tree's blackboard table */
static int orchard_mgmt_bb(struct smp_streamer *ctxt)
{
	const struct orchard_cbor_table *t = &mgmt_st.table;
	struct bb_rsp_body_r *r = &rsp.bb;
	struct orchard_blackboard *bb;
	struct bb_req req;
	size_t n = 0;
	uint32_t off;
	int rc;

	if (!orchard_smp_req_bb(ctxt->reader->zs, &req)) {
		return MGMT_ERR_EINVAL;
	}
	off = req.bb_req_off_present ? req.bb_req_off.bb_req_off : 0U;
	rc = lock_tree();
	if (rc != MGMT_ERR_EOK) {
		return rc;
	}
	r->bb_rsp_body_gen = mgmt_tree->gen;
	bb = mgmt_tree->bb;
	orchard_store_status(&mgmt_st);
	for (uint32_t i = off; bb != NULL && i < t->num && n < ORCHARD_SMP_MAX_BB; i++) {
		struct literal_r *v = &r->bb_rsp_body_v_literal_m[n++];
		int slot = t->slot[i];

		switch (bb->entries[slot].type) {
		case ORCHARD_BB_TYPE_BOOL:
			*v = (struct literal_r){.literal_bool = orchard_bb_get_bool(bb, slot),
						.literal_choice = literal_bool_c};
			break;
		case ORCHARD_BB_TYPE_FLOAT:
			*v = float_literal(orchard_bb_get_float(bb, slot));
			break;
#if ORCHARD_DEMAND
		case ORCHARD_BB_TYPE_DEMAND:
			*v = (struct literal_r){
				.literal_bool = orchard_demand_live(orchard_bb_get_ptr(bb, slot)),
				.literal_choice = literal_bool_c};
			break;
#endif
		default:
			*v = (struct literal_r){.literal_i32_m = orchard_bb_get_int(bb, slot),
						.literal_choice = literal_i32_m_c};
			break;
		}
	}
	k_mutex_unlock(mgmt_lock);
	if (!mgmt_st.running) {
		return group_error(ctxt->writer->zs, ORCHARD_RC_NO_TREE, NULL);
	}
	r->bb_rsp_body_off = off;
	r->bb_rsp_body_v_literal_m_count = n;
	return orchard_smp_rsp_bb(ctxt->writer->zs, r) ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}
#endif /* CONFIG_ORCHARD_MCUMGR_BB */

#if defined(CONFIG_ORCHARD_MCUMGR_PVEC_MAX)
/*
 * Read: {} -> {"v", "gen", "need"}. Write: {"v"?, "seed"?, "persist"?, "restart"?}:
 * set the vector, seed, restart, between two ticks (the tree lock), then as a read.
 */
static int orchard_mgmt_pvec(struct smp_streamer *ctxt)
{
	struct pvec_rsp_body_r *r = &rsp.pvec;
	struct pvec_req req;
	size_t n;
	int rc;

	if (!orchard_smp_req_pvec(ctxt->reader->zs, &req)) {
		return MGMT_ERR_EINVAL;
	}
	rc = lock_tree();
	if (rc != MGMT_ERR_EOK) {
		return rc;
	}
	if (mgmt_tree->pvec == NULL) {
		k_mutex_unlock(mgmt_lock);
		return MGMT_ERR_ENOTSUP;
	}
	if (req.pvec_req_v_present) {
		const struct pvec_req_v_r *v = &req.pvec_req_v;

		n = v->pvec_req_v_literal_m_count;
		if (n > mgmt_tree->pvec_size || n < mgmt_tree->pvec_need) {
			k_mutex_unlock(mgmt_lock);
			return group_error(ctxt->writer->zs,
					   (n > mgmt_tree->pvec_size) ? ORCHARD_RC_TOO_LARGE
								      : ORCHARD_RC_BAD_ARGUMENT,
					   NULL);
		}
		for (size_t i = 0; i < mgmt_tree->pvec_size; i++) {
			const struct literal_r *l = &v->pvec_req_v_literal_m[i];

			if (i >= n) {
				(void)orchard_pvec_set_int(mgmt_tree, i, 0);
			} else if (l->literal_choice == literal_float16_c) {
				(void)orchard_pvec_set_float(mgmt_tree, i, l->literal_float16);
			} else if (l->literal_choice == literal_float32_c) {
				(void)orchard_pvec_set_float(mgmt_tree, i, l->literal_float32);
			} else if (l->literal_choice == literal_bool_c) {
				(void)orchard_pvec_set_int(mgmt_tree, i, l->literal_bool ? 1 : 0);
			} else {
				(void)orchard_pvec_set_int(mgmt_tree, i, l->literal_i32_m);
			}
		}
	}
	if (req.pvec_req_seed_present) {
		orchard_seed(mgmt_tree, req.pvec_req_seed.pvec_req_seed);
	}
	if (req.pvec_req_persist_present && req.pvec_req_persist.pvec_req_persist) {
		/* NAME.opv next to the running document (§7.9) */
		rc = orchard_store_save_pvec();
		if (rc != ORCHARD_RC_OK) {
			k_mutex_unlock(mgmt_lock);
			return group_error(ctxt->writer->zs, rc, NULL);
		}
	}
	if (req.pvec_req_restart_present && req.pvec_req_restart.pvec_req_restart) {
		orchard_restart(mgmt_tree);
	}
	n = MIN(mgmt_tree->pvec_size, (size_t)ORCHARD_SMP_MAX_PVEC);
	for (size_t i = 0; i < n; i++) {
		const struct orchard_pv *pv = &mgmt_tree->pvec[i];

		r->pvec_rsp_body_v_literal_m[i] =
			(pv->type == ORCHARD_PV_FLOAT)
				? float_literal(pv->v.f)
				: (struct literal_r){.literal_i32_m = pv->v.i,
						     .literal_choice = literal_i32_m_c};
	}
	r->pvec_rsp_body_v_literal_m_count = n;
	r->pvec_rsp_body_gen = mgmt_tree->gen;
	r->pvec_rsp_body_need = (uint32_t)mgmt_tree->pvec_need;
	k_mutex_unlock(mgmt_lock);
	return orchard_smp_rsp_pvec(ctxt->writer->zs, r) ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}
#endif /* CONFIG_ORCHARD_MCUMGR_PVEC_MAX */

#if defined(CONFIG_ORCHARD_MCUMGR_TRACE_CHUNK)
static uint8_t trace_buf[CONFIG_ORCHARD_MCUMGR_TRACE_CHUNK * 8];

/* Read: {"max"?} -> {"r", "gen", "drop", "left"}: takes the oldest records of the ring */
static int orchard_mgmt_trace(struct smp_streamer *ctxt)
{
	struct trace_rsp_body_r *r = &rsp.trace;
	struct trace_req req;
	struct orchard_trace_rec rec;
	uint32_t max = CONFIG_ORCHARD_MCUMGR_TRACE_CHUNK;
	size_t n = 0;
	int rc;

	if (!orchard_smp_req_trace(ctxt->reader->zs, &req)) {
		return MGMT_ERR_EINVAL;
	}
	if (req.trace_req_max_present) {
		max = MIN(max, req.trace_req_max.trace_req_max);
	}
	rc = lock_tree();
	if (rc != MGMT_ERR_EOK) {
		return rc;
	}
	if (mgmt_tree->trace == NULL) {
		k_mutex_unlock(mgmt_lock);
		return MGMT_ERR_ENOTSUP;
	}
	while (n < max && orchard_trace_read(mgmt_tree, &rec, 1) == 1U) {
		uint8_t *b = &trace_buf[n++ * 8U];

		sys_put_le32(rec.tick, b);
		sys_put_le16(rec.node, b + 4);
		b[6] = rec.status;
		b[7] = rec.prev;
	}
	r->trace_rsp_body_gen = mgmt_tree->gen;
	r->trace_rsp_body_drop = orchard_trace_dropped(mgmt_tree);
	r->trace_rsp_body_left = (uint32_t)orchard_trace_pending(mgmt_tree);
	k_mutex_unlock(mgmt_lock);
	r->trace_rsp_body_r = zbytes(trace_buf, n * 8U);
	return orchard_smp_rsp_trace(ctxt->writer->zs, r) ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}
#endif /* CONFIG_ORCHARD_MCUMGR_TRACE_CHUNK */

#if defined(CONFIG_ORCHARD_MCUMGR_STATS_PAGE)
/* Read: {"off"?, "reset"?} -> {"s", "gen", "off", "total"}: counters by runtime node */
static int orchard_mgmt_stats(struct smp_streamer *ctxt)
{
	struct stats_rsp_body_r *r = &rsp.stats;
	struct stats_req req;
	uint32_t off;
	size_t n = 0;
	int rc;

	if (!orchard_smp_req_stats(ctxt->reader->zs, &req)) {
		return MGMT_ERR_EINVAL;
	}
	off = req.stats_req_off_present ? req.stats_req_off.stats_req_off : 0U;
	rc = lock_tree();
	if (rc != MGMT_ERR_EOK) {
		return rc;
	}
	if (mgmt_tree->stats == NULL) {
		k_mutex_unlock(mgmt_lock);
		return MGMT_ERR_ENOTSUP;
	}
	for (size_t i = off; i < mgmt_tree->used && n < ORCHARD_SMP_MAX_STATS; i++) {
		const struct orchard_node_stats *st = orchard_stats_of(mgmt_tree, &mgmt_tree->pool[i]);
		struct node_stats *o = &r->stats_rsp_body_s_node_stats_m[n++];

		if (st == NULL) {
			*o = (struct node_stats){0};
			continue;
		}
		o->node_stats_ticks = st->ticks;
		o->node_stats_successes = st->successes;
		o->node_stats_failures = st->failures;
		o->node_stats_running = st->running;
		o->node_stats_halts = st->halts;
		o->node_stats_running_ms = st->running_ms;
	}
	if (req.stats_req_reset_present && req.stats_req_reset.stats_req_reset) {
		orchard_stats_reset(mgmt_tree);
	}
	r->stats_rsp_body_s_node_stats_m_count = n;
	r->stats_rsp_body_gen = mgmt_tree->gen;
	r->stats_rsp_body_off = off;
	r->stats_rsp_body_total = (uint32_t)mgmt_tree->used;
	k_mutex_unlock(mgmt_lock);
	return orchard_smp_rsp_stats(ctxt->writer->zs, r) ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}
#endif /* CONFIG_ORCHARD_MCUMGR_STATS_PAGE */

#if defined(CONFIG_ORCHARD_WASM)
/* How long a scan may take: loading every module and reloading the tree */
#define SCAN_TIMEOUT_MS 5000

/*
 * Read: {} -> {"cat": {"h", "len"}, "dir", "heap": {"size", "used"}, "leaves": [...]}
 * Write: {} -> the same, after a scan of the directory and a reload of the tree;
 * {"delete": file} removes that file of the directory first (§7.11)
 */
static int leaves_report(struct smp_streamer *ctxt)
{
	/* Only used from the SMP thread */
	static uint8_t hash[8];
	struct leaves_rsp_body_r *r = &rsp.leaves;
	const struct orchard_wasm_status *res;
	size_t n;
	bool ok;
	int rc = lock_tree();

	if (rc != MGMT_ERR_EOK) {
		return rc;
	}
	n = MIN(orchard_wasm_results(&res), (size_t)ORCHARD_SMP_MAX_LEAVES);
	for (size_t i = 0; i < n; i++) {
		const struct orchard_wasm_status *st = &res[i];
		struct leaf_scan *ls = &r->leaves_rsp_body_leaves_leaf_scan_m[i];

		*ls = (struct leaf_scan){
			.leaf_scan_rc = st->rc,
			.leaf_scan_file = zstr(st->file),
			.leaf_scan_size = st->size,
		};
		if (st->leaf[0] != '\0') {
			ls->leaf_scan_name = (struct leaf_scan_name){zstr(st->leaf)};
			ls->leaf_scan_name_present = true;
			ls->leaf_scan_id = (struct leaf_scan_id){st->id};
			ls->leaf_scan_id_present = true;
		}
		if (st->msg[0] != '\0') {
			ls->leaf_scan_msg = (struct leaf_scan_msg){zstr(st->msg)};
			ls->leaf_scan_msg_present = true;
		}
	}
	r->leaves_rsp_body_leaves_leaf_scan_m_count = n;
	r->leaves_rsp_body_dir = zstr(orchard_wasm_dir());
	r->leaves_rsp_body_cat = cat_info(&orchard_wasm_catalog, hash);
	orchard_wasm_heap(&r->heap_used, &r->heap_size);
	/* The scan results stay put while the tree lock is held */
	ok = orchard_smp_rsp_leaves(ctxt->writer->zs, r);
	k_mutex_unlock(mgmt_lock);
	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

/* Write: {? "delete": file name} -> the report, after the delete and a scan */
static int orchard_mgmt_leaves_scan(struct smp_streamer *ctxt)
{
	/* Only used from the SMP thread */
	static char file[sizeof(((struct orchard_wasm_status *)0)->file)];
	struct leaves_req req;
	const struct zcbor_string *zfile = &req.leaves_req_delete.leaves_req_delete;
	int rc;

	if (orchard_wasm_dir() == NULL) {
		return MGMT_ERR_ENOTSUP;
	}
	if (!orchard_smp_req_leaves(ctxt->reader->zs, &req)) {
		return MGMT_ERR_EINVAL;
	}
	if (!req.leaves_req_delete_present) {
		rc = orchard_wasm_request_scan(SCAN_TIMEOUT_MS);
	} else {
		if (zfile->len == 0U || zfile->len >= sizeof(file)) {
			return group_error(ctxt->writer->zs, ORCHARD_RC_BAD_ARGUMENT, NULL);
		}
		memcpy(file, zfile->value, zfile->len);
		file[zfile->len] = '\0';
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
#if defined(CONFIG_ORCHARD_MCUMGR_PVEC_MAX)
	[ORCHARD_MGMT_ID_PVEC] = {.mh_read = orchard_mgmt_pvec, .mh_write = orchard_mgmt_pvec},
#endif
#if defined(CONFIG_ORCHARD_MCUMGR_TRACE_CHUNK)
	[ORCHARD_MGMT_ID_TRACE] = {.mh_read = orchard_mgmt_trace},
#endif
#if defined(CONFIG_ORCHARD_MCUMGR_STATS_PAGE)
	[ORCHARD_MGMT_ID_STATS] = {.mh_read = orchard_mgmt_stats},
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
