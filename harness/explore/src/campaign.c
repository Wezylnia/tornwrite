#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <explore/explore.h>
#include <explore/record.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>

/* Adds the totals of one case to the campaign summary. */
static void explore_add_case(struct explore_summary *summary,
                             const struct explore_case_result *result)
{
    ++summary->record_count;
    summary->run_count += result->run_count;
    summary->pruned_run_count += result->pruned_run_count;
    summary->violating_run_count += result->violating_run_count;
}

/* Explores one program operation under the preload plan `plan` and writes its record. */
static enum scan_status explore_write_case(const struct scan_target *target,
                                           const struct scan_config *config,
                                           const struct scan_preload_plan *plan,
                                           uint64_t cut_operation_index,
                                           const struct explore_limits *limits, FILE *stream,
                                           struct explore_summary *summary)
{
    struct explore_case_result result = {0};
    enum scan_status status =
        explore_case_watched(target, config, plan, cut_operation_index, limits, NULL, &result);
    if (status == SCAN_STATUS_OK) {
        const struct explore_record record = {
            .library = target->name,
            .workload_seed = config->workload_seed,
            .cut_operation_index = cut_operation_index,
            .limits = *limits,
            .retry_interrupted_update = config->retry_interrupted_update,
            .preload_before_update = config->preload_before_update,
            .choose_completed_units = config->choose_completed_units,
            .resident_keys = config->resident_keys,
            .preload_collection = config->preload_collection,
            .result = &result,
        };
        status = explore_record_write(stream, &record);
    }
    if (status == SCAN_STATUS_OK) {
        explore_add_case(summary, &result);
    }
    explore_case_result_destroy(&result);
    return status;
}

enum scan_status explore_run_campaign(const struct scan_target *target,
                                      const struct scan_config *config,
                                      const struct explore_limits *limits, FILE *stream,
                                      struct explore_summary *summary_out)
{
    if (target == NULL || config == NULL || limits == NULL || stream == NULL ||
        summary_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *summary_out = (struct explore_summary){0};
    struct scan_preload_plan plan = {false, 0U};
    enum scan_status status = scan_plan_preload(target, config, &plan);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    if (!plan.reached) {
        summary_out->preload_not_reached = true;
        return SCAN_STATUS_OK;
    }
    uint64_t *indices = NULL;
    size_t count = 0U;
    status = scan_list_program_targets_planned(target, config, &plan, &indices, &count);
    for (size_t index = 0U; status == SCAN_STATUS_OK && index < count; ++index) {
        status =
            explore_write_case(target, config, &plan, indices[index], limits, stream, summary_out);
    }
    free(indices);
    return status;
}
