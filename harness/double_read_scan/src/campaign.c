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

/* The checker of the current run of one case, the sites of the case's runs so far, and the first
 * failure of either. */
struct campaign_case {
    struct double_read_scan_log log;
    struct double_read_scan_site_table sites;
    uint64_t cut_operation_index;
    enum double_read_status failure;
};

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
    return double_read_scan_sites_write(&campaign_case->sites, stream, &run);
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
static enum double_read_status explore_case_sites(const struct scan_target *target,
                                                  const struct scan_config *config,
                                                  const struct scan_preload_plan *plan,
                                                  uint64_t cut_operation_index,
                                                  const struct explore_limits *limits, FILE *stream,
                                                  struct double_read_scan_summary *summary)
{
    struct campaign_case campaign_case = {.cut_operation_index = cut_operation_index,
                                          .failure = DOUBLE_READ_STATUS_OK};
    const struct explore_run_watch watch = {.begin_run = begin_run,
                                            .operation = double_read_scan_log_observe,
                                            .end_run = end_run,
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
    double_read_scan_sites_release(&campaign_case.sites);
    double_read_scan_log_release(&campaign_case.log);
    return status;
}

/* Explores each program operation of the update under the reached plan `plan`. */
static enum double_read_status
explore_program_targets(const struct scan_target *target, const struct scan_config *config,
                        const struct scan_preload_plan *plan, const struct explore_limits *limits,
                        FILE *stream, struct double_read_scan_summary *summary)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    const enum scan_status listed =
        scan_list_program_targets_planned(target, config, plan, &indices, &count);
    enum double_read_status status = double_read_scan_status_from_scan(listed);
    for (size_t index = 0U; status == DOUBLE_READ_STATUS_OK && index < count; ++index) {
        status = explore_case_sites(target, config, plan, indices[index], limits, stream, summary);
    }
    free(indices);
    return status;
}

enum double_read_status double_read_scan_run_campaign(const struct scan_target *target,
                                                      const struct scan_config *config,
                                                      const struct explore_limits *limits,
                                                      FILE *stream,
                                                      struct double_read_scan_summary *summary_out)
{
    if (summary_out != NULL) {
        *summary_out = (struct double_read_scan_summary){0};
    }
    if (target == NULL || config == NULL || limits == NULL || stream == NULL ||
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
        status = explore_program_targets(target, config, &plan, limits, stream, summary_out);
    }
    if (status != DOUBLE_READ_STATUS_OK) {
        *summary_out = (struct double_read_scan_summary){0};
    }
    return status;
}
