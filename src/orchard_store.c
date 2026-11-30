/*
 * SPDX-License-Identifier: MIT
 *
 * Tree files, activation and boot fallback (protocol §6.1 step 5, §7.7, §7.9).
 *
 * Requests (boot, reload, activate) are queued one at a time and run by
 * orchard_store_poll() in the ticking thread, which holds the tree lock. The
 * store's own mutex guards the request slot and the state that the SMP
 * handlers and the file system hook read.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include <orchard/orchard_json.h>
#include <orchard/orchard_port.h>
#include <orchard/orchard_store.h>

#include "cbor_rd.h"

#if defined(CONFIG_MCUMGR_GRP_FS_FILE_ACCESS_HOOK)
#include <zephyr/mgmt/mcumgr/mgmt/callbacks.h>
#include <zephyr/mgmt/mcumgr/mgmt/mgmt_defines.h>
#include <zephyr/mgmt/mcumgr/grp/fs_mgmt/fs_mgmt_callbacks.h>
#endif

#define PATH_LEN ORCHARD_STORE_PATH_LEN

enum request {
	REQ_NONE,
	REQ_BOOT,
	REQ_RELOAD,
	REQ_ACTIVATE,
};

static struct {
	const struct orchard_store_config *cfg;
	struct k_mutex mutex; /* guards everything below */
	struct k_sem done;
	char trees_dir[PATH_LEN];
	char state_path[PATH_LEN];
	char tmp_path[PATH_LEN];
	char pvec_tmp[PATH_LEN];
	struct orchard_store_status st;
	uint8_t req;
	bool req_persist;
	char req_path[PATH_LEN];
	uint32_t req_seq;
	uint32_t done_seq;
	struct orchard_store_result done_res;
} store;

static bool set_path(char *dst, const char *src)
{
	size_t len = strlen(src);

	if (len >= PATH_LEN) {
		return false;
	}
	memcpy(dst, src, len + 1U);
	return true;
}

static bool join(char *dst, const char *dir, const char *name)
{
	size_t a = strlen(dir), b = strlen(name);

	if (a + 1U + b >= PATH_LEN) {
		return false;
	}
	memcpy(dst, dir, a);
	dst[a] = '/';
	memcpy(dst + a + 1U, name, b + 1U);
	return true;
}

/* ------------------------------------------------------------ state file */

static size_t put_head(uint8_t *p, uint8_t major, size_t v)
{
	if (v < 24U) {
		p[0] = (uint8_t)((major << 5) | v);
		return 1;
	}
	if (v < 256U) {
		p[0] = (uint8_t)((major << 5) | 24U);
		p[1] = (uint8_t)v;
		return 2;
	}
	p[0] = (uint8_t)((major << 5) | 25U);
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)v;
	return 3;
}

static size_t put_tstr(uint8_t *p, const char *s)
{
	size_t len = strlen(s);
	size_t n = put_head(p, CBOR_TSTR, len);

	memcpy(p + n, s, len);
	return n + len;
}

/* {"active": path, ? "good": path}, through a temporary file and a rename */
static void write_state(const char *active, const char *good)
{
	uint8_t buf[2U * PATH_LEN + 24U];
	struct fs_file_t f;
	size_t n = 0;
	ssize_t w;
	int rc;

	n += put_head(buf, CBOR_MAP, (good[0] != '\0') ? 2U : 1U);
	n += put_tstr(buf + n, "active");
	n += put_tstr(buf + n, active);
	if (good[0] != '\0') {
		n += put_tstr(buf + n, "good");
		n += put_tstr(buf + n, good);
	}

	fs_file_t_init(&f);
	rc = fs_open(&f, store.tmp_path, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC);
	if (rc < 0) {
		printk("orchard: cannot write %s (%d)\n", store.tmp_path, rc);
		return;
	}
	w = fs_write(&f, buf, n);
	rc = fs_close(&f);
	if (w != (ssize_t)n || rc < 0) {
		printk("orchard: cannot write %s (%d)\n", store.tmp_path, (w < 0) ? (int)w : rc);
		return;
	}
	rc = fs_rename(store.tmp_path, store.state_path);
	if (rc < 0) {
		printk("orchard: cannot rename to %s (%d)\n", store.state_path, rc);
	}
}

