#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include <scan/scan.h>
#include <scan/target.h>

#include "scan_cli.h"

/* Prints the summary to standard output. Returns false when either line cannot be written. */
static bool print_summary(const struct scan_summary *summary)
{
    const int first_line =
        printf("records=%" PRIu64 " violations=%" PRIu64 " skipped=%" PRIu64 "\n",
               summary->record_count, summary->violation_count, summary->skipped_target_count);
    const int second_line = printf(
        "clean_cut=%" PRIu64 " torn_program=%" PRIu64 " torn_erase=%" PRIu64 " weak_sector=%" PRIu64
        " nested_recovery=%" PRIu64 " operations_per_update=%" PRIu64 "\n",
        summary->clean_cut_cases, summary->torn_program_cases, summary->torn_erase_cases,
        summary->weak_sector_cases, summary->nested_recovery_cases,
        summary->flash_operations_per_update);
    const int not_reached_line =
        summary->preload_not_reached ? printf("preload_not_reached=1\n") : 0;
    return first_line >= 0 && second_line >= 0 && not_reached_line >= 0;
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

    FILE *output = fopen(argv[3], "wb");
    if (output == NULL) {
        perror("Could not open scan output");
        return EXIT_FAILURE;
    }
    const struct scan_config config = {.flash_geometry = *geometry,
                                       .workload_seed = seed,
                                       .retry_interrupted_update = retry,
                                       .preload_before_update = preload};
    struct scan_summary summary = {0};
    const enum scan_status status = scan_run_campaign(target, &config, output, &summary);
    const int flush_status = fflush(output);
    const int close_status = fclose(output);
    if (status != SCAN_STATUS_OK || flush_status != 0 || close_status != 0) {
        scan_cli_diagnose("Scan failed (status=%d, flush=%d, close=%d)\n", status, flush_status,
                          close_status);
        return EXIT_FAILURE;
    }
    if (!print_summary(&summary)) {
        return EXIT_FAILURE;
    }
    return summary.violation_count == 0U ? EXIT_SUCCESS : EXIT_FAILURE;
}
