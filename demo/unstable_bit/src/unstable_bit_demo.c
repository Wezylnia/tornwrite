/* The unstable-bit demo. The same workload and fault model are run on FlashDB and on the flashkv
 * engine: the default campaign of the scan for seed 0x20261018 and the 16x4096-prog1 geometry,
 * which covers every cut of each update, with torn programs drawn from the seeded choices. The
 * program prints the violating records of FlashDB, the counts of both targets, and the replay in
 * detail of the FlashDB torn program at cut 156 with its recorded choice sequence. Its counts cover
 * only the cuts of that workload; they are not a proof for every state. */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <flashdb_kv/scan_target.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unstable_bit/unstable_bit_compare.h>

#define UNSTABLE_BIT_DEMO_FLASHDB_CUT_OPERATION_INDEX 156U

static const struct scan_config demo_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

static const uint32_t demo_choices[] = {0U, 2U, 0U, 1U, 1U, 0U, 0U};

/* Returns the position after key in record, or NULL when the key is absent. */
static const char *field_start(const char *record, const char *key)
{
    const char *found = strstr(record, key);
    return found == NULL ? NULL : found + strlen(key);
}

/* Prints one violating FlashDB record as its cut, its fault model and its violation rule. */
static void print_violation(const char *record)
{
    const char *cut = field_start(record, "\"cut_operation_index\":");
    const char *model = field_start(record, "\"fault_model\":\"");
    const char *rule = field_start(record, "\"violation_rule\":\"");
    if (cut == NULL || model == NULL || rule == NULL) {
        printf("flashdb violation: unreadable record\n");
        return;
    }
    printf("flashdb violation: cut %llu %.*s %.*s\n", strtoull(cut, NULL, 10),
           (int)strcspn(model, "\""), model, (int)strcspn(rule, "\""), rule);
}

/* Prints one replay outcome on one line: the target, the cut, whether it triggered, and the rule
 * and details of the violation, or "none" when the recovered state is complete. */
static void print_outcome(const char *target, uint64_t cut_operation_index,
                          const struct scan_replay_result *result)
{
    const char *rule = result->violation_rule != NULL ? result->violation_rule : "none";
    printf("%s cut %llu: cut_triggered=%d violation_rule=%s details=%s\n", target,
           (unsigned long long)cut_operation_index, result->cut_triggered ? 1 : 0, rule,
           result->details);
}

int main(void)
{
    static struct unstable_bit_comparison comparison;
    struct scan_replay_result replay = {0};

    if (unstable_bit_compare(&demo_config, &comparison) != UNSTABLE_BIT_STATUS_OK) {
        /* The exit status reports the failure, so the message is best effort. */
        (void)fprintf(stderr, "the campaigns of the comparison failed\n");
        return 1;
    }
    printf("seed 0x20261018, geometry 16x4096-prog1, default campaign of each target\n");
    printf("flashdb: %llu records, %llu violations\n",
           (unsigned long long)comparison.flashdb.record_count,
           (unsigned long long)comparison.flashdb.violation_count);
    for (size_t index = 0U; index < comparison.flashdb.kept_record_count; ++index) {
        print_violation(comparison.flashdb.kept_records[index]);
    }
    printf("flashkv: %llu records, %llu violations\n",
           (unsigned long long)comparison.engine.record_count,
           (unsigned long long)comparison.engine.violation_count);
    if (scan_replay_case(flashdb_scan_target(), &demo_config, SCAN_FAULT_TORN_PROGRAM,
                         UNSTABLE_BIT_DEMO_FLASHDB_CUT_OPERATION_INDEX, demo_choices,
                         sizeof(demo_choices) / sizeof(demo_choices[0]),
                         &replay) != SCAN_STATUS_OK) {
        return 1;
    }
    print_outcome("flashdb", UNSTABLE_BIT_DEMO_FLASHDB_CUT_OPERATION_INDEX, &replay);
    return 0;
}
