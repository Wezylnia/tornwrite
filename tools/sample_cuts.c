#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <explore/record.h>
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

/* Samples the cut and run count of one explore_result line, with the configuration that the line
 * records, and writes its sample_result record. */
static enum scan_status sample_line(const struct scan_target *target,
                                    const struct fsim_geometry *geometry,
                                    enum scan_sample_model model, const char *line, FILE *output)
{
    struct explore_result_line fields = {0};
    if (explore_read_result_line(line, target->name, &fields) != SCAN_STATUS_OK) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    if (fields.cut_kind == EXPLORE_CUT_ERASE) {
        scan_cli_diagnose("sample_cuts samples torn programs only; cut %llu is an erase\n",
                          (unsigned long long)fields.cut_operation_index);
        explore_result_line_destroy(&fields);
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    struct scan_config config = {0};
    scan_cli_config_from_result_line(geometry, &fields, &config);
    struct scan_sample_result result = {0};
    enum scan_status status =
        scan_sample_cut(target, &config, fields.cut_operation_index, model,
                        fields.limits.max_value_changes, fields.run_count, &result);
    if (status == SCAN_STATUS_OK) {
        const struct scan_sample_record record = {
            .library = target->name,
            .workload_seed = config.workload_seed,
            .cut_operation_index = fields.cut_operation_index,
            .model = model,
            .max_value_changes = fields.limits.max_value_changes,
            .result = &result,
        };
        status = scan_sample_record_write(output, &record);
    }
    scan_sample_result_destroy(&result);
    explore_result_line_destroy(&fields);
    return status;
}

/* Samples every line of `exploration` and writes one sample_result record per line to `output`.
 * A line that does not fit the buffer, or that the reader refuses, is refused. */
static enum scan_status sample_exploration(const struct scan_target *target,
                                           const struct fsim_geometry *geometry,
                                           enum scan_sample_model model, FILE *exploration,
                                           FILE *output)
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
            status = sample_line(target, geometry, model, line, output);
        }
    }
    free(line);
    return status;
}

/* Samples the cuts of the exploration output at `exploration_path` and writes the sample records to
 * `output_path`. Returns false, after a diagnostic, when a file cannot be opened, written or
 * closed, or when a line is refused. */
static bool sample_files(const struct scan_target *target, const struct fsim_geometry *geometry,
                         enum scan_sample_model model, const char *exploration_path,
                         const char *output_path)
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
        sample_exploration(target, geometry, model, exploration, output);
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
    if (argc < 6) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <output.jsonl> "
                          "<per-bit|per-byte> <exploration output.jsonl>\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    enum scan_sample_model model = SCAN_SAMPLE_PER_BIT;
    if (!parse_model(argv[4], &model)) {
        scan_cli_diagnose("Unknown model, expected per-bit or per-byte: %s\n", argv[4]);
        return EXIT_FAILURE;
    }
    const struct scan_target *target = scan_cli_find_target(argv[1]);
    const struct fsim_geometry *geometry = scan_cli_find_geometry(argv[2]);
    if (target == NULL || geometry == NULL) {
        scan_cli_diagnose("Unknown library or geometry: %s %s\n", argv[1], argv[2]);
        return EXIT_FAILURE;
    }
    return sample_files(target, geometry, model, argv[5], argv[3]) ? EXIT_SUCCESS : EXIT_FAILURE;
}
