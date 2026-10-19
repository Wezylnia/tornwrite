#ifndef LITTLEFS_KV_LITTLEFS_KV_H
#define LITTLEFS_KV_LITTLEFS_KV_H

#include <stddef.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>

#define LFS_KV_MAX_KEY_LENGTH_BYTES 15U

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
    LFS_KV_STATUS_NOT_MOUNTED = -4,
    LFS_KV_STATUS_LITTLEFS_ERROR = -5
};

struct lfs_kv_geometry {
    size_t block_size_bytes;
    size_t block_count;
    size_t read_size_bytes;
    size_t program_size_bytes;
};

struct lfs_kv;
struct choice_driver;

/* Creates an adapter over `device` using the supplied LittleFS geometry. The caller owns the flash
 * device and keeps it alive until destroying the adapter. Clears `adapter_out` on failure. Returns
 * INVALID_ARGUMENT or NO_MEMORY. */
LFS_KV_WARN_UNUSED_RESULT enum lfs_kv_status lfs_kv_create(struct fsim_device *device,
                                                           const struct lfs_kv_geometry *geometry,
                                                           struct lfs_kv **adapter_out);

/* Formats the configured blocks and mounts the new filesystem. Returns ALREADY_MOUNTED or
 * LITTLEFS_ERROR when LittleFS fails. */
LFS_KV_WARN_UNUSED_RESULT enum lfs_kv_status lfs_kv_format_and_mount(struct lfs_kv *adapter);

/* Mounts an existing filesystem. Returns INVALID_ARGUMENT, ALREADY_MOUNTED, or LITTLEFS_ERROR. */
LFS_KV_WARN_UNUSED_RESULT enum lfs_kv_status lfs_kv_mount(struct lfs_kv *adapter);

/* Installs an optional caller-owned choice driver for weak-sector programming and unstable reads.
 * The driver stays valid until replaced, cleared with NULL, or the adapter is destroyed. It can be
 * changed only while unmounted. Returns INVALID_ARGUMENT for a NULL or mounted adapter. */
LFS_KV_WARN_UNUSED_RESULT enum lfs_kv_status
lfs_kv_set_choice_driver(struct lfs_kv *adapter, struct choice_driver *choices);

/* Releases the adapter and any mounted LittleFS resources. Accepts NULL; never owns the flash
 * device. */
void lfs_kv_destroy(struct lfs_kv *adapter);

/* Returns the KV callbacks backed by this adapter. The returned store does not own the adapter. */
struct kv_store lfs_kv_as_store(struct lfs_kv *adapter);

#endif
