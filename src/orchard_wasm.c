/*
 * SPDX-License-Identifier: MIT
 *
 * WebAssembly leaves on Zephyr with WAMR: load the modules of a directory,
 * add their leaves to the tree, and serve the catalog with them (orchard_wasm.h).
 * A leaf is a leaf file (<leaf name>.leaf, protocol §4.9.1: the module, bytecode or
 * AOT, metadata and source; only the module is read), or a bare module: bytecode (.wasm, run by the
 * interpreter) or, with CONFIG_ORCHARD_WASM_AOT, native code compiled ahead of time
 * by wamrc (.aot), or, with CONFIG_ORCHARD_LLEXT, machine code for this firmware as a
 * Zephyr loadable extension (an ELF object: .llext, or in a leaf file).
 */

#include <errno.h>
#include <string.h>

#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/printk.h>

#include <wasm_export.h>

#if defined(CONFIG_ORCHARD_LLEXT)
#include <zephyr/llext/buf_loader.h>
#include <zephyr/llext/llext.h>
#include <zephyr/llext/symbol.h>
#endif

#include <orchard/orchard.h>
#include <orchard/orchard_blackboard.h>
#include <orchard/orchard_cbor.h>
#include <orchard/orchard_port.h>
#include <orchard/orchard_wasm.h>
#if defined(CONFIG_ORCHARD_STORE)
#include <orchard/orchard_store.h>
#endif

#define MAX_LEAVES CONFIG_ORCHARD_WASM_MAX_LEAVES
#define MAX_FILES ORCHARD_WASM_MAX_FILES
#define TABLE_SIZE CONFIG_ORCHARD_WASM_TABLE_SIZE
#define PATH_LEN 80
/* Exceptions logged per module and scan: a failing leaf ticks 100 times a second */
#define MAX_LOGGED_FAULTS 3

struct slot {
	uint8_t *buf; /* the file: the interpreter runs bytecode in place, AOT data points into it */
	wasm_module_t module;
	wasm_module_inst_t inst;
	wasm_exec_env_t env;
	wasm_function_inst_t tick;
#if defined(CONFIG_ORCHARD_LLEXT)
	struct llext *ext;                          /* an extension: no WAMR handles */
	int64_t (*native_tick)(int32_t, int32_t);   /* its orchard_tick */
#endif
	struct orchard_wasm_leaf model;
	struct orchard_param_def params[ORCHARD_PARAMS_MAX];
	uint32_t faults;
};

static const struct orchard_wasm_config *cfg;
static struct orchard_leaf_def table[TABLE_SIZE];
static struct slot slots[MAX_LEAVES];
static size_t num_slots;
static struct orchard_wasm_status results[MAX_FILES];
static size_t num_results;
static struct orchard_wasm_leaf models[MAX_LEAVES];
static uint8_t catalog_buf[CONFIG_ORCHARD_WASM_CATALOG_SIZE];
static uint8_t heap[CONFIG_ORCHARD_WASM_HEAP_SIZE] __aligned(8);
static bool runtime_up;

/* 1: scan, 2: delete delete_name, then scan */
static atomic_t scan_requested;
static K_SEM_DEFINE(scan_done, 0, 1);
static char delete_name[sizeof(results[0].file)];
static int delete_rc;

struct orchard_catalog orchard_wasm_catalog;

/* ------------------------------------------------------------------ functions for leaves */

static struct orchard_tree *tree_of(void)
{
	return cfg != NULL ? cfg->tree : NULL;
}

static int32_t native_param(wasm_exec_env_t env, int32_t i)
{
	ARG_UNUSED(env);
	return i < 0 ? 0 : orchard_leaf_param(tree_of(), (size_t)i);
}

static uint32_t native_now_ms(wasm_exec_env_t env)
{
	const struct orchard_tree *tree = tree_of();

	ARG_UNUSED(env);
	/* The tick's time, so leaves see the fixed step too (orchard_set_fixed_step()) */
	return (uint32_t)((tree != NULL) ? orchard_now(tree) : orchard_port_now_ms());
}

static uint32_t native_random(wasm_exec_env_t env)
{
	struct orchard_tree *tree = tree_of();

	ARG_UNUSED(env);
	/* The tree's generator, so a seeded run is the same run (protocol §5.11) */
	return (tree != NULL) ? orchard_rand(tree) : 0U;
}

