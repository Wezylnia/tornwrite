#ifndef DOUBLE_READ_SCAN_CAMPAIGN_H
#define DOUBLE_READ_SCAN_CAMPAIGN_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <double_read/double_read.h>
#include <explore/explore.h>
#include <scan/scan.h>
#include <scan/target.h>

/* The totals of a double-read campaign: its explore_result records and their runs, its
 * double_read_site records, and the events of those sites by kind, indexed by enum
 * double_read_event_kind. */
struct double_read_scan_summary {
    uint64_t record_count;
    uint64_t run_count;
    uint64_t pruned_run_count;
    uint64_t violating_run_count;
    uint64_t site_count;
    uint64_t events[DOUBLE_READ_EVENT_KIND_COUNT];
    /* Set when a preloaded campaign's plan is not reached; the campaign then writes no records. */
    bool preload_not_reached;
};

/* The options of a double-read campaign beyond its bounds. With `run_results`, the campaign writes
 * one double_read_run_result record per run after the site records of each case. `cut_indices`
 * lists the one-based cuts to explore, as `cut_count` values in any order, and a `cut_count` of 0
 * explores every program operation of the update. A listed cut that is not a program operation of
 * the update is refused. */
struct double_read_scan_options {
    bool run_results;
    const uint64_t *cut_indices;
    size_t cut_count;
};

/* Explores every program operation of the update in order, as explore_run_campaign does, with the
 * double-read checker on each run of each case. For each case it writes to `stream` the case's
 * explore_result record, then one double_read_site record per site of the case: the events of one
 * kind with one call stack over the runs of the case, in the order of their first event, with the
 * choices of the site's first run. Stores the totals in `summary_out`. With the preload on and a
 * plan that is not reached, it writes no records and sets `preload_not_reached`. Returns
 * INVALID_ARGUMENT for NULL arguments and for a run limit of 0; the statuses of
 * explore_case_watched, mapped as double_read_scan_run maps scan statuses; NO_MEMORY and
 * DEVICE_ERROR from the checker and its event buffers; and the statuses of the record writers. On
 * failure the summary is cleared, and `stream` holds the records of the cases before the failing
 * one and may hold part of its records. */
DOUBLE_READ_WARN_UNUSED_RESULT enum double_read_status
double_read_scan_run_campaign(const struct scan_target *target, const struct scan_config *config,
                              const struct explore_limits *limits, FILE *stream,
                              struct double_read_scan_summary *summary_out);

/* Explores like double_read_scan_run_campaign, with the options `options`, which must not be NULL.
 * Returns its statuses, and INVALID_ARGUMENT for a NULL `options` and for a listed cut that is not
 * a program operation of the update, before any run. */
DOUBLE_READ_WARN_UNUSED_RESULT enum double_read_status double_read_scan_run_campaign_with_options(
    const struct scan_target *target, const struct scan_config *config,
    const struct explore_limits *limits, const struct double_read_scan_options *options,
    FILE *stream, struct double_read_scan_summary *summary_out);

#endif
