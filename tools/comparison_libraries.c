#include "comparison_libraries.h"

#include <stddef.h>
#include <string.h>

#include <esp_idf_nvs_kv/scan_target.h>
#include <flashdb_kv/scan_target.h>
#include <flashkv_kv/scan_target.h>
#include <littlefs_kv/scan_target.h>
#include <spiffs_kv/scan_target.h>
#include <zephyr_nvs_kv/scan_target.h>
#include <zms_kv/scan_target.h>

/* The libraries of the comparison, in the order of the cross-library report. The key limit of each
 * library comes from its scan target. */
static const struct comparison_library_entry comparison_libraries[] = {
    {"littlefs", littlefs_scan_target},
    {"littlefs_in_place", littlefs_in_place_scan_target},
    {"flashdb", flashdb_scan_target},
    {"spiffs", spiffs_scan_target},
    {"spiffs_check", spiffs_check_scan_target},
    {"flashkv", flashkv_scan_target},
    {"zephyr_nvs", zephyr_nvs_scan_target},
    {"zms", zms_scan_target},
    {"esp_idf_nvs", esp_idf_nvs_scan_target},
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

uint32_t comparison_libraries_key_limit(const struct comparison_library_entry *entry)
{
    return entry->target()->key_limit;
}
