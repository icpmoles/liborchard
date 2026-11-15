/*
 * SPDX-License-Identifier: MIT
 *
 * native_sim only, built against the host's C library (native_simulator target):
 * executable memory for modules compiled ahead of time by wamrc. The runtime's
 * heap is a static array of the Zephyr image, which the host does not let run.
 */

#include <stddef.h>
#include <stdint.h>
#include <sys/mman.h>

#define HDR 16U /* keeps the code 16-byte aligned and remembers the mapping's size */

void *orchard_wasm_host_exec_alloc(unsigned int size)
{
	size_t len = (size_t)size + HDR;
	uint8_t *p = mmap(NULL, len, PROT_READ | PROT_WRITE | PROT_EXEC,
			  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	if (p == MAP_FAILED) {
		return NULL;
	}
	*(size_t *)p = len;
	return p + HDR;
}

void orchard_wasm_host_exec_free(void *addr)
{
	if (addr != NULL) {
		uint8_t *p = (uint8_t *)addr - HDR;

		munmap(p, *(size_t *)p);
	}
}
