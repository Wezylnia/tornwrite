#ifndef EXPLORE_PROGRESS_H
#define EXPLORE_PROGRESS_H

#include <stdbool.h>
#include <stdint.h>

#include <explore/explore.h>
#include <scan/scan.h>

/* Where one case sits in a campaign, and the progress that the campaign reports to. */
struct explore_case_progress {
    const struct explore_progress *progress;
    /* One-based number of the case among the `case_count` cases of the campaign. */
    uint64_t case_number;
    uint64_t case_count;
    uint64_t cut_operation_index;
};

/* Writes the progress line of the case `where` with the counts of its runs so far, as struct
 * explore_progress describes it, and flushes the stream. `ended` is true on the line that follows
 * the last run of the case. Returns IO_ERROR when the line cannot be written or flushed. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_progress_report(const struct explore_case_progress *where, uint64_t run_count,
                        uint64_t violating_run_count, bool ended);

/* Explores the case of the cut at `cut_operation_index` as explore_case_watched does for a program
 * cut and explore_erase_case_watched for an erase cut, with no watch, and reports to `where` after
 * every `interval_runs`-th run of the case. A NULL `where` reports nothing. Returns the statuses of
 * explore_case_watched, and IO_ERROR when a progress line cannot be written. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_case_reporting(const struct scan_target *target, const struct scan_config *config,
                       const struct scan_preload_plan *plan, uint64_t cut_operation_index,
                       const struct explore_limits *limits, bool erase_cut,
                       const struct explore_case_progress *where,
                       struct explore_case_result *result_out);

#endif
