#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <maintenance/record.h>
#include <maintenance/sample.h>
#include <scan/target.h>

#include "scan_cli.h"

/* The arguments after the program name: library, geometry, output, seed, key count, operation
 * count and weights, and for a sampled run the sample count. An optional last argument,
 * preload=<keys>, puts keys 0 to <keys> - 1 before the workload. */
#define RUN_MAINTENANCE_UNCUT_ARGUMENTS   8
#define RUN_MAINTENANCE_SAMPLED_ARGUMENTS 9
#define RUN_MAINTENANCE_PRELOAD_PREFIX    "preload="

/* The line that both runs print: the records written, the records that name a rule, the flash
 * operations of the workload (0 for an uncut run), the puts and commits that the library refused,
 * and the rule that the uncut run violated. */
static bool print_summary(uint64_t records, uint64_t violations, uint64_t flash_operations,
                          const struct maintenance_summary *run)
{
    return printf("records=%" PRIu64 " violations=%" PRIu64 " flash_operations=%" PRIu64
                  " refused_puts=%" PRIu64 " refused_commits=%" PRIu64 " uncut_rule=%s\n",
                  records, violations, flash_operations, run->refused_put_count,
                  run->refused_commit_count,
                  run->violation.rule != NULL ? run->violation.rule : "none") >= 0;
}

static bool parse_config(char **argv, struct maintenance_config *config)
{
    return scan_cli_parse_uint64(argv[4], &config->workload_seed) &&
           scan_cli_parse_uint32(argv[5], &config->key_count) &&
           scan_cli_parse_uint32(argv[6], &config->operation_count) &&
           scan_cli_parse_weights(argv[7], config->mix.weights, WL_OPERATION_KIND_COUNT);
}

/* Runs the workload once without a cut and writes its record. */
static int run_uncut(const struct scan_target *target, const struct maintenance_config *config,
                     FILE *output)
{
    struct maintenance_summary summary;
    const enum maintenance_status status = maintenance_run(target, config, &summary);
    const struct maintenance_record record = {.library = target->name,
                                              .config = config,
                                              .summary = &summary,
                                              .fault_model = MAINTENANCE_FAULT_NONE,
                                              .violation = summary.violation};

    if (status != MAINTENANCE_STATUS_OK) {
        scan_cli_diagnose("Maintenance run failed (status=%d)\n", status);
        return EXIT_FAILURE;
    }
    if (maintenance_record_write(output, &record) != MAINTENANCE_STATUS_OK) {
        scan_cli_diagnose("Could not write the maintenance record\n");
        return EXIT_FAILURE;
    }
    const uint64_t violations = summary.violation.rule != NULL ? 1U : 0U;
    if (!print_summary(1U, violations, 0U, &summary)) {
        return EXIT_FAILURE;
    }
    return violations == 0U ? EXIT_SUCCESS : EXIT_FAILURE;
}

/* Runs the workload and `sample_count` cut samples, and writes one record for each sample. */
static int run_sampled(const struct scan_target *target, const struct maintenance_config *config,
                       uint64_t sample_count, FILE *output)
{
    struct maintenance_sampling_summary summary;
    const enum maintenance_status status =
        maintenance_run_sampling(target, config, sample_count, output, &summary);

    if (status != MAINTENANCE_STATUS_OK) {
        scan_cli_diagnose("Maintenance sampling failed (status=%d)\n", status);
        return EXIT_FAILURE;
    }
    if (!print_summary(summary.record_count, summary.violation_count, summary.flash_operation_count,
                       &summary.run)) {
        return EXIT_FAILURE;
    }
    return summary.violation_count == 0U && summary.run.violation.rule == NULL ? EXIT_SUCCESS
                                                                               : EXIT_FAILURE;
}

/* Runs the tool on an open output and closes it. */
static int run_and_close(const struct scan_target *target, const struct maintenance_config *config,
                         const uint64_t *sample_count, FILE *output)
{
    const int run_status = sample_count == NULL
                               ? run_uncut(target, config, output)
                               : run_sampled(target, config, *sample_count, output);
    const int flush_status = fflush(output);
    const int close_status = fclose(output);

    if (flush_status != 0 || close_status != 0) {
        scan_cli_diagnose("Could not write the output (flush=%d, close=%d)\n", flush_status,
                          close_status);
        return EXIT_FAILURE;
    }
    return run_status;
}

int main(int argc, char **argv)
{
    int positional = argc;
    uint32_t preload_key_count = 0U;

    if (argc > 1 && strncmp(argv[argc - 1], RUN_MAINTENANCE_PRELOAD_PREFIX,
                            strlen(RUN_MAINTENANCE_PRELOAD_PREFIX)) == 0) {
        if (!scan_cli_parse_uint32(argv[argc - 1] + strlen(RUN_MAINTENANCE_PRELOAD_PREFIX),
                                   &preload_key_count)) {
            scan_cli_diagnose("Invalid preload key count: %s\n", argv[argc - 1]);
            return EXIT_FAILURE;
        }
        positional = argc - 1;
    }
    if (positional != RUN_MAINTENANCE_UNCUT_ARGUMENTS &&
        positional != RUN_MAINTENANCE_SAMPLED_ARGUMENTS) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <output.jsonl> <seed> <keys> "
                          "<operations> <weights> [<samples>] [preload=<keys>]\n",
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
    uint64_t sample_count = 0U;
    if (!parse_config(argv, &config) || (positional == RUN_MAINTENANCE_SAMPLED_ARGUMENTS &&
                                         !scan_cli_parse_uint64(argv[8], &sample_count))) {
        scan_cli_diagnose("Invalid seed, key count, operation count, weights or sample count\n");
        return EXIT_FAILURE;
    }
    FILE *output = fopen(argv[3], "wb");
    if (output == NULL) {
        perror("Could not open the maintenance output");
        return EXIT_FAILURE;
    }
    return run_and_close(target, &config,
                         positional == RUN_MAINTENANCE_SAMPLED_ARGUMENTS ? &sample_count : NULL,
                         output);
}