static void native_log(wasm_exec_env_t env, const char *msg)
{
	const struct orchard_tree *tree = tree_of();
	const char *name = (tree != NULL && tree->leaf_node != NULL) ? tree->leaf_node->leaf->name
								     : "?";

	ARG_UNUSED(env);
	printk("leaf %s: %s\n", name, msg);
}

static void native_out_int(wasm_exec_env_t env, int32_t v)
{
	ARG_UNUSED(env);
#if ORCHARD_BLACKBOARD
	if (tree_of()->bb != NULL) {
		(void)orchard_bb_out_int(tree_of()->bb, v);
	}
#else
	ARG_UNUSED(v);
#endif
}

static void native_out_bool(wasm_exec_env_t env, int32_t v)
{
	ARG_UNUSED(env);
#if ORCHARD_BLACKBOARD
	if (tree_of()->bb != NULL) {
		(void)orchard_bb_out_bool(tree_of()->bb, v != 0);
	}
#else
	ARG_UNUSED(v);
#endif
}

static void native_out_float(wasm_exec_env_t env, float v)
{
	ARG_UNUSED(env);
#if ORCHARD_BLACKBOARD
	if (tree_of()->bb != NULL) {
		(void)orchard_bb_out_float(tree_of()->bb, v);
	}
#else
	ARG_UNUSED(v);
#endif
}

static int32_t native_hw_get(wasm_exec_env_t env, int32_t group, int32_t item)
{
	ARG_UNUSED(env);
	return cfg->hw_get != NULL ? cfg->hw_get(cfg->user, group, item) : -1;
}

static int32_t native_hw_set(wasm_exec_env_t env, int32_t group, int32_t item, int32_t value)
{
	ARG_UNUSED(env);
	return cfg->hw_set != NULL ? cfg->hw_set(cfg->user, group, item, value) : -1;
}

#if defined(CONFIG_ORCHARD_LLEXT)
/*
 * The same functions for leaves compiled to machine code (orchard_leaf.h in an extension):
 * exported to extensions under their C names, as the leaves declare them.
 */
int32_t orchard_param(int32_t i);
uint32_t orchard_now_ms(void);
uint32_t orchard_random(void);
void orchard_log(const char *msg);
void orchard_out_int(int32_t v);
void orchard_out_bool(int32_t v);
void orchard_out_float(float v);
int32_t orchard_hw_get(int32_t group, int32_t item);
int32_t orchard_hw_set(int32_t group, int32_t item, int32_t value);

int32_t orchard_param(int32_t i)
{
	return native_param(NULL, i);
}
uint32_t orchard_now_ms(void)
{
	return native_now_ms(NULL);
}
uint32_t orchard_random(void)
{
	return native_random(NULL);
}
void orchard_log(const char *msg)
{
	native_log(NULL, msg != NULL ? msg : "");
}
void orchard_out_int(int32_t v)
{
	native_out_int(NULL, v);
}
void orchard_out_bool(int32_t v)
{
	native_out_bool(NULL, v);
}
void orchard_out_float(float v)
{
	native_out_float(NULL, v);
}
int32_t orchard_hw_get(int32_t group, int32_t item)
{
	return native_hw_get(NULL, group, item);
}
int32_t orchard_hw_set(int32_t group, int32_t item, int32_t value)
{
	return native_hw_set(NULL, group, item, value);
}
EXPORT_SYMBOL(orchard_param);
EXPORT_SYMBOL(orchard_now_ms);
EXPORT_SYMBOL(orchard_random);
EXPORT_SYMBOL(orchard_log);
EXPORT_SYMBOL(orchard_out_int);
EXPORT_SYMBOL(orchard_out_bool);
EXPORT_SYMBOL(orchard_out_float);
EXPORT_SYMBOL(orchard_hw_get);
EXPORT_SYMBOL(orchard_hw_set);
#endif /* CONFIG_ORCHARD_LLEXT */

/* Import module "orchard" of orchard_leaf.h */
static NativeSymbol natives[] = {
	{"param", (void *)native_param, "(i)i", NULL},
	{"now_ms", (void *)native_now_ms, "()i", NULL},
	{"random", (void *)native_random, "()i", NULL},
	{"log", (void *)native_log, "($)", NULL},
	{"out_int", (void *)native_out_int, "(i)", NULL},
	{"out_bool", (void *)native_out_bool, "(i)", NULL},
	{"out_float", (void *)native_out_float, "(f)", NULL},
	{"hw_get", (void *)native_hw_get, "(ii)i", NULL},
	{"hw_set", (void *)native_hw_set, "(iii)i", NULL},
};

