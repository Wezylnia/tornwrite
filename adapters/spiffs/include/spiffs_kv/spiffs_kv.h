#ifndef SPIFFS_KV_SPIFFS_KV_H
#define SPIFFS_KV_SPIFFS_KV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>

/* Longest key the adapter accepts. Each key is stored as a file named by its hexadecimal form. */
#define SPIFFS_KV_MAX_KEY_BYTES 16U

/* The program unit of the flash layouts that the adapter takes: one byte at a time. */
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
    SPIFFS_KV_STATUS_DEVICE_ERROR = -3,
    SPIFFS_KV_STATUS_LIBRARY_ERROR = -4
};

struct spiffs_kv;

/* True when the adapter takes `geometry`: 16 sectors of 4096 bytes, 4 sectors of 16384 bytes, or 7
 * sectors of 131072 bytes, each programmed one byte at a time. The read unit is not compared. */
bool spiffs_kv_supports_geometry(const struct fsim_geometry *geometry);

/* Creates an adapter over `device`. Each adapter has its own file system state, so adapters on
 * different devices may coexist. The device must match a layout of spiffs_kv_supports_geometry;
 * otherwise INVALID_ARGUMENT is returned. Clears `adapter_out` on failure.
 * The caller owns the device. */
SPIFFS_KV_WARN_UNUSED_RESULT enum spiffs_kv_status spiffs_kv_create(struct fsim_device *device,
                                                                    struct spiffs_kv **adapter_out);

/* Creates an adapter like spiffs_kv_create, whose mounts run SPIFFS_check after the library's own
 * mount, as the library's FAQ asks after a power loss. Clears `adapter_out` on failure. The caller
 * owns the device. */
SPIFFS_KV_WARN_UNUSED_RESULT enum spiffs_kv_status
spiffs_kv_create_with_check(struct fsim_device *device, struct spiffs_kv **adapter_out);

/* Erases every sector, creates an empty file system, and mounts it. Returns INVALID_ARGUMENT for a
 * NULL or already mounted adapter, and LIBRARY_ERROR when the library cannot format or mount. */
SPIFFS_KV_WARN_UNUSED_RESULT enum spiffs_kv_status spiffs_kv_format(struct spiffs_kv *adapter);

/* Mounts the file system already stored on the flash. Returns INVALID_ARGUMENT for a NULL or
 * already mounted adapter, and LIBRARY_ERROR when the flash holds no file system. An adapter from
 * spiffs_kv_create_with_check also runs SPIFFS_check after the mount: DEVICE_ERROR when the flash
 * fails during the check, and LIBRARY_ERROR for a finding that the check does not mend. A failed
 * check leaves the adapter unmounted. */
SPIFFS_KV_WARN_UNUSED_RESULT enum spiffs_kv_status spiffs_kv_mount(struct spiffs_kv *adapter);

/* Unmounts and releases the adapter. Accepts NULL. Never owns the device. */
void spiffs_kv_destroy(struct spiffs_kv *adapter);

/* Returns the key-value callbacks backed by this adapter. The returned store does not own the
 * adapter. Over a NULL adapter every callback returns INVALID_ARGUMENT. */
struct kv_store spiffs_kv_as_store(struct spiffs_kv *adapter);

#endif
