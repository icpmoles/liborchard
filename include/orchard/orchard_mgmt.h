/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Zephyr only (CONFIG_ORCHARD_MCUMGR): MCUmgr (SMP) group that lets a host
 * read the tree and the status of its last tick. See docs/smp.md for the
 * protocol.
 */

#ifndef ORCHARD_ORCHARD_MGMT_H_
#define ORCHARD_ORCHARD_MGMT_H_

#include <zephyr/kernel.h>

#include <orchard/orchard.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Serve `tree` over SMP. `lock` must be held by the application whenever it
 * ticks, loads or halts the tree; the SMP handlers take it while they read.
 * `reload` is called by the "reload" command (from the SMP thread, so it
 * should only ask the ticking thread to reload), NULL to reject the command.
 */
void orchard_mgmt_attach(struct orchard_tree *tree, struct k_mutex *lock, void (*reload)(void));

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_MGMT_H_ */