/* ------------------------------------------------------------------ ticking */

static struct slot *slot_of(const struct orchard_leaf_def *leaf)
{
	size_t i = (size_t)(leaf - table);

	return (i >= cfg->num_leaves && i - cfg->num_leaves < num_slots)
		       ? &slots[i - cfg->num_leaves]
		       : NULL;
}

static enum orchard_status wasm_leaf_tick(void *user, int32_t arg, uint32_t *state)
{
	const struct orchard_node *node = tree_of()->leaf_node;
	struct slot *s = (node != NULL) ? slot_of(node->leaf) : NULL;
	uint32_t argv[2] = {(uint32_t)arg, *state};

	ARG_UNUSED(user);
	if (s == NULL) {
		return ORCHARD_FAILURE;
	}
#if defined(CONFIG_ORCHARD_LLEXT)
	if (s->native_tick != NULL) {
		/* machine code: no sandbox, no budget, as a C leaf of the firmware */
		uint64_t r = (uint64_t)s->native_tick(arg, (int32_t)*state);

		*state = (uint32_t)(r >> 32);
		return (uint32_t)r <= (uint32_t)ORCHARD_RUNNING ? (enum orchard_status)(uint32_t)r
								 : ORCHARD_FAILURE;
	}
#endif
#if defined(WASM_ENABLE_INSTRUCTION_METERING) && WASM_ENABLE_INSTRUCTION_METERING != 0
	if (CONFIG_ORCHARD_WASM_INSTRUCTION_LIMIT > 0) {
		wasm_runtime_set_instruction_count_limit(s->env,
							 CONFIG_ORCHARD_WASM_INSTRUCTION_LIMIT);
	}
#endif
	if (!wasm_runtime_call_wasm(s->env, s->tick, 2, argv)) {
		if (s->faults++ < MAX_LOGGED_FAULTS) {
			printk("leaf %s: %s\n", s->model.name, wasm_runtime_get_exception(s->inst));
		}
		wasm_runtime_clear_exception(s->inst);
		return ORCHARD_FAILURE;
	}
	/* i64 result: status in the low word, the node's state in the high word */
	*state = argv[1];
	return argv[0] <= (uint32_t)ORCHARD_RUNNING ? (enum orchard_status)argv[0] : ORCHARD_FAILURE;
}

/* ------------------------------------------------------------------ loading */

static bool has_ext(const char *name, const char *ext)
{
	size_t n = strlen(name), e = strlen(ext);

	return n > e && strcmp(name + n - e, ext) == 0;
}

/* The extensions a scan loads */
static bool loadable(const char *name)
{
	return has_ext(name, ".leaf") || has_ext(name, ".wasm") ||
	       (IS_ENABLED(CONFIG_ORCHARD_WASM_AOT) && has_ext(name, ".aot")) ||
	       (IS_ENABLED(CONFIG_ORCHARD_LLEXT) && has_ext(name, ".llext"));
}

#if defined(CONFIG_ORCHARD_WASM_AOT)
#define AOT_E_TYPE_XIP 4

/* An AOT file starts with "\0aot", its version, then the target info section */
static bool is_aot(const uint8_t *b, size_t len)
{
	return len >= 4U && memcmp(b, "\0aot", 4) == 0;
}

/* Compiled with wamrc --enable-indirect-mode: its code runs from the file's buffer */
static bool is_xip(const uint8_t *b, size_t len)
{
	return len >= 22U && sys_get_le32(b + 8) == 0U /* AOT_SECTION_TYPE_TARGET_INFO */ &&
	       sys_get_le16(b + 20) == AOT_E_TYPE_XIP;
}

#if defined(CONFIG_ARCH_POSIX)
/* native_sim: the runtime heap is not executable, the host maps the code (orchard_wasm_host.c) */
void *orchard_wasm_host_exec_alloc(unsigned int size);
void orchard_wasm_host_exec_free(void *addr);
void set_exec_mem_alloc_func(void *(*alloc_func)(unsigned int), void (*free_func)(void *));
#endif
#endif /* CONFIG_ORCHARD_WASM_AOT */

/*
 * Load the module of `s->buf`, which stays allocated while the module is loaded: the
 * interpreter runs bytecode in place, and an AOT module's data segments point into it.
 * (wasm_runtime_load_ex() with wasm_binary_freeable would copy them, but WAMR applies
 * the flag to an AOT module only after loading it, so they still point into the buffer.)
 */
