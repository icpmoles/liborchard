/*
 * SPDX-License-Identifier: MIT
 *
 * Run-time helpers of the ARM EABI for leaves compiled to machine code (CONFIG_ORCHARD_LLEXT).
 * The compiler turns ordinary C into calls to these where the CPU has no instruction for it:
 * integer division on Cortex-M0/M0+ (chase.c's `%` is __aeabi_uidivmod), 64-bit shifts,
 * multiplication and division everywhere, and floating point without an FPU. They live in
 * libgcc, linked into the firmware; an extension can only call what the firmware exports,
 * and Zephyr exports the memory helpers (__aeabi_memcpy...) but not these.
 */

#include <zephyr/llext/symbol.h>

#define ORCHARD_AEABI(fn)                                                                          \
	extern void fn(void);                                                                      \
	EXPORT_SYMBOL(fn)

/* Integers: 32-bit division, 64-bit multiplication, shifts, division, comparison */
ORCHARD_AEABI(__aeabi_idiv);
ORCHARD_AEABI(__aeabi_uidiv);
ORCHARD_AEABI(__aeabi_idivmod);
ORCHARD_AEABI(__aeabi_uidivmod);
ORCHARD_AEABI(__aeabi_lmul);
ORCHARD_AEABI(__aeabi_llsl);
ORCHARD_AEABI(__aeabi_llsr);
ORCHARD_AEABI(__aeabi_lasr);
ORCHARD_AEABI(__aeabi_ldivmod);
ORCHARD_AEABI(__aeabi_uldivmod);
ORCHARD_AEABI(__aeabi_lcmp);
ORCHARD_AEABI(__aeabi_ulcmp);

#if !defined(CONFIG_FPU)
/* Single precision without an FPU: arithmetic, comparisons, conversions */
ORCHARD_AEABI(__aeabi_fadd);
ORCHARD_AEABI(__aeabi_fsub);
ORCHARD_AEABI(__aeabi_frsub);
ORCHARD_AEABI(__aeabi_fmul);
ORCHARD_AEABI(__aeabi_fdiv);
ORCHARD_AEABI(__aeabi_fcmpeq);
ORCHARD_AEABI(__aeabi_fcmplt);
ORCHARD_AEABI(__aeabi_fcmple);
ORCHARD_AEABI(__aeabi_fcmpgt);
ORCHARD_AEABI(__aeabi_fcmpge);
ORCHARD_AEABI(__aeabi_fcmpun);
ORCHARD_AEABI(__aeabi_f2iz);
ORCHARD_AEABI(__aeabi_f2uiz);
ORCHARD_AEABI(__aeabi_i2f);
ORCHARD_AEABI(__aeabi_ui2f);
/* Double precision: a literal like 0.5 without the f suffix makes a double */
ORCHARD_AEABI(__aeabi_f2d);
ORCHARD_AEABI(__aeabi_d2f);
ORCHARD_AEABI(__aeabi_dadd);
ORCHARD_AEABI(__aeabi_dsub);
ORCHARD_AEABI(__aeabi_dmul);
ORCHARD_AEABI(__aeabi_ddiv);
ORCHARD_AEABI(__aeabi_dcmplt);
ORCHARD_AEABI(__aeabi_dcmpgt);
ORCHARD_AEABI(__aeabi_d2iz);
ORCHARD_AEABI(__aeabi_i2d);
#endif
