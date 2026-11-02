/*
 * SPDX-License-Identifier: MIT
 */

#include <orchard/orchard_demand.h>
#include <orchard/orchard_port.h>

#include "port_worker.h"

int orchard_demand_init(struct orchard_demand *d, uint32_t lease_ms)
{
	d->lease_ms = lease_ms;
	d->last = 0;
	d->holds = 0;
	d->renewed = false;
	d->shutdown = false;
	return orchard_port_sync_init(&d->sync);
}

/* With the lock held: ms left on the lease, 0 if lapsed; UINT32_MAX while held */
static uint32_t lease_left(const struct orchard_demand *d)
{
	orchard_time_t elapsed;

	if (d->holds > 0U) {
		return UINT32_MAX;
	}
	if (!d->renewed) {
		return 0;
	}
	/* Unsigned, right across the wrap of a 32-bit clock */
	elapsed = (orchard_time_t)(orchard_port_now_ms() - d->last);
	return (elapsed < d->lease_ms) ? (uint32_t)(d->lease_ms - elapsed) : 0U;
}

static void renew_locked(struct orchard_demand *d)
{
	bool was_live = lease_left(d) > 0U;

	d->last = orchard_port_now_ms();
	d->renewed = true;
	/* Only the idle -> live edge needs a wake-up */
	if (!was_live) {
		orchard_port_sync_wake(&d->sync);
	}
}

void orchard_demand_renew(struct orchard_demand *d)
{
	orchard_port_sync_lock(&d->sync);
	renew_locked(d);
	orchard_port_sync_unlock(&d->sync);
}

void orchard_demand_hold(struct orchard_demand *d)
{
	orchard_port_sync_lock(&d->sync);
	if (d->holds == 0U && lease_left(d) == 0U) {
		orchard_port_sync_wake(&d->sync);
	}
	if (d->holds < UINT16_MAX) {
		d->holds++;
	}
	orchard_port_sync_unlock(&d->sync);
}

void orchard_demand_release(struct orchard_demand *d)
{
	orchard_port_sync_lock(&d->sync);
	if (d->holds > 0U) {
		d->holds--;
	}
	/* The grace period: live for another lease_ms */
	renew_locked(d);
	orchard_port_sync_unlock(&d->sync);
}

bool orchard_demand_live(struct orchard_demand *d)
{
	bool live;

	orchard_port_sync_lock(&d->sync);
	live = lease_left(d) > 0U;
	orchard_port_sync_unlock(&d->sync);
	return live;
}

bool orchard_demand_park(struct orchard_demand *d)
{
	bool live;

	orchard_port_sync_lock(&d->sync);
	while (!d->shutdown && lease_left(d) == 0U) {
		orchard_port_sync_wait(&d->sync, ORCHARD_PORT_FOREVER);
	}
	live = !d->shutdown;
	orchard_port_sync_unlock(&d->sync);
	return live;
}

bool orchard_demand_sleep(struct orchard_demand *d, uint32_t ms)
{
	orchard_time_t start = orchard_port_now_ms();
	uint32_t left;
	bool live;

	orchard_port_sync_lock(&d->sync);
	for (;;) {
		orchard_time_t elapsed = (orchard_time_t)(orchard_port_now_ms() - start);

		left = lease_left(d);
		if (d->shutdown || left == 0U || elapsed >= ms) {
			break;
		}
		/* Wake at the end of the sleep or of the lease, whichever is first */
		orchard_port_sync_wait(&d->sync, ((uint32_t)(ms - elapsed) < left)
							? (uint32_t)(ms - elapsed)
							: left);
	}
	live = !d->shutdown && left > 0U;
	orchard_port_sync_unlock(&d->sync);
	return live;
}

void orchard_demand_shutdown(struct orchard_demand *d)
{
	orchard_port_sync_lock(&d->sync);
	d->shutdown = true;
	orchard_port_sync_wake(&d->sync);
	orchard_port_sync_unlock(&d->sync);
}