static wasm_module_t load_module(struct slot *s, uint32_t size, char *err, uint32_t err_size)
{
#if defined(CONFIG_ORCHARD_WASM_AOT)
	/* The code of an XIP module runs from the buffer, which is not executable everywhere */
	if (is_aot(s->buf, size) && is_xip(s->buf, size)) {
		snprintk(err, err_size, "XIP module: compile without --enable-indirect-mode");
		return NULL;
	}
#else
	if (size >= 4U && memcmp(s->buf, "\0aot", 4) == 0) {
		snprintk(err, err_size, "AOT module: this firmware runs bytecode only");
		return NULL;
	}
#endif
	if (size >= 4U && memcmp(s->buf, "\177ELF", 4) == 0) {
		snprintk(err, err_size, "machine code: this firmware has no LLEXT leaves");
		return NULL;
	}
#if !defined(WASM_ENABLE_INTERP) || WASM_ENABLE_INTERP == 0
	if (size >= 4U && memcmp(s->buf, "\0asm", 4) == 0) {
		snprintk(err, err_size, "bytecode: this firmware runs only .aot modules");
		return NULL;
	}
#endif
	return wasm_runtime_load(s->buf, size, err, err_size);
}

#if defined(CONFIG_ORCHARD_LLEXT)
static bool is_elf(const uint8_t *b, size_t len)
{
	return len >= 4U && memcmp(b, "\177ELF", 4) == 0;
}

/*
 * Load the extension in `s->buf` (freed: the LLEXT heap has its sections now), run its
 * constructors and find its two functions. Returns its model, or NULL with `err`.
 */
static const uint8_t *load_llext(struct slot *s, uint32_t size, char *err, size_t err_size,
				 int *rc)
{
	struct llext_buf_loader loader = LLEXT_TEMPORARY_BUF_LOADER(s->buf, size);
	struct llext_load_param param = LLEXT_LOAD_PARAM_DEFAULT;
	const void *(*info)(void);
	char name[LLEXT_MAX_NAME_LEN + 1];
	int r;

	snprintk(name, sizeof(name), "orchard%u", (unsigned int)(s - slots));
	r = llext_load(&loader.loader, name, &s->ext, &param);
	wasm_runtime_free(s->buf);
	s->buf = NULL;
	if (r != 0) {
		*rc = (r == -ENOMEM) ? ORCHARD_RC_TOO_LARGE : ORCHARD_RC_MALFORMED;
		snprintk(err, err_size, "LLEXT: %s (%d)",
			 r == -ENOMEM ? "heap full (CONFIG_LLEXT_HEAP_SIZE)"
				      : "not an extension for this firmware",
			 r);
		return NULL;
	}
	r = llext_bringup(s->ext);
	if (r != 0) {
		*rc = ORCHARD_RC_MALFORMED;
		snprintk(err, err_size, "LLEXT: constructors failed (%d)", r);
		return NULL;
	}
	info = (const void *(*)(void))(uintptr_t)llext_find_sym(&s->ext->exp_tab,
								   "orchard_leaf_info");
	s->native_tick = (int64_t (*)(int32_t, int32_t))(uintptr_t)llext_find_sym(
		&s->ext->exp_tab, "orchard_tick");
	if (info == NULL || s->native_tick == NULL) {
		*rc = ORCHARD_RC_MALFORMED;
		snprintk(err, err_size, "no orchard_leaf_info and orchard_tick exported");
		return NULL;
	}
	return info();
}
#endif /* CONFIG_ORCHARD_LLEXT */

static void unload(struct slot *s)
{
#if defined(CONFIG_ORCHARD_LLEXT)
	if (s->ext != NULL) {
		(void)llext_teardown(s->ext);
		(void)llext_unload(&s->ext);
	}
#endif
	if (s->env != NULL) {
		wasm_runtime_destroy_exec_env(s->env);
	}
	if (s->inst != NULL) {
		wasm_runtime_deinstantiate(s->inst);
	}
	if (s->module != NULL) {
		wasm_runtime_unload(s->module);
	}
	if (s->buf != NULL) {
		wasm_runtime_free(s->buf);
	}
	memset(s, 0, sizeof(*s));
}

