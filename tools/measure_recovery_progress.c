/* Measures the recovery progress of one storage library under repeated interruption, for one seed
 * of the standard comparison workload, and writes its comparison_recovery_progress records to the
 * file named by the third argument: one record per cut position and count of interrupted
 * recoveries. The diagnostic lines that the library prints go to standard output. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <comparison/comparison.h>

#include "scan_cli.h"

/* Writes the progress records of the library for the seed. */
static enum comparison_status tool_write_progress(FILE *out, const char *name,
                                                  const struct scan_target *target, uint64_t seed)
{
    struct comparison_config config = {0};
    const struct comparison_library library = {.target = target, .key_limit = 0U};
    enum comparison_status status = comparison_standard_config(&config, seed);

    if (status == COMPARISON_STATUS_OK) {
        status = comparison_write_progress_records(out, name, &library, &config);
    }
    return status;
}

int main(int argc, char **argv)
{
    const struct scan_target *target = NULL;
    FILE *records = NULL;
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (argc != 4) {
        /* A failed diagnostic write does not change the exit status. */
        (void)fprintf(stderr,
                      "usage: measure_recovery_progress <library> <seed-hex> <records-path>\n");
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
    status = tool_write_progress(records, argv[1], target, strtoull(argv[2], NULL, 16));
    if (fclose(records) != 0 || status != COMPARISON_STATUS_OK) {
        /* A failed diagnostic write does not change the exit status. */
        (void)fprintf(stderr, "measure_recovery_progress failed: status %d\n", (int)status);
        return 1;
    }
    return 0;
}