static void read_state(void)
{
	char buf[2U * PATH_LEN + 24U];
	long len = orchard_port_read_file(store.state_path, buf, sizeof(buf));
	struct cbor_rd r;
	size_t n;

	if (len <= 0) {
		return;
	}
	cbor_rd_init(&r, (const uint8_t *)buf, (size_t)len);
	if (!cbor_map(&r, &n)) {
		return;
	}
	for (size_t i = 0; i < n; i++) {
		const char *key, *val;
		size_t klen, vlen;
		char *dst;

		if (!cbor_tstr(&r, &key, &klen)) {
			return;
		}
		if (cbor_peek(&r) != CBOR_TSTR) {
			if (!cbor_skip(&r)) {
				return;
			}
			continue;
		}
		if (!cbor_tstr(&r, &val, &vlen)) {
			return;
		}
		dst = cbor_str_eq(key, klen, "active") ? store.st.active
		      : cbor_str_eq(key, klen, "good") ? store.st.good
							: NULL;
		if (dst != NULL && vlen < PATH_LEN) {
			memcpy(dst, val, vlen);
			dst[vlen] = '\0';
		}
	}
}

/* ------------------------------------------------------- parameter vector */

#if ORCHARD_PVEC
/* NAME.opv: read before its tree is loaded, written by orchard_store_save_pvec() */
static uint8_t pvec_buf[CONFIG_ORCHARD_STORE_PVEC_FILE];
static long pvec_len;

/* The vector file of a tree document: NAME.obt -> NAME.opv */
static bool pvec_path(char *dst, const char *path)
{
	size_t len = strlen(path);

	if (len < 4U || len >= PATH_LEN || strcmp(path + len - 4U, ".obt") != 0) {
		return false;
	}
	memcpy(dst, path, len - 3U);
	memcpy(dst + len - 3U, "opv", 4);
	return true;
}

/*
 * Read and check the vector of the tree document `path` before the tree is
 * loaded, so a refused vector leaves the old tree running (§7.9). pvec_len is
 * then its length, 0 if there is none.
 */
static int pvec_prepare(const char *path, struct orchard_store_result *res)
{
	static char hdr_buf[ORCHARD_DOC_HEADER_MAX];
	struct orchard_tree *tree = store.cfg->tree;
	struct orchard_doc_header h;
	struct fs_dirent ent;
	char vpath[PATH_LEN];
	long hl;
	int rc;

	pvec_len = 0;
	if (tree->pvec == NULL || !pvec_path(vpath, path) || fs_stat(vpath, &ent) < 0) {
		return ORCHARD_RC_OK;
	}
	res->err.sec = 0;
	if (ent.size > sizeof(pvec_buf)) {
		res->err.msg = "vector file larger than CONFIG_ORCHARD_STORE_PVEC_FILE";
		return ORCHARD_RC_TOO_LARGE;
	}
	pvec_len = orchard_port_read_file(vpath, (char *)pvec_buf, sizeof(pvec_buf));
	if (pvec_len < 0) {
		pvec_len = 0;
		res->err.msg = "vector file not readable";
		return ORCHARD_RC_IO;
	}
	/* The tree's header: its body CRC and the entries it reads */
	hl = orchard_port_read_file_at(path, 0, hdr_buf, sizeof(hdr_buf));
	if (hl <= 0 || orchard_doc_read_header((const uint8_t *)hdr_buf, (size_t)hl, &h) != 0) {
		return ORCHARD_RC_OK; /* the tree loader reports it */
	}
	rc = orchard_check_pvec_doc(pvec_buf, (size_t)pvec_len, tree->pvec_size, h.needs[7],
				    h.body_crc, &res->err);
	if (rc != ORCHARD_RC_OK) {
		printk("orchard: %s refused: %s\n", vpath, (res->err.msg != NULL) ? res->err.msg : "");
		pvec_len = 0;
	}
	return rc;
}