static bool name_taken(const char *name, uint16_t id, const char **why)
{
	const struct orchard_tree *tree = tree_of();
	int in_cat = orchard_wasm_catalog_has(cfg->base, id, name);

	if (in_cat == 1) {
		*why = "leaf id is used by the firmware";
		return true;
	}
	if (in_cat == 2) {
		*why = "leaf name is used by the firmware";
		return true;
	}
	for (size_t i = 0; i < cfg->num_leaves; i++) {
		if (strcmp(cfg->leaves[i].name, name) == 0) {
			*why = "leaf name is used by the firmware";
			return true;
		}
	}
	for (size_t i = 0; i < tree->num_threaded; i++) {
		if (strcmp(tree->threaded[i].leaf.name, name) == 0) {
			*why = "leaf name is used by the firmware";
			return true;
		}
	}
	for (size_t i = 0; i < num_slots; i++) {
		if (slots[i].model.id == id) {
			*why = "leaf id is used by another file";
			return true;
		}
		if (strcmp(slots[i].model.name, name) == 0) {
			*why = "leaf name is used by another file";
			return true;
		}
	}
	return false;
}

static bool has_signature(wasm_function_inst_t fn, wasm_module_inst_t inst, uint32_t params,
			  wasm_valkind_t result)
{
	wasm_valkind_t r;

	if (fn == NULL || wasm_func_get_param_count(fn, inst) != params ||
	    wasm_func_get_result_count(fn, inst) != 1U) {
		return false;
	}
	wasm_func_get_result_types(fn, inst, &r);
	return r == result;
}

/* Load one file into `s`; on failure fill `st` and leave `s` empty */
static int load_file(const char *path, struct slot *s, struct orchard_wasm_status *st)
{
	struct fs_dirent ent;
	wasm_function_inst_t info;
	uint32_t argv[1] = {0};
	const char *why = NULL;
	const bool leaf_file = has_ext(st->file, ".leaf");
	const uint8_t *raw;
	uint32_t off = 0, size;
	char err[64];
	long n;

#define FAIL(rc_, ...)                                                                             \
	do {                                                                                       \
		st->rc = (rc_);                                                                    \
		snprintk(st->msg, sizeof(st->msg), __VA_ARGS__);                                   \
		unload(s);                                                                         \
		return -1;                                                                         \
	} while (0)

	if (fs_stat(path, &ent) != 0) {
		FAIL(ORCHARD_RC_IO, "cannot read the file");
	}
	st->size = (uint32_t)ent.size;
	size = (uint32_t)ent.size;
	if (leaf_file) {
		/* Only the module goes to RAM: metadata and source stay in the file */
		uint8_t head[ORCHARD_WASM_LEAF_HEAD];
		int rc;

		n = orchard_port_read_file_at(path, 0, (char *)head, sizeof(head));
		if (n <= 0) {
			FAIL(ORCHARD_RC_IO, "cannot read the file");
		}
		rc = orchard_wasm_leaf_file(head, (size_t)n, size, &off, &size, &why);
		if (rc != ORCHARD_RC_OK) {
			FAIL(rc, "%s", why);
		}
	}
	if (size == 0U || size > CONFIG_ORCHARD_WASM_MAX_FILE) {
		FAIL(ORCHARD_RC_TOO_LARGE, "module is empty or larger than %u bytes",
		     CONFIG_ORCHARD_WASM_MAX_FILE);
	}
	s->buf = wasm_runtime_malloc(size);
	if (s->buf == NULL) {
		FAIL(ORCHARD_RC_TOO_LARGE, "runtime heap full");
	}
	n = orchard_port_read_file_at(path, off, (char *)s->buf, size);
	if (n != (long)size) {
		FAIL(ORCHARD_RC_IO, "cannot read the file");
	}
#if defined(CONFIG_ORCHARD_LLEXT)
	if (is_elf(s->buf, size)) {
		int rc = ORCHARD_RC_MALFORMED;

		raw = load_llext(s, size, err, sizeof(err), &rc);
		if (raw == NULL) {
			FAIL(rc, "%s", err);
		}
		goto decode;
	}
#endif
	s->module = load_module(s, size, err, sizeof(err));
	if (s->module == NULL) {
		FAIL(ORCHARD_RC_MALFORMED, "%s", err);
	}
	s->inst = wasm_runtime_instantiate(s->module, CONFIG_ORCHARD_WASM_STACK_SIZE, 0, err,
					   sizeof(err));
	if (s->inst == NULL) {
		FAIL(ORCHARD_RC_TOO_LARGE, "%s", err);
	}
	info = wasm_runtime_lookup_function(s->inst, "orchard_leaf_info");
	s->tick = wasm_runtime_lookup_function(s->inst, "orchard_tick");
	if (!has_signature(info, s->inst, 0, WASM_I32) ||
	    !has_signature(s->tick, s->inst, 2, WASM_I64)) {
		FAIL(ORCHARD_RC_MALFORMED, "no orchard_leaf_info and orchard_tick: see orchard_leaf.h");
	}
	s->env = wasm_runtime_create_exec_env(s->inst, CONFIG_ORCHARD_WASM_STACK_SIZE);
	if (s->env == NULL) {
		FAIL(ORCHARD_RC_TOO_LARGE, "runtime heap full");
	}
	if (!wasm_runtime_call_wasm(s->env, info, 0, argv)) {
		FAIL(ORCHARD_RC_MALFORMED, "orchard_leaf_info: %s", wasm_runtime_get_exception(s->inst));
	}
	if (!wasm_runtime_validate_app_addr(s->inst, argv[0], ORCHARD_WASM_INFO_SIZE)) {
		FAIL(ORCHARD_RC_MALFORMED, "orchard_leaf_info: bad address");
	}
	raw = wasm_runtime_addr_app_to_native(s->inst, argv[0]);
#if defined(CONFIG_ORCHARD_LLEXT)
decode:
#endif
	if (raw == NULL) {
		FAIL(ORCHARD_RC_MALFORMED, "orchard_leaf_info returned no model");
	}
	if (orchard_wasm_leaf_decode(raw, ORCHARD_WASM_INFO_SIZE, &s->model, &why) != ORCHARD_RC_OK) {
		FAIL(ORCHARD_RC_MALFORMED, "%s", why);
	}
	strncpy(st->leaf, s->model.name, sizeof(st->leaf) - 1U);
	st->id = s->model.id;
	/* A new version of a leaf replaces its file (§4.9.1) */
	if (leaf_file && (strlen(st->file) != strlen(s->model.name) + 5U ||
			  strncmp(st->file, s->model.name, strlen(s->model.name)) != 0)) {
		FAIL(ORCHARD_RC_REFUSED, "file name must be %s.leaf",
		     s->model.name);
	}
	if (name_taken(s->model.name, s->model.id, &why)) {
		FAIL(ORCHARD_RC_REFUSED, "%s", why);
	}
	st->rc = ORCHARD_RC_OK;
	st->msg[0] = '\0';
	return 0;
#undef FAIL
}

