/* The unstable-bit demo. A torn program that leaves one unstable bit is replayed on the FlashDB
 * target and on the flashkv engine target, with the same seed, geometry and choice sequence. The
 * FlashDB replay is the recorded case of the scan at its cut. The engine's operation at that cut is
 * not a program, so the engine is replayed at the first program operation of its own update
 * instead. The program prints both outcomes; it does not decide whether the engine survived. */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <flashdb_kv/scan_target.h>
#include <flashkv_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>

#define UNSTABLE_BIT_DEMO_FLASHDB_CUT_OPERATION_INDEX 156U

static const struct scan_config demo_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

static const uint32_t demo_choices[] = {0U, 2U, 0U, 1U, 1U, 0U, 0U};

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
    struct scan_replay_result flashdb_result = {0};
    struct scan_replay_result engine_result = {0};
    uint64_t *program_indices = NULL;
    size_t program_count = 0U;
    const size_t choice_count = sizeof(demo_choices) / sizeof(demo_choices[0]);

    if (scan_replay_case(flashdb_scan_target(), &demo_config, SCAN_FAULT_TORN_PROGRAM,
                         UNSTABLE_BIT_DEMO_FLASHDB_CUT_OPERATION_INDEX, demo_choices, choice_count,
                         &flashdb_result) != SCAN_STATUS_OK) {
        return 1;
    }
    if (scan_list_program_targets(flashkv_scan_target(), &demo_config, &program_indices,
                                  &program_count) != SCAN_STATUS_OK ||
        program_count == 0U) {
        free(program_indices);
        return 1;
    }
    const uint64_t engine_cut_operation_index = program_indices[0];
    const enum scan_status engine_status =
        scan_replay_case(flashkv_scan_target(), &demo_config, SCAN_FAULT_TORN_PROGRAM,
                         engine_cut_operation_index, demo_choices, choice_count, &engine_result);
    free(program_indices);
    if (engine_status != SCAN_STATUS_OK) {
        return 1;
    }
    print_outcome("flashdb", UNSTABLE_BIT_DEMO_FLASHDB_CUT_OPERATION_INDEX, &flashdb_result);
    print_outcome("flashkv", engine_cut_operation_index, &engine_result);
    return 0;
}
