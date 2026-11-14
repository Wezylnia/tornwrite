#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <double_read/double_read.h>
#include <double_read/record.h>
#include <double_read_scan/campaign.h>
#include <explore/explore.h>
#include <explore/record.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>

#include "run_log.h"
#include "site_table.h"

/* The number of outcomes that a case keeps after its first growth. */
#define CAMPAIGN_FIRST_OUTCOME_CAPACITY 16U

/* The outcome of one run of a case, kept until the records of the case are written: its number,
 * whether it was pruned, the rule it violated or NULL, and the site numbers of its events, which
 * the outcome owns. */
struct campaign_run_outcome {
    uint64_t run_number;
    bool pruned;
    const char *violation_rule;
    uint64_t *site_numbers;
    size_t site_count;
};

/* The outcomes of the runs of a case, in the order of the runs. */
struct campaign_run_outcomes {
    struct campaign_run_outcome *entries;
    size_t count;
    size_t capacity;
};

/* The checker of the current run of one case, the sites of the case runs so far, the outcomes of
 * those runs when they are kept, the outcome that the watch reported for the current run, and the
 * first failure of any of them. */
struct campaign_case {
    struct double_read_scan_log log;
    struct double_read_scan_site_table sites;
    struct campaign_run_outcomes outcomes;
    bool keep_outcomes;
    uint64_t cut_operation_index;
    uint64_t pending_run_number;
    bool pending_pruned;
    const char *pending_rule;
    enum double_read_status failure;
};

/* Stores the outcome that the watch reports for the run that ends next. */
static void record_outcome(void *context, uint64_t run_number, bool pruned,
                           const char *violation_rule)
{
    struct campaign_case *campaign_case = context;

    campaign_case->pending_run_number = run_number;
    campaign_case->pending_pruned = pruned;
    campaign_case->pending_rule = violation_rule;
}

/* Frees the site numbers of the outcomes and the outcomes, which is then zeroed. */
static void release_outcomes(struct campaign_run_outcomes *outcomes)
{
    for (size_t index = 0U; index < outcomes->count; ++index) {
        free(outcomes->entries[index].site_numbers);
    }
    free(outcomes->entries);
    *outcomes = (struct campaign_run_outcomes){NULL, 0U, 0U};
}

/* Makes room for one more outcome. Returns false when the outcomes cannot grow. */
static bool reserve_outcome(struct campaign_run_outcomes *outcomes)
{
    if (outcomes->count < outcomes->capacity) {
        return true;
    }
    size_t capacity = CAMPAIGN_FIRST_OUTCOME_CAPACITY;
    if (outcomes->capacity != 0U) {
        if (outcomes->capacity > SIZE_MAX / 2U / sizeof(*outcomes->entries)) {
            return false;
        }
        capacity = outcomes->capacity * 2U;
    }
    struct campaign_run_outcome *entries = realloc(outcomes->entries, capacity * sizeof(*entries));
    if (entries == NULL) {
        return false;
    }
    outcomes->entries = entries;
    outcomes->capacity = capacity;
    return true;
}

/* Appends the outcome of the run that ended last, with the site numbers of its events, to the
 * outcomes of the case. Returns NO_MEMORY when the outcome cannot be stored. */
static enum double_read_status keep_run_outcome(struct campaign_case *campaign_case)
{
    uint64_t *site_numbers = NULL;
    size_t site_count = 0U;
    enum double_read_status status = double_read_scan_sites_numbers_of_run(
        &campaign_case->sites, &campaign_case->log, &site_numbers, &site_count);
    if (status == DOUBLE_READ_STATUS_OK && !reserve_outcome(&campaign_case->outcomes)) {
        status = DOUBLE_READ_STATUS_NO_MEMORY;
    }
    if (status != DOUBLE_READ_STATUS_OK) {
        free(site_numbers);
        return status;
    }
    struct campaign_run_outcome *outcome =
        &campaign_case->outcomes.entries[campaign_case->outcomes.count];
    outcome->run_number = campaign_case->pending_run_number;
    outcome->pruned = campaign_case->pending_pruned;
    outcome->violation_rule = campaign_case->pending_rule;
    outcome->site_numbers = site_numbers;
    outcome->site_count = site_count;
    ++campaign_case->outcomes.count;
    return DOUBLE_READ_STATUS_OK;
}

/* Writes one double_read_run_result record per kept outcome, in the order of the runs, for the case
 * of `run`. */
