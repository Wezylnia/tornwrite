#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include <explore/explore.h>
#include <scan/scan.h>
#include <scan/target.h>

#include "scan_cli.h"

struct exploration_request {
    const struct scan_target *target;
    struct scan_config config;
    struct explore_limits limits;
    const char *output_path;
};

/* Prints the summary line to standard output. Returns false when the line cannot be written. */
static bool print_summary(const struct explore_summary *summary)
{
    const int printed = printf("records=%" PRIu64 " runs=%" PRIu64 " pruned_runs=%" PRIu64
                               " violating_runs=%" PRIu64 "\n",
                               summary->record_count, summary->run_count, summary->pruned_run_count,
                               summary->violating_run_count);
    const int not_reached_line =
        summary->preload_not_reached ? printf("preload_not_reached=1\n") : 0;
    return printed >= 0 && not_reached_line >= 0;
}

/* Reads the seven command-line words after the program name into `request_out`. On failure, a
 * diagnostic is written. */
static bool parse_request(char **arguments, struct exploration_request *request_out)
{
    request_out->target = scan_cli_find_target(arguments[1]);
    const struct fsim_geometry *geometry = scan_cli_find_geometry(arguments[2]);
    if (request_out->target == NULL || geometry == NULL) {
        scan_cli_diagnose("Unknown library or geometry: %s %s\n", arguments[1], arguments[2]);
        return false;
    }
    request_out->config.flash_geometry = *geometry;
    request_out->output_path = arguments[3];
    if (!scan_cli_parse_uint64(arguments[4], &request_out->config.workload_seed)) {
        scan_cli_diagnose("Invalid seed: %s\n", arguments[4]);
        return false;
    }
    if (!scan_cli_parse_uint32(arguments[5], &request_out->limits.max_value_changes)) {
        scan_cli_diagnose("Invalid max value changes: %s\n", arguments[5]);
        return false;
    }
    if (!scan_cli_parse_uint64(arguments[6], &request_out->limits.max_runs_per_case) ||
        request_out->limits.max_runs_per_case == 0U) {
        scan_cli_diagnose("Invalid max runs per case, expected a positive integer: %s\n",
                          arguments[6]);
        return false;
    }
    if (!scan_cli_parse_switch(arguments[7], &request_out->limits.prune_states)) {
        scan_cli_diagnose("Invalid pruning switch, expected on or off: %s\n", arguments[7]);
        return false;
    }
    return true;
}

/* Explores `request` and writes one record per case to its output file. Writes the campaign
 * summary to `summary_out`. Returns false, after a diagnostic, when the output cannot be opened,
 * written or closed. */
static bool explore_into_file(const struct exploration_request *request,
                              struct explore_summary *summary_out)
{
    FILE *output = fopen(request->output_path, "wb");
    if (output == NULL) {
        perror("Could not open exploration output");
        return false;
    }
    const enum scan_status status = explore_run_campaign(request->target, &request->config,
                                                         &request->limits, output, summary_out);
    const int flush_status = fflush(output);
    const int close_status = fclose(output);
    if (status != SCAN_STATUS_OK || flush_status != 0 || close_status != 0) {
        scan_cli_diagnose("Exploration failed (status=%d, flush=%d, close=%d)\n", status,
                          flush_status, close_status);
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc < 8) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <output.jsonl> <seed> "
                          "<max value changes> <max runs per case> <on|off pruning> "
                          "[retry] [preload] [units]\n",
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
    struct exploration_request request = {0};
    if (!parse_request(argv, &request)) {
        return EXIT_FAILURE;
    }
    request.config.retry_interrupted_update = retry;
    request.config.preload_before_update = preload;
    request.config.choose_completed_units = units;
    struct explore_summary summary = {0};
    if (!explore_into_file(&request, &summary) || !print_summary(&summary)) {
        return EXIT_FAILURE;
    }
    return summary.violating_run_count == 0U ? EXIT_SUCCESS : EXIT_FAILURE;
}
