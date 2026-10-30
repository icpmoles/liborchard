/*
 * SPDX-License-Identifier: MIT
 *
 * POSIX.1-2008 port: only clock_gettime(CLOCK_MONOTONIC) and open/read, so it
 * builds on glibc (Ubuntu), musl and QNX Neutrino alike.
 */

#if !defined(_POSIX_C_SOURCE) || _POSIX_C_SOURCE < 200809L
#undef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>

#include <orchard/orchard_port.h>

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
