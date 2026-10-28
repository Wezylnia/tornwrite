#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include <scan/degradation_campaign.h>

/* Runs the degradation case of one program operation with each read value, in order, and writes a
 * record for each run. */
static enum scan_status scan_degradation_cut(const struct scan_target *target,
                                             const struct scan_config *config,
                                             const struct scan_preload_plan *plan,
                                             uint64_t cut_operation_index, FILE *stream,
                                             struct scan_degradation_summary *summary)
{
    for (uint32_t read_value = 0U; read_value < SCAN_DEGRADATION_READ_VALUE_COUNT; ++read_value) {
        struct scan_deferred_result result = {0};
        enum scan_status status = scan_run_degradation_case(
            target, config, plan, cut_operation_index, read_value, &result);
        if (status != SCAN_STATUS_OK) {
            return status;
        }
        const struct scan_degradation_record record = {
            .library = target->name,
            .workload_seed = config->workload_seed,
            .cut_operation_index = cut_operation_index,
            .read_value = read_value,
            .retry_interrupted_update = config->retry_interrupted_update,
            .preload_before_update = config->preload_before_update,
            .result = &result};
        status = scan_degradation_record_write(stream, &record);
        if (status != SCAN_STATUS_OK) {
            return status;
        }
        ++summary->record_count;
        if (result.violation_rule != NULL) {
            ++summary->violation_count;
        }
    }
    return SCAN_STATUS_OK;
}

enum scan_status scan_run_degradation_campaign(const struct scan_target *target,
                                               const struct scan_config *config, FILE *stream,
                                               struct scan_degradation_summary *summary_out)
{
    if (summary_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *summary_out = (struct scan_degradation_summary){0};
    if (target == NULL || config == NULL || stream == NULL || config->choose_completed_units) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }

    struct scan_preload_plan plan = {false, 0U};
    enum scan_status status = scan_plan_preload(target, config, &plan);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    if (!plan.reached) {
        summary_out->preload_not_reached = true;
        return SCAN_STATUS_OK;
    }

    uint64_t *cut_indices = NULL;
    size_t cut_count = 0U;
    status = scan_list_program_targets_planned(target, config, &plan, &cut_indices, &cut_count);
    for (size_t index = 0U; status == SCAN_STATUS_OK && index < cut_count; ++index) {
        status =
            scan_degradation_cut(target, config, &plan, cut_indices[index], stream, summary_out);
    }
    free(cut_indices);
    return status;
}