/* Leaf table entry of a loaded module, parameters as in its model (spec §4.5) */
static void add_leaf(struct slot *s, struct orchard_leaf_def *def)
{
	size_t np = 0;

	for (size_t i = 1; i < s->model.num_ports; i++) {
		const struct orchard_wasm_port *p = &s->model.ports[i];

		if (p->dir == 0U) {
			s->params[np].name = p->name;
			s->params[np].def = p->has_default ? p->def : 0;
			s->params[np].frac_bits = 0;
			np++;
		}
	}
	*def = (struct orchard_leaf_def){
		.name = s->model.name,
		.fn = wasm_leaf_tick,
		.params = np > 0U ? s->params : NULL,
		.num_params = np,
	};
}

bool orchard_wasm_is_leaf_file(const char *name)
{
	size_t len = strlen(name);

	return len > 0U && len < sizeof(results[0].file) && strchr(name, '/') == NULL &&
	       loadable(name);
}

/* *.leaf, *.wasm (and *.aot) files of the directory, sorted by name */
static size_t list_dir(char names[][sizeof(results[0].file)], size_t cap, size_t *skipped)
{
	struct fs_dir_t dir;
	struct fs_dirent ent;
	size_t n = 0;

	*skipped = 0;
	fs_dir_t_init(&dir);
	if (fs_opendir(&dir, cfg->dir) != 0) {
		return 0;
	}
	while (fs_readdir(&dir, &ent) == 0 && ent.name[0] != '\0') {
		size_t len = strlen(ent.name);

		if (ent.type != FS_DIR_ENTRY_FILE || !loadable(ent.name)) {
			continue;
		}
		if (n == cap || len >= sizeof(results[0].file)) {
			(*skipped)++;
			continue;
		}
		size_t at = n++;

		/* insertion sort: a scan loads files in the same order every time */
		while (at > 0U && strcmp(names[at - 1U], ent.name) > 0) {
			memcpy(names[at], names[at - 1U], sizeof(names[0]));
			at--;
		}
		memcpy(names[at], ent.name, len + 1U);
	}
	fs_closedir(&dir);
	return n;
}

