#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <flashdb_kv/scan_target.h>
#include <littlefs_kv/scan_target.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <spiffs_kv/scan_target.h>

static bool parse_seed(const char *text, uint64_t *seed_out)
{
    char *end = NULL;
    if (text[0] == '-') {
        return false;
    }
    errno = 0;
    const uintmax_t value = strtoumax(text, &end, 0);
    if (errno != 0 || end == text || *end != '\0' || value > UINT64_MAX) {
        return false;
    }
    *seed_out = (uint64_t)value;
    return true;
}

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
    return first_line >= 0 && second_line >= 0;
}

struct scan_geometry_choice {
    const char *name;
    struct fsim_geometry geometry;
};

static const struct scan_geometry_choice geometry_choices[] = {
    {.name = "8x256-prog16",
     .geometry = {.sector_size_bytes = 256U,
                  .sector_count = 8U,
                  .read_unit_bytes = 16U,
                  .program_unit_bytes = 16U}},
    {.name = "16x4096-prog1",
     .geometry = {.sector_size_bytes = 4096U,
                  .sector_count = 16U,
                  .read_unit_bytes = 1U,
                  .program_unit_bytes = 1U}},
};

/* Returns the geometry named by `geometry_name`, or NULL when no geometry has that name. */
static const struct fsim_geometry *find_geometry(const char *geometry_name)
{
    for (size_t index = 0U; index < sizeof(geometry_choices) / sizeof(geometry_choices[0]);
         ++index) {
        if (strcmp(geometry_choices[index].name, geometry_name) == 0) {
            return &geometry_choices[index].geometry;
        }
    }
    return NULL;
}

/* Returns the target named by `library_name`, or NULL when no target has that name. */
static const struct scan_target *find_target(const char *library_name)
{
    if (strcmp(library_name, "littlefs") == 0) {
        return littlefs_scan_target();
    }
    if (strcmp(library_name, "flashdb") == 0) {
        return flashdb_scan_target();
    }
    if (strcmp(library_name, "spiffs") == 0) {
        return spiffs_scan_target();
    }
    return NULL;
}

/* Writes a diagnostic to standard error. When the text cannot be written, the failure is reported
 * with perror, which needs no further output. The caller's exit status is unaffected either way. */
static void diagnose(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    if (vfprintf(stderr, format, arguments) < 0) {
        perror("could not write a diagnostic");
    }
    va_end(arguments);
}

int main(int argc, char **argv)
{
    if (argc != 5) {
        diagnose("Usage: %s <library> <geometry> <output.jsonl> <seed>\n", argv[0]);
        return EXIT_FAILURE;
    }

    const struct scan_target *target = find_target(argv[1]);
    const struct fsim_geometry *geometry = find_geometry(argv[2]);
    if (target == NULL || geometry == NULL) {
        diagnose("Unknown library or geometry: %s %s\n", argv[1], argv[2]);
        return EXIT_FAILURE;
    }

    uint64_t seed = 0U;
    if (!parse_seed(argv[4], &seed)) {
        diagnose("Invalid seed: %s\n", argv[4]);
        return EXIT_FAILURE;
    }

    FILE *output = fopen(argv[3], "wb");
    if (output == NULL) {
        perror("Could not open scan output");
        return EXIT_FAILURE;
    }
    const struct scan_config config = {.flash_geometry = *geometry, .workload_seed = seed};
    struct scan_summary summary = {0};
    const enum scan_status status = scan_run_campaign(target, &config, output, &summary);
    const int flush_status = fflush(output);
    const int close_status = fclose(output);
    if (status != SCAN_STATUS_OK || flush_status != 0 || close_status != 0) {
        diagnose("Scan failed (status=%d, flush=%d, close=%d)\n", status, flush_status,
                 close_status);
        return EXIT_FAILURE;
    }
    if (!print_summary(&summary)) {
        return EXIT_FAILURE;
    }
    return summary.violation_count == 0U ? EXIT_SUCCESS : EXIT_FAILURE;
}
