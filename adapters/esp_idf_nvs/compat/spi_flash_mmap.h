#ifndef ESP_IDF_NVS_KV_COMPAT_SPI_FLASH_MMAP_H
#define ESP_IDF_NVS_KV_COMPAT_SPI_FLASH_MMAP_H

/* The parts of components/spi_flash/include/spi_flash_mmap.h of ESP-IDF v5.5.6 that NVS uses, with
 * the same values: the status of a failed flash operation and the flash sector size. An NVS page is
 * one sector. */

#include "esp_err.h"

#define ESP_ERR_FLASH_OP_FAIL (ESP_ERR_FLASH_BASE + 1)

#define SPI_FLASH_SEC_SIZE 4096

#endif
