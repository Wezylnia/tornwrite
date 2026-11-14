#ifndef FLASHDB_KV_FLASHDB_KV_H
#define FLASHDB_KV_FLASHDB_KV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>

/* Longest key the adapter accepts. Each key is stored as a hexadecimal KVDB name. */
#define FLASHDB_KV_MAX_KEY_BYTES 16U

/* Largest number of default values that flashdb_kv_create_with_defaults takes. */
#define FLASHDB_KV_MAX_DEFAULT_VALUES 8U

#if defined(__GNUC__) || defined(__clang__)
#define FLASHDB_KV_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define FLASHDB_KV_WARN_UNUSED_RESULT
#endif

enum flashdb_kv_status {
    FLASHDB_KV_STATUS_OK = 0,
    FLASHDB_KV_STATUS_INVALID_ARGUMENT = -1,
    FLASHDB_KV_STATUS_NO_MEMORY = -2,
    FLASHDB_KV_STATUS_BUSY = -3,
    FLASHDB_KV_STATUS_DEVICE_ERROR = -4,
    FLASHDB_KV_STATUS_LIBRARY_ERROR = -5
};

struct flashdb_kv;

/* A default value: the value that the database holds for `key` once the library has formatted the
 * flash, until the key is written. The adapter keeps the pointers, so `key` and `value` must stay
 * valid while the adapter is alive. */
struct flashdb_kv_default {
    const uint8_t *key;
    size_t key_length_bytes;
    const uint8_t *value;
    size_t value_length_bytes;
};

/* Returns whether the adapter takes a device of `geometry`: 16 sectors of 4096 bytes, 4 sectors of
 * 16,384 bytes, or 7 sectors of 131,072 bytes, each programmed in the program unit of the build
 * (one byte, or four bytes when the write granularity is 32 bits). Returns false for a NULL
 * geometry. */
bool flashdb_kv_supports_geometry(const struct fsim_geometry *geometry);

/* Creates an adapter over `device`. The library reaches the flash through one global binding, so
 * only one adapter may exist at a time: BUSY is returned while another adapter is alive. The device
 * must have a geometry that flashdb_kv_supports_geometry takes; otherwise INVALID_ARGUMENT is
 * returned, and DEVICE_ERROR when its geometry cannot be read. Clears
 * `adapter_out` on failure. The caller owns the device and keeps it alive until the adapter is
 * destroyed. */
FLASHDB_KV_WARN_UNUSED_RESULT enum flashdb_kv_status
flashdb_kv_create(struct fsim_device *device, struct flashdb_kv **adapter_out);

/* Creates an adapter as flashdb_kv_create does, and gives the database `default_count` default
 * values from `defaults`, which may be NULL only with a count of zero. The library writes the
 * defaults when every sector header fails its check, which is the case on blank flash, so the first
 * format writes them. A database that the flash already holds keeps its stored values. Returns
 * INVALID_ARGUMENT for a NULL list with a count, a count above FLASHDB_KV_MAX_DEFAULT_VALUES, a key
 * of 0 or more than FLASHDB_KV_MAX_KEY_BYTES bytes, an empty value, a NULL value, or a key that an
 * earlier default already has; it also refuses every device that flashdb_kv_create refuses. Clears
 * `adapter_out` on failure. The caller owns the device and the default values. */
FLASHDB_KV_WARN_UNUSED_RESULT enum flashdb_kv_status
flashdb_kv_create_with_defaults(struct fsim_device *device,
                                const struct flashdb_kv_default *defaults, size_t default_count,
                                struct flashdb_kv **adapter_out);

/* Erases every sector and creates an empty database. Returns INVALID_ARGUMENT when the database is
 * already open, DEVICE_ERROR when an erase fails, and LIBRARY_ERROR when the library cannot open
 * the erased flash. */
FLASHDB_KV_WARN_UNUSED_RESULT enum flashdb_kv_status flashdb_kv_format(struct flashdb_kv *adapter);

/* Opens the database already stored on the flash. Returns INVALID_ARGUMENT when the database is
 * already open and LIBRARY_ERROR when the library cannot open the flash. */
FLASHDB_KV_WARN_UNUSED_RESULT enum flashdb_kv_status flashdb_kv_mount(struct flashdb_kv *adapter);

/* Closes the database and releases the adapter. Accepts NULL. Never owns the device. */
void flashdb_kv_destroy(struct flashdb_kv *adapter);

/* Releases the binding of `adapter` to the flash operations of the library and keeps the adapter
 * whole: its library state, its database and its device stay as they are. While it is suspended,
 * the library's flash calls fail, so the store of `adapter` must not be used. Another adapter may
 * be created meanwhile. Returns INVALID_ARGUMENT for a NULL adapter and for an adapter that does
 * not hold the binding. The caller passes a live adapter. */
FLASHDB_KV_WARN_UNUSED_RESULT enum flashdb_kv_status
flashdb_kv_suspend(const struct flashdb_kv *adapter);

/* Binds `adapter` to the flash operations again. Returns INVALID_ARGUMENT for a NULL adapter, BUSY
 * while another adapter holds the binding, and OK when `adapter` holds it afterwards, whether it
 * was suspended or already bound. The caller passes a live adapter. */
FLASHDB_KV_WARN_UNUSED_RESULT enum flashdb_kv_status flashdb_kv_resume(struct flashdb_kv *adapter);

/* Returns the key-value callbacks backed by this adapter. The returned store does not own the
 * adapter. Over a NULL adapter every callback returns INVALID_ARGUMENT. */
struct kv_store flashdb_kv_as_store(struct flashdb_kv *adapter);

#endif
