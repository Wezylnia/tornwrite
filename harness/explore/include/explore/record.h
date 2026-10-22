#ifndef EXPLORE_RECORD_H
#define EXPLORE_RECORD_H

#include <stdint.h>
#include <stdio.h>

#include <explore/explore.h>
#include <scan/scan.h>

/* One explored case, with the identity of its campaign. */
struct explore_record {
    /* Adapter identifier, such as "littlefs". NUL-terminated UTF-8. */
    const char *library;
    uint64_t workload_seed;
    uint64_t cut_operation_index;
    struct explore_limits limits;
    /* True for an exploration with the retry, which writes the record type explore_retry_result. */
    bool retry_interrupted_update;
    /* True for an exploration with the preload, which writes the record type
     * explore_preload_result, or explore_preload_retry_result with the retry. */
    bool preload_before_update;
    const struct explore_case_result *result;
};

/* Writes one explore_result record as a JSON Lines v1 line, followed by LF, to `stream`. The caller
 * owns and flushes the stream. Invalid records write no bytes. Returns INVALID_ARGUMENT for a NULL
 * input, a zero cut index, a missing library, a violation without details, or a choice count
 * without a sequence; NO_MEMORY, COUNTER_OVERFLOW, or IO_ERROR otherwise. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_record_write(FILE *stream, const struct explore_record *record);

#endif
