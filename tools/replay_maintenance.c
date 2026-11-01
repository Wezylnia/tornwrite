#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <maintenance/sample.h>
#include <scan/target.h>

#include "scan_cli.h"

/* The arguments after the program name: library, geometry, workload seed, key count, operation
 * count, weights and choices. */
#define REPLAY_MAINTENANCE_ARGUMENTS 8

static bool parse_config(char **argv, struct maintenance_config *config)
{
    return scan_cli_parse_uint64(argv[3], &config->workload_seed) &&
           scan_cli_parse_uint32(argv[4], &config->key_count) &&
           scan_cli_parse_uint32(argv[5], &config->operation_count) &&
           scan_cli_parse_weights(argv[6], config->mix.weights, WL_OPERATION_KIND_COUNT);
}

int main(int argc, char **argv)
{
    if (argc != REPLAY_MAINTENANCE_ARGUMENTS) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <seed> <keys> <operations> <weights> "
                          "<choices, comma-separated, empty for none, or @file holding them>\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    const struct scan_target *target = scan_cli_find_target(argv[1]);
    const struct fsim_geometry *geometry = scan_cli_find_geometry(argv[2]);
    if (target == NULL || geometry == NULL) {
        scan_cli_diagnose("Unknown library or geometry: %s %s\n", argv[1], argv[2]);
        return EXIT_FAILURE;
    }
    struct maintenance_config config = {.geometry = *geometry};
    uint32_t *choices = NULL;
    size_t choice_count = 0U;
    if (!parse_config(argv, &config) ||
        !scan_cli_parse_choice_argument(argv[7], &choices, &choice_count)) {
        scan_cli_diagnose("Invalid seed, key count, operation count, weights or choices\n");
        return EXIT_FAILURE;
    }
    const enum maintenance_status status =
        maintenance_replay_record(target, &config, choices, choice_count, stdout);
    free(choices);
    if (status != MAINTENANCE_STATUS_OK) {
        scan_cli_diagnose("Maintenance replay failed (status=%d)\n", status);
        return EXIT_FAILURE;
    }
    if (fflush(stdout) != 0) {
        scan_cli_diagnose("Could not write the record\n");
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
