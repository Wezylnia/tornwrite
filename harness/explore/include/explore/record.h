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
    /* True for an exploration whose deferred cases choose the completed units of the interrupted
     * program. Its record type has the word units after the first word, as in explore_units_result
     * and explore_units_preload_retry_result. */
    bool choose_completed_units;
    const struct explore_case_result *result;
};

/* Writes one explore_result record as a JSON Lines v1 line, followed by LF, to `stream`. The caller
 * owns and flushes the stream. Invalid records write no bytes. Returns INVALID_ARGUMENT for a NULL
 * input, a zero cut index, a missing library, a violation without details, or a choice count
 * without a sequence; NO_MEMORY, COUNTER_OVERFLOW, or IO_ERROR otherwise. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_record_write(FILE *stream, const struct explore_record *record);

/* Returns the record type of an explore_result line written with the given options: explore_result,
 * with the word units after the first word when `units` is true, then the word preload when
 * `preload` is true, then the word retry when `retry` is true. */
const char *explore_record_type_name(bool retry, bool preload, bool units);

/* The fields of an explore_result line that the sampling tool reads. */
struct explore_result_line {
    uint64_t cut_operation_index;
    uint64_t run_count;
};

/* Reads the cut index and the run count of one explore_result line of the exploration with the
 * given library, workload seed and options. The line's record type must be the one that the options
 * name, and its library and workload seed must match. Each field is found by its JSON name, and the
 * other fields are not checked. Each number must be followed by ',' or '}' and must fit in 64 bits.
 * Stores the fields in `*result_out` on success and leaves it unchanged otherwise. Returns
 * INVALID_ARGUMENT for a NULL argument and for a line that does not match. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_read_result_line(const char *line, const char *library, uint64_t workload_seed, bool retry,
                         bool preload, bool units, struct explore_result_line *result_out);

#endif
