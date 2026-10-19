#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <littlefs_kv/scan_target.h>
#include <scan/scan.h>
#include <scan/target.h>

static int parse_seed(const char *text, uint64_t *seed_out)
{
    char *end = NULL;
    if (text[0] == '-') {
        return 0;
    }
    errno = 0;
    const uintmax_t value = strtoumax(text, &end, 0);
    if (errno != 0 || end == text || *end != '\0' || value > UINT64_MAX) {
        return 0;
    }
    *seed_out = (uint64_t)value;
    return 1;
}

static void print_summary(const struct scan_summary *summary)
{
    (void)printf("records=%" PRIu64 " violations=%" PRIu64 " skipped=%" PRIu64 "\n",
                 summary->record_count, summary->violation_count, summary->skipped_target_count);
    (void)printf("clean_cut=%" PRIu64 " torn_program=%" PRIu64 " torn_erase=%" PRIu64
                 " weak_sector=%" PRIu64 " nested_recovery=%" PRIu64
                 " operations_per_update=%" PRIu64 "\n",
                 summary->clean_cut_cases, summary->torn_program_cases, summary->torn_erase_cases,
                 summary->weak_sector_cases, summary->nested_recovery_cases,
                 summary->flash_operations_per_update);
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
};

static int same_geometry(const struct fsim_geometry *left, const struct fsim_geometry *right)
{
    return left->sector_size_bytes == right->sector_size_bytes &&
           left->sector_count == right->sector_count &&
           left->read_unit_bytes == right->read_unit_bytes &&
           left->program_unit_bytes == right->program_unit_bytes;
}

/* Returns the target named by `library` when `geometry_name` names the geometry it runs on. */
static const struct scan_target *select_target(const char *library, const char *geometry_name)
{
    const struct scan_target *target = NULL;
    if (strcmp(library, "littlefs") == 0) {
        target = lfs_kv_scan_target();
    }
    for (size_t index = 0U;
         target != NULL && index < sizeof(geometry_choices) / sizeof(geometry_choices[0]);
         ++index) {
        if (strcmp(geometry_choices[index].name, geometry_name) == 0 &&
            same_geometry(&geometry_choices[index].geometry, &target->flash_geometry)) {
            return target;
        }
    }
    return NULL;
}

int main(int argc, char **argv)
{
    if (argc != 5) {
        (void)fprintf(stderr, "Usage: %s <library> <geometry> <output.jsonl> <seed>\n", argv[0]);
        return EXIT_FAILURE;
    }

    const struct scan_target *target = select_target(argv[1], argv[2]);
    if (target == NULL) {
        (void)fprintf(stderr, "Unsupported library or geometry: %s %s\n", argv[1], argv[2]);
        return EXIT_FAILURE;
    }

    uint64_t seed = 0U;
    if (!parse_seed(argv[4], &seed)) {
        (void)fprintf(stderr, "Invalid seed: %s\n", argv[4]);
        return EXIT_FAILURE;
    }

    FILE *output = fopen(argv[3], "wb");
    if (output == NULL) {
        perror("Could not open scan output");
        return EXIT_FAILURE;
    }
    struct scan_summary summary = {0};
    const enum scan_status status = scan_run_campaign(target, output, seed, &summary);
    const int flush_status = fflush(output);
    const int close_status = fclose(output);
    if (status != SCAN_STATUS_OK || flush_status != 0 || close_status != 0) {
        (void)fprintf(stderr, "Scan failed (status=%d, flush=%d, close=%d)\n", status, flush_status,
                      close_status);
        return EXIT_FAILURE;
    }
    print_summary(&summary);
    return summary.violation_count == 0U ? EXIT_SUCCESS : EXIT_FAILURE;
}
