#include <stdbool.h>
#include <stddef.h>

#include <choice/choice.h>
#include <scan/degradation_case.h>

/* The table of the bound-table driver: the entry i answers every draw with the bound i + 1. The
 * draw of the state of a deferred byte has the bound 3, and the state numbered 2 in
 * docs/fault-model.md is unstable. The draw of the value of a read has the bound 2. The bound 1 has
 * no draw, and its entry is 0. */
enum {
    SCAN_DEGRADATION_TABLE_ENTRIES = 3,
    SCAN_DEGRADATION_VALUE_ENTRY = 1,
    SCAN_DEGRADATION_STATE_ENTRY = 2
};
#define SCAN_DEGRADATION_UNSTABLE_STATE 2U

/* The checkpoint of a degradation run only asks the run to settle, and lets it go on. */
static bool scan_degradation_continue(void *context, uint64_t flash_digest,
                                      uint64_t first_values_digest, const uint8_t *value,
                                      size_t value_length, bool present)
{
    (void)context;
    (void)flash_digest;
    (void)first_values_digest;
    (void)value;
    (void)value_length;
    (void)present;
    return true;
}

enum scan_status scan_run_degradation_case(const struct scan_target *target,
                                           const struct scan_config *config,
                                           const struct scan_preload_plan *plan,
                                           uint64_t cut_operation_index, uint32_t read_value,
                                           struct scan_deferred_result *result_out)
{
    if (result_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *result_out = (struct scan_deferred_result){0};
    if (config == NULL || read_value >= SCAN_DEGRADATION_READ_VALUE_COUNT ||
        config->choose_completed_units) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }

    uint32_t table[SCAN_DEGRADATION_TABLE_ENTRIES] = {0U};
    table[SCAN_DEGRADATION_VALUE_ENTRY] = read_value;
    table[SCAN_DEGRADATION_STATE_ENTRY] = SCAN_DEGRADATION_UNSTABLE_STATE;
    struct choice_driver *choices = NULL;
    if (choice_create_by_bound(table, SCAN_DEGRADATION_TABLE_ENTRIES, &choices) !=
        CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    const struct scan_checkpoint checkpoint = {.continue_case = scan_degradation_continue,
                                               .settle_read_unstable_bytes = true};
    const enum scan_status status = scan_run_deferred_case_planned(
        target, config, plan, cut_operation_index, 0U, choices, &checkpoint, result_out);
    choice_driver_destroy(choices);
    return status;
}