static void build_catalog(void)
{
	size_t len = 0;
	int rc = ORCHARD_RC_OK;

	for (size_t i = 0; i < num_slots; i++) {
		models[i] = slots[i].model;
	}
	if (num_slots > 0U) {
		rc = orchard_wasm_catalog_build(cfg->base, models, num_slots, catalog_buf,
						sizeof(catalog_buf), &len);
	}
	if (num_slots == 0U || rc != ORCHARD_RC_OK) {
		if (rc != ORCHARD_RC_OK) {
			printk("orchard wasm: catalog: %s%s, the leaves stay out\n", orchard_rc_name(rc),
			       rc == ORCHARD_RC_TOO_LARGE ? " (CONFIG_ORCHARD_WASM_CATALOG_SIZE)" : "");
			for (size_t i = 0; i < num_results; i++) {
				if (results[i].rc == ORCHARD_RC_OK) {
					results[i].rc = (uint8_t)rc;
					snprintk(results[i].msg, sizeof(results[i].msg),
						 rc == ORCHARD_RC_TOO_LARGE ? "the catalog is full"
									    : "the catalog cannot be read");
				}
			}
			for (size_t i = 0; i < num_slots; i++) {
				unload(&slots[i]);
			}
			num_slots = 0;
		}
		orchard_wasm_catalog.doc = cfg->base->doc;
		orchard_wasm_catalog.len = cfg->base->len;
		return;
	}
	orchard_wasm_catalog.doc = catalog_buf;
	orchard_wasm_catalog.len = len;
}

/*
 * Load the directory again; `remove`, if not NULL, is a file of it to delete once no
 * module is loaded (*remove_rc: 0 or a negative errno). -ENOENT without such a file:
 * nothing changes.
 */
static int scan(const char *remove, int *remove_rc)
{
	static char names[MAX_FILES][sizeof(results[0].file)];
	struct orchard_tree *tree = tree_of();
	struct orchard_load_error err;
	size_t files, skipped;
	char rpath[PATH_LEN];

	if (!runtime_up) {
		return -ENODEV;
	}
	if (remove != NULL) {
		struct fs_dirent ent;

		/* a path that does not fit would name another file */
		if (snprintk(rpath, sizeof(rpath), "%s/%s", cfg->dir, remove) >= (int)sizeof(rpath) ||
		    fs_stat(rpath, &ent) != 0 || ent.type != FS_DIR_ENTRY_FILE) {
			*remove_rc = -ENOENT;
			return -ENOENT;
		}
	}
	/* Nodes point into the table: the tree goes before the leaves change */
	orchard_clear(tree);
	for (size_t i = 0; i < num_slots; i++) {
		unload(&slots[i]);
	}
	num_slots = 0;
	if (remove != NULL) {
		/* No module is loaded: none reads the file any more */
		*remove_rc = fs_unlink(rpath);
		printk("orchard wasm: deleted %s: %d\n", remove, *remove_rc);
	}
	memcpy(table, cfg->leaves, cfg->num_leaves * sizeof(table[0]));
	tree->leaves = table;
	tree->num_leaves = cfg->num_leaves;

	files = list_dir(names, MAX_FILES, &skipped);
	num_results = 0;
	for (size_t i = 0; i < files; i++) {
		struct orchard_wasm_status *st = &results[num_results++];
		char path[PATH_LEN];

		memset(st, 0, sizeof(*st));
		memcpy(st->file, names[i], sizeof(st->file));
		if (num_slots == MAX_LEAVES || cfg->num_leaves + num_slots == TABLE_SIZE) {
			st->rc = ORCHARD_RC_TOO_LARGE;
			snprintk(st->msg, sizeof(st->msg), "at most %d leaves (CONFIG_ORCHARD_WASM_MAX_LEAVES)",
				 MAX_LEAVES);
			continue;
		}
		if (snprintk(path, sizeof(path), "%s/%s", cfg->dir, names[i]) >= (int)sizeof(path)) {
			st->rc = ORCHARD_RC_TOO_LARGE;
			snprintk(st->msg, sizeof(st->msg), "path longer than %d bytes", PATH_LEN - 1);
			continue;
		}
		if (load_file(path, &slots[num_slots], st) == 0) {
			add_leaf(&slots[num_slots], &table[cfg->num_leaves + num_slots]);
			num_slots++;
		} else {
			printk("orchard wasm: %s: %s\n", names[i], st->msg);
		}
	}
	if (skipped > 0U) {
		printk("orchard wasm: %zu more files not loaded\n", skipped);
	}
	build_catalog();
	tree->num_leaves = cfg->num_leaves + num_slots;

	/* The catalog and the leaf table must agree, or trees using the leaves will not load */
	if (orchard_catalog_check(&orchard_wasm_catalog, tree, &err) != ORCHARD_RC_OK) {
		printk("orchard wasm: catalog check: %.*s: %s\n", (int)err.name_len,
		       err.name != NULL ? err.name : "", err.msg);
	}
	return (int)num_slots;
}

