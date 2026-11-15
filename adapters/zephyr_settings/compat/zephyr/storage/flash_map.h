#ifndef ZEPHYR_SETTINGS_COMPAT_ZEPHYR_STORAGE_FLASH_MAP_H
#define ZEPHYR_SETTINGS_COMPAT_ZEPHYR_STORAGE_FLASH_MAP_H

/* The flash-area interface of Zephyr's <zephyr/storage/flash_map.h> that FCB and the settings
 * subsystem use. The adapter implements it on its simulated flash (src/settings_flash.c). */

#include <stddef.h>
#include <stdint.h>

#include <sys/types.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>

/* The host build has one storage partition, numbered 0; the label names no partition here. */
#define PARTITION_ID(label) 0

struct flash_area {
    uint8_t fa_id;
    off_t fa_off;
    size_t fa_size;
    const struct device *fa_dev;
};

struct flash_sector {
    off_t fs_off;
    size_t fs_size;
};

/* The adapter's implementations carry the prefix zephyr_settings_flash_, as flash_get_parameters
 * does, so that every flash name that the adapter defines is its own. */
#define flash_area_open        zephyr_settings_flash_area_open
#define flash_area_close       zephyr_settings_flash_area_close
#define flash_area_read        zephyr_settings_flash_area_read
#define flash_area_write       zephyr_settings_flash_area_write
#define flash_area_flatten     zephyr_settings_flash_area_flatten
#define flash_area_align       zephyr_settings_flash_area_align
#define flash_area_get_sectors zephyr_settings_flash_area_get_sectors

int flash_area_open(uint8_t id, const struct flash_area **fa);
void flash_area_close(const struct flash_area *fa);
int flash_area_read(const struct flash_area *fa, off_t off, void *dst, size_t len);
int flash_area_write(const struct flash_area *fa, off_t off, const void *src, size_t len);
int flash_area_flatten(const struct flash_area *fa, off_t off, size_t len);
uint32_t flash_area_align(const struct flash_area *fa);
int flash_area_get_sectors(int fa_id, uint32_t *count, struct flash_sector *sectors);

#endif
