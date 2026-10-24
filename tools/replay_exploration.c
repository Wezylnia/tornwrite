#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <choice/choice.h>
#include <explore/explore.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>

#include "scan_cli.h"

struct replay_request {
    const struct scan_target *target;
    struct scan_config config;
    uint64_t cut_index;
    uint32_t max_value_changes;
    uint32_t *values;
    size_t value_count;
};

/* Reads the six command-line words into `request_out`. On failure, a diagnostic is written and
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

/* Replays the choice sequence of `request` through a replay driver and writes the outcome of the
 * deferred case to `result_out`. Returns false, after a diagnostic, when the driver cannot be
 * created or the case fails. */
static bool run_replay(const struct replay_request *request,
                       struct scan_deferred_result *result_out)
{
    struct choice_driver *choices = NULL;
    const enum choice_status choice_status =
        choice_create_replay(request->values, request->value_count, &choices);
    if (choice_status != CHOICE_STATUS_OK) {
        scan_cli_diagnose("Could not create the replay driver (status=%d)\n", choice_status);
        return false;
    }
    const enum scan_status status =
        scan_run_deferred_case(request->target, &request->config, request->cut_index,
                               request->max_value_changes, choices, NULL, result_out);
    choice_driver_destroy(choices);
    if (status != SCAN_STATUS_OK) {
        scan_cli_diagnose("Replay failed (status=%d)\n", status);
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc < 7) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <seed> <cut index> <max value changes> "
                          "<choices, comma-separated, empty for none, or @file holding them> "
                          "[retry] [preload] [units]\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    bool retry = false;
    bool preload = false;
    bool units = false;
    if (!scan_cli_parse_options(7, argc, argv, &retry, &preload, &units)) {
        scan_cli_diagnose(
            "Invalid optional word: expected retry, preload or units, each at most once\n");
        return EXIT_FAILURE;
    }
    struct replay_request request = {0};
    if (!parse_request(argv, &request)) {
        return EXIT_FAILURE;
    }
    request.config.retry_interrupted_update = retry;
    request.config.preload_before_update = preload;
    request.config.choose_completed_units = units;
    struct scan_deferred_result result = {0};
    const bool replayed = run_replay(&request, &result);
    free(request.values);
    if (!replayed) {
        return EXIT_FAILURE;
    }

    /* A deferred case always takes its cut at a program operation, so the line reports the cut as
     * taken. */
    const int printed =
        printf("cut_triggered=1 violation_rule=%s details=%s choices_exhausted=%d\n",
               result.violation_rule != NULL ? result.violation_rule : "none",
               result.details != NULL ? result.details : "none", result.choices_exhausted ? 1 : 0);
    return printed < 0 ? EXIT_FAILURE : EXIT_SUCCESS;
}
