/* Declarations of the CBMC built-ins that the properties call. CBMC gives them their meaning
 * when it verifies a property; this header lets other compilers parse the property files. */
#ifndef FLASHKV_CBMC_INTRINSICS_H
#define FLASHKV_CBMC_INTRINSICS_H

#include <stdbool.h>

/* The names are fixed by CBMC. The suppression lines are longer than the column limit, so the
 * block is left unformatted and each suppression stays on the line above its declaration. */
/* clang-format off */
/* NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming) */
void __CPROVER_assume(bool condition);
/* NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming) */
void __CPROVER_assert(bool condition, const char *message);
/* clang-format on */

#endif
