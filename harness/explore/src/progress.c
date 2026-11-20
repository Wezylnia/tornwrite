#include "progress.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <explore/explore.h>
#include <scan/scan.h>

enum scan_status explore_progress_report(const struct explore_case_progress *where,
                                         uint64_t run_count, uint64_t violating_run_count,
                                         bool ended)
{
    FILE *stream = where->progress->stream;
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
