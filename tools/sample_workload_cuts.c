#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include <scan/target.h>
#include <scan/workload_sample.h>

#include "scan_cli.h"

/* The arguments after the program name: library, geometry, output, seed, key count, operation
 * count, restart interval and sample count. */
#define SAMPLE_WORKLOAD_ARGUMENTS 9

/* Prints the fields of `work`, each name prefixed with `name`. Returns false when they cannot be
 * written. */
static bool print_work(const char *name, const struct scan_flash_work *work)
{
    return printf(" %s_erases=%" PRIu64 " %s_programs=%" PRIu64 " %s_program_bytes=%" PRIu64
                  " %s_reads=%" PRIu64 " %s_read_bytes=%" PRIu64,
                  name, work->erase_count, name, work->program_count, name, work->program_bytes,
                  name, work->read_count, name, work->read_bytes) >= 0;
}

/* Prints the summary to standard output. Returns false when the line cannot be written. */
static bool print_summary(const struct scan_workload_summary *summary)
{
    return printf("records=%" PRIu64 " violations=%" PRIu64 " flash_operations=%" PRIu64
                  " refused_puts=%" PRIu64 " restarts=%" PRIu64,
                  summary->record_count, summary->violation_count, summary->flash_operation_count,
                  summary->refused_put_count, summary->restart_count) >= 0 &&
           print_work("largest_write", &summary->largest_write_work) &&
           print_work("largest_restart", &summary->largest_restart_work) && printf("\n") >= 0;
}

/* Parses the numbers of the configuration from argv[4] to argv[8]. */
static bool parse_numbers(char **argv, struct scan_workload_config *config)
{
    return scan_cli_parse_uint64(argv[4], &config->workload_seed) &&
           scan_cli_parse_uint32(argv[5], &config->key_count) &&
           scan_cli_parse_uint32(argv[6], &config->operation_count) &&
           scan_cli_parse_uint32(argv[7], &config->restart_interval) &&
           scan_cli_parse_uint64(argv[8], &config->sample_count);
}

int main(int argc, char **argv)
{
    if (argc != SAMPLE_WORKLOAD_ARGUMENTS) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <output.jsonl> <seed> <keys> "
                          "<operations> <restart_interval> <samples>\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    const struct scan_target *target = scan_cli_find_target(argv[1]);
    const struct fsim_geometry *geometry = scan_cli_find_geometry(argv[2]);
    if (target == NULL || geometry == NULL) {
        scan_cli_diagnose("Unknown library or geometry: %s %s\n", argv[1], argv[2]);
        return EXIT_FAILURE;
    }
    struct scan_workload_config config = {.flash_geometry = *geometry};
    if (!parse_numbers(argv, &config)) {
        scan_cli_diagnose("Invalid number among: %s %s %s %s %s\n", argv[4], argv[5], argv[6],
                          argv[7], argv[8]);
        return EXIT_FAILURE;
    }
    FILE *output = fopen(argv[3], "wb");
    if (output == NULL) {
        perror("Could not open sample output");
        return EXIT_FAILURE;
    }
    struct scan_workload_summary summary = {0};
    const enum scan_status status = scan_run_workload_sampling(target, &config, output, &summary);
    const int flush_status = fflush(output);
    const int close_status = fclose(output);
    if (status != SCAN_STATUS_OK || flush_status != 0 || close_status != 0) {
        scan_cli_diagnose("Sampling failed (status=%d, flush=%d, close=%d)\n", status, flush_status,
                          close_status);
        return EXIT_FAILURE;
    }
    if (!print_summary(&summary)) {
        return EXIT_FAILURE;
    }
    return summary.violation_count == 0U ? EXIT_SUCCESS : EXIT_FAILURE;
}
