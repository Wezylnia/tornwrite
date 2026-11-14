#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include <scan/record.h>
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

/* Reads the optional words of the campaign from index 5. Returns false, after a diagnostic, for a
 * word that the tool does not take and for a repeated word. */
static bool read_campaign_words(int argc, char **argv, bool *retry_out, bool *preload_out,
                                bool *pre_programming_out, bool *resident_out)
{
    if (!scan_cli_parse_resident_campaign_options(5, argc, argv, retry_out, preload_out,
                                                  pre_programming_out, resident_out)) {
        scan_cli_diagnose("Invalid optional word: expected retry, preload, pre-programming-nor or "
                          "resident-keys (which needs preload), each at most once\n");
        return false;
    }
    return true;
}

/* Writes the closing record of the campaign, with the record and violation counts of its summary.
 */
static enum scan_status write_campaign_end(const struct scan_target *target,
                                           const struct scan_config *config,
                                           const struct scan_summary *summary, FILE *output)
{
    const struct scan_campaign_end_record end = {
        .library = target->name,
        .workload_seed = config->workload_seed,
        .record_count = summary->record_count,
        .violation_count = summary->violation_count,
    };
    return scan_campaign_end_write(output, &end);
}

/* Runs the campaign of `config` against `target`, writes its records to `output_path` and prints
 * its summary. Returns the exit status of the tool: success only when the campaign completes
 * without a violation and the output closes cleanly. */
static int run_and_report(const struct scan_target *target, const struct scan_config *config,
                          const char *output_path)
{
    FILE *output = fopen(output_path, "wb");
    if (output == NULL) {
        perror("Could not open scan output");
        return EXIT_FAILURE;
    }
    struct scan_summary uncut_summary = {0};
    enum scan_status status = scan_uncut_target(target, config, output, &uncut_summary);
    struct scan_summary summary = {0};
    if (status == SCAN_STATUS_OK) {
        status = scan_run_campaign(target, config, output, &summary);
    }
    if (status == SCAN_STATUS_OK) {
        status = write_campaign_end(target, config, &summary, output);
    }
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
    return summary.violation_count == 0U && uncut_summary.violation_count == 0U ? EXIT_SUCCESS
                                                                                : EXIT_FAILURE;
}

int main(int argc, char **argv)
{
    if (argc < 5) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <output.jsonl> <seed> "
                          "[retry] [preload] [pre-programming-nor] [resident-keys] "
                          "[cuts=<first>-<last>]\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    int positional = argc;
    uint64_t first_cut = 0U;
    uint64_t last_cut = 0U;
    if (!scan_cli_take_cut_range(argc, argv, 5, &positional, &first_cut, &last_cut)) {
        scan_cli_diagnose("Invalid cut range: %s, expected cuts=<first>-<last> with "
                          "1 <= first <= last\n",
                          argv[argc - 1]);
        return EXIT_FAILURE;
    }
    bool retry = false;
    bool preload = false;
    bool pre_programming = false;
    bool resident = false;
    if (!read_campaign_words(positional, argv, &retry, &preload, &pre_programming, &resident)) {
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
                                       .erase_starts_with_pre_program = pre_programming,
                                       .workload_seed = seed,
                                       .retry_interrupted_update = retry,
                                       .preload_before_update = preload,
                                       .resident_keys = resident,
                                       .first_cut_operation = first_cut,
                                       .last_cut_operation = last_cut};
    return run_and_report(target, &config, argv[3]);
}
