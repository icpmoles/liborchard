/*
 * SPDX-License-Identifier: MIT
 *
 * Clock and file reading of the POSIX and WASI ports: clock_gettime(CLOCK_MONOTONIC)
 * and open/read/lseek. POSIX.1-2008, and in wasi-libc (WASI preview 1), where
 * files are those of the directories the runtime pre-opens (wasmtime --dir).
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

long orchard_port_read_file_at(const char *path, size_t off, char *buf, size_t cap)
{
	size_t total = 0;
	int fd = open(path, O_RDONLY);

	if (fd < 0) {
		return -errno;
	}
	/* (lseek): the function, not wasi-libc's macro (a GNU statement expression) */
	if ((lseek)(fd, (off_t)off, SEEK_SET) < 0) {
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