int orchard_store_save_pvec(void)
{
	struct orchard_tree *tree;
	char path[PATH_LEN], vpath[PATH_LEN];
	struct fs_file_t f;
	bool running, doc;
	uint32_t crc;
	size_t n;
	ssize_t w;
	int rc;

	if (store.cfg == NULL) {
		return ORCHARD_RC_NO_TREE;
	}
	tree = store.cfg->tree;
	k_mutex_lock(&store.mutex, K_FOREVER);
	running = store.st.running;
	doc = (store.st.fmt == ORCHARD_FMT_CBOR);
	crc = store.st.crc;
	memcpy(path, store.st.path, PATH_LEN);
	k_mutex_unlock(&store.mutex);
	if (!running) {
		return ORCHARD_RC_NO_TREE;
	}
	if (!doc || tree->pvec == NULL || !pvec_path(vpath, path)) {
		return ORCHARD_RC_REFUSED;
	}
	n = orchard_encode_pvec_doc(tree, crc, pvec_buf, sizeof(pvec_buf));
	if (n > sizeof(pvec_buf)) {
		return ORCHARD_RC_TOO_LARGE;
	}
	fs_file_t_init(&f);
	rc = fs_open(&f, store.pvec_tmp, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC);
	if (rc < 0) {
		return ORCHARD_RC_IO;
	}
	w = fs_write(&f, pvec_buf, n);
	rc = fs_close(&f);
	if (w != (ssize_t)n || rc < 0 || fs_rename(store.pvec_tmp, vpath) < 0) {
		printk("orchard: cannot write %s\n", vpath);
		return ORCHARD_RC_IO;
	}
	printk("orchard: wrote %s, %zu entries\n", vpath, tree->pvec_size);
	return ORCHARD_RC_OK;
}
#endif /* ORCHARD_PVEC */

/* ---------------------------------------------------------------- loading */

static void before_build(void *user)
{
	const struct orchard_store_config *cfg = user;

	orchard_halt(cfg->tree);
	if (cfg->before_load != NULL) {
		cfg->before_load(cfg->user);
	}
}

static bool is_document(const char *path)
{
	char magic[3];

	return orchard_port_read_file_at(path, 0, magic, sizeof(magic)) == 3 &&
	       (uint8_t)magic[0] == 0xD9U && (uint8_t)magic[1] == 0xD9U &&
	       (uint8_t)magic[2] == 0xF7U;
}

static void result_init(struct orchard_store_result *res, const char *path)
{
	memset(res, 0, sizeof(*res));
	(void)set_path(res->path, path);
	res->err.sec = -1;
	res->err.def = -1;
	res->err.node = -1;
	res->err.port = -1;
	res->err.off = -1;
}

/* Keep the error's name: it may point into the load buffer */
static void keep_name(struct orchard_store_result *res)
{
	size_t len = MIN(res->err.name_len, sizeof(res->name_buf) - 1U);

	if (res->err.name != NULL) {
		memcpy(res->name_buf, res->err.name, len);
	}
	res->name_buf[len] = '\0';
	res->err.name = NULL;
	res->err.name_len = len;
}

/*
 * Load one file. *lost: the old tree is gone (cleared by the JSON loader,
 * or a leaf init hook failed after the build).
 */