int orchard_wasm_init(const struct orchard_wasm_config *config)
{
	RuntimeInitArgs args;

	cfg = config;
	orchard_wasm_catalog.doc = cfg->base->doc;
	orchard_wasm_catalog.len = cfg->base->len;
	if (cfg->num_leaves > TABLE_SIZE) {
		printk("orchard wasm: %zu leaves do not fit CONFIG_ORCHARD_WASM_TABLE_SIZE\n",
		       cfg->num_leaves);
		return -ENOMEM;
	}

#if defined(CONFIG_ORCHARD_WASM_AOT) && defined(CONFIG_ARCH_POSIX)
	set_exec_mem_alloc_func(orchard_wasm_host_exec_alloc, orchard_wasm_host_exec_free);
#endif
	memset(&args, 0, sizeof(args));
	args.mem_alloc_type = Alloc_With_Pool;
	args.mem_alloc_option.pool.heap_buf = heap;
	args.mem_alloc_option.pool.heap_size = sizeof(heap);
	args.native_module_name = "orchard";
	args.native_symbols = natives;
	args.n_native_symbols = ARRAY_SIZE(natives);
	if (!wasm_runtime_full_init(&args)) {
		printk("orchard wasm: the runtime did not start\n");
		return -ENOMEM;
	}
	runtime_up = true;
	/* The host uploads into it, and the file system group does not create directories */
	(void)fs_mkdir(cfg->dir);
	return orchard_wasm_scan();
}

int orchard_wasm_scan(void)
{
	return scan(NULL, NULL);
}

int orchard_wasm_request_scan(int32_t timeout_ms)
{
	k_sem_reset(&scan_done);
	atomic_set(&scan_requested, 1);
	return k_sem_take(&scan_done, K_MSEC(timeout_ms)) == 0 ? 0 : -EAGAIN;
}

int orchard_wasm_request_delete(const char *file, int32_t timeout_ms)
{
	if (cfg == NULL) {
		return -ENODEV;
	}
	if (!orchard_wasm_is_leaf_file(file)) {
		return -EINVAL;
	}
	/* Requests come from the SMP thread, one at a time */
	strncpy(delete_name, file, sizeof(delete_name) - 1U);
	delete_rc = 0;
	k_sem_reset(&scan_done);
	atomic_set(&scan_requested, 2);
	if (k_sem_take(&scan_done, K_MSEC(timeout_ms)) != 0) {
		return -EAGAIN;
	}
	return delete_rc;
}

bool orchard_wasm_poll(void)
{
	atomic_val_t req = atomic_set(&scan_requested, 0);

	if (req == 0) {
		return false;
	}
	if (scan(req == 2 ? delete_name : NULL, &delete_rc) == -ENOENT) {
		/* nothing to delete: the tree and the leaves did not change */
		k_sem_give(&scan_done);
		return true;
	}
#if defined(CONFIG_ORCHARD_STORE)
	/* The scan cleared the tree: load it again now, so the reply can say how it went */
	orchard_store_reload();
	orchard_store_poll();
#endif
	k_sem_give(&scan_done);
	return true;
}

size_t orchard_wasm_results(const struct orchard_wasm_status **out)
{
	*out = results;
	return num_results;
}

const char *orchard_wasm_dir(void)
{
	return cfg != NULL ? cfg->dir : NULL;
}

void orchard_wasm_heap(uint32_t *used, uint32_t *total)
{
	mem_alloc_info_t info;

	*used = 0;
	*total = sizeof(heap);
	if (runtime_up && wasm_runtime_get_mem_alloc_info(&info)) {
		*used = info.total_size - info.total_free_size;
		*total = info.total_size;
	}
}
