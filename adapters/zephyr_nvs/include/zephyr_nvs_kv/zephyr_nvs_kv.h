#ifndef ZEPHYR_NVS_KV_ZEPHYR_NVS_KV_H
#define ZEPHYR_NVS_KV_ZEPHYR_NVS_KV_H

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <zephyr_nvs_kv/flash_device.h>

/* NVS addresses each entry by a 16-bit id. A key is four bytes, a little-endian number below
 * 0xFFFF, which is the id; NVS reserves 0xFFFF for its own entries. */
#define ZEPHYR_NVS_KV_KEY_BYTES 4U

/* Longest value the adapter stores; `get` reads a value into a buffer of this size. */
#define ZEPHYR_NVS_KV_MAX_VALUE_BYTES 256U

struct zephyr_nvs_kv;

/* Creates an adapter that runs Zephyr NVS on `device`, one NVS sector per flash sector. Returns
 * INVALID_ARGUMENT for a NULL argument or a device the flash driver refuses, and NO_MEMORY;
 * `adapter_out` is cleared on failure. The caller owns the device and keeps it alive until the
 * adapter is destroyed. */
ZEPHYR_NVS_KV_WARN_UNUSED_RESULT enum zephyr_nvs_kv_status
zephyr_nvs_kv_create(struct fsim_device *device, struct zephyr_nvs_kv **adapter_out);

/* Erases every sector and mounts NVS on the erased flash. Returns INVALID_ARGUMENT for a NULL
 * adapter and LIBRARY_ERROR when an erase or the mount fails. */
ZEPHYR_NVS_KV_WARN_UNUSED_RESULT enum zephyr_nvs_kv_status
zephyr_nvs_kv_format(struct zephyr_nvs_kv *adapter);

/* Mounts NVS on the flash as it is (`nvs_mount`). Returns INVALID_ARGUMENT for a NULL adapter and
 * LIBRARY_ERROR when NVS refuses the geometry or the mount fails. */
ZEPHYR_NVS_KV_WARN_UNUSED_RESULT enum zephyr_nvs_kv_status
zephyr_nvs_kv_mount(struct zephyr_nvs_kv *adapter);

/* Releases the adapter. NVS keeps no state that needs closing, so the flash is not touched. Accepts
 * NULL. Never owns the device. */
void zephyr_nvs_kv_destroy(struct zephyr_nvs_kv *adapter);

/* Returns the key-value callbacks backed by this adapter. `put` refuses a value longer than
 * ZEPHYR_NVS_KV_MAX_VALUE_BYTES with INVALID_ARGUMENT, and a full flash is NO_SPACE. `get` makes
 * one library read into the adapter's buffer and copies from it. `remove` reads the key first,
 * because NVS deletes an absent id without an error. `sync` returns at once: NVS writes each entry
 * before its call returns. `reopen` clears a power cut on the device and mounts NVS again. The
 * returned store does not own the adapter. Over a NULL adapter every callback returns
 * INVALID_ARGUMENT. */
struct kv_store zephyr_nvs_kv_as_store(struct zephyr_nvs_kv *adapter);

#endif
