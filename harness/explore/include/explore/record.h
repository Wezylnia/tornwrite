#ifndef EXPLORE_RECORD_H
#define EXPLORE_RECORD_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <explore/explore.h>
#include <scan/scan.h>

/* The kind of the cut of an explored case: a torn program, or an interrupted erase. The record
 * names it as `program` or `erase`. */
enum explore_cut_kind { EXPLORE_CUT_PROGRAM = 0, EXPLORE_CUT_ERASE = 1 };

/* One explored case, with the identity of its campaign. */
struct explore_record {
    /* Adapter identifier, such as "littlefs". NUL-terminated UTF-8. */
    const char *library;
    uint64_t workload_seed;
    uint64_t cut_operation_index;
    /* The kind of the cut, which the record writes as the string `program` or `erase`. */
    enum explore_cut_kind cut_kind;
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
    /* True for an exploration whose preloaded cases put resident keys. The record type does not
     * name this flag. */
    bool resident_keys;
    /* True for an exploration whose preload is the collection plan. The record type does not name
     * this flag. */
    bool preload_collection;
    const struct explore_case_result *result;
};

/* Writes one explore_result record as a JSON Lines v2 line, followed by LF, to `stream`. The caller
 * owns and flushes the stream. Invalid records write no bytes. Returns INVALID_ARGUMENT for a NULL
 * input, a zero cut index, a missing library, a violation without details, or a choice count
 * without a sequence; NO_MEMORY, COUNTER_OVERFLOW, or IO_ERROR otherwise. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_record_write(FILE *stream, const struct explore_record *record);

/* Returns the record type of an explore_result line written with the given options: explore_result,
 * with the word units after the first word when `units` is true, then the word preload when
 * `preload` is true, then the word retry when `retry` is true. */
const char *explore_record_type_name(bool retry, bool preload, bool units);

/* The fields of an explore_result line that the replay and sampling tools read: the workload and
 * the switches of the exploration that wrote the line, the cut, the run count, and the choice
 * sequence of the first violating run. `choices` is owned by the caller and released with
 * explore_result_line_destroy. */
struct explore_result_line {
    uint64_t workload_seed;
    uint64_t cut_operation_index;
    enum explore_cut_kind cut_kind;
    uint64_t run_count;
    struct explore_limits limits;
    bool retry_interrupted_update;
    bool preload_before_update;
    bool choose_completed_units;
    bool resident_keys;
    bool preload_collection;
    uint32_t *choices;
    size_t choice_count;
};

/* Reads one explore_result line of the exploration of `library` into `*result_out`. Each field is
 * found by its JSON name. The schema version must be 2, the record type must name the retry,
 * preload and units flags that the line sets, and each number must fit its type and be followed by
 * ',' or '}', or by ']' inside the choice sequence. A refused line leaves `*result_out` unchanged.
 * Returns INVALID_ARGUMENT for a NULL argument and for a line that does not match, and NO_MEMORY
 * when the choice sequence cannot be allocated. */
EXPLORE_WARN_UNUSED_RESULT enum scan_status
explore_read_result_line(const char *line, const char *library,
                         struct explore_result_line *result_out);

/* Releases the choice sequence of a line read by explore_read_result_line and clears it. */
void explore_result_line_destroy(struct explore_result_line *fields);

#endif
