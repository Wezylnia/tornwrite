#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include <scan/degradation_campaign.h>
#include <scan/scan.h>
#include <scan/target.h>

#include "scan_cli.h"

/* Prints the summary to standard output. Returns false when a line cannot be written. */
static bool print_summary(const struct scan_degradation_summary *summary)
{
    const int summary_line = printf("records=%" PRIu64 " violations=%" PRIu64 "\n",
                                    summary->record_count, summary->violation_count);
    const int not_reached_line =
        summary->preload_not_reached ? printf("preload_not_reached=1\n") : 0;
    return summary_line >= 0 && not_reached_line >= 0;
}

/* Runs the campaign of `config` into the file at `output_path` and stores its totals in
 * `summary_out`. Returns false, after a diagnostic, when the campaign fails or the output cannot be
 * opened, written or closed. */
static bool run_into_file(const struct scan_target *target, const struct scan_config *config,
                          const char *output_path, struct scan_degradation_summary *summary_out)
{
    FILE *output = fopen(output_path, "wb");
    if (output == NULL) {
        perror("Could not open the output file");
        return false;
    }
    const enum scan_status status =
        scan_run_degradation_campaign(target, config, output, summary_out);
    const int flush_status = fflush(output);
    const int close_status = fclose(output);
    if (status != SCAN_STATUS_OK || flush_status != 0 || close_status != 0) {
        scan_cli_diagnose("Degradation campaign failed (status=%d, flush=%d, close=%d)\n", status,
                          flush_status, close_status);
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc < 5) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <output.jsonl> <seed> "
                          "[retry] [preload]\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    bool retry = false;
    bool preload = false;
    if (!scan_cli_parse_options(5, argc, argv, &retry, &preload, NULL)) {
        scan_cli_diagnose("Invalid optional word: expected retry or preload, each at most once\n");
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
    struct scan_degradation_summary summary = {0};
    if (!run_into_file(target, &config, argv[3], &summary) || !print_summary(&summary)) {
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
