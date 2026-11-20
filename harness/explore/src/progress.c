#include "progress.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <explore/explore.h>
#include <scan/scan.h>

static const char status_temporary_suffix[] = ".tmp";

enum scan_status explore_reporting_begin(const struct explore_progress *progress,
                                         struct explore_reporting *reporting_out)
{
    if (reporting_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *reporting_out = (struct explore_reporting){progress, NULL};
    if (progress == NULL || progress->status_path == NULL) {
        return SCAN_STATUS_OK;
    }
    const size_t path_length = strlen(progress->status_path);
    char *temporary = malloc(path_length + sizeof(status_temporary_suffix));
    if (temporary == NULL) {
        *reporting_out = (struct explore_reporting){NULL, NULL};
        return SCAN_STATUS_NO_MEMORY;
    }
    memcpy(temporary, progress->status_path, path_length);
    memcpy(temporary + path_length, status_temporary_suffix, sizeof(status_temporary_suffix));
    reporting_out->status_temporary_path = temporary;
    return SCAN_STATUS_OK;
}

void explore_reporting_end(struct explore_reporting *reporting)
{
    if (reporting != NULL) {
        free(reporting->status_temporary_path);
        *reporting = (struct explore_reporting){NULL, NULL};
    }
}

/* Writes the progress line of the case `where` with the counts of its runs so far to the progress
 * stream, as struct explore_progress describes it, and flushes the stream. Does nothing when there
 * is no stream. `ended` is true on the line that follows the last run of the case. */
static enum scan_status explore_write_progress_line(const struct explore_case_progress *where,
                                                    uint64_t run_count,
                                                    uint64_t violating_run_count, bool ended)
{
    FILE *stream = where->reporting->progress->stream;
    if (stream == NULL) {
        return SCAN_STATUS_OK;
    }
    const int written = fprintf(stream,
                                "case=%" PRIu64 " cases=%" PRIu64 " cut=%" PRIu64 " runs=%" PRIu64
                                " violating_runs=%" PRIu64 " ended=%d\n",
                                where->case_number, where->case_count, where->cut_operation_index,
                                run_count, violating_run_count, ended ? 1 : 0);
    if (written < 0 || fflush(stream) != 0) {
        return SCAN_STATUS_IO_ERROR;
    }
    return SCAN_STATUS_OK;
}

/* Rewrites the status file of the campaign with the line of the run that just finished. The line
 * is written to the temporary file, which is renamed over the status path. Does nothing when there
 * is no status path. */
static enum scan_status explore_write_status(const struct explore_case_progress *where,
                                             uint64_t run_count, uint64_t violating_run_count)
{
    const struct explore_reporting *reporting = where->reporting;
    if (reporting->progress->status_path == NULL) {
        return SCAN_STATUS_OK;
    }
    FILE *file = fopen(reporting->status_temporary_path, "wb");
    if (file == NULL) {
        return SCAN_STATUS_IO_ERROR;
    }
    const int written =
        fprintf(file,
                "case=%" PRIu64 " cases=%" PRIu64 " cut=%" PRIu64 " runs=%" PRIu64
                " violating_runs=%" PRIu64 " total_runs=%" PRIu64 "\n",
                where->case_number, where->case_count, where->cut_operation_index, run_count,
                violating_run_count, where->runs_before_case + run_count);
    const int closed = fclose(file);
    if (written < 0 || closed != 0 ||
        rename(reporting->status_temporary_path, reporting->progress->status_path) != 0) {
        (void)remove(reporting->status_temporary_path);
        return SCAN_STATUS_IO_ERROR;
    }
    return SCAN_STATUS_OK;
}

enum scan_status explore_report_run(const struct explore_case_progress *where, uint64_t run_count,
                                    uint64_t violating_run_count)
{
    const enum scan_status status = explore_write_status(where, run_count, violating_run_count);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    if (run_count % where->reporting->progress->interval_runs != 0U) {
        return SCAN_STATUS_OK;
    }
    return explore_write_progress_line(where, run_count, violating_run_count, false);
}

enum scan_status explore_report_case_end(const struct explore_case_progress *where,
                                         uint64_t run_count, uint64_t violating_run_count)
{
    return explore_write_progress_line(where, run_count, violating_run_count, true);
}
