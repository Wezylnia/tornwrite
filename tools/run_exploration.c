#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include <explore/explore.h>
#include <scan/scan.h>
#include <scan/target.h>

#include "scan_cli.h"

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

/* Explores `request` and writes one record per case to its output file. Writes the campaign
 * summary to `summary_out`. Returns false, after a diagnostic, when the output cannot be opened,
 * written or closed. */
static bool explore_into_file(const struct scan_cli_exploration_request *request,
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
                          "[retry] [preload] [units] [resident-keys] [collection]\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    bool retry = false;
    bool preload = false;
    bool units = false;
    bool resident = false;
    bool collection = false;
    if (!scan_cli_parse_exploration_options(8, argc, argv, &retry, &preload, &units, &resident,
                                            &collection)) {
        scan_cli_diagnose(
            "Invalid optional word: expected retry, preload, units, resident-keys or "
            "collection (which needs preload; collection refuses resident-keys), each "
            "at most once\n");
        return EXIT_FAILURE;
    }
    struct scan_cli_exploration_request request;
    if (!scan_cli_parse_exploration_request(argv, &request)) {
        return EXIT_FAILURE;
    }
    request.config.retry_interrupted_update = retry;
    request.config.preload_before_update = preload;
    request.config.choose_completed_units = units;
    request.config.resident_keys = resident;
    request.config.preload_collection = collection;
    struct explore_summary summary = {0};
    if (!explore_into_file(&request, &summary) || !print_summary(&summary)) {
        return EXIT_FAILURE;
    }
    return summary.violating_run_count == 0U ? EXIT_SUCCESS : EXIT_FAILURE;
}
