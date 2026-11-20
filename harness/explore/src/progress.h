#ifndef EXPLORE_PROGRESS_H
#define EXPLORE_PROGRESS_H

#include <stdbool.h>
#include <stdint.h>

#include <explore/explore.h>
#include <scan/scan.h>

/* The progress that a campaign reports to, with the name under which its status file is written
 * before it is renamed over the status path. The temporary name is owned by the reporting. */
struct explore_reporting {
    const struct explore_progress *progress;
    char *status_temporary_path;
};

/* Where one case sits in a campaign, and the reporting of the campaign. */
struct explore_case_progress {
    const struct explore_reporting *reporting;
    /* One-based number of the case among the `case_count` cases of the campaign. */
    uint64_t case_number;
    uint64_t case_count;
    uint64_t cut_operation_index;
    /* The runs of the cases before this one. */
    uint64_t runs_before_case;
};

/* Prepares the reporting of a campaign to `progress`, which may be NULL, and allocates the
 * temporary name of its status file. Returns INVALID_ARGUMENT for a NULL `reporting_out` and
 * NO_MEMORY when the name cannot be allocated, leaving `*reporting_out` empty. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_reporting_begin(const struct explore_progress *progress,
                        struct explore_reporting *reporting_out);

/* Releases what explore_reporting_begin allocated. Accepts NULL and an empty reporting. */
void explore_reporting_end(struct explore_reporting *reporting);

/* Reports one finished run of the case `where`, with the counts of the case up to and including
 * that run: it rewrites the status file, and writes a progress line when the run count is a
 * multiple of the interval. Returns IO_ERROR when the file or the line cannot be written. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_report_run(const struct explore_case_progress *where, uint64_t run_count,
                   uint64_t violating_run_count);

/* Writes the progress line that ends the case `where`, with the counts of the whole case, to the
 * progress stream when there is one. Returns IO_ERROR when the line cannot be written or flushed.
 */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_report_case_end(const struct explore_case_progress *where, uint64_t run_count,
                        uint64_t violating_run_count);

/* Explores the case of the cut at `cut_operation_index` as explore_case_watched does for a program
 * cut and explore_erase_case_watched for an erase cut, with no watch, and reports each run to
 * `where`. A NULL `where` reports nothing. Returns the statuses of explore_case_watched, and
 * IO_ERROR when a report cannot be written. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_case_reporting(const struct scan_target *target, const struct scan_config *config,
                       const struct scan_preload_plan *plan, uint64_t cut_operation_index,
                       const struct explore_limits *limits, bool erase_cut,
                       const struct explore_case_progress *where,
                       struct explore_case_result *result_out);

#endif