static enum double_read_status write_run_outcomes(const struct campaign_run_outcomes *outcomes,
                                                  const struct double_read_run *run, FILE *stream)
{
    for (size_t index = 0U; index < outcomes->count; ++index) {
        const struct campaign_run_outcome *outcome = &outcomes->entries[index];
        const struct double_read_run_result result = {.run_number = outcome->run_number,
                                                      .pruned = outcome->pruned,
                                                      .violation_rule = outcome->violation_rule,
                                                      .site_numbers = outcome->site_numbers,
                                                      .site_count = outcome->site_count};
        const enum double_read_status status = double_read_write_run_result(stream, run, &result);
        if (status != DOUBLE_READ_STATUS_OK) {
            return status;
        }
    }
    return DOUBLE_READ_STATUS_OK;
}

/* Tells whether `list` holds `value` among its `count` values. */
static bool list_contains(const uint64_t *list, size_t count, uint64_t value)
{
    for (size_t index = 0U; index < count; ++index) {
        if (list[index] == value) {
            return true;
        }
    }
    return false;
}

/* Starts the checker of a run. A failure stops the exploration. */
static enum scan_status begin_run(void *context, uint64_t run_number)
{
    struct campaign_case *campaign_case = context;

    (void)run_number;
    campaign_case->failure =
        double_read_scan_log_start(&campaign_case->log, campaign_case->cut_operation_index);
    return campaign_case->failure == DOUBLE_READ_STATUS_OK ? SCAN_STATUS_OK
                                                           : SCAN_STATUS_DEVICE_ERROR;
}

/* Adds the events of a run to the sites of the case. A failure of the run's checker, or of the
 * sites, stops the exploration. */
static enum scan_status end_run(void *context, uint64_t run_number, const uint32_t *choices,
                                size_t choice_count)
{
    struct campaign_case *campaign_case = context;

    campaign_case->failure = campaign_case->log.status;
    if (campaign_case->failure == DOUBLE_READ_STATUS_OK) {
        campaign_case->failure = double_read_scan_sites_add_run(
            &campaign_case->sites, &campaign_case->log, run_number, choices, choice_count);
    }
    if (campaign_case->failure == DOUBLE_READ_STATUS_OK && campaign_case->keep_outcomes) {
        campaign_case->failure = keep_run_outcome(campaign_case);
    }
    return campaign_case->failure == DOUBLE_READ_STATUS_OK ? SCAN_STATUS_OK
                                                           : SCAN_STATUS_DEVICE_ERROR;
}

/* Writes the explore_result record of the case, then its double_read_site records. */
static enum double_read_status write_case(const struct scan_target *target,
                                          const struct scan_config *config,
                                          const struct explore_limits *limits,
                                          const struct campaign_case *campaign_case,
                                          const struct explore_case_result *result, FILE *stream)
{
    const struct explore_record record = {
        .library = target->name,
        .workload_seed = config->workload_seed,
        .cut_operation_index = campaign_case->cut_operation_index,
        .limits = *limits,
        .retry_interrupted_update = config->retry_interrupted_update,
        .preload_before_update = config->preload_before_update,
        .choose_completed_units = config->choose_completed_units,
        .resident_keys = config->resident_keys,
        .preload_collection = config->preload_collection,
        .result = result,
    };
    const enum scan_status written = explore_record_write(stream, &record);
    if (written != SCAN_STATUS_OK) {
        return double_read_scan_status_from_scan(written);
    }
    const struct double_read_run run = {target->name,
                                        config->workload_seed,
                                        campaign_case->cut_operation_index,
                                        limits->max_value_changes,
                                        config->retry_interrupted_update,
                                        config->preload_before_update,
                                        config->choose_completed_units,
                                        NULL,
                                        0U};
    const enum double_read_status sites_written =
        double_read_scan_sites_write(&campaign_case->sites, stream, &run);
    if (sites_written != DOUBLE_READ_STATUS_OK) {
        return sites_written;
    }
    return write_run_outcomes(&campaign_case->outcomes, &run, stream);
}

/* Adds the totals of one case and of its sites to the campaign summary. */
static void add_case(struct double_read_scan_summary *summary,
                     const struct explore_case_result *result,
                     const struct double_read_scan_site_table *sites)
{
    ++summary->record_count;
    summary->run_count += result->run_count;
    summary->pruned_run_count += result->pruned_run_count;
    summary->violating_run_count += result->violating_run_count;
    summary->site_count += sites->count;
    for (size_t index = 0U; index < sites->count; ++index) {
        const struct double_read_site *site = &sites->sites[index].site;
        summary->events[(size_t)site->kind] += site->event_count;
    }
}

/* Explores one program operation under the preload plan `plan` with the checker on each run, and
 * writes the case's records. */
