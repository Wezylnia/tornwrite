#ifndef EASYFLASH_KV_EASYFLASH_KV_H
#define EASYFLASH_KV_EASYFLASH_KV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>

/* Longest key the adapter accepts. Each key is stored as a hexadecimal environment name. */
#define EASYFLASH_KV_MAX_KEY_BYTES 16U

#if defined(__GNUC__) || defined(__clang__)
#define EASYFLASH_KV_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define EASYFLASH_KV_WARN_UNUSED_RESULT
#endif

enum easyflash_kv_status {
    EASYFLASH_KV_STATUS_OK = 0,
    EASYFLASH_KV_STATUS_INVALID_ARGUMENT = -1,
    EASYFLASH_KV_STATUS_NO_MEMORY = -2,
    EASYFLASH_KV_STATUS_BUSY = -3,
    EASYFLASH_KV_STATUS_DEVICE_ERROR = -4,
    EASYFLASH_KV_STATUS_LIBRARY_ERROR = -5
};

struct easyflash_kv;

/* Returns whether the adapter takes a device of `geometry`: 16 sectors of 4096 bytes, read and
 * programmed one byte at a time. Returns false for a NULL geometry. */
bool easyflash_kv_supports_geometry(const struct fsim_geometry *geometry);

/* Creates an adapter over `device` and starts the library on it, as a boot does: the library's RAM
 * state is zeroed first, so a create after destroy starts fresh. A blank device is formatted as
 * part of the start. Only one adapter is alive at a time, because the library's port functions take
 * no context: BUSY is returned while another adapter is alive. INVALID_ARGUMENT is returned for a
 * NULL device or a geometry that easyflash_kv_supports_geometry refuses; DEVICE_ERROR when the
 * geometry cannot be read or the library's flash access fails; LIBRARY_ERROR when the library
 * cannot start. Clears `adapter_out` on failure. The caller owns the device and keeps it alive
 * until the adapter is destroyed. */
EASYFLASH_KV_WARN_UNUSED_RESULT enum easyflash_kv_status
easyflash_kv_create(struct fsim_device *device, struct easyflash_kv **adapter_out);

/* Releases the adapter and unbinds the device from the library. Accepts NULL. Never owns the
 * device. */
void easyflash_kv_destroy(struct easyflash_kv *adapter);

/* Returns the key-value callbacks backed by this adapter. The returned store does not own the
 * adapter. Over a NULL adapter every callback returns INVALID_ARGUMENT. */
struct kv_store easyflash_kv_as_store(struct easyflash_kv *adapter);

#endif /* EASYFLASH_KV_EASYFLASH_KV_H */