static int load_file(const char *path, struct orchard_store_result *res, bool *lost)
{
	const struct orchard_store_config *cfg = store.cfg;
	struct orchard_tree *tree = cfg->tree;
	struct orchard_doc_header hdr;
	struct orchard_cbor_table table = {0};
	struct fs_dirent ent;
	bool doc;
	int rc;

	result_init(res, path);
	*lost = false;
	if (strlen(path) >= PATH_LEN || fs_stat(path, &ent) < 0 || ent.type != FS_DIR_ENTRY_FILE) {
		res->rc = ORCHARD_RC_IO;
		res->err.rc = ORCHARD_RC_IO;
		res->err.msg = "file not found";
		return res->rc;
	}

	doc = is_document(path);
	if (doc) {
		struct orchard_cbor_opts opts = {
			.catalog = cfg->catalog,
			.before_build = before_build,
			.user = (void *)cfg,
			.table = &table,
		};

#if ORCHARD_PVEC
		rc = pvec_prepare(path, res);
		if (rc == ORCHARD_RC_OK) {
			rc = orchard_load_doc_file(tree, path, cfg->buf, cfg->buf_size, &opts,
						   &hdr, &res->err);
		}
		/* Checked against this tree's header: loads */
		if (rc == ORCHARD_RC_OK && pvec_len > 0) {
			(void)orchard_load_pvec_doc(tree, pvec_buf, (size_t)pvec_len, 0, NULL);
		}
#else
		rc = orchard_load_doc_file(tree, path, cfg->buf, cfg->buf_size, &opts, &hdr,
					   &res->err);
#endif
		*lost = (rc == ORCHARD_RC_INIT_FAILED);
	} else {
		struct orchard_json_error jerr;

		before_build((void *)cfg);
		rc = orchard_load_json_file(tree, path, cfg->buf, cfg->buf_size, &jerr);
		*lost = (rc != 0);
		res->err.msg = jerr.msg;
		if (rc == 0) {
			rc = ORCHARD_RC_OK;
		} else if (rc == -EFBIG) {
			rc = ORCHARD_RC_TOO_LARGE;
		} else if (rc < -1) {
			rc = ORCHARD_RC_IO;
		} else if (jerr.msg != NULL && strcmp(jerr.msg, "leaf init failed") == 0) {
			rc = ORCHARD_RC_INIT_FAILED;
		} else {
			rc = ORCHARD_RC_MALFORMED;
			printk("orchard: %s:%u:%u: %s\n", path, jerr.line, jerr.col,
			       (jerr.msg != NULL) ? jerr.msg : "?");
		}
		res->err.rc = (uint8_t)rc;
	}
	res->rc = rc;
	res->gen = tree->gen;
	keep_name(res);

	k_mutex_lock(&store.mutex, K_FOREVER);
	if (rc == ORCHARD_RC_OK) {
		struct orchard_store_status *st = &store.st;

		st->running = true;
		(void)set_path(st->path, path);
		st->fmt = doc ? ORCHARD_FMT_CBOR : ORCHARD_FMT_JSON;
		st->has_header = (st->fmt == ORCHARD_FMT_CBOR);
		st->crc = st->has_header ? hdr.body_crc : 0U;
		st->has_uuid = st->has_header && hdr.has_uuid;
		memcpy(st->uuid, hdr.uuid, sizeof(st->uuid));
		st->rev = st->has_header ? hdr.rev : 0U;
		st->table = table;
	} else if (*lost) {
		store.st.running = false;
		store.st.path[0] = '\0';
		store.st.table.num = 0;
	}
	k_mutex_unlock(&store.mutex);

	if (rc == ORCHARD_RC_OK) {
		printk("orchard: loaded %s, %zu nodes\n", path, orchard_node_count(tree));
	} else {
		printk("orchard: %s refused: %s (%d) at def %d node %d port %d: %s%s%s\n", path,
		       orchard_rc_name(rc), rc, res->err.def, res->err.node, res->err.port,
		       (res->err.msg != NULL) ? res->err.msg : "", res->name_buf[0] ? " " : "",
		       res->name_buf);
	}
	return rc;
}

