#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include <scan/scan.h>

#include "scan_cli.h"

/* Prints the preload plan that a run_exploration run with the same library, geometry, seed and
 * words searches for, as the line reached=<0|1> filler_put_count=<n>. */
int main(int argc, char **argv)
{
    if (argc < 4) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <seed> [exploration words]\n", argv[0]);
        return EXIT_FAILURE;
    }
    struct scan_cli_plan_request request;
    if (!scan_cli_parse_plan_request(argc, argv, &request)) {
        return EXIT_FAILURE;
    }
    struct scan_preload_plan plan;
    const enum scan_status status = scan_plan_preload(request.target, &request.config, &plan);
    if (status != SCAN_STATUS_OK) {
        scan_cli_diagnose("Preload plan search failed (status=%d)\n", status);
        return EXIT_FAILURE;
    }
    const int printed = printf("reached=%d filler_put_count=%" PRIu32 "\n", plan.reached ? 1 : 0,
                               plan.filler_put_count);
    return printed >= 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
