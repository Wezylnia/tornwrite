/* Measures the recovery progress of one storage library under repeated interruption, for one seed
 * of the standard comparison workload, and writes its comparison_recovery_progress records to the
 * file named by the third argument: one record per cut position and count of interrupted
 * recoveries. The optional fourth argument is the budget divisor of the records, two by default.
 * The diagnostic lines that the library prints go to standard output. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <comparison/comparison.h>

#include "scan_cli.h"

/* Writes the progress records of the library for the seed, each with the budget divisor. */
static enum comparison_status tool_write_progress(FILE *out, const char *name,
                                                  const struct scan_target *target, uint64_t seed,
                                                  uint32_t budget_divisor)
{
    struct comparison_config config = {0};
    const struct comparison_library library = {.target = target};
    enum comparison_status status = comparison_standard_config(&config, seed);

    if (status == COMPARISON_STATUS_OK) {
        status = comparison_write_progress_records(out, name, &library, &config, budget_divisor);
    }
    return status;
}

int main(int argc, char **argv)
{
    const struct scan_target *target = NULL;
    FILE *records = NULL;
    uint32_t budget_divisor = COMPARISON_PROGRESS_BUDGET_DIVISOR;
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (argc != 4 && argc != 5) {
        /* A failed diagnostic write does not change the exit status. */
        (void)fprintf(stderr, "usage: measure_recovery_progress <library> <seed-hex> "
                              "<records-path> [budget-divisor]\n");
        return 2;
    }
    if (argc == 5 && (!scan_cli_parse_uint32(argv[4], &budget_divisor) || budget_divisor == 0U)) {
        /* A failed diagnostic write does not change the exit status. */
        (void)fprintf(stderr, "invalid budget divisor: %s\n", argv[4]);
        return 2;
    }
    target = scan_cli_find_target(argv[1]);
    if (target == NULL) {
        /* A failed diagnostic write does not change the exit status. */
        (void)fprintf(stderr, "unknown library: %s\n", argv[1]);
        return 2;
    }
    records = fopen(argv[3], "w");
    if (records == NULL) {
        /* A failed diagnostic write does not change the exit status. */
        (void)fprintf(stderr, "cannot open records file: %s\n", argv[3]);
        return 1;
    }
    status = tool_write_progress(records, argv[1], target, strtoull(argv[2], NULL, 16),
                                 budget_divisor);
    if (fclose(records) != 0 || status != COMPARISON_STATUS_OK) {
        /* A failed diagnostic write does not change the exit status. */
        (void)fprintf(stderr, "measure_recovery_progress failed: status %d\n", (int)status);
        return 1;
    }
    return 0;
}