static enum double_read_status
explore_case_sites(const struct scan_target *target, const struct scan_config *config,
                   const struct scan_preload_plan *plan, uint64_t cut_operation_index,
                   const struct explore_limits *limits,
                   const struct double_read_scan_options *options, FILE *stream,
                   struct double_read_scan_summary *summary)
{
    struct campaign_case campaign_case = {.cut_operation_index = cut_operation_index,
                                          .keep_outcomes = options->run_results,
                                          .failure = DOUBLE_READ_STATUS_OK};
    const struct explore_run_watch watch = {.begin_run = begin_run,
                                            .operation = double_read_scan_log_observe,
                                            .end_run = end_run,
                                            .run_outcome = record_outcome,
                                            .context = &campaign_case};
    struct explore_case_result result = {0};
    const enum scan_status explored =
        explore_case_watched(target, config, plan, cut_operation_index, limits, &watch, &result);
    enum double_read_status status = campaign_case.failure != DOUBLE_READ_STATUS_OK
                                         ? campaign_case.failure
                                         : double_read_scan_status_from_scan(explored);
    if (status == DOUBLE_READ_STATUS_OK) {
        status = write_case(target, config, limits, &campaign_case, &result, stream);
    }
    if (status == DOUBLE_READ_STATUS_OK) {
        add_case(summary, &result, &campaign_case.sites);
    }
    explore_case_result_destroy(&result);
    release_outcomes(&campaign_case.outcomes);
    double_read_scan_sites_release(&campaign_case.sites);
    double_read_scan_log_release(&campaign_case.log);
    return status;
}

/* Keeps in `indices`, in their order, the targets that the options list, and refuses a listed cut
 * that is not a target. Keeps every target when the options list no cut. */
static enum double_read_status select_listed_targets(const struct double_read_scan_options *options,
                                                     uint64_t *indices, size_t *count)
{
    if (options->cut_count == 0U) {
        return DOUBLE_READ_STATUS_OK;
    }
    if (options->cut_indices == NULL) {
        return DOUBLE_READ_STATUS_INVALID_ARGUMENT;
    }
    for (size_t listed = 0U; listed < options->cut_count; ++listed) {
        if (!list_contains(indices, *count, options->cut_indices[listed])) {
            return DOUBLE_READ_STATUS_INVALID_ARGUMENT;
        }
    }
    size_t kept = 0U;
    for (size_t index = 0U; index < *count; ++index) {
        if (list_contains(options->cut_indices, options->cut_count, indices[index])) {
            indices[kept] = indices[index];
            ++kept;
        }
    }
    *count = kept;
    return DOUBLE_READ_STATUS_OK;
}

/* Explores each program operation of the update that the options select, under the reached plan
 * `plan`. */
static enum double_read_status
explore_program_targets(const struct scan_target *target, const struct scan_config *config,
                        const struct scan_preload_plan *plan, const struct explore_limits *limits,
                        const struct double_read_scan_options *options, FILE *stream,
                        struct double_read_scan_summary *summary)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    const enum scan_status listed =
        scan_list_program_targets_planned(target, config, plan, &indices, &count);
    enum double_read_status status = double_read_scan_status_from_scan(listed);
    if (status == DOUBLE_READ_STATUS_OK) {
        status = select_listed_targets(options, indices, &count);
    }
    for (size_t index = 0U; status == DOUBLE_READ_STATUS_OK && index < count; ++index) {
        status = explore_case_sites(target, config, plan, indices[index], limits, options, stream,
                                    summary);
    }
    free(indices);
    return status;
}

enum double_read_status double_read_scan_run_campaign_with_options(
    const struct scan_target *target, const struct scan_config *config,
    const struct explore_limits *limits, const struct double_read_scan_options *options,
    FILE *stream, struct double_read_scan_summary *summary_out)
{
    if (summary_out != NULL) {
        *summary_out = (struct double_read_scan_summary){0};
    }
    if (target == NULL || config == NULL || limits == NULL || options == NULL || stream == NULL ||
        summary_out == NULL || limits->max_runs_per_case == 0U) {
        return DOUBLE_READ_STATUS_INVALID_ARGUMENT;
    }
    struct scan_preload_plan plan = {false, 0U};
    enum double_read_status status =
        double_read_scan_status_from_scan(scan_plan_preload(target, config, &plan));
    if (status == DOUBLE_READ_STATUS_OK && !plan.reached) {
        summary_out->preload_not_reached = true;
        return DOUBLE_READ_STATUS_OK;
    }
    if (status == DOUBLE_READ_STATUS_OK) {
        status =
            explore_program_targets(target, config, &plan, limits, options, stream, summary_out);
    }
    if (status != DOUBLE_READ_STATUS_OK) {
        *summary_out = (struct double_read_scan_summary){0};
    }
    return status;
}

enum double_read_status double_read_scan_run_campaign(const struct scan_target *target,
                                                      const struct scan_config *config,
                                                      const struct explore_limits *limits,
                                                      FILE *stream,
                                                      struct double_read_scan_summary *summary_out)
{
    static const struct double_read_scan_options no_options = {false, NULL, 0U};

    return double_read_scan_run_campaign_with_options(target, config, limits, &no_options, stream,
                                                      summary_out);
}
