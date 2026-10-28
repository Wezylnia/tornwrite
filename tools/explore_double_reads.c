#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include <double_read/double_read.h>
#include <double_read/record.h>
#include <double_read_scan/campaign.h>
#include <explore/explore.h>
#include <scan/scan.h>
#include <scan/target.h>

#include "scan_cli.h"

/* Prints the summary line to standard output. Returns false when the line cannot be written. */
static bool print_summary(const struct double_read_scan_summary *summary)
{
    if (printf("records=%" PRIu64 " runs=%" PRIu64 " pruned_runs=%" PRIu64
               " violating_runs=%" PRIu64 " sites=%" PRIu64,
               summary->record_count, summary->run_count, summary->pruned_run_count,
               summary->violating_run_count, summary->site_count) < 0) {
        return false;
    }
    for (unsigned int kind = 0U; kind < DOUBLE_READ_EVENT_KIND_COUNT; ++kind) {
        if (printf(" %s=%" PRIu64, double_read_event_name((enum double_read_event_kind)kind),
                   summary->events[kind]) < 0) {
            return false;
        }
    }
    const int not_reached_line =
        summary->preload_not_reached ? printf("\npreload_not_reached=1") : 0;
    return not_reached_line >= 0 && printf("\n") >= 0;
}

/* Runs the campaign of `request` into its output file and stores its totals in `summary_out`.
 * Returns false, after a diagnostic, when the campaign fails or the output cannot be opened,
 * written or closed. */
static bool explore_into_file(const struct scan_cli_exploration_request *request,
                              struct double_read_scan_summary *summary_out)
{
    FILE *output = fopen(request->output_path, "wb");
    if (output == NULL) {
        perror("Could not open the output file");
        return false;
    }
    const enum double_read_status status = double_read_scan_run_campaign(
        request->target, &request->config, &request->limits, output, summary_out);
    const int flush_status = fflush(output);
    const int close_status = fclose(output);
    if (status != DOUBLE_READ_STATUS_OK || flush_status != 0 || close_status != 0) {
        scan_cli_diagnose("Double-read exploration failed (status=%d, flush=%d, close=%d)\n",
                          status, flush_status, close_status);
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
    struct scan_cli_exploration_request request;
    if (!scan_cli_parse_exploration_request(argv, &request)) {
        return EXIT_FAILURE;
    }
    request.config.retry_interrupted_update = retry;
    request.config.preload_before_update = preload;
    request.config.choose_completed_units = units;
    struct double_read_scan_summary summary = {0};
    if (!explore_into_file(&request, &summary) || !print_summary(&summary)) {
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
