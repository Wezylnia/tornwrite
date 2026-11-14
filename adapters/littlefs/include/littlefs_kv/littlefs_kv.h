#ifndef LITTLEFS_KV_LITTLEFS_KV_H
#define LITTLEFS_KV_LITTLEFS_KV_H

#include <stddef.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>

#define LFS_KV_MAX_KEY_LENGTH_BYTES 15U
/* The longest value of a key. get stages a value in a fixed buffer of the adapter. */
#define LFS_KV_MAX_VALUE_BYTES 256U

#if defined(__GNUC__) || defined(__clang__)
#define LFS_KV_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define LFS_KV_WARN_UNUSED_RESULT
#endif

enum lfs_kv_status {
    LFS_KV_STATUS_OK = 0,
    LFS_KV_STATUS_INVALID_ARGUMENT = -1,
    LFS_KV_STATUS_NO_MEMORY = -2,
    LFS_KV_STATUS_ALREADY_MOUNTED = -3,
    LFS_KV_STATUS_LITTLEFS_ERROR = -4
};

/* The ways a put writes a key's file. STAGED writes the value to a staging file and renames it over
 * the key's file, so a power cut leaves the old value or the new one. IN_PLACE truncates the key's
 * file and writes the value into it, with no staging file and no rename, so a power cut between the
 * two steps can leave the key with a shorter value. CROSS_PAIR keeps the keys in the directory
 * `values`: it writes the value to the staging file in the root and renames the file into `values`,
 * so the rename crosses two metadata pairs and commits twice. The format creates `values`; a put on
 * a volume that has none returns NOT_FOUND. */
enum lfs_kv_put_mode { LFS_KV_PUT_STAGED = 0, LFS_KV_PUT_IN_PLACE = 1, LFS_KV_PUT_CROSS_PAIR = 2 };

struct lfs_kv_geometry {
    size_t block_size_bytes;
    size_t block_count;
    size_t read_size_bytes;
    size_t program_size_bytes;
};

struct lfs_kv;

/* Creates an adapter over `device` using the supplied LittleFS geometry. The caller owns the flash
 * device and keeps it alive until destroying the adapter. Clears `adapter_out` on failure. Returns
 * INVALID_ARGUMENT or NO_MEMORY. */
LFS_KV_WARN_UNUSED_RESULT enum lfs_kv_status lfs_kv_create(struct fsim_device *device,
                                                           const struct lfs_kv_geometry *geometry,
                                                           struct lfs_kv **adapter_out);

/* Creates an adapter as lfs_kv_create does, with the put mode `put_mode`. Returns INVALID_ARGUMENT
 * for a mode outside enum lfs_kv_put_mode, and otherwise the statuses of lfs_kv_create. */
LFS_KV_WARN_UNUSED_RESULT enum lfs_kv_status
lfs_kv_create_with_put_mode(struct fsim_device *device, const struct lfs_kv_geometry *geometry,
                            enum lfs_kv_put_mode put_mode, struct lfs_kv **adapter_out);

/* Formats the configured blocks and mounts the new filesystem. Returns INVALID_ARGUMENT,
 * ALREADY_MOUNTED, or LITTLEFS_ERROR when LittleFS fails. */
LFS_KV_WARN_UNUSED_RESULT enum lfs_kv_status lfs_kv_format_and_mount(struct lfs_kv *adapter);

/* Mounts an existing filesystem. Returns INVALID_ARGUMENT, ALREADY_MOUNTED, or LITTLEFS_ERROR. */
LFS_KV_WARN_UNUSED_RESULT enum lfs_kv_status lfs_kv_mount(struct lfs_kv *adapter);

/* Releases the adapter, which holds every LittleFS buffer of a mounted filesystem. Accepts NULL;
 * never owns the flash device. */
void lfs_kv_destroy(struct lfs_kv *adapter);

/* Returns the KV callbacks backed by this adapter. The returned store does not own the adapter.
 * Over a NULL adapter every callback returns INVALID_ARGUMENT. */
struct kv_store lfs_kv_as_store(struct lfs_kv *adapter);

#endif
