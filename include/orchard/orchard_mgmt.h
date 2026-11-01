/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief MCUmgr (SMP) group for the tree status (Zephyr only).
 *
 * Needs CONFIG_ORCHARD_MCUMGR. Lets a host read the tree and the status of
 * its last tick. See docs/65_smp.md for the protocol.
 */

#ifndef ORCHARD_ORCHARD_MGMT_H_
#define ORCHARD_ORCHARD_MGMT_H_

#include <zephyr/kernel.h>

#include <orchard/orchard.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Serve a tree over SMP.
 *
 * @param tree   Tree to serve.
 * @param lock   Must be held by the application whenever it ticks, loads or
 *               halts the tree; the SMP handlers take it while they read.
 * @param reload Called by the "reload" command (from the SMP thread, so it
 *               should only ask the ticking thread to reload), NULL to reject
 *               the command.
 */
void orchard_mgmt_attach(struct orchard_tree *tree, struct k_mutex *lock, void (*reload)(void));

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_MGMT_H_ */