/* After a successful load: it is the last good tree, and maybe the boot tree */
static void loaded(const char *path, bool persist)
{
	bool changed = false;
	char active[PATH_LEN], good[PATH_LEN];

	k_mutex_lock(&store.mutex, K_FOREVER);
	if (strcmp(store.st.good, path) != 0) {
		(void)set_path(store.st.good, path);
		changed = true;
	}
	if ((persist || store.st.active[0] == '\0') && strcmp(store.st.active, path) != 0) {
		(void)set_path(store.st.active, path);
		changed = true;
	}
	memcpy(active, store.st.active, PATH_LEN);
	memcpy(good, store.st.good, PATH_LEN);
	k_mutex_unlock(&store.mutex);

	if (changed) {
		write_state(active, good);
	}
}

/* Boot: active, else good, else the fallback JSON tree (§7.9) */
static void load_boot(struct orchard_store_result *res)
{
	const char *cand[3];
	char active[PATH_LEN], good[PATH_LEN];
	size_t n = 0;

	k_mutex_lock(&store.mutex, K_FOREVER);
	memcpy(active, store.st.active, PATH_LEN);
	memcpy(good, store.st.good, PATH_LEN);
	k_mutex_unlock(&store.mutex);

	if (active[0] != '\0') {
		cand[n++] = active;
	}
	if (good[0] != '\0' && strcmp(good, active) != 0) {
		cand[n++] = good;
	}
	if (store.cfg->fallback != NULL && strcmp(store.cfg->fallback, active) != 0 &&
	    strcmp(store.cfg->fallback, good) != 0) {
		cand[n++] = store.cfg->fallback;
	}
	result_init(res, "");
	res->rc = ORCHARD_RC_NO_TREE;
	res->err.rc = ORCHARD_RC_NO_TREE;
	res->err.msg = "no tree to load";
	for (size_t i = 0; i < n; i++) {
		bool lost;

		if (load_file(cand[i], res, &lost) == ORCHARD_RC_OK) {
			loaded(cand[i], false);
			return;
		}
	}
}

/*
 * A requested load. If it lost the old tree, the last good, the boot and the
 * fallback tree are tried in turn, so the device does not stay without one.
 */
static void load_request(const char *path, bool persist, struct orchard_store_result *res)
{
	char good[PATH_LEN], active[PATH_LEN];
	struct orchard_store_result again;
	const char *cand[3];
	bool lost;

	if (load_file(path, res, &lost) == ORCHARD_RC_OK) {
		loaded(path, persist);
		return;
	}
	if (!lost) {
		return; /* refused by the check pass: the old tree still runs */
	}
	k_mutex_lock(&store.mutex, K_FOREVER);
	memcpy(good, store.st.good, PATH_LEN);
	memcpy(active, store.st.active, PATH_LEN);
	k_mutex_unlock(&store.mutex);
	cand[0] = good;
	cand[1] = active;
	cand[2] = (store.cfg->fallback != NULL) ? store.cfg->fallback : "";
	for (size_t i = 0; i < ARRAY_SIZE(cand); i++) {
		bool tried = cand[i][0] == '\0' || strcmp(cand[i], path) == 0;

		for (size_t j = 0; j < i && !tried; j++) {
			tried = strcmp(cand[i], cand[j]) == 0;
		}
		if (!tried && load_file(cand[i], &again, &lost) == ORCHARD_RC_OK) {
			loaded(cand[i], false);
			return;
		}
	}
}

bool orchard_store_poll(void)
{
	struct orchard_store_result res;
	char path[PATH_LEN];
	uint8_t req;
	bool persist;
	uint32_t seq;

	if (store.cfg == NULL) {
		return false;
	}
	k_mutex_lock(&store.mutex, K_FOREVER);
	req = store.req;
	persist = store.req_persist;
	seq = store.req_seq;
	memcpy(path, store.req_path, PATH_LEN);
	if (req == REQ_RELOAD) {
		if (store.st.running) {
			memcpy(path, store.st.path, PATH_LEN);
		} else {
			req = REQ_BOOT;
		}
	}
	k_mutex_unlock(&store.mutex);

	if (req == REQ_NONE) {
		return false;
	}
	if (req == REQ_BOOT) {
		load_boot(&res);
	} else {
		load_request(path, persist, &res);
	}

	k_mutex_lock(&store.mutex, K_FOREVER);
	store.st.last = res;
	store.done_res = res;
	store.done_seq = seq;
	store.req = REQ_NONE;
	k_mutex_unlock(&store.mutex);
	k_sem_give(&store.done);
	return true;
}

