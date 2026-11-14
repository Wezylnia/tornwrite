#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <scan/nested_sweep.h>
#include <scan/scan.h>
#include <scan/target.h>

#include "scan_cli.h"

/* The arguments after the program name: library, geometry, workload seed, the first and the last
 * offset of the update, and the optional words of a campaign, which start at the sixth argument.
 * The records go to standard output, one scan_nested_sweep record per line, and the totals to
 * standard error. A range swept in parts writes the same bytes as the range swept at once, in the
 * order of the parts. */
#define RUN_NESTED_SWEEP_ARGUMENTS 6
#define RUN_NESTED_SWEEP_OPTIONS   6

int main(int argc, char **argv)
{
    if (argc < RUN_NESTED_SWEEP_ARGUMENTS) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <seed> <first offset> <last offset> "
                          "[retry] [preload] [pre-programming-nor] [resident-keys]\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    bool retry = false;
    bool preload = false;
    bool pre_programming = false;
    bool resident = false;
    if (!scan_cli_parse_resident_campaign_options(RUN_NESTED_SWEEP_OPTIONS, argc, argv, &retry,
                                                  &preload, &pre_programming, &resident)) {
        scan_cli_diagnose("Invalid optional word: expected retry, preload, pre-programming-nor or "
                          "resident-keys (which needs preload), each at most once\n");
        return EXIT_FAILURE;
    }
    const struct scan_target *target = scan_cli_find_target(argv[1]);
    const struct fsim_geometry *geometry = scan_cli_find_geometry(argv[2]);
    struct scan_config config = {0};
    uint64_t first_offset = 0U;
    uint64_t last_offset = 0U;
    if (target == NULL || geometry == NULL ||
        !scan_cli_parse_uint64(argv[3], &config.workload_seed) ||
        !scan_cli_parse_uint64(argv[4], &first_offset) ||
        !scan_cli_parse_uint64(argv[5], &last_offset)) {
        scan_cli_diagnose("Unknown library or geometry, or an invalid seed or offset\n");
        return EXIT_FAILURE;
    }
    config.flash_geometry = *geometry;
    config.retry_interrupted_update = retry;
    config.preload_before_update = preload;
    config.erase_starts_with_pre_program = pre_programming;
    config.resident_keys = resident;
    struct scan_nested_sweep_totals totals = {0U, 0U, 0U};
    const enum scan_status status = scan_run_nested_sweep(target, &config, first_offset,
                                                          last_offset, stdout, NULL, NULL, &totals);
    if (status != SCAN_STATUS_OK) {
        scan_cli_diagnose("The nested sweep failed (status=%d)\n", status);
        return EXIT_FAILURE;
    }
    if (fflush(stdout) != 0) {
        scan_cli_diagnose("Could not write the records\n");
        return EXIT_FAILURE;
    }
    scan_cli_diagnose("Swept %" PRIu64 " first-level cuts: %" PRIu64 " nested cases, %" PRIu64
                      " violations\n",
                      totals.first_level_cuts, totals.nested_cases, totals.violations);
    return EXIT_SUCCESS;
}
