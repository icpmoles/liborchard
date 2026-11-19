/*
 * SPDX-License-Identifier: MIT
 *
 * Thread primitives used by orchard_worker.c, implemented per OS in
 * port_posix.c, port_zephyr.c and port_wasi.c (where they do nothing). Private
 * to the library.
 */

#ifndef ORCHARD_PORT_WORKER_H_
#define ORCHARD_PORT_WORKER_H_

#include <orchard/orchard_sync.h>
#include <orchard/orchard_worker.h>

/* orchard_port_sync_wait() without a timeout */
#define ORCHARD_PORT_FOREVER UINT32_MAX

int orchard_port_sync_init(struct orchard_sync *s);
void orchard_port_sync_destroy(struct orchard_sync *s);
void orchard_port_sync_lock(struct orchard_sync *s);
void orchard_port_sync_unlock(struct orchard_sync *s);
/* With the lock held: wait for a wake or `ms` milliseconds; may wake early */
void orchard_port_sync_wait(struct orchard_sync *s, uint32_t ms);
/* With the lock held: wake every waiter */
void orchard_port_sync_wake(struct orchard_sync *s);

/* Body of every worker thread, in orchard_worker.c */
void orchard_worker_main(struct orchard_worker *w);

/* Set up w->sync, then start a thread running orchard_worker_main(w) */
int orchard_port_worker_start(struct orchard_worker *w);
/* Wait for the thread to exit, then release w->sync */
void orchard_port_worker_join(struct orchard_worker *w);

#endif /* ORCHARD_PORT_WORKER_H_ */
