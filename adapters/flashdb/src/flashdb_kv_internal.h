#ifndef FLASHDB_KV_FLASHDB_KV_INTERNAL_H
#define FLASHDB_KV_FLASHDB_KV_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

/* Shared by the adapter and its white-box tests. The adapter's public interface is flashdb_kv.h. */

/* The FAL read callback of the library. Reads `size_bytes` bytes at `offset` of the adapter bound
 * by the last create, into `buffer`. Returns 0 when the device accepts the read, and -1 otherwise;
 * on -1, every byte of `buffer` is zero. */
int flashdb_fal_read(long offset, uint8_t *buffer, size_t size_bytes);

#endif
