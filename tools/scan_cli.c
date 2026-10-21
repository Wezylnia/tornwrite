#include "scan_cli.h"

#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ctype.h>
#include <flashdb_kv/scan_target.h>
#include <flashkv_kv/scan_target.h>
#include <littlefs_kv/scan_target.h>
#include <spiffs_kv/scan_target.h>
#include <zephyr_nvs_kv/scan_target.h>

struct scan_cli_geometry_choice {
    const char *name;
    struct fsim_geometry geometry;
};

static const struct scan_cli_geometry_choice geometry_choices[] = {
    {.name = "8x256-prog16",
     .geometry = {.sector_size_bytes = 256U,
                  .sector_count = 8U,
                  .read_unit_bytes = 16U,
                  .program_unit_bytes = 16U}},
    {.name = "16x4096-prog1",
     .geometry = {.sector_size_bytes = 4096U,
                  .sector_count = 16U,
                  .read_unit_bytes = 1U,
                  .program_unit_bytes = 1U}},
};

const struct scan_target *scan_cli_find_target(const char *library_name)
{
    if (strcmp(library_name, "littlefs") == 0) {
        return littlefs_scan_target();
    }
    if (strcmp(library_name, "flashdb") == 0) {
        return flashdb_scan_target();
    }
    if (strcmp(library_name, "spiffs") == 0) {
        return spiffs_scan_target();
    }
    if (strcmp(library_name, "flashkv") == 0) {
        return flashkv_scan_target();
    }
    if (strcmp(library_name, "zephyr_nvs") == 0) {
        return zephyr_nvs_scan_target();
    }
    return NULL;
}

const struct fsim_geometry *scan_cli_find_geometry(const char *geometry_name)
{
    for (size_t index = 0U; index < sizeof(geometry_choices) / sizeof(geometry_choices[0]);
         ++index) {
        if (strcmp(geometry_choices[index].name, geometry_name) == 0) {
            return &geometry_choices[index].geometry;
        }
    }
    return NULL;
}

bool scan_cli_parse_uint64(const char *text, uint64_t *value_out)
{
    char *end = NULL;
    if (isdigit((unsigned char)text[0]) == 0) {
        return false;
    }
    errno = 0;
    const uintmax_t value = strtoumax(text, &end, 0);
    if (errno != 0 || end == text || *end != '\0' || value > UINT64_MAX) {
        return false;
    }
    *value_out = (uint64_t)value;
    return true;
}

void scan_cli_diagnose(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    if (vfprintf(stderr, format, arguments) < 0) {
        perror("could not write a diagnostic");
    }
    va_end(arguments);
}
