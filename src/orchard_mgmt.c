/*
 * SPDX-License-Identifier: MIT
 *
 * MCUmgr group for orchard trees: structure, last-tick status, reload.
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

#define ORCHARD_MGMT_ID_TREE 0
#define ORCHARD_MGMT_ID_STATUS 1
#define ORCHARD_MGMT_ID_RELOAD 2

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

static const struct mgmt_handler orchard_mgmt_handlers[] = {
	[ORCHARD_MGMT_ID_TREE] = {.mh_read = orchard_mgmt_tree},
	[ORCHARD_MGMT_ID_STATUS] = {.mh_read = orchard_mgmt_status},
	[ORCHARD_MGMT_ID_RELOAD] = {.mh_write = orchard_mgmt_reload},
};

static struct mgmt_group orchard_mgmt_group = {
	.mg_handlers = orchard_mgmt_handlers,
	.mg_handlers_count = ARRAY_SIZE(orchard_mgmt_handlers),
	.mg_group_id = CONFIG_ORCHARD_MCUMGR_GROUP_ID,
#if IS_ENABLED(CONFIG_MCUMGR_GRP_ENUM_DETAILS_NAME)
	.mg_group_name = "orchard",
#endif
};

static void orchard_mgmt_register_group(void)
{
	mgmt_register_group(&orchard_mgmt_group);
}

MCUMGR_HANDLER_DEFINE(orchard_mgmt, orchard_mgmt_register_group);
