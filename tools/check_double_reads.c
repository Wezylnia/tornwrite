#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <double_read/double_read.h>
#include <double_read/record.h>
#include <double_read_scan/double_read_scan.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>

#include "scan_cli.h"

struct check_request {
    const struct scan_target *target;
    struct scan_config config;
    uint64_t cut_index;
    uint32_t max_value_changes;
    uint32_t *values;
    size_t value_count;
};

/* Reads the six command-line words after the program name into `request_out`. On failure, a
 * diagnostic is written and `request_out` holds no allocation. */
static bool parse_request(char **arguments, struct check_request *request_out)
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
    if (!scan_cli_parse_uint64(arguments[4], &request_out->cut_index)) {
        scan_cli_diagnose("Invalid cut index: %s\n", arguments[4]);
        return false;
    }
    if (!scan_cli_parse_uint32(arguments[5], &request_out->max_value_changes)) {
        scan_cli_diagnose("Invalid max value changes: %s\n", arguments[5]);
        return false;
    }
    if (!scan_cli_parse_choice_argument(arguments[6], &request_out->values,
                                        &request_out->value_count)) {
        scan_cli_diagnose("Invalid choice sequence: %s\n", arguments[6]);
        return false;
    }
    return true;
}

/* Prints the counts of the events by kind and the outcome of the run on one line. */
static bool print_summary(const struct double_read_scan_counts *counts,
                          const struct scan_deferred_result *result)
{
    for (unsigned int kind = 0U; kind < DOUBLE_READ_EVENT_KIND_COUNT; ++kind) {
        if (printf("%s=%llu ", double_read_event_name((enum double_read_event_kind)kind),
                   (unsigned long long)counts->events[kind]) < 0) {
            return false;
        }
    }
    return printf("violation_rule=%s choices_exhausted=%d\n",
                  result->violation_rule != NULL ? result->violation_rule : "none",
                  result->choices_exhausted ? 1 : 0) >= 0;
}

int main(int argc, char **argv)
{
    if (argc < 8) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <seed> <cut index> <max value changes> "
                          "<choices, comma-separated, empty for none, or @file holding them> "
                          "<output file> [retry] [preload] [units]\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    bool retry = false;
    bool preload = false;
    bool units = false;
    if (!scan_cli_parse_options(8, argc, argv, &retry, &preload, &units)) {
        scan_cli_diagnose(
            "Invalid optional word: expected retry, preload or units, each at most once\n");
        return EXIT_FAILURE;
    }
    struct check_request request = {0};
    if (!parse_request(argv, &request)) {
        return EXIT_FAILURE;
    }
    request.config.retry_interrupted_update = retry;
    request.config.preload_before_update = preload;
    request.config.choose_completed_units = units;
    FILE *stream = fopen(argv[7], "w");
    if (stream == NULL) {
        scan_cli_diagnose("Cannot open the output file: %s\n", argv[7]);
        free(request.values);
        return EXIT_FAILURE;
    }
    struct double_read_scan_counts counts = {{0U}};
    struct scan_deferred_result result = {0};
    const enum double_read_status status = double_read_scan_run(
        request.target, &request.config, request.cut_index, request.max_value_changes,
        request.values, request.value_count, stream, &counts, &result);
    free(request.values);
    const bool closed = fclose(stream) == 0;
    if (status != DOUBLE_READ_STATUS_OK || !closed) {
        scan_cli_diagnose("The checked run failed (status=%d)\n", status);
        return EXIT_FAILURE;
    }
    return print_summary(&counts, &result) ? EXIT_SUCCESS : EXIT_FAILURE;
}
