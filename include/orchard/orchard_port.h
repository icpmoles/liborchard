/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief OS services: monotonic clock and file loading.
 *
 * Implemented in src/port_zephyr.c (Zephyr kernel and file system APIs) and
 * src/port_posix_io.c with src/port_posix.c (POSIX.1-2008: Linux, QNX, ...) or
 * src/port_wasi.c (WASI preview 1, one thread). The core does not need
 * these, they are a convenience.
 */

#ifndef ORCHARD_ORCHARD_PORT_H_
#define ORCHARD_ORCHARD_PORT_H_

#include <stddef.h>
#include <stdint.h>

#include <orchard/orchard_cbor.h>
#include <orchard/orchard_json.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Monotonic milliseconds since an arbitrary start (boot on Zephyr).
 *
 * As wide as orchard_time_t: a 32-bit clock wraps around every 49.7 days, which
 * wait nodes handle; a 64-bit one does not wrap.
 */
orchard_time_t orchard_port_now_ms(void);

/**
 * @brief Read a whole file into a buffer.
 *
 * @param path File to read.
 * @param buf  Destination buffer.
 * @param cap  Size of `buf` in bytes.
 * @return Number of bytes read, or a negative errno value. A file larger than
 *         `cap` is an error (-EFBIG), not silently truncated.
 */
long orchard_port_read_file(const char *path, char *buf, size_t cap);

/**
 * @brief Read part of a file.
 *
 * @param path File to read.
 * @param off  Offset of the first byte.
 * @param buf  Destination buffer.
 * @param cap  Bytes to read at most.
 * @return Number of bytes read, fewer than `cap` at the end of the file, or a
 *         negative errno value.
 */
long orchard_port_read_file_at(const char *path, size_t off, char *buf, size_t cap);

/**
 * @brief Load a tree document (`.obt`) from a file (protocol §5.1).
 *
 * Reads the header, then the body into `buf`; the editor section is not read.
 *
 * @param tree Tree set up with orchard_init().
 * @param path Tree document to load.
 * @param buf  Load buffer: holds the body, so its size is the body limit.
 * @param cap  Size of `buf` in bytes, at least ORCHARD_DOC_HEADER_MAX.
 * @param opts Loader options, may be NULL.
 * @param hdr  The document's header on return, may be NULL.
 * @param err  Error location, may be NULL.
 * @return As orchard_load_cbor(), or ORCHARD_RC_IO if the file cannot be read.
 */
int orchard_load_doc_file(struct orchard_tree *tree, const char *path, char *buf, size_t cap,
			  const struct orchard_cbor_opts *opts, struct orchard_doc_header *hdr,
			  struct orchard_load_error *err);

/**
 * @brief orchard_port_read_file() + orchard_load_json().
 *
 * @param tree Tree set up with orchard_init().
 * @param path Tree file to load.
 * @param buf  Scratch buffer for the file contents, free again on return.
 * @param cap  Size of `buf` in bytes.
 * @param err  Reason of the failure, may be NULL.
 * @return 0 on success, a negative errno value if the file could not be read
 *         (err->msg is set to a short description), or -1 if it is not a
 *         valid tree.
 */
int orchard_load_json_file(struct orchard_tree *tree, const char *path, char *buf, size_t cap,
			   struct orchard_json_error *err);

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_PORT_H_ */
