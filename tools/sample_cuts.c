#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ctype.h>
#include <scan/sample.h>
#include <scan/scan.h>
#include <scan/target.h>

#include "scan_cli.h"

/* The longest line of an exploration output, which holds one record with its choice sequence. */
#define SAMPLE_CUTS_MAX_LINE_BYTES (1U << 22)

/* Stores in `*model_out` the model named by `text`, "per-bit" or "per-byte". Returns false, leaving
 * `*model_out` unchanged, for any other text. */
static bool parse_model(const char *text, enum scan_sample_model *model_out)
{
    if (strcmp(text, "per-bit") == 0) {
        *model_out = SCAN_SAMPLE_PER_BIT;
        return true;
    }
    if (strcmp(text, "per-byte") == 0) {
        *model_out = SCAN_SAMPLE_PER_BYTE;
        return true;
    }
    return false;
}

/* Stores in `*value_out` the unsigned integer that follows `key` in `line`, where `key` is a JSON
 * field name with its colon. Returns false when the key is absent or not followed by digits. */
static bool find_uint_field(const char *line, const char *key, uint64_t *value_out)
{
    const char *found = strstr(line, key);
    if (found == NULL) {
        return false;
    }
    const char *digits = found + strlen(key);
    if (!isdigit((unsigned char)*digits)) {
        return false;
    }
    *value_out = strtoull(digits, NULL, 10);
    return true;
}

/* Samples the cut and run count of one exploration line, and writes its sample_result record. */
static enum scan_status sample_line(const struct scan_target *target,
                                    const struct scan_config *config, enum scan_sample_model model,
                                    uint32_t max_value_changes, const char *line, FILE *output)
{
    uint64_t cut_operation_index = 0U;
    uint64_t run_count = 0U;
    if (!find_uint_field(line, "\"cut_operation_index\":", &cut_operation_index) ||
        !find_uint_field(line, "\"run_count\":", &run_count)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    struct scan_sample_result result = {0};
    enum scan_status status = scan_sample_cut(target, config, cut_operation_index, model,
                                              max_value_changes, run_count, &result);
    if (status == SCAN_STATUS_OK) {
        const struct scan_sample_record record = {
            .library = target->name,
            .workload_seed = config->workload_seed,
            .cut_operation_index = cut_operation_index,
            .model = model,
            .max_value_changes = max_value_changes,
            .result = &result,
        };
        status = scan_sample_record_write(output, &record);
    }
    scan_sample_result_destroy(&result);
    return status;
}

/* Samples every line of `exploration` and writes one sample_result record per line to `output`.
 * A line that does not fit the buffer, or that lacks a cut or a run count, is refused. */
static enum scan_status sample_exploration(const struct scan_target *target,
                                           const struct scan_config *config,
                                           enum scan_sample_model model, uint32_t max_value_changes,
                                           FILE *exploration, FILE *output)
{
    char *line = malloc(SAMPLE_CUTS_MAX_LINE_BYTES);
    if (line == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    enum scan_status status = SCAN_STATUS_OK;
    while (status == SCAN_STATUS_OK &&
           fgets(line, SAMPLE_CUTS_MAX_LINE_BYTES, exploration) != NULL) {
        if (strchr(line, '\n') == NULL && !feof(exploration)) {
            status = SCAN_STATUS_INVALID_ARGUMENT;
        } else {
            status = sample_line(target, config, model, max_value_changes, line, output);
        }
    }
    free(line);
    return status;
}

/* Parses the model, the value-change bound and the optional words of the command line. Returns
 * false, after a diagnostic, when one of them is refused. */
static bool parse_sampling_options(int argc, char **argv, enum scan_sample_model *model_out,
                                   uint32_t *max_value_changes_out, bool *retry_out,
                                   bool *preload_out)
{
    if (!parse_model(argv[5], model_out)) {
        scan_cli_diagnose("Unknown model, expected per-bit or per-byte: %s\n", argv[5]);
        return false;
    }
    if (!scan_cli_parse_uint32(argv[6], max_value_changes_out)) {
        scan_cli_diagnose("Invalid max value changes: %s\n", argv[6]);
        return false;
    }
    if (!scan_cli_parse_options(8, argc, argv, retry_out, preload_out)) {
        scan_cli_diagnose("Invalid optional word: expected retry or preload, each at most once\n");
        return false;
    }
    return true;
}

/* Samples the cuts of the exploration output at `exploration_path` and writes the sample records to
 * `output_path`. Returns false, after a diagnostic, when a file cannot be opened, written or
 * closed, or when a line is refused. */
static bool sample_files(const struct scan_target *target, const struct scan_config *config,
                         enum scan_sample_model model, uint32_t max_value_changes,
                         const char *exploration_path, const char *output_path)
{
    FILE *exploration = fopen(exploration_path, "rb");
    if (exploration == NULL) {
        perror("Could not open exploration output");
        return false;
    }
    FILE *output = fopen(output_path, "wb");
    if (output == NULL) {
        perror("Could not open sample output");
        /* The exploration file was only read, so its close status cannot matter. */
        (void)fclose(exploration);
        return false;
    }
    const enum scan_status status =
        sample_exploration(target, config, model, max_value_changes, exploration, output);
    const int flush_status = fflush(output);
    const int close_status = fclose(output);
    const int exploration_close_status = fclose(exploration);
    if (status != SCAN_STATUS_OK || flush_status != 0 || close_status != 0 ||
        exploration_close_status != 0) {
        scan_cli_diagnose("Sampling failed (status=%d, flush=%d, close=%d)\n", status, flush_status,
                          close_status);
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc < 8) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <output.jsonl> <seed> "
                          "<per-bit|per-byte> <max value changes> <exploration output.jsonl> "
                          "[retry] [preload]\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    enum scan_sample_model model = SCAN_SAMPLE_PER_BIT;
    uint32_t max_value_changes = 0U;
    bool retry = false;
    bool preload = false;
    if (!parse_sampling_options(argc, argv, &model, &max_value_changes, &retry, &preload)) {
        return EXIT_FAILURE;
    }
    const struct scan_target *target = scan_cli_find_target(argv[1]);
    const struct fsim_geometry *geometry = scan_cli_find_geometry(argv[2]);
    if (target == NULL || geometry == NULL) {
        scan_cli_diagnose("Unknown library or geometry: %s %s\n", argv[1], argv[2]);
        return EXIT_FAILURE;
    }
    uint64_t seed = 0U;
    if (!scan_cli_parse_uint64(argv[4], &seed)) {
        scan_cli_diagnose("Invalid seed: %s\n", argv[4]);
        return EXIT_FAILURE;
    }
    const struct scan_config config = {.flash_geometry = *geometry,
                                       .workload_seed = seed,
                                       .retry_interrupted_update = retry,
                                       .preload_before_update = preload};
    return sample_files(target, &config, model, max_value_changes, argv[7], argv[3]) ? EXIT_SUCCESS
                                                                                     : EXIT_FAILURE;
}
