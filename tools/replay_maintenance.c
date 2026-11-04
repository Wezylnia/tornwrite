#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <maintenance/sample.h>
#include <scan/target.h>

#include "scan_cli.h"
#include "scan_cli_trace.h"

/* The arguments after the program name: library, geometry, workload seed, key count, operation
 * count, weights and choices, and optionally the word trace and the path of the trace file. An
 * optional last argument, preload=<keys>, is the preload key count of the replayed run. */
#define REPLAY_MAINTENANCE_ARGUMENTS       8
#define REPLAY_MAINTENANCE_TRACE_ARGUMENTS 10
#define REPLAY_MAINTENANCE_TRACE_WORD      8
#define REPLAY_MAINTENANCE_PRELOAD_PREFIX  "preload="

static bool parse_config(char **argv, struct maintenance_config *config)
{
    return scan_cli_parse_uint64(argv[3], &config->workload_seed) &&
           scan_cli_parse_uint32(argv[4], &config->key_count) &&
           scan_cli_parse_uint32(argv[5], &config->operation_count) &&
           scan_cli_parse_weights(argv[6], config->mix.weights, WL_OPERATION_KIND_COUNT);
}

/* Removes the optional last argument, preload=<keys>, from the count of arguments: the count
 * without it goes to `positional_out`, and its key count to `preload_out`, 0 when it is absent.
 * Returns false when its key count is not a number. */
static bool take_preload(int argc, char **argv, int *positional_out, uint32_t *preload_out)
{
    const size_t prefix_length = strlen(REPLAY_MAINTENANCE_PRELOAD_PREFIX);

    *positional_out = argc;
    *preload_out = 0U;
    if (argc > 1 &&
        strncmp(argv[argc - 1], REPLAY_MAINTENANCE_PRELOAD_PREFIX, prefix_length) == 0) {
        if (!scan_cli_parse_uint32(argv[argc - 1] + prefix_length, preload_out)) {
            return false;
        }
        *positional_out = argc - 1;
    }
    return true;
}

/* Writes the trace of `trace` to the file at `path`. A diagnostic names the failure. */
static bool write_trace_file(const struct scan_cli_trace *trace, const char *path)
{
    FILE *output = fopen(path, "wb");
    if (output == NULL) {
        perror("Could not open the trace file");
        return false;
    }
    const enum scan_cli_trace_status status = scan_cli_trace_write(trace, output);
    const int flush_status = fflush(output);
    const int close_status = fclose(output);
    if (status != SCAN_CLI_TRACE_STATUS_OK || flush_status != 0 || close_status != 0) {
        scan_cli_diagnose("Could not write the trace file (status=%d, flush=%d, close=%d)\n",
                          status, flush_status, close_status);
        return false;
    }
    return true;
}

/* Replays the record. With a trace path, the replay runs on the traced target, and the flash
 * operations of the replayed sample's device are written to the file after a replay that ran. */
static enum maintenance_status replay_record(const struct scan_target *target,
                                             const struct maintenance_config *config,
                                             const uint32_t *choices, size_t choice_count,
                                             const char *trace_path)
{
    struct scan_cli_trace *trace = NULL;
    if (trace_path != NULL) {
        if (scan_cli_trace_begin(target, &trace) != SCAN_CLI_TRACE_STATUS_OK) {
            scan_cli_diagnose("Could not start the trace\n");
            return MAINTENANCE_STATUS_NO_MEMORY;
        }
        target = scan_cli_trace_target(trace);
    }
    enum maintenance_status status =
        maintenance_replay_record(target, config, choices, choice_count, stdout);
    if (trace != NULL) {
        if (status == MAINTENANCE_STATUS_OK && !write_trace_file(trace, trace_path)) {
            status = MAINTENANCE_STATUS_IO_ERROR;
        }
        scan_cli_trace_end(trace);
    }
    return status;
}

int main(int argc, char **argv)
{
    int positional = argc;
    uint32_t preload_key_count = 0U;

    if (!take_preload(argc, argv, &positional, &preload_key_count)) {
        scan_cli_diagnose("Invalid preload key count: %s\n", argv[argc - 1]);
        return EXIT_FAILURE;
    }
    const bool traced = positional == REPLAY_MAINTENANCE_TRACE_ARGUMENTS &&
                        strcmp(argv[REPLAY_MAINTENANCE_TRACE_WORD], "trace") == 0 &&
                        argv[REPLAY_MAINTENANCE_TRACE_WORD + 1][0] != '\0';
    if (positional != REPLAY_MAINTENANCE_ARGUMENTS && !traced) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <seed> <keys> <operations> <weights> "
                          "<choices, comma-separated, empty for none, or @file holding them> "
                          "[trace <file>] [preload=<keys>]\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    const struct scan_target *target = scan_cli_find_target(argv[1]);
    const struct fsim_geometry *geometry = scan_cli_find_geometry(argv[2]);
    if (target == NULL || geometry == NULL) {
        scan_cli_diagnose("Unknown library or geometry: %s %s\n", argv[1], argv[2]);
        return EXIT_FAILURE;
    }
    struct maintenance_config config = {.geometry = *geometry,
                                        .preload_key_count = preload_key_count};
    uint32_t *choices = NULL;
    size_t choice_count = 0U;
    if (!parse_config(argv, &config) ||
        !scan_cli_parse_choice_argument(argv[7], &choices, &choice_count)) {
        scan_cli_diagnose("Invalid seed, key count, operation count, weights or choices\n");
        return EXIT_FAILURE;
    }
    const enum maintenance_status status =
        replay_record(target, &config, choices, choice_count,
                      traced ? argv[REPLAY_MAINTENANCE_TRACE_WORD + 1] : NULL);
    free(choices);
    if (status != MAINTENANCE_STATUS_OK) {
        scan_cli_diagnose("Maintenance replay failed (status=%d)\n", status);
        return EXIT_FAILURE;
    }
    if (fflush(stdout) != 0) {
        scan_cli_diagnose("Could not write the record\n");
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
