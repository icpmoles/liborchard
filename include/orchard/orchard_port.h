/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * OS services used by orchard. Implemented in src/port_zephyr.c (Zephyr
 * kernel and file system APIs) and src/port_posix.c (POSIX.1-2008: Linux,
 * QNX, ...). The core does not need these, they are a convenience.
 */

#ifndef ORCHARD_ORCHARD_PORT_H_
#define ORCHARD_ORCHARD_PORT_H_

#include <stddef.h>
#include <stdint.h>

#include <orchard/orchard_json.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Monotonic milliseconds, wraps around after ~49 days */
uint32_t orchard_port_now_ms(void);

/*
 * Read the file at `path` into `buf` (at most `cap` bytes). Returns the
 * number of bytes read, or a negative errno value. A file larger than `cap`
 * is an error (-EFBIG), not silently truncated.
 */
long orchard_port_read_file(const char *path, char *buf, size_t cap);

/*
 * orchard_port_read_file() + orchard_load_json(). Returns 0 on success, a
 * negative errno value if the file could not be read (err->msg is set to a
 * short description), or -1 if it is not a valid tree.
 */
int orchard_load_json_file(struct orchard_tree *tree, const char *path, char *buf, size_t cap,
			   struct orchard_json_error *err);

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_PORT_H_ */
