/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief Demands: cooperative parking of driver threads, driven by the tree.
 *
 * A driver thread (camera, radio, a slow sensor) should only work while some
 * part of the tree needs its data. A demand carries that signal from the tree
 * to the driver:
 *
 * - The tree **renews a lease**: a condition calls orchard_demand_renew()
 *   whenever it is ticked, or the tree uses a `renew` node. A condition that
 *   is no longer ticked (another branch took over) stops renewing, and the
 *   lease lapses `lease_ms` later on its own: no unsubscribe needed.
 * - Or the tree **holds** it: a `scope` decorator holds the demand while its
 *   subtree runs and releases it when the subtree finishes or is halted. The
 *   release renews the lease, so `lease_ms` is also a grace period: a scope
 *   near the root, entered and left on every tick, holds it continuously.
 * - The driver **parks**: orchard_demand_park() blocks until the demand is
 *   live, the driver works while orchard_demand_live() holds, finishes its
 *   step, cleans up (powers the camera down) and parks again. It is never
 *   suspended from outside, so it never stops holding a lock or mid-transfer.
 *
 * @code{.c}
 * static struct orchard_demand camera;   // orchard_demand_init(&camera, 300)
 *
 * static void camera_thread(void *a, void *b, void *c)
 * {
 *	while (orchard_demand_park(&camera)) {
 *		camera_start();
 *		while (orchard_demand_live(&camera)) {
 *			publish(detect());            // safe stopping points
 *		}
 *		camera_stop();                        // cleanup always runs
 *	}
 * }
 * @endcode
 *
 * In tree files a demand is a blackboard entry made with ORCHARD_BB_DEMAND():
 *
 * @code{.json}
 * { "type": "scope", "resource": "{camera}", "children": [ ... ] }
 * { "type": "renew", "resource": "{camera}" }
 * @endcode
 *
 * Where the scope sits sets the policy, without changing the driver: near
 * the leaves the camera is lazy and cheap (a warm-up each time), around a
 * mission phase it warms up once per phase, near the root it is always on.
 */

#ifndef ORCHARD_ORCHARD_DEMAND_H_
#define ORCHARD_ORCHARD_DEMAND_H_

#include <stdbool.h>
#include <stdint.h>

#include <orchard/orchard.h>
#include <orchard/orchard_sync.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A demand. Set up with orchard_demand_init(). Fields are private. */
struct orchard_demand {
	struct orchard_sync sync;
	uint32_t lease_ms;    /**< lease length, also the grace period after a release */
	orchard_time_t last;  /**< last renewal or release */
	uint16_t holds;       /**< scopes holding it */
	bool renewed;         /**< `last` is valid */
	bool shutdown;        /**< orchard_demand_shutdown() was called */
};

/** @brief Set up a demand whose lease lasts `lease_ms` milliseconds. @return 0 or -errno. */
int orchard_demand_init(struct orchard_demand *d, uint32_t lease_ms);

/** @brief Tree side: the data is needed now. Cheap; wakes a parked driver. */
void orchard_demand_renew(struct orchard_demand *d);

/** @brief Tree side: needed until orchard_demand_release(). Counted. */
void orchard_demand_hold(struct orchard_demand *d);

/** @brief Tree side: end one hold; the lease keeps it live for `lease_ms`. */
void orchard_demand_release(struct orchard_demand *d);

/** @brief Driver side: held, or renewed less than `lease_ms` ago. */
bool orchard_demand_live(struct orchard_demand *d);

/**
 * @brief Driver side: block until the demand is live.
 *
 * Costs no CPU while parked.
 *
 * @return true when live, false after orchard_demand_shutdown().
 */
bool orchard_demand_park(struct orchard_demand *d);

/**
 * @brief Driver side: sleep `ms` milliseconds, or less if the demand lapses.
 *
 * For drivers that sample periodically. @return orchard_demand_live() at the end.
 */
bool orchard_demand_sleep(struct orchard_demand *d, uint32_t ms);

/** @brief Make orchard_demand_park() return false, so drivers can exit. */
void orchard_demand_shutdown(struct orchard_demand *d);

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_DEMAND_H_ */
