#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <ctype.h>
#include <explore/record.h>
#include <scan/scan.h>

/* The record schema version that the reader accepts. */
#define EXPLORE_RESULT_LINE_SCHEMA_VERSION 2U

/* Reads the unsigned integer at `*cursor` and moves the cursor past its digits. Returns false when
 * no digit is there, or when the value exceeds UINT64_MAX. */
static bool read_uint_at(const char **cursor, uint64_t *value_out)
{
    if (!isdigit((unsigned char)**cursor)) {
        return false;
    }
    uint64_t value = 0U;
    while (isdigit((unsigned char)**cursor)) {
        const uint64_t digit = (uint64_t)(**cursor - '0');
        if (value > (UINT64_MAX - digit) / 10U) {
            return false;
        }
        value = value * 10U + digit;
        ++*cursor;
    }
    *value_out = value;
    return true;
}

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
    uint64_t value = 0U;
    if (!read_uint_at(&digits, &value) || (*digits != ',' && *digits != '}')) {
        return false;
    }
    *value_out = value;
    return true;
}

/* Like read_uint64_field, and also returns false when the value exceeds UINT32_MAX. */
static bool read_uint32_field(const char *line, const char *key, uint32_t *value_out)
{
    uint64_t value = 0U;
    if (!read_uint64_field(line, key, &value) || value > UINT32_MAX) {
        return false;
    }
    *value_out = (uint32_t)value;
    return true;
}

/* Stores in `*value_out` the boolean that follows `key` in `line`, which is the literal true or
 * false followed by ',' or '}'. Returns false for any other text after the key. */
static bool read_bool_field(const char *line, const char *key, bool *value_out)
{
    const char *value = strstr(line, key);
    if (value == NULL) {
        return false;
    }
    value += strlen(key);
    bool parsed = false;
    size_t length = 0U;
    if (strncmp(value, "true", 4U) == 0) {
        parsed = true;
        length = 4U;
    } else if (strncmp(value, "false", 5U) == 0) {
        parsed = false;
        length = 5U;
    } else {
        return false;
    }
    if (value[length] != ',' && value[length] != '}') {
        return false;
    }
    *value_out = parsed;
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

/* Stores in `*kind_out` the cut kind that the field `cut_kind` of `line` names, `program` or
 * `erase`. Returns false when the field names neither. */
static bool read_cut_kind_field(const char *line, enum explore_cut_kind *kind_out)
{
    if (has_string_field(line, "\"cut_kind\":\"", "program")) {
        *kind_out = EXPLORE_CUT_PROGRAM;
        return true;
    }
    if (has_string_field(line, "\"cut_kind\":\"", "erase")) {
        *kind_out = EXPLORE_CUT_ERASE;
        return true;
    }
    return false;
}

/* Stores in `*choices_out` and `*count_out` the values of the choice sequence of `line`, which
 * ends the line. Each value fits 32 bits, and the values are separated by single commas. An empty
 * sequence stores NULL and zero. Returns INVALID_ARGUMENT for a missing or unterminated sequence,
 * and NO_MEMORY when the values cannot be allocated. */
static enum scan_status read_choice_sequence(const char *line, uint32_t **choices_out,
                                             size_t *count_out)
{
    static const char key[] = "\"choice_sequence\":[";
    const char *cursor = strstr(line, key);
    if (cursor == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    cursor += strlen(key);
    const char *end = strchr(cursor, ']');
    if (end == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    if (cursor == end) {
        *choices_out = NULL;
        *count_out = 0U;
        return SCAN_STATUS_OK;
    }
    size_t capacity = 1U;
    for (const char *comma = cursor; comma < end; ++comma) {
        capacity += *comma == ',' ? 1U : 0U;
    }
    uint32_t *choices = malloc(capacity * sizeof(*choices));
    if (choices == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    size_t count = 0U;
    for (;;) {
        uint64_t value = 0U;
        if (!read_uint_at(&cursor, &value) || value > UINT32_MAX || cursor > end) {
            free(choices);
            return SCAN_STATUS_INVALID_ARGUMENT;
        }
        choices[count++] = (uint32_t)value;
        if (cursor == end) {
            break;
        }
        if (*cursor != ',') {
            free(choices);
            return SCAN_STATUS_INVALID_ARGUMENT;
        }
        ++cursor;
    }
    *choices_out = choices;
    *count_out = count;
    return SCAN_STATUS_OK;
}

enum scan_status explore_read_result_line(const char *line, const char *library,
                                          struct explore_result_line *result_out)
{
    if (line == NULL || library == NULL || result_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    struct explore_result_line fields = {0};
    uint64_t version = 0U;
    bool matches =
        read_uint64_field(line, "\"schema_version\":", &version) &&
        version == EXPLORE_RESULT_LINE_SCHEMA_VERSION &&
        has_string_field(line, "\"library\":\"", library) &&
        read_uint64_field(line, "\"workload_seed\":", &fields.workload_seed) &&
        read_uint64_field(line, "\"cut_operation_index\":", &fields.cut_operation_index) &&
        read_cut_kind_field(line, &fields.cut_kind) &&
        read_uint64_field(line, "\"run_count\":", &fields.run_count) &&
        read_uint32_field(line, "\"max_value_changes\":", &fields.limits.max_value_changes) &&
        read_uint64_field(line, "\"max_runs_per_case\":", &fields.limits.max_runs_per_case) &&
        read_bool_field(line, "\"state_pruning\":", &fields.limits.prune_states) &&
        read_bool_field(line, "\"retry_interrupted_update\":", &fields.retry_interrupted_update) &&
        read_bool_field(line, "\"preload_before_update\":", &fields.preload_before_update) &&
        read_bool_field(line, "\"choose_completed_units\":", &fields.choose_completed_units) &&
        read_bool_field(line, "\"resident_keys\":", &fields.resident_keys) &&
        read_bool_field(line, "\"preload_collection\":", &fields.preload_collection) &&
        read_bool_field(line, "\"program_settles_unstable_bits\":",
                        &fields.limits.program_settles_unstable_bits) &&
        read_uint32_field(line, "\"max_mixed_bytes\":", &fields.limits.max_mixed_bytes) &&
        read_uint32_field(line, "\"max_erase_deviations\":", &fields.limits.max_erase_deviations) &&
        read_bool_field(line,
                        "\"hold_reads_until_released\":", &fields.limits.hold_reads_until_released);
    matches = matches && has_string_field(line, "\"record_type\":\"",
                                          explore_record_type_name(fields.retry_interrupted_update,
                                                                   fields.preload_before_update,
                                                                   fields.choose_completed_units));
    if (!matches) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    const enum scan_status status =
        read_choice_sequence(line, &fields.choices, &fields.choice_count);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    *result_out = fields;
    return SCAN_STATUS_OK;
}

void explore_result_line_destroy(struct explore_result_line *fields)
{
    if (fields == NULL) {
        return;
    }
    free(fields->choices);
    fields->choices = NULL;
    fields->choice_count = 0U;
}
