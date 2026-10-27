/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Port helpers built on top of the per-OS orchard_port_read_file().
 */

#include <errno.h>

#include <orchard/orchard_port.h>

int orchard_load_json_file(struct orchard_tree *tree, const char *path, char *buf, size_t cap,
			   struct orchard_json_error *err)
{
	long n = orchard_port_read_file(path, buf, cap);

	if (n < 0) {
		if (err != NULL) {
			err->msg = (n == -EFBIG) ? "file larger than buffer" : "cannot read file";
			err->line = 0;
			err->col = 0;
		}
		orchard_clear(tree);
		return (int)n;
	}
	return orchard_load_json(tree, buf, (size_t)n, err);
}
