#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <scan/scan.h>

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

int main(int argc, char **argv)
{
    if (argc != 3) {
        (void)fprintf(stderr, "Usage: %s <output.jsonl> <seed>\n", argv[0]);
        return EXIT_FAILURE;
    }

    uint64_t seed = 0U;
    if (!parse_seed(argv[2], &seed)) {
        (void)fprintf(stderr, "Invalid seed: %s\n", argv[2]);
        return EXIT_FAILURE;
    }

    FILE *output = fopen(argv[1], "wb");
    if (output == NULL) {
        perror("Could not open scan output");
        return EXIT_FAILURE;
    }
    struct scan_summary summary = {0};
    const enum scan_status status = scan_run_littlefs_campaign(output, seed, &summary);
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
