/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief Lock and condition variable of the port, embedded in workers and demands.
 *
 * The one place, with orchard_blackboard.h, where an OS type shows in a public
 * header: the application allocates these objects statically, so it needs
 * their size. The fields are private to the library.
 */

#ifndef ORCHARD_ORCHARD_SYNC_H_
#define ORCHARD_ORCHARD_SYNC_H_

#if defined(__ZEPHYR__)
#include <zephyr/kernel.h>
#else
#include <pthread.h>
#endif

/** @brief A lock and a condition variable (CLOCK_MONOTONIC on POSIX). */
struct orchard_sync {
#if defined(__ZEPHYR__)
	struct k_mutex lock;
	struct k_condvar cond;
#else
	pthread_mutex_t lock;
	pthread_cond_t cond;
#endif
};

#endif /* ORCHARD_ORCHARD_SYNC_H_ */
