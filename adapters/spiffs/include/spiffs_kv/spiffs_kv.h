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

#if defined(__GNUC__) || defined(__clang__)
#define SPIFFS_KV_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define SPIFFS_KV_WARN_UNUSED_RESULT
#endif

enum spiffs_kv_status {
    SPIFFS_KV_STATUS_OK = 0,
    SPIFFS_KV_STATUS_INVALID_ARGUMENT = -1,
    SPIFFS_KV_STATUS_NO_MEMORY = -2,
    SPIFFS_KV_STATUS_BUSY = -3,
    SPIFFS_KV_STATUS_DEVICE_ERROR = -4,
    SPIFFS_KV_STATUS_LIBRARY_ERROR = -5
};

struct spiffs_kv;

/* Creates an adapter over `device`. The library reaches the flash through one global binding, so
 * only one adapter may exist at a time: BUSY is returned while another adapter is alive. The device
 * must match the layout (16 sectors of 4096 bytes, one-byte programming); otherwise
 * INVALID_ARGUMENT is returned. Clears `adapter_out` on failure. The caller owns the device. */
SPIFFS_KV_WARN_UNUSED_RESULT enum spiffs_kv_status spiffs_kv_create(struct fsim_device *device,
                                                                    struct spiffs_kv **adapter_out);

/* Erases every sector and creates an empty file system. */
SPIFFS_KV_WARN_UNUSED_RESULT enum spiffs_kv_status spiffs_kv_format(struct spiffs_kv *adapter);

/* Mounts the file system already stored on the flash. Returns LIBRARY_ERROR when the flash holds no
 * file system. */
SPIFFS_KV_WARN_UNUSED_RESULT enum spiffs_kv_status spiffs_kv_mount(struct spiffs_kv *adapter);

/* Unmounts and releases the adapter. Accepts NULL. Never owns the device. */
void spiffs_kv_destroy(struct spiffs_kv *adapter);

/* Returns the key-value callbacks backed by this adapter. The returned store does not own the
 * adapter. */
struct kv_store spiffs_kv_as_store(struct spiffs_kv *adapter);

#endif
