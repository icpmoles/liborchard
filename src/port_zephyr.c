/*
 * SPDX-License-Identifier: MIT
 *
 * Zephyr port: kernel uptime, the native file system API (fs_open/fs_read)
 * and kernel threads, mutexes and condition variables, so it needs no POSIX
 * layer.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/fs/fs.h>
#include <zephyr/sys/printk.h>

#include <orchard/orchard_port.h>

#include "blackboard.h"
#include "port_worker.h"

orchard_time_t orchard_port_now_ms(void)
{
#if ORCHARD_TIME_64BIT
	return (orchard_time_t)k_uptime_get();
#else
	/* The low 32 bits of the 64-bit uptime: wraps at 2^32 ms */
	return k_uptime_get_32();
#endif
}

long orchard_port_read_file(const char *path, char *buf, size_t cap)
{
#ifdef CONFIG_FILE_SYSTEM
	struct fs_file_t file;
	size_t total = 0;
	ssize_t n = 0;
	char probe;
	int rc;

	fs_file_t_init(&file);
	rc = fs_open(&file, path, FS_O_READ);
	if (rc < 0) {
		return rc;
	}

	while (total < cap) {
		n = fs_read(&file, buf + total, cap - total);
		if (n <= 0) {
			break;
		}
		total += (size_t)n;
	}
	if (n >= 0 && total == cap && fs_read(&file, &probe, 1) > 0) {
		n = -EFBIG;
	}

	fs_close(&file);
	return (n < 0) ? (long)n : (long)total;
#else
	ARG_UNUSED(path);
	ARG_UNUSED(buf);
	ARG_UNUSED(cap);
	return -ENOTSUP;
#endif
}

long orchard_port_read_file_at(const char *path, size_t off, char *buf, size_t cap)
{
#ifdef CONFIG_FILE_SYSTEM
	struct fs_file_t file;
	size_t total = 0;
	ssize_t n = 0;
	int rc;

	fs_file_t_init(&file);
	rc = fs_open(&file, path, FS_O_READ);
	if (rc < 0) {
		return rc;
	}
	rc = fs_seek(&file, (off_t)off, FS_SEEK_SET);
	if (rc < 0) {
		fs_close(&file);
		return rc;
	}
	while (total < cap) {
		n = fs_read(&file, buf + total, cap - total);
		if (n <= 0) {
			break;
		}
		total += (size_t)n;
	}
	fs_close(&file);
	return (n < 0) ? (long)n : (long)total;
#else
	ARG_UNUSED(path);
	ARG_UNUSED(off);
	ARG_UNUSED(buf);
	ARG_UNUSED(cap);
	return -ENOTSUP;
#endif
}

static void worker_entry(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	orchard_worker_main(p1);
}

int orchard_port_sync_init(struct orchard_sync *s)
{
	k_mutex_init(&s->lock);
	k_condvar_init(&s->cond);
	return 0;
}

void orchard_port_sync_destroy(struct orchard_sync *s)
{
	ARG_UNUSED(s);
}

void orchard_port_sync_lock(struct orchard_sync *s)
{
	k_mutex_lock(&s->lock, K_FOREVER);
}

void orchard_port_sync_unlock(struct orchard_sync *s)
{
	k_mutex_unlock(&s->lock);
}

void orchard_port_sync_wait(struct orchard_sync *s, uint32_t ms)
{
	k_condvar_wait(&s->cond, &s->lock, (ms == ORCHARD_PORT_FOREVER) ? K_FOREVER : K_MSEC(ms));
}

void orchard_port_sync_wake(struct orchard_sync *s)
{
	k_condvar_broadcast(&s->cond);
}

int orchard_port_worker_start(struct orchard_worker *w)
{
	k_tid_t tid;

	if (w->stack == NULL) {
		return -EINVAL;
	}
	orchard_port_sync_init(&w->sync);
	tid = k_thread_create(&w->thread, w->stack, w->stack_size, worker_entry, w, NULL, NULL,
			      w->priority, 0, K_NO_WAIT);
	/* Shows up as the leaf name in the shell and in taskstat; "fade.2" in a pool */
#if defined(CONFIG_THREAD_NAME)
	if (w->def->num_workers > 1U) {
		char name[CONFIG_THREAD_MAX_NAME_LEN];

		snprintk(name, sizeof(name), "%s.%u", w->def->leaf.name, (unsigned int)w->index);
		k_thread_name_set(tid, name);
	} else {
		k_thread_name_set(tid, w->def->leaf.name);
	}
#else
	ARG_UNUSED(tid);
#endif
	return 0;
}

void orchard_port_worker_join(struct orchard_worker *w)
{
	k_thread_join(&w->thread, K_FOREVER);
}

/* A spinlock, so interrupt handlers can publish to the blackboard too */
void orchard_port_bb_lock_init(struct orchard_blackboard *bb)
{
	memset(&bb->lock, 0, sizeof(bb->lock));
}

unsigned int orchard_port_bb_lock(struct orchard_blackboard *bb)
{
	return (unsigned int)k_spin_lock(&bb->lock).key;
}

void orchard_port_bb_unlock(struct orchard_blackboard *bb, unsigned int key)
{
	k_spinlock_key_t k = {.key = (int)key};

	k_spin_unlock(&bb->lock, k);
}
