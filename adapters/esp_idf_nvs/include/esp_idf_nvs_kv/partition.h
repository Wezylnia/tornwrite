#ifndef ESP_IDF_NVS_KV_PARTITION_H
#define ESP_IDF_NVS_KV_PARTITION_H

#include <esp_partition.h>
#include <flashsim/flashsim.h>

#if defined(__GNUC__) || defined(__clang__)
#define ESP_IDF_NVS_PARTITION_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define ESP_IDF_NVS_PARTITION_WARN_UNUSED_RESULT
#endif

/* The partition calls of ESP-IDF that NVS makes (esp_partition.h), on a flashsim device. The shim
 * holds one partition: the data partition of subtype NVS and label ESP_IDF_NVS_PARTITION_LABEL,
 * at address 0, covering the whole device, with one flash sector as its erase size. NVS finds the
 * partition with esp_partition_find_first, which takes no context, so the shim keeps a single
 * static binding to the bound device.
 *
 * The calls follow the host partition implementation of ESP-IDF
 * (components/esp_partition/partition_linux.c): a range that starts past the partition is
 * ESP_ERR_INVALID_ARG, a range that ends past it is ESP_ERR_INVALID_SIZE, an erase whose start or
 * length is not a whole number of sectors is ESP_ERR_INVALID_ARG or ESP_ERR_INVALID_SIZE, and a
 * flash operation that the device refuses, a power cut included, is ESP_ERR_FLASH_OP_FAIL. A NULL
 * partition, a partition other than the bound one and a NULL buffer with a nonzero length are
 * ESP_ERR_INVALID_ARG. A read that returns an error sets the first `size` bytes of its destination
 * to zero. esp_partition_read_raw and esp_partition_write_raw act as
 * esp_partition_read and esp_partition_write, because the partition is not encrypted. Each write is
 * one program of the device, and each erase erases its sectors in order. */

/* The label of the bound partition, the default NVS partition of ESP-IDF. */
#define ESP_IDF_NVS_PARTITION_LABEL "nvs"

/* Result of binding a device to the shim. */
enum esp_idf_nvs_partition_status {
    ESP_IDF_NVS_PARTITION_STATUS_OK = 0,
    ESP_IDF_NVS_PARTITION_STATUS_INVALID_ARGUMENT = -1,
    ESP_IDF_NVS_PARTITION_STATUS_BUSY = -2
};

/* Binds `device`, which the binding borrows, as the partition of the shim and points
 * `*partition_out` at it. The device must have sectors of SPI_FLASH_SEC_SIZE bytes, the NVS page
 * size, read and program single bytes, as the byte-addressed SPI flash of ESP-IDF does, and hold at
 * most UINT32_MAX bytes, the largest partition size. Returns INVALID_ARGUMENT for a NULL argument
 * or a device that does not meet these conditions, and BUSY while a device is bound;
 * `*partition_out` is cleared on failure when `partition_out` is not NULL. */
ESP_IDF_NVS_PARTITION_WARN_UNUSED_RESULT enum esp_idf_nvs_partition_status
esp_idf_nvs_partition_bind(struct fsim_device *device, const esp_partition_t **partition_out);

/* Releases the binding when `partition` is the bound partition, and does nothing otherwise, NULL
 * included. */
void esp_idf_nvs_partition_unbind(const esp_partition_t *partition);

#endif
