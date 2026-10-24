#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <ctype.h>
#include <explore/record.h>
#include <scan/scan.h>

/* Stores in `*value_out` the unsigned integer that follows `key` in `line`, where `key` holds the
 * quoted field name and its colon. Returns false when the key is absent, when no digit follows it,
 * when a character other than ',' or '}' follows the digits, or when the value exceeds UINT64_MAX.
 */
static bool read_uint64_field(const char *line, const char *key, uint64_t *value_out)
{
    const char *digits = strstr(line, key);
    if (digits == NULL) {
        return false;
    }
    digits += strlen(key);
    if (!isdigit((unsigned char)*digits)) {
        return false;
    }
    uint64_t value = 0U;
    while (isdigit((unsigned char)*digits)) {
        const uint64_t digit = (uint64_t)(*digits - '0');
        if (value > (UINT64_MAX - digit) / 10U) {
            return false;
        }
        value = value * 10U + digit;
        ++digits;
    }
    if (*digits != ',' && *digits != '}') {
        return false;
    }
    *value_out = value;
    return true;
}

/* Returns true when `line` holds `key` followed by the text `expected` and its closing quote. `key`
 * holds the quoted field name, its colon and the opening quote. */
static bool has_string_field(const char *line, const char *key, const char *expected)
{
    const char *value = strstr(line, key);
    if (value == NULL) {
        return false;
    }
    value += strlen(key);
    const size_t length = strlen(expected);
    return strncmp(value, expected, length) == 0 && value[length] == '"';
}

enum scan_status explore_read_result_line(const char *line, const char *library,
                                          uint64_t workload_seed, bool retry, bool preload,
                                          bool units, struct explore_result_line *result_out)
{
    if (line == NULL || library == NULL || result_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    uint64_t seed = 0U;
    struct explore_result_line fields = {0U, 0U};
    if (!has_string_field(line, "\"record_type\":\"",
                          explore_record_type_name(retry, preload, units)) ||
        !has_string_field(line, "\"library\":\"", library) ||
        !read_uint64_field(line, "\"workload_seed\":", &seed) || seed != workload_seed ||
        !read_uint64_field(line, "\"cut_operation_index\":", &fields.cut_operation_index) ||
        !read_uint64_field(line, "\"run_count\":", &fields.run_count)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *result_out = fields;
    return SCAN_STATUS_OK;
}
