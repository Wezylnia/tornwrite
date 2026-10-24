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

bool scan_cli_parse_uint32(const char *text, uint32_t *value_out)
{
    uint64_t value = 0U;
    if (!scan_cli_parse_uint64(text, &value) || value > UINT32_MAX) {
        return false;
    }
    *value_out = (uint32_t)value;
    return true;
}

bool scan_cli_parse_switch(const char *text, bool *value_out)
{
    if (strcmp(text, "on") == 0) {
        *value_out = true;
        return true;
    }
    if (strcmp(text, "off") == 0) {
        *value_out = false;
        return true;
    }
    return false;
}

/* Parses comma-separated decimal choice values. The empty string is the empty sequence. On success,
 * `values_out` is NULL when the sequence is empty and otherwise owned by the caller. */
static bool scan_cli_parse_choice_list(const char *text, uint32_t **values_out, size_t *count_out)
{
    *values_out = NULL;
    *count_out = 0U;
    if (text[0] == '\0') {
        return true;
    }
    size_t count = 1U;
    for (const char *cursor = text; *cursor != '\0'; ++cursor) {
        if (*cursor == ',') {
            ++count;
        }
    }
    uint32_t *values = malloc(count * sizeof(*values));
    if (values == NULL) {
        return false;
    }
    const char *cursor = text;
    for (size_t index = 0U; index < count; ++index) {
        char *end = NULL;
        errno = 0;
        const unsigned long long value = strtoull(cursor, &end, 10);
        const bool separator_ok = index + 1U == count ? *end == '\0' : *end == ',';
        if (isdigit((unsigned char)cursor[0]) == 0 || errno != 0 || end == cursor ||
            !separator_ok || value > UINT32_MAX) {
            free(values);
            return false;
        }
        values[index] = (uint32_t)value;
        cursor = end + 1;
    }
    *values_out = values;
    *count_out = count;
    return true;
}

/* Reads the file at `path` into a NUL-terminated string without its trailing line ends. Returns
 * NULL when the file cannot be read; otherwise the caller owns the string. */
static char *scan_cli_read_choice_file(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }
    char *text = NULL;
    long size = -1L;
    if (fseek(file, 0L, SEEK_END) == 0) {
        size = ftell(file);
    }
    if (size >= 0L && fseek(file, 0L, SEEK_SET) == 0) {
        text = malloc((size_t)size + 1U);
    }
    if (text != NULL && fread(text, 1U, (size_t)size, file) != (size_t)size) {
        free(text);
        text = NULL;
    }
    if (fclose(file) != 0 || text == NULL) {
        free(text);
        return NULL;
    }
    size_t length = (size_t)size;
    while (length > 0U && (text[length - 1U] == '\n' || text[length - 1U] == '\r')) {
        --length;
    }
    text[length] = '\0';
    return text;
}

/* Parses the choice argument: the sequence itself, or `@` followed by the path of a file that
 * holds it. */
bool scan_cli_parse_choice_argument(const char *argument, uint32_t **values_out, size_t *count_out)
{
    if (argument[0] != '@') {
        return scan_cli_parse_choice_list(argument, values_out, count_out);
    }
    char *text = scan_cli_read_choice_file(&argument[1]);
    if (text == NULL) {
        *values_out = NULL;
        *count_out = 0U;
        return false;
    }
    const bool parsed = scan_cli_parse_choice_list(text, values_out, count_out);
    free(text);
    return parsed;
}

bool scan_cli_parse_options(int first, int argc, char **argv, bool *retry_out, bool *preload_out,
                            bool *units_out)
{
    bool retry_given = false;
    bool preload_given = false;
    bool units_given = false;
    for (int index = first; index < argc; ++index) {
        if (strcmp(argv[index], "retry") == 0 && !retry_given) {
            retry_given = true;
        } else if (strcmp(argv[index], "preload") == 0 && !preload_given) {
            preload_given = true;
        } else if (units_out != NULL && strcmp(argv[index], "units") == 0 && !units_given) {
            units_given = true;
        } else {
            return false;
        }
    }
    *retry_out = retry_given;
    *preload_out = preload_given;
    if (units_out != NULL) {
        *units_out = units_given;
    }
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
