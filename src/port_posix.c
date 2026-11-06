/*
 * SPDX-License-Identifier: MIT
 *
 * POSIX.1-2008 port: clock_gettime(CLOCK_MONOTONIC), open/read and pthreads
 * (with a CLOCK_MONOTONIC condition variable), so it builds on glibc (Ubuntu),
 * musl and QNX Neutrino alike.
 */

#if !defined(_POSIX_C_SOURCE) || _POSIX_C_SOURCE < 200809L
#undef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

#include <orchard/orchard_port.h>

#include "blackboard.h"
#include "port_worker.h"

orchard_time_t orchard_port_now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	/* Truncated to 32 bits with a 32-bit clock, so it wraps at 2^32 ms like Zephyr's */
	return (orchard_time_t)((uint64_t)ts.tv_sec * 1000U + (uint64_t)ts.tv_nsec / 1000000U);
}

long orchard_port_read_file(const char *path, char *buf, size_t cap)
{
	size_t total = 0;
	int fd = open(path, O_RDONLY);

	if (fd < 0) {
		return -errno;
	}

	for (;;) {
		char probe;
		/* Once the buffer is full, read one more byte to detect oversize files */
		ssize_t n = (total < cap) ? read(fd, buf + total, cap - total) : read(fd, &probe, 1);

		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			n = -errno;
			close(fd);
			return (long)n;
		}
		if (n == 0) {
			break;
		}
		if (total == cap) {
			close(fd);
			return -EFBIG;
		}
		total += (size_t)n;
	}

	close(fd);
	return (long)total;
}

long orchard_port_read_file_at(const char *path, size_t off, char *buf, size_t cap)
{
	size_t total = 0;
	int fd = open(path, O_RDONLY);

	if (fd < 0) {
		return -errno;
	}
	if (lseek(fd, (off_t)off, SEEK_SET) < 0) {
		long rc = -errno;

		close(fd);
		return rc;
	}
	while (total < cap) {
		ssize_t n = read(fd, buf + total, cap - total);

		if (n < 0) {
			long rc;

			if (errno == EINTR) {
				continue;
			}
			rc = -errno;
			close(fd);
			return rc;
		}
		if (n == 0) {
			break;
		}
		total += (size_t)n;
	}
	close(fd);
	return (long)total;
}

static void *worker_entry(void *arg)
{
	orchard_worker_main(arg);
	return NULL;
}

int orchard_port_sync_init(struct orchard_sync *s)
{
	pthread_condattr_t cattr;
	int rc = pthread_mutex_init(&s->lock, NULL);

	if (rc != 0) {
		return -rc;
	}
	/* Monotonic, so timed waits ignore changes of the wall clock */
	rc = pthread_condattr_init(&cattr);
	if (rc == 0) {
		rc = pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
		if (rc == 0) {
			rc = pthread_cond_init(&s->cond, &cattr);
		}
		pthread_condattr_destroy(&cattr);
	}
	if (rc != 0) {
		pthread_mutex_destroy(&s->lock);
		return -rc;
	}
	return 0;
}

void orchard_port_sync_destroy(struct orchard_sync *s)
{
	pthread_cond_destroy(&s->cond);
	pthread_mutex_destroy(&s->lock);
}

void orchard_port_sync_lock(struct orchard_sync *s)
{
	pthread_mutex_lock(&s->lock);
}

void orchard_port_sync_unlock(struct orchard_sync *s)
{
	pthread_mutex_unlock(&s->lock);
}

void orchard_port_sync_wait(struct orchard_sync *s, uint32_t ms)
{
	struct timespec ts;

	if (ms == ORCHARD_PORT_FOREVER) {
		pthread_cond_wait(&s->cond, &s->lock);
		return;
	}
	clock_gettime(CLOCK_MONOTONIC, &ts);
	ts.tv_sec += (time_t)(ms / 1000U);
	ts.tv_nsec += (long)(ms % 1000U) * 1000000L;
	if (ts.tv_nsec >= 1000000000L) {
		ts.tv_sec++;
		ts.tv_nsec -= 1000000000L;
	}
	pthread_cond_timedwait(&s->cond, &s->lock, &ts);
}

void orchard_port_sync_wake(struct orchard_sync *s)
{
	pthread_cond_broadcast(&s->cond);
}

int orchard_port_worker_start(struct orchard_worker *w)
{
	pthread_attr_t attr;
	int rc = orchard_port_sync_init(&w->sync);

	if (rc != 0) {
		return rc;
	}
	rc = pthread_attr_init(&attr);
	if (rc == 0) {
		if (w->stack_size != 0) {
			size_t size = (w->stack_size < PTHREAD_STACK_MIN) ? PTHREAD_STACK_MIN
									  : w->stack_size;
			rc = pthread_attr_setstacksize(&attr, size);
		}
		if (rc == 0) {
			rc = pthread_create(&w->thread, &attr, worker_entry, w);
		}
		pthread_attr_destroy(&attr);
	}
	if (rc != 0) {
		orchard_port_sync_destroy(&w->sync);
		return -rc;
	}
	return 0;
}

void orchard_port_worker_join(struct orchard_worker *w)
{
	pthread_join(w->thread, NULL);
	orchard_port_sync_destroy(&w->sync);
}

void orchard_port_bb_lock_init(struct orchard_blackboard *bb)
{
	pthread_mutex_init(&bb->lock, NULL);
}

unsigned int orchard_port_bb_lock(struct orchard_blackboard *bb)
{
	pthread_mutex_lock(&bb->lock);
	return 0;
}

void orchard_port_bb_unlock(struct orchard_blackboard *bb, unsigned int key)
{
	(void)key;
	pthread_mutex_unlock(&bb->lock);
}
