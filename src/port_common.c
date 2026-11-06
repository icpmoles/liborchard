/*
 * SPDX-License-Identifier: MIT
 *
 * Port helpers built on top of the per-OS orchard_port_read_file().
 */

#include <errno.h>
#include <string.h>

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

static int io_fail(struct orchard_load_error *err, int rc, const char *msg)
{
	if (err != NULL) {
		memset(err, 0, sizeof(*err));
		err->rc = (uint8_t)rc;
		err->sec = -1;
		err->def = -1;
		err->node = -1;
		err->port = -1;
		err->off = -1;
		err->msg = msg;
	}
	return rc;
}

int orchard_load_doc_file(struct orchard_tree *tree, const char *path, char *buf, size_t cap,
			  const struct orchard_cbor_opts *opts, struct orchard_doc_header *hdr,
			  struct orchard_load_error *err)
{
	struct orchard_doc_header h;
	size_t want = (cap < ORCHARD_DOC_HEADER_MAX) ? cap : ORCHARD_DOC_HEADER_MAX;
	long n = orchard_port_read_file_at(path, 0, buf, want);
	int rc;

	if (hdr != NULL) {
		memset(hdr, 0, sizeof(*hdr));
	}
	if (n < 0) {
		return io_fail(err, ORCHARD_RC_IO, "cannot read file");
	}
	rc = orchard_doc_read_header((const uint8_t *)buf, (size_t)n, &h);
	if (hdr != NULL) {
		*hdr = h;
	}
	if (rc != ORCHARD_RC_OK) {
		io_fail(err, rc, (rc == ORCHARD_RC_BAD_DOCUMENT) ? "no CBOR magic" : "header malformed");
		if (err != NULL) {
			err->sec = 0;
		}
		return rc;
	}
	if (h.body_len > cap) {
		io_fail(err, ORCHARD_RC_TOO_LARGE, "body larger than the load buffer");
		if (err != NULL) {
			err->sec = 0;
		}
		return ORCHARD_RC_TOO_LARGE;
	}
	n = orchard_port_read_file_at(path, h.len, buf, h.body_len);
	if (n < 0 || (size_t)n != h.body_len) {
		return io_fail(err, ORCHARD_RC_IO, "file shorter than its body");
	}
	return orchard_load_doc_body(tree, &h, (const uint8_t *)buf, opts, err);
}
