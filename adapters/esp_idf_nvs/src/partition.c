#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <esp_idf_nvs_kv/partition.h>
#include <spi_flash_mmap.h>

/* The NVS page size, which is the flash sector size of ESP-IDF; the bound device must have sectors
 * of this size. */
#define ESP_IDF_NVS_PARTITION_SECTOR_BYTES ((uint32_t)SPI_FLASH_SEC_SIZE)
#define ESP_IDF_NVS_PARTITION_UNIT_BYTES   1U

/* The one partition of the shim and the device it is bound to. `device` is NULL while nothing is
 * bound. NVS finds the partition through esp_partition_find_first, which takes no context, so the
 * binding is static. */
static struct {
    struct fsim_device *device;
    esp_partition_t partition;
} esp_idf_nvs_binding = {NULL, {0}};

/* Reports whether `geometry` describes a device that NVS can use as its partition. */
static bool esp_idf_nvs_partition_accepts(const struct fsim_geometry *geometry)
{
    return geometry->sector_size_bytes == ESP_IDF_NVS_PARTITION_SECTOR_BYTES &&
           geometry->read_unit_bytes == ESP_IDF_NVS_PARTITION_UNIT_BYTES &&
           geometry->program_unit_bytes == ESP_IDF_NVS_PARTITION_UNIT_BYTES &&
           geometry->sector_count <= UINT32_MAX / ESP_IDF_NVS_PARTITION_SECTOR_BYTES;
}

enum esp_idf_nvs_partition_status esp_idf_nvs_partition_bind(struct fsim_device *device,
                                                             const esp_partition_t **partition_out)
{
    if (partition_out == NULL) {
        return ESP_IDF_NVS_PARTITION_STATUS_INVALID_ARGUMENT;
    }
    *partition_out = NULL;
    struct fsim_geometry geometry = {0U, 0U, 0U, 0U};
    if (device == NULL || fsim_device_get_geometry(device, &geometry) != FSIM_STATUS_OK ||
        !esp_idf_nvs_partition_accepts(&geometry)) {
        return ESP_IDF_NVS_PARTITION_STATUS_INVALID_ARGUMENT;
    }
    if (esp_idf_nvs_binding.device != NULL) {
        return ESP_IDF_NVS_PARTITION_STATUS_BUSY;
    }
    esp_partition_t *partition = &esp_idf_nvs_binding.partition;
    memset(partition, 0, sizeof(*partition));
    partition->flash_chip = NULL;
    partition->type = ESP_PARTITION_TYPE_DATA;
    partition->subtype = ESP_PARTITION_SUBTYPE_DATA_NVS;
    partition->address = 0U;
    partition->size = (uint32_t)geometry.sector_count * ESP_IDF_NVS_PARTITION_SECTOR_BYTES;
    partition->erase_size = ESP_IDF_NVS_PARTITION_SECTOR_BYTES;
    memcpy(partition->label, ESP_IDF_NVS_PARTITION_LABEL, sizeof(ESP_IDF_NVS_PARTITION_LABEL));
    partition->encrypted = false;
    partition->readonly = false;
    esp_idf_nvs_binding.device = device;
    *partition_out = partition;
    return ESP_IDF_NVS_PARTITION_STATUS_OK;
}

void esp_idf_nvs_partition_unbind(const esp_partition_t *partition)
{
    if (partition != NULL && partition == &esp_idf_nvs_binding.partition) {
        esp_idf_nvs_binding.device = NULL;
    }
}

/* Reports whether `partition` is the bound partition. */
static bool esp_idf_nvs_partition_is_bound(const esp_partition_t *partition)
{
    return esp_idf_nvs_binding.device != NULL && partition == &esp_idf_nvs_binding.partition;
}

const esp_partition_t *esp_partition_find_first(esp_partition_type_t type,
                                                esp_partition_subtype_t subtype, const char *label)
{
    const esp_partition_t *partition = &esp_idf_nvs_binding.partition;
    if (!esp_idf_nvs_partition_is_bound(partition) || type != partition->type ||
        subtype != partition->subtype || (label != NULL && strcmp(label, partition->label) != 0)) {
        return NULL;
    }
    return partition;
}

uint32_t esp_partition_get_main_flash_sector_size(void)
{
    return ESP_IDF_NVS_PARTITION_SECTOR_BYTES;
}

/* Checks a read or write of `size` bytes at `offset` of `partition` from `buffer`, in the order of
 * the host partition implementation of ESP-IDF. Returns ESP_OK when the call may go to the device.
 */
static esp_err_t esp_idf_nvs_partition_check_range(const esp_partition_t *partition, size_t offset,
                                                   const void *buffer, size_t size)
{
    if (!esp_idf_nvs_partition_is_bound(partition) || (buffer == NULL && size > 0U) ||
        offset > partition->size) {
        return ESP_ERR_INVALID_ARG;
    }
    if (size > partition->size - offset) {
        return ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

/* Sets the first `size` bytes of `dst` to zero. Does nothing for a NULL destination. */
static void esp_idf_nvs_zero_fill(void *dst, size_t size)
{
    if (dst != NULL) {
        memset(dst, 0, size);
    }
}

esp_err_t esp_partition_read(const esp_partition_t *partition, size_t src_offset, void *dst,
                             size_t size)
{
    const esp_err_t status = esp_idf_nvs_partition_check_range(partition, src_offset, dst, size);
    if (status != ESP_OK) {
        esp_idf_nvs_zero_fill(dst, size);
        return status;
    }
    if (fsim_read(esp_idf_nvs_binding.device, src_offset, dst, size) == FSIM_STATUS_OK) {
        return ESP_OK;
    }
    esp_idf_nvs_zero_fill(dst, size);
    return ESP_ERR_FLASH_OP_FAIL;
}

esp_err_t esp_partition_read_raw(const esp_partition_t *partition, size_t src_offset, void *dst,
                                 size_t size)
{
    return esp_partition_read(partition, src_offset, dst, size);
}

esp_err_t esp_partition_write(const esp_partition_t *partition, size_t dst_offset, const void *src,
                              size_t size)
{
    const esp_err_t status = esp_idf_nvs_partition_check_range(partition, dst_offset, src, size);
    if (status != ESP_OK) {
        return status;
    }
    return fsim_program(esp_idf_nvs_binding.device, dst_offset, src, size) == FSIM_STATUS_OK
               ? ESP_OK
               : ESP_ERR_FLASH_OP_FAIL;
}

esp_err_t esp_partition_write_raw(const esp_partition_t *partition, size_t dst_offset,
                                  const void *src, size_t size)
{
    return esp_partition_write(partition, dst_offset, src, size);
}

esp_err_t esp_partition_erase_range(const esp_partition_t *partition, size_t offset, size_t size)
{
    if (!esp_idf_nvs_partition_is_bound(partition) || offset > partition->size ||
        offset % partition->erase_size != 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    if (size > partition->size - offset || size % partition->erase_size != 0U) {
        return ESP_ERR_INVALID_SIZE;
    }
    const size_t first_sector = offset / partition->erase_size;
    const size_t sector_end = first_sector + (size / partition->erase_size);
    for (size_t sector = first_sector; sector < sector_end; ++sector) {
        if (fsim_erase_sector(esp_idf_nvs_binding.device, sector) != FSIM_STATUS_OK) {
            return ESP_ERR_FLASH_OP_FAIL;
        }
    }
    return ESP_OK;
}
