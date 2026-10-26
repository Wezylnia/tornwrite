#ifndef ESP_IDF_NVS_KV_ESP_IDF_NVS_KV_H
#define ESP_IDF_NVS_KV_ESP_IDF_NVS_KV_H

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>

#if defined(__GNUC__) || defined(__clang__)
#define ESP_IDF_NVS_KV_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define ESP_IDF_NVS_KV_WARN_UNUSED_RESULT
#endif

/* Longest key the adapter accepts. NVS names an entry by a string of at most 15 characters, and the
 * adapter writes each key byte as two lowercase hexadecimal digits. */
#define ESP_IDF_NVS_KV_MAX_KEY_BYTES 7U

/* Longest value the adapter stores; `get` reads a value into a buffer of this size. */
#define ESP_IDF_NVS_KV_MAX_VALUE_BYTES 256U

/* Result of an ESP-IDF NVS adapter call. */
enum esp_idf_nvs_kv_status {
    ESP_IDF_NVS_KV_STATUS_OK = 0,
    ESP_IDF_NVS_KV_STATUS_INVALID_ARGUMENT = -1,
    ESP_IDF_NVS_KV_STATUS_NO_MEMORY = -2,
    ESP_IDF_NVS_KV_STATUS_BUSY = -3,
    ESP_IDF_NVS_KV_STATUS_LIBRARY_ERROR = -4
};

struct esp_idf_nvs_kv;

/* Creates an adapter that runs ESP-IDF NVS on `device`, one NVS page per flash sector. NVS finds
 * its partition by label, through a partition call that takes no context, so the adapter binds the
 * device as the one partition of the partition shim (esp_idf_nvs_kv/partition.h): only one adapter
 * may exist at a time, and BUSY is returned while another one is alive. Returns INVALID_ARGUMENT
 * for a NULL argument or a device that the partition shim refuses, and NO_MEMORY; `adapter_out` is
 * cleared on failure. The caller owns the device and keeps it alive until the adapter is
 * destroyed. */
ESP_IDF_NVS_KV_WARN_UNUSED_RESULT enum esp_idf_nvs_kv_status
esp_idf_nvs_kv_create(struct fsim_device *device, struct esp_idf_nvs_kv **adapter_out);

/* Erases the partition with nvs_flash_erase_partition, then mounts NVS on the erased flash. Returns
 * INVALID_ARGUMENT for a NULL adapter and LIBRARY_ERROR when the erase or the mount fails; the
 * adapter is then not mounted. */
ESP_IDF_NVS_KV_WARN_UNUSED_RESULT enum esp_idf_nvs_kv_status
esp_idf_nvs_kv_format(struct esp_idf_nvs_kv *adapter);

/* Mounts NVS on the flash as it is: nvs_flash_init_partition, then nvs_open_from_partition of the
 * adapter's namespace for reading and writing, which writes the namespace entry when the flash has
 * none. A mounted adapter is unmounted first. Returns INVALID_ARGUMENT for a NULL adapter and
 * LIBRARY_ERROR when NVS refuses the flash or a flash operation fails; the adapter is then not
 * mounted. */
ESP_IDF_NVS_KV_WARN_UNUSED_RESULT enum esp_idf_nvs_kv_status
esp_idf_nvs_kv_mount(struct esp_idf_nvs_kv *adapter);

/* Closes the namespace, deinitialises NVS, which writes nothing to the flash, releases the
 * partition binding and frees the adapter. Accepts NULL. Never owns the device. */
void esp_idf_nvs_kv_destroy(struct esp_idf_nvs_kv *adapter);

/* Returns the key-value callbacks backed by this adapter. A key holds 1 to
 * ESP_IDF_NVS_KV_MAX_KEY_BYTES bytes and is stored under its hexadecimal name; a value holds 1 to
 * ESP_IDF_NVS_KV_MAX_VALUE_BYTES bytes and is stored as an NVS blob. Other lengths are
 * INVALID_ARGUMENT.
 * - `put` is nvs_set_blob, then nvs_commit. A store that cannot take the value is NO_SPACE, and an
 *   allocation that fails in the library is NO_MEMORY.
 * - `get` makes one nvs_get_blob into the adapter's buffer and copies from it.
 * - `remove` is nvs_erase_key, then nvs_commit; an absent key is NOT_FOUND.
 * - `sync` is nvs_commit.
 * - `reopen` clears a power cut on the device and mounts NVS again.
 * A callback on an adapter that is not mounted returns IO_ERROR, and so does any other failure of
 * the library. The returned store does not own the adapter. Over a NULL adapter every callback
 * returns INVALID_ARGUMENT. */
struct kv_store esp_idf_nvs_kv_as_store(struct esp_idf_nvs_kv *adapter);

#endif
