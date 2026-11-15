#ifndef SCAN_RECORD_H
#define SCAN_RECORD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <scan/scan.h>

enum scan_fault_model {
    SCAN_FAULT_INVALID = -1,
    SCAN_FAULT_CLEAN_CUT = 0,
    SCAN_FAULT_TORN_PROGRAM = 1,
    SCAN_FAULT_TORN_ERASE = 2,
    SCAN_FAULT_WEAK_SECTOR = 3
};

struct scan_record {
    /* Adapter identifier, such as "littlefs". NUL-terminated UTF-8. */
    const char *library;
    uint64_t workload_seed;
    /* One-based flash operation index where the cut occurs. */
    uint64_t cut_operation_index;
    enum scan_fault_model fault_model;
    /* Choices in call order. NULL is valid only when `choice_count` is zero. */
    const uint32_t *choice_sequence;
    size_t choice_count;
    /* Violated oracle rule, or NULL when the case passed. */
    const char *violation_rule;
    /* Short explanation of the observed outcome. NUL-terminated UTF-8. */
    const char *details;
    /* True for a case of a retry campaign, which writes the record type scan_retry_result. */
    bool retry;
    /* True for a case of a preloaded campaign, which writes the record type scan_preload_result,
     * or scan_preload_retry_result with `retry`. */
    bool preload;
    /* True for a case of a preloaded campaign with resident keys, which writes the record types
     * scan_resident_preload_result, or scan_resident_preload_retry_result with `retry`. Requires
     * `preload`. */
    bool resident_keys;
    /* True for a case that chooses the completed units of its interrupted program, which writes the
     * record types scan_units_result, scan_units_retry_result, scan_units_preload_result or
     * scan_units_preload_retry_result, as `retry` and `preload` name them. Excludes resident keys
     * and collection. */
    bool units;
    /* True for a case of a preloaded campaign with the collection plan, which writes the record
     * types scan_collection_preload_result, or scan_collection_preload_retry_result with `retry`.
     * Requires `preload` and excludes resident keys. */
    bool collection;
};

/* Writes one scan record, of the record type that its flags name, as a JSON
 * Lines v1 line, followed by LF, to `stream`. The caller owns and flushes the stream. Invalid
 * records write no bytes. Returns INVALID_ARGUMENT for a NULL input, a zero cut index, an unknown
 * fault model, a flag combination that names no record type, a missing required string, invalid
 * UTF-8, or a choice count without a sequence;
 * NO_MEMORY, COUNTER_OVERFLOW, or IO_ERROR otherwise. */
SCAN_WARN_UNUSED_RESULT enum scan_status scan_record_write(FILE *stream,
                                                           const struct scan_record *record);

/* The uncut run of a campaign: no cut and no fault, with the family flags of the campaign. */
struct scan_uncut_record {
    /* Adapter identifier, such as "littlefs". NUL-terminated UTF-8. */
    const char *library;
    uint64_t workload_seed;
    /* Choices of the uninterrupted check in call order. NULL is valid only when `choice_count` is
     * zero. */
    const uint32_t *choice_sequence;
    size_t choice_count;
    /* Violated oracle rule, or NULL when the check passed. */
    const char *violation_rule;
    /* Short explanation of the observed outcome. NUL-terminated UTF-8. */
    const char *details;
    /* The family flags of the campaign, named as the uncut record of the record schema names them.
     */
    bool retry;
    bool preload;
    bool units;
    bool resident_keys;
    bool collection;
};

/* Writes one scan_uncut_result record, as a JSON Lines line followed by LF, to `stream`. The record
 * has schema version 2, no cut and the fault model `none`. The caller owns and flushes the stream.
 * Invalid records write no bytes. Returns INVALID_ARGUMENT for a NULL input, a missing required
 * string, invalid UTF-8, or a choice count without a sequence; NO_MEMORY, COUNTER_OVERFLOW, or
 * IO_ERROR otherwise. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_uncut_record_write(FILE *stream, const struct scan_uncut_record *record);

/* The closing record of a campaign: the case records that the campaign wrote and the number of them
 * that name a violated rule. The tool writes it last in the campaign's output file. */
struct scan_campaign_end_record {
    /* Adapter identifier, such as "littlefs". NUL-terminated UTF-8. */
    const char *library;
    uint64_t workload_seed;
    uint64_t record_count;
    uint64_t violation_count;
};

/* Writes one scan_campaign_end record, as a JSON Lines line followed by LF, to `stream`. The record
 * has schema version 2. The caller owns and flushes the stream. Invalid records write no bytes.
 * Returns INVALID_ARGUMENT for a NULL input, a missing library, or invalid UTF-8; NO_MEMORY,
 * COUNTER_OVERFLOW, or IO_ERROR otherwise. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_campaign_end_write(FILE *stream, const struct scan_campaign_end_record *record);

#endif
