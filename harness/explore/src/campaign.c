#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <explore/explore.h>
#include <explore/record.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>

#include "progress.h"

/* Adds the totals of one case to the campaign summary. */
static void explore_add_case(struct explore_summary *summary,
                             const struct explore_case_result *result)
{
    ++summary->record_count;
    summary->run_count += result->run_count;
    summary->pruned_run_count += result->pruned_run_count;
    summary->violating_run_count += result->violating_run_count;
}

/* Writes the record of a case to `stream` and flushes the stream, so that the file holds the record
 * when the case has ended. */
static enum scan_status explore_write_record(const struct scan_target *target,
                                             const struct scan_config *config,
                                             uint64_t cut_operation_index, bool erase_cut,
                                             const struct explore_limits *limits,
                                             const struct explore_case_result *result, FILE *stream)
{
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
        .result = result,
    };
    const enum scan_status status = explore_record_write(stream, &record);
    if (status == SCAN_STATUS_OK && fflush(stream) != 0) {
        return SCAN_STATUS_IO_ERROR;
    }
    return status;
}

/* Explores one cut under the preload plan `plan` and writes its record. The cut is an erase when
 * `erase_cut` is set, and a torn program otherwise. A case that reports progress to `where` also
 * reports its end after the record. */
static enum scan_status explore_write_case(const struct scan_target *target,
                                           const struct scan_config *config,
                                           const struct scan_preload_plan *plan,
                                           uint64_t cut_operation_index, bool erase_cut,
                                           const struct explore_limits *limits,
                                           const struct explore_case_progress *where, FILE *stream,
                                           struct explore_summary *summary)
{
    struct explore_case_result result = {0};
    enum scan_status status = explore_case_reporting(target, config, plan, cut_operation_index,
                                                     limits, erase_cut, where, &result);
    if (status == SCAN_STATUS_OK) {
        status = explore_write_record(target, config, cut_operation_index, erase_cut, limits,
                                      &result, stream);
    }
    if (status == SCAN_STATUS_OK && where != NULL) {
        status = explore_report_case_end(where, result.run_count, result.violating_run_count);
    }
    if (status == SCAN_STATUS_OK) {
        explore_add_case(summary, &result);
    }
    explore_case_result_destroy(&result);
    return status;
}

/* Explores every program operation, or every erase operation when `erase_cut` is set, in order
 * under the preload plan `plan`, and writes one record per case. The campaign reports to
 * `reporting` when that is not NULL. The caller checks the arguments and clears `summary_out`. */
static enum scan_status explore_run_cuts(const struct scan_target *target,
                                         const struct scan_config *config,
                                         const struct scan_preload_plan *plan,
                                         const struct explore_limits *limits, bool erase_cut,
                                         const struct explore_reporting *reporting, FILE *stream,
                                         struct explore_summary *summary_out)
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
        const struct explore_case_progress where = {reporting, (uint64_t)index + 1U,
                                                    (uint64_t)count, indices[index],
                                                    summary_out->run_count};
        status = explore_write_case(target, config, plan, indices[index], erase_cut, limits,
                                    reporting == NULL ? NULL : &where, stream, summary_out);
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

/* Returns true when `progress` is NULL, or has a stream or a status path, a status path that is not
 * empty, and an interval of at least one run. */
static bool explore_progress_is_valid(const struct explore_progress *progress)
{
    return progress == NULL ||
           ((progress->stream != NULL || progress->status_path != NULL) &&
            (progress->status_path == NULL || progress->status_path[0] != '\0') &&
            progress->interval_runs > 0U);
}

enum scan_status explore_run_campaign_with_progress(
    const struct scan_target *target, const struct scan_config *config,
    const struct scan_preload_plan *plan, const struct explore_limits *limits, bool erase_cut,
    const struct explore_progress *progress, FILE *stream, struct explore_summary *summary_out)
{
    if (!explore_campaign_arguments_are_set(target, config, limits, stream, summary_out) ||
        !explore_progress_is_valid(progress)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *summary_out = (struct explore_summary){0};
    struct scan_preload_plan searched = {false, 0U};
    if (plan == NULL) {
        const enum scan_status status = scan_plan_preload(target, config, &searched);
        if (status != SCAN_STATUS_OK) {
            return status;
        }
        plan = &searched;
    }
    struct explore_reporting reporting = {NULL, NULL};
    enum scan_status status = explore_reporting_begin(progress, &reporting);
    if (status == SCAN_STATUS_OK) {
        status = explore_run_cuts(target, config, plan, limits, erase_cut,
                                  progress == NULL ? NULL : &reporting, stream, summary_out);
    }
    explore_reporting_end(&reporting);
    return status;
}

enum scan_status explore_run_campaign(const struct scan_target *target,
                                      const struct scan_config *config,
                                      const struct explore_limits *limits, FILE *stream,
                                      struct explore_summary *summary_out)
{
    return explore_run_campaign_with_progress(target, config, NULL, limits, false, NULL, stream,
                                              summary_out);
}

enum scan_status explore_run_erase_campaign(const struct scan_target *target,
                                            const struct scan_config *config,
                                            const struct explore_limits *limits, FILE *stream,
                                            struct explore_summary *summary_out)
{
    return explore_run_campaign_with_progress(target, config, NULL, limits, true, NULL, stream,
                                              summary_out);
}

enum scan_status explore_run_campaign_with_plan(const struct scan_target *target,
                                                const struct scan_config *config,
                                                const struct scan_preload_plan *plan,
                                                const struct explore_limits *limits, FILE *stream,
                                                struct explore_summary *summary_out)
{
    if (plan == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    return explore_run_campaign_with_progress(target, config, plan, limits, false, NULL, stream,
                                              summary_out);
}

enum scan_status explore_run_erase_campaign_with_plan(const struct scan_target *target,
                                                      const struct scan_config *config,
                                                      const struct scan_preload_plan *plan,
                                                      const struct explore_limits *limits,
                                                      FILE *stream,
                                                      struct explore_summary *summary_out)
{
    if (plan == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    return explore_run_campaign_with_progress(target, config, plan, limits, true, NULL, stream,
                                              summary_out);
}
