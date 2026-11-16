#include <stdbool.h>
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

/* Explores one cut under the preload plan `plan` and writes its record. The cut is an erase when
 * `erase_cut` is set, and a torn program otherwise. */
static enum scan_status explore_write_case(const struct scan_target *target,
                                           const struct scan_config *config,
                                           const struct scan_preload_plan *plan,
                                           uint64_t cut_operation_index, bool erase_cut,
                                           const struct explore_limits *limits, FILE *stream,
                                           struct explore_summary *summary)
{
    struct explore_case_result result = {0};
    enum scan_status status =
        erase_cut ? explore_erase_case_watched(target, config, plan, cut_operation_index, limits,
                                               NULL, &result)
                  : explore_case_watched(target, config, plan, cut_operation_index, limits, NULL,
                                         &result);
    if (status == SCAN_STATUS_OK) {
        const struct explore_record record = {
            .library = target->name,
            .workload_seed = config->workload_seed,
            .cut_operation_index = cut_operation_index,
            .cut_kind = erase_cut ? EXPLORE_CUT_ERASE : EXPLORE_CUT_PROGRAM,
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

/* Explores every program operation, or every erase operation when `erase_cut` is set, in order
 * under the preload plan `plan`, and writes one record per case. The caller checks the arguments
 * and clears `summary_out`. */
static enum scan_status explore_run_cuts(const struct scan_target *target,
                                         const struct scan_config *config,
                                         const struct scan_preload_plan *plan,
                                         const struct explore_limits *limits, bool erase_cut,
                                         FILE *stream, struct explore_summary *summary_out)
{
    if (!plan->reached) {
        summary_out->preload_not_reached = true;
        return SCAN_STATUS_OK;
    }
    uint64_t *indices = NULL;
    size_t count = 0U;
    enum scan_status status =
        erase_cut ? scan_list_erase_targets(target, config, &indices, &count)
                  : scan_list_program_targets_planned(target, config, plan, &indices, &count);
    for (size_t index = 0U; status == SCAN_STATUS_OK && index < count; ++index) {
        status = explore_write_case(target, config, plan, indices[index], erase_cut, limits, stream,
                                    summary_out);
    }
    free(indices);
    return status;
}

/* Returns true when none of the campaign's pointer arguments is NULL. */
static bool explore_campaign_arguments_are_set(const struct scan_target *target,
                                               const struct scan_config *config,
                                               const struct explore_limits *limits,
                                               const FILE *stream,
                                               const struct explore_summary *summary_out)
{
    return target != NULL && config != NULL && limits != NULL && stream != NULL &&
           summary_out != NULL;
}

/* Explores like explore_run_cuts, with the plan that scan_plan_preload searches for `config`. */
static enum scan_status explore_run_searched(const struct scan_target *target,
                                             const struct scan_config *config,
                                             const struct explore_limits *limits, bool erase_cut,
                                             FILE *stream, struct explore_summary *summary_out)
{
    if (!explore_campaign_arguments_are_set(target, config, limits, stream, summary_out)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *summary_out = (struct explore_summary){0};
    struct scan_preload_plan plan = {false, 0U};
    const enum scan_status status = scan_plan_preload(target, config, &plan);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    return explore_run_cuts(target, config, &plan, limits, erase_cut, stream, summary_out);
}

enum scan_status explore_run_campaign(const struct scan_target *target,
                                      const struct scan_config *config,
                                      const struct explore_limits *limits, FILE *stream,
                                      struct explore_summary *summary_out)
{
    return explore_run_searched(target, config, limits, false, stream, summary_out);
}

enum scan_status explore_run_erase_campaign(const struct scan_target *target,
                                            const struct scan_config *config,
                                            const struct explore_limits *limits, FILE *stream,
                                            struct explore_summary *summary_out)
{
    return explore_run_searched(target, config, limits, true, stream, summary_out);
}

enum scan_status explore_run_campaign_with_plan(const struct scan_target *target,
                                                const struct scan_config *config,
                                                const struct scan_preload_plan *plan,
                                                const struct explore_limits *limits, FILE *stream,
                                                struct explore_summary *summary_out)
{
    if (plan == NULL ||
        !explore_campaign_arguments_are_set(target, config, limits, stream, summary_out)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *summary_out = (struct explore_summary){0};
    return explore_run_cuts(target, config, plan, limits, false, stream, summary_out);
}

enum scan_status explore_run_erase_campaign_with_plan(const struct scan_target *target,
                                                      const struct scan_config *config,
                                                      const struct scan_preload_plan *plan,
                                                      const struct explore_limits *limits,
                                                      FILE *stream,
                                                      struct explore_summary *summary_out)
{
    if (plan == NULL ||
        !explore_campaign_arguments_are_set(target, config, limits, stream, summary_out)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *summary_out = (struct explore_summary){0};
    return explore_run_cuts(target, config, plan, limits, true, stream, summary_out);
}
