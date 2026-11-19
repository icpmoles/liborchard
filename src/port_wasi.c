/*
 * SPDX-License-Identifier: MIT
 *
 * WASI port (WebAssembly System Interface, preview 1, wasi-libc): one thread.
 * The clock and file reading are the POSIX ones (port_posix_io.c), which
 * wasi-libc provides on top of WASI's clock_time_get and fd_* calls.
 *
 * WASI preview 1 has no threads, so the tree, the loader and the application
 * all run in one: the locks have nothing to exclude and are no-ops, and
 * threaded leaves cannot start their workers (orchard_init_leaves() returns
 * -ENOTSUP and those leaves fail when ticked). Demands work: they only need
 * the clock.
 */

#include <errno.h>

#include <orchard/orchard_port.h>

#include "blackboard.h"
#include "port_worker.h"

int orchard_port_sync_init(struct orchard_sync *s)
{
	(void)s;
	return 0;
}

void orchard_port_sync_destroy(struct orchard_sync *s)
{
	(void)s;
}

void orchard_port_sync_lock(struct orchard_sync *s)
{
	(void)s;
}

void orchard_port_sync_unlock(struct orchard_sync *s)
{
	(void)s;
}

/* Nobody else could wake the caller: return at once, as an early wake-up */
void orchard_port_sync_wait(struct orchard_sync *s, uint32_t ms)
{
	(void)s;
	(void)ms;
}

void orchard_port_sync_wake(struct orchard_sync *s)
{
	(void)s;
}

int orchard_port_worker_start(struct orchard_worker *w)
{
	(void)w;
	return -ENOTSUP;
}

void orchard_port_worker_join(struct orchard_worker *w)
{
	(void)w;
}

void orchard_port_bb_lock_init(struct orchard_blackboard *bb)
{
	(void)bb;
}

unsigned int orchard_port_bb_lock(struct orchard_blackboard *bb)
{
	(void)bb;
	return 0;
}

void orchard_port_bb_unlock(struct orchard_blackboard *bb, unsigned int key)
{
	(void)bb;
	(void)key;
}
