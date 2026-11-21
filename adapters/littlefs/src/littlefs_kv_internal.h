#ifndef LITTLEFS_KV_LITTLEFS_KV_INTERNAL_H
#define LITTLEFS_KV_LITTLEFS_KV_INTERNAL_H

#include <lfs.h>

/* Shared by the adapter and its white-box tests. The adapter's public interface is littlefs_kv.h.
 */

/* The read callback of the library: reads `length` bytes at `offset` of `block` of the store that
 * `config` belongs to, into `buffer`. Returns 0 when the device accepts the read. Otherwise returns
 * LFS_ERR_INVAL for an address outside the store and LFS_ERR_IO for a refused read, and sets every
 * byte of `buffer` to zero. */
int lfs_kv_read_block(const struct lfs_config *config, lfs_block_t block, lfs_off_t offset,
                      void *buffer, lfs_size_t length);

#endif
