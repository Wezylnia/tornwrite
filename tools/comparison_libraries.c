#include "comparison_libraries.h"

#include <stddef.h>
#include <string.h>

#include <esp_idf_nvs_kv/scan_target.h>
#include <flashdb_kv/scan_target.h>
#include <flashkv/config.h>
#include <flashkv_kv/scan_target.h>
#include <littlefs_kv/scan_target.h>
#include <spiffs_kv/scan_target.h>
#include <zephyr_nvs_kv/scan_target.h>
#include <zms_kv/scan_target.h>

/* The libraries of the comparison, in the order of the cross-library report. flashkv declares the
 * key limit of its engine. */
static const struct comparison_library_entry comparison_libraries[] = {
    {"littlefs", littlefs_scan_target, 0U},
    {"flashdb", flashdb_scan_target, 0U},
    {"spiffs", spiffs_scan_target, 0U},
    {"spiffs_check", spiffs_check_scan_target, 0U},
    {"flashkv", flashkv_scan_target, FKV_MAX_KEYS},
    {"zephyr_nvs", zephyr_nvs_scan_target, 0U},
    {"zms", zms_scan_target, 0U},
    {"esp_idf_nvs", esp_idf_nvs_scan_target, 0U},
};

const struct comparison_library_entry *comparison_libraries_find(const char *name)
{
    for (size_t index = 0U; index < sizeof(comparison_libraries) / sizeof(comparison_libraries[0]);
         ++index) {
        if (strcmp(comparison_libraries[index].name, name) == 0) {
            return &comparison_libraries[index];
        }
    }
    return NULL;
}