/* ---------------------------------------------------------------- requests */

void orchard_store_reload(void)
{
	k_mutex_lock(&store.mutex, K_FOREVER);
	if (store.req == REQ_NONE) {
		store.req = REQ_RELOAD;
		store.req_seq++;
	}
	k_mutex_unlock(&store.mutex);
}

int orchard_store_activate(const char *path, bool persist, k_timeout_t timeout,
			   struct orchard_store_result *res)
{
	k_timepoint_t end = sys_timepoint_calc(timeout);
	uint32_t seq;

	if (store.cfg == NULL) {
		return ORCHARD_RC_NO_TREE;
	}
	if (strlen(path) >= PATH_LEN) {
		return ORCHARD_RC_IO;
	}
	k_mutex_lock(&store.mutex, K_FOREVER);
	if (store.req != REQ_NONE) {
		k_mutex_unlock(&store.mutex);
		return ORCHARD_RC_BUSY;
	}
	store.req = REQ_ACTIVATE;
	store.req_persist = persist;
	(void)set_path(store.req_path, path);
	seq = ++store.req_seq;
	k_sem_reset(&store.done);
	k_mutex_unlock(&store.mutex);

	for (;;) {
		k_mutex_lock(&store.mutex, K_FOREVER);
		if (store.done_seq == seq) {
			int rc = store.done_res.rc;

			if (res != NULL) {
				*res = store.done_res;
			}
			k_mutex_unlock(&store.mutex);
			return rc;
		}
		k_mutex_unlock(&store.mutex);
		if (k_sem_take(&store.done, sys_timepoint_timeout(end)) != 0) {
			return ORCHARD_RC_IN_PROGRESS;
		}
	}
}

static uint8_t flags_locked(const char *path)
{
	uint8_t f = 0;

	if (store.st.active[0] != '\0' && strcmp(path, store.st.active) == 0) {
		f |= ORCHARD_ST_ACTIVE;
	}
	if (store.st.running && strcmp(path, store.st.path) == 0) {
		f |= ORCHARD_ST_RUNNING;
	}
	if (store.st.good[0] != '\0' && strcmp(path, store.st.good) == 0) {
		f |= ORCHARD_ST_GOOD;
	}
	return f;
}

/* A tree's vector (NAME.opv) is locked when its tree is (§7.9); with the store mutex */
static bool opv_locked(const char *path)
{
	char obt[PATH_LEN];
	size_t len = strlen(path);

	if (len < 4U || len >= PATH_LEN || strcmp(path + len - 4U, ".opv") != 0) {
		return false;
	}
	memcpy(obt, path, len - 3U);
	memcpy(obt + len - 3U, "obt", 4);
	return flags_locked(obt) != 0U;
}

uint8_t orchard_store_flags(const char *path)
{
	uint8_t f;

	k_mutex_lock(&store.mutex, K_FOREVER);
	f = flags_locked(path);
	k_mutex_unlock(&store.mutex);
	return f;
}

/* A file directly in the tree directory, without ".." */
static bool in_trees_dir(const char *path)
{
	size_t n = strlen(store.trees_dir);

	return strncmp(path, store.trees_dir, n) == 0 && path[n] == '/' &&
	       strchr(path + n + 1U, '/') == NULL && strstr(path, "..") == NULL &&
	       path[n + 1U] != '\0';
}

int orchard_store_delete(const char *path)
{
	bool locked;
	int rc;

	k_mutex_lock(&store.mutex, K_FOREVER);
	locked = flags_locked(path) != 0U || opv_locked(path);
	k_mutex_unlock(&store.mutex);
	if (store.cfg == NULL || !in_trees_dir(path) || locked) {
		return ORCHARD_RC_REFUSED;
	}
	rc = fs_unlink(path);
	return (rc == 0) ? ORCHARD_RC_OK : ORCHARD_RC_IO;
}

