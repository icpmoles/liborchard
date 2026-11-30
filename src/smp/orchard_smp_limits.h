/*
 * SPDX-License-Identifier: MIT
 *
 * The most entries of each list in an SMP response: the arrays of the generated
 * response structs (orchard_smp_rsp_types.h). The protocol leaves lists unbounded;
 * each page holds what Kconfig allows, and hosts ask for the next with "off".
 */

#ifndef ORCHARD_SMP_LIMITS_H_
#define ORCHARD_SMP_LIMITS_H_

#include <orchard/orchard_cbor.h>

/* tree: nodes per chunk */
#define ORCHARD_SMP_MAX_NODES CONFIG_ORCHARD_MCUMGR_TREE_CHUNK

/* trees: tree files per page */
#if defined(CONFIG_ORCHARD_MCUMGR_TREES_PAGE)
#define ORCHARD_SMP_MAX_TREES CONFIG_ORCHARD_MCUMGR_TREES_PAGE
#else
#define ORCHARD_SMP_MAX_TREES 1
#endif

/* bb: the whole blackboard table of a tree */
#if defined(CONFIG_ORCHARD_MCUMGR_BB) && ORCHARD_CBOR_MAX_BB > 0
#define ORCHARD_SMP_MAX_BB ORCHARD_CBOR_MAX_BB
#else
#define ORCHARD_SMP_MAX_BB 1
#endif

/* leaves: the files of a scan */
#if defined(CONFIG_ORCHARD_WASM)
#include <orchard/orchard_wasm.h>
#define ORCHARD_SMP_MAX_LEAVES ORCHARD_WASM_MAX_FILES
#else
#define ORCHARD_SMP_MAX_LEAVES 1
#endif

/* pvec: the whole parameter vector, in a request and in a response */
#if defined(CONFIG_ORCHARD_MCUMGR_PVEC_MAX)
#define ORCHARD_SMP_MAX_PVEC CONFIG_ORCHARD_MCUMGR_PVEC_MAX
#else
#define ORCHARD_SMP_MAX_PVEC 1
#endif

/* stats: nodes per page */
#if defined(CONFIG_ORCHARD_MCUMGR_STATS_PAGE)
#define ORCHARD_SMP_MAX_STATS CONFIG_ORCHARD_MCUMGR_STATS_PAGE
#else
#define ORCHARD_SMP_MAX_STATS 1
#endif

#endif /* ORCHARD_SMP_LIMITS_H_ */
