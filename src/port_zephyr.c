/*
 * SPDX-License-Identifier: MIT
 *
 * Zephyr port: kernel uptime and the native file system API (fs_open/fs_read),
 * so it needs no POSIX layer.
 */

#include <errno.h>

#include <zephyr/kernel.h>
#include <zephyr/fs/fs.h>

#include <orchard/orchard_port.h>

orchard_time_t orchard_port_now_ms(void)
{
#if ORCHARD_TIME_64BIT
	return (orchard_time_t)k_uptime_get();
#else
	/* The low 32 bits of the 64-bit uptime: wraps at 2^32 ms */
	return k_uptime_get_32();
#endif
}

long orchard_port_read_file(const char *path, char *buf, size_t cap)
{
#ifdef CONFIG_FILE_SYSTEM
	struct fs_file_t file;
	size_t total = 0;
	ssize_t n = 0;
	char probe;
	int rc;

	fs_file_t_init(&file);
	rc = fs_open(&file, path, FS_O_READ);
	if (rc < 0) {
		return rc;
	}

	while (total < cap) {
		n = fs_read(&file, buf + total, cap - total);
		if (n <= 0) {
			break;
		}
		total += (size_t)n;
	}
	if (n >= 0 && total == cap && fs_read(&file, &probe, 1) > 0) {
		n = -EFBIG;
	}

	fs_close(&file);
	return (n < 0) ? (long)n : (long)total;
#else
	ARG_UNUSED(path);
	ARG_UNUSED(buf);
	ARG_UNUSED(cap);
	return -ENOTSUP;
#endif
}
