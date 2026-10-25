#ifndef ZMS_KV_ZMS_KV_H
#define ZMS_KV_ZMS_KV_H

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>

#if defined(__GNUC__) || defined(__clang__)
#define ZMS_KV_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define ZMS_KV_WARN_UNUSED_RESULT
#endif

/* ZMS addresses each entry by a 32-bit id. A key is four bytes, a little-endian number that is the
 * id; ZMS reserves the id 0xFFFFFFFF for its own header entries. */
#define ZMS_KV_KEY_BYTES 4U

/* Longest value the adapter stores; `get` reads a value into a buffer of this size. */
#define ZMS_KV_MAX_VALUE_BYTES 256U

/* Result of a ZMS adapter call. */
enum zms_kv_status {
    ZMS_KV_STATUS_OK = 0,
    ZMS_KV_STATUS_INVALID_ARGUMENT = -1,
    ZMS_KV_STATUS_NO_MEMORY = -2,
    ZMS_KV_STATUS_LIBRARY_ERROR = -3
};

struct zms_kv;

/* Creates an adapter that runs Zephyr ZMS on `device`, one ZMS sector per flash sector. Returns
 * INVALID_ARGUMENT for a NULL argument or a device the flash driver refuses, and NO_MEMORY;
 * `adapter_out` is cleared on failure. The caller owns the device and keeps it alive until the
 * adapter is destroyed. */
ZMS_KV_WARN_UNUSED_RESULT enum zms_kv_status zms_kv_create(struct fsim_device *device,
                                                           struct zms_kv **adapter_out);

/* Erases every sector and mounts ZMS on the erased flash. Returns INVALID_ARGUMENT for a NULL
 * adapter and LIBRARY_ERROR when an erase or the mount fails. */
ZMS_KV_WARN_UNUSED_RESULT enum zms_kv_status zms_kv_format(struct zms_kv *adapter);

/* Mounts ZMS on the flash as it is. Returns INVALID_ARGUMENT for a NULL adapter and LIBRARY_ERROR
 * when ZMS refuses the geometry or the mount fails. */
ZMS_KV_WARN_UNUSED_RESULT enum zms_kv_status zms_kv_mount(struct zms_kv *adapter);

/* Releases the adapter. ZMS keeps no state that needs closing, so the flash is not touched. Accepts
 * NULL. Never owns the device. */
void zms_kv_destroy(struct zms_kv *adapter);

/* Returns the key-value callbacks backed by this adapter. `put` refuses a value outside
 * 1 to ZMS_KV_MAX_VALUE_BYTES bytes with INVALID_ARGUMENT, and a full flash is NO_SPACE. `get`
 * makes one library read into the adapter's buffer and copies from it. `remove` checks the key
 * first, because ZMS deletes an absent id without an error. `sync` returns at once: ZMS writes each
 * entry before its call returns. `reopen` clears a power cut on the device and mounts ZMS again.
 * The returned store does not own the adapter. Over a NULL adapter every callback returns
 * INVALID_ARGUMENT. */
struct kv_store zms_kv_as_store(struct zms_kv *adapter);

#endif
