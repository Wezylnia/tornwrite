#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>

#include "scan_cli.h"

struct replay_request {
    const struct scan_target *target;
    struct scan_config config;
    enum scan_fault_model fault_model;
    uint64_t cut_index;
    uint32_t *choices;
    size_t choice_count;
};

static bool parse_fault_model(const char *text, enum scan_fault_model *model_out)
{
    if (strcmp(text, "clean_cut") == 0) {
        *model_out = SCAN_FAULT_CLEAN_CUT;
        return true;
    }
    if (strcmp(text, "torn_program") == 0) {
        *model_out = SCAN_FAULT_TORN_PROGRAM;
        return true;
    }
    if (strcmp(text, "torn_erase") == 0) {
        *model_out = SCAN_FAULT_TORN_ERASE;
        return true;
    }
    if (strcmp(text, "weak_sector") == 0) {
        *model_out = SCAN_FAULT_WEAK_SECTOR;
        return true;
    }
    return false;
}

/* Parses comma-separated decimal choice values. The empty string is the empty sequence. On success,
 * `values_out` is NULL when the sequence is empty and otherwise owned by the caller. */
static bool parse_choices(const char *text, uint32_t **values_out, size_t *count_out)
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
        if (cursor[0] == '-' || errno != 0 || end == cursor || !separator_ok ||
            value > UINT32_MAX) {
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
static char *read_choice_file(const char *path)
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
static bool parse_choice_argument(const char *argument, uint32_t **values_out, size_t *count_out)
{
    if (argument[0] != '@') {
        return parse_choices(argument, values_out, count_out);
    }
    char *text = read_choice_file(&argument[1]);
    if (text == NULL) {
        *values_out = NULL;
        *count_out = 0U;
        return false;
    }
    const bool parsed = parse_choices(text, values_out, count_out);
    free(text);
    return parsed;
}

/* Reads the seven command-line words into `request_out`. On failure, a diagnostic is written and
 * `request_out` holds no allocation. */
static bool parse_request(char **arguments, struct replay_request *request_out)
{
    request_out->target = scan_cli_find_target(arguments[1]);
    const struct fsim_geometry *geometry = scan_cli_find_geometry(arguments[2]);
    if (request_out->target == NULL || geometry == NULL) {
        scan_cli_diagnose("Unknown library or geometry: %s %s\n", arguments[1], arguments[2]);
        return false;
    }
    request_out->config.flash_geometry = *geometry;
    if (!scan_cli_parse_uint64(arguments[3], &request_out->config.workload_seed)) {
        scan_cli_diagnose("Invalid seed: %s\n", arguments[3]);
        return false;
    }
    if (!parse_fault_model(arguments[4], &request_out->fault_model)) {
        scan_cli_diagnose("Unknown fault model, expected clean_cut, torn_program, torn_erase or "
                          "weak_sector: %s\n",
                          arguments[4]);
        return false;
    }
    if (!scan_cli_parse_uint64(arguments[5], &request_out->cut_index)) {
        scan_cli_diagnose("Invalid cut index: %s\n", arguments[5]);
        return false;
    }
    if (!parse_choice_argument(arguments[6], &request_out->choices, &request_out->choice_count)) {
        scan_cli_diagnose("Invalid choice sequence: %s\n", arguments[6]);
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc != 7) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <seed> "
                          "<clean_cut|torn_program|torn_erase|weak_sector> <cut index> "
                          "<choices, comma-separated, empty for none, or @file holding them>\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    struct replay_request request = {0};
    if (!parse_request(argv, &request)) {
        return EXIT_FAILURE;
    }
    struct scan_replay_result result = {0};
    const enum scan_status status =
        scan_replay_case(request.target, &request.config, request.fault_model, request.cut_index,
                         request.choices, request.choice_count, &result);
    free(request.choices);
    if (status != SCAN_STATUS_OK) {
        scan_cli_diagnose("Replay failed (status=%d)\n", status);
        return EXIT_FAILURE;
    }
    const int printed =
        printf("cut_triggered=%d violation_rule=%s details=%s choices_exhausted=%d\n",
               result.cut_triggered ? 1 : 0,
               result.violation_rule != NULL ? result.violation_rule : "none", result.details,
               result.choices_exhausted ? 1 : 0);
    return printed < 0 ? EXIT_FAILURE : EXIT_SUCCESS;
}