void orchard_store_status(struct orchard_store_status *st)
{
	k_mutex_lock(&store.mutex, K_FOREVER);
	*st = store.st;
	k_mutex_unlock(&store.mutex);
}

const char *orchard_store_trees_dir(void)
{
	return store.trees_dir;
}

const char *orchard_store_fallback(void)
{
	return (store.cfg != NULL) ? store.cfg->fallback : NULL;
}

const struct orchard_store_config *orchard_store_config(void)
{
	return store.cfg;
}

/* ------------------------------------------------------- file system hook */

#if defined(CONFIG_MCUMGR_GRP_FS_FILE_ACCESS_HOOK)
static bool ends_with(const char *s, const char *suffix)
{
	size_t a = strlen(s), b = strlen(suffix);

	return a >= b && strcmp(s + a - b, suffix) == 0;
}

/* Writes to the state file and to the documents in use are refused (§7.9) */
static enum mgmt_cb_return fs_access_cb(uint32_t event, enum mgmt_cb_return prev_status,
					int32_t *rc, uint16_t *group, bool *abort_more, void *data,
					size_t data_size)
{
	const struct fs_mgmt_file_access *fa = data;
	bool deny;

	ARG_UNUSED(event);
	ARG_UNUSED(prev_status);
	ARG_UNUSED(group);
	ARG_UNUSED(abort_more);
	ARG_UNUSED(data_size);

	if (fa->access != FS_MGMT_FILE_ACCESS_WRITE) {
		return MGMT_CB_OK;
	}
	k_mutex_lock(&store.mutex, K_FOREVER);
	deny = strcmp(fa->filename, store.state_path) == 0 ||
	       strcmp(fa->filename, store.tmp_path) == 0 ||
	       strcmp(fa->filename, store.pvec_tmp) == 0 ||
	       (ends_with(fa->filename, ".obt") && flags_locked(fa->filename) != 0U);
	deny = deny || opv_locked(fa->filename); /* a tree's vector, as the tree (§7.9) */
	k_mutex_unlock(&store.mutex);
	if (deny) {
		*rc = MGMT_ERR_EACCESSDENIED;
		return MGMT_CB_ERROR_RC;
	}
	return MGMT_CB_OK;
}

static struct mgmt_callback fs_access_hook = {
	.callback = fs_access_cb,
	.event_id = MGMT_EVT_OP_FS_MGMT_FILE_ACCESS,
};
#endif

int orchard_store_init(const struct orchard_store_config *cfg)
{
	int rc;

	k_mutex_init(&store.mutex);
	k_sem_init(&store.done, 0, 1);
	if (!join(store.trees_dir, cfg->dir, "trees") ||
	    !join(store.state_path, cfg->dir, "state.cbor") ||
	    !join(store.tmp_path, cfg->dir, "state.tmp") ||
	    !join(store.pvec_tmp, cfg->dir, "pvec.tmp") ||
	    (cfg->fallback != NULL && strlen(cfg->fallback) >= PATH_LEN)) {
		return -EINVAL;
	}
	rc = fs_mkdir(cfg->dir);
	if (rc < 0 && rc != -EEXIST) {
		printk("orchard: cannot create %s (%d)\n", cfg->dir, rc);
	}
	rc = fs_mkdir(store.trees_dir);
	if (rc < 0 && rc != -EEXIST) {
		printk("orchard: cannot create %s (%d)\n", store.trees_dir, rc);
	}
	read_state();

	k_mutex_lock(&store.mutex, K_FOREVER);
	store.cfg = cfg;
	store.req = REQ_BOOT;
	store.req_seq++;
	k_mutex_unlock(&store.mutex);

#if defined(CONFIG_MCUMGR_GRP_FS_FILE_ACCESS_HOOK)
	mgmt_callback_register(&fs_access_hook);
#endif
	return 0;
}
