#ifndef SPIFFS_KV_SPIFFS_KV_H
#define SPIFFS_KV_SPIFFS_KV_H

#include <stddef.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>

/* Longest key the adapter accepts. Each key is stored as a file named by its hexadecimal form. */
#define SPIFFS_KV_MAX_KEY_BYTES 16U

/* The flash layout the adapter requires: 16 sectors of 4096 bytes, programmed one byte at a
 * time. */
#define SPIFFS_KV_SECTOR_SIZE_BYTES  4096U
#define SPIFFS_KV_SECTOR_COUNT       16U
#define SPIFFS_KV_PROGRAM_UNIT_BYTES 1U
/* The size of the whole flash that the layout describes. */
#define SPIFFS_KV_DEVICE_SIZE_BYTES (SPIFFS_KV_SECTOR_SIZE_BYTES * SPIFFS_KV_SECTOR_COUNT)

#if defined(__GNUC__) || defined(__clang__)
#define SPIFFS_KV_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define SPIFFS_KV_WARN_UNUSED_RESULT
#endif

enum spiffs_kv_status {
    SPIFFS_KV_STATUS_OK = 0,
    SPIFFS_KV_STATUS_INVALID_ARGUMENT = -1,
    SPIFFS_KV_STATUS_NO_MEMORY = -2,
    SPIFFS_KV_STATUS_DEVICE_ERROR = -3,
    SPIFFS_KV_STATUS_LIBRARY_ERROR = -4
};

struct spiffs_kv;

/* Creates an adapter over `device`. Each adapter has its own file system state, so adapters on
 * different devices may coexist. The device must match the layout (16 sectors of 4096 bytes,
 * one-byte programming); otherwise INVALID_ARGUMENT is returned. Clears `adapter_out` on failure.
 * The caller owns the device. */
SPIFFS_KV_WARN_UNUSED_RESULT enum spiffs_kv_status spiffs_kv_create(struct fsim_device *device,
                                                                    struct spiffs_kv **adapter_out);

/* Erases every sector, creates an empty file system, and mounts it. Returns INVALID_ARGUMENT for a
 * NULL or already mounted adapter, and LIBRARY_ERROR when the library cannot format or mount. */
SPIFFS_KV_WARN_UNUSED_RESULT enum spiffs_kv_status spiffs_kv_format(struct spiffs_kv *adapter);

/* Mounts the file system already stored on the flash. Returns INVALID_ARGUMENT for a NULL or
 * already mounted adapter, and LIBRARY_ERROR when the flash holds no file system. */
SPIFFS_KV_WARN_UNUSED_RESULT enum spiffs_kv_status spiffs_kv_mount(struct spiffs_kv *adapter);

/* Unmounts and releases the adapter. Accepts NULL. Never owns the device. */
void spiffs_kv_destroy(struct spiffs_kv *adapter);

/* Returns the key-value callbacks backed by this adapter. The returned store does not own the
 * adapter. Over a NULL adapter every callback returns INVALID_ARGUMENT. */
struct kv_store spiffs_kv_as_store(struct spiffs_kv *adapter);

#endif
