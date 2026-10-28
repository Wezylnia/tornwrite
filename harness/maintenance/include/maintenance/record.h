#ifndef MAINTENANCE_RECORD_H
#define MAINTENANCE_RECORD_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <maintenance/maintenance.h>

/* The fault of a record: none for an uninterrupted run, or the kind of the power cut that a sampled
 * run takes. */
enum maintenance_fault_model {
    MAINTENANCE_FAULT_NONE = 0,
    MAINTENANCE_FAULT_CLEAN_CUT = 1,
    MAINTENANCE_FAULT_TORN_PROGRAM = 2,
    MAINTENANCE_FAULT_TORN_ERASE = 3
};

/* One maintenance_result record. `summary` holds the counts of the operations that the
 * uninterrupted run of `config` executed and skipped; a sampled run carries the counts of its
 * configuration's uninterrupted run. `cut_operation_index` and `interrupted_operation` are 0 when
 * `fault_model` is NONE, and one-based otherwise. `violation.rule` is NULL when no rule was
 * violated, and then `violation.operation` is 0 and `violation.details` is NULL or an explanation
 * of the outcome; a violated rule needs details. `violation.operation` is the operation whose check
 * failed in an uninterrupted run and 0 in a sampled one. `choices` is the sampled run's choice
 * sequence, and empty for an uninterrupted run. */
struct maintenance_record {
    /* Adapter identifier, such as "flashkv". NUL-terminated UTF-8. */
    const char *library;
    const struct maintenance_config *config;
    const struct maintenance_summary *summary;
    enum maintenance_fault_model fault_model;
    uint64_t cut_operation_index;
    uint64_t interrupted_operation;
    const uint32_t *choices;
    size_t choice_count;
    struct maintenance_violation violation;
};

/* Writes one maintenance_result record as a JSON Lines v1 line, followed by LF, to `stream`. The
 * caller owns and flushes the stream. Invalid records write no bytes. Returns INVALID_ARGUMENT for
 * a NULL input, a fault model that is not one of the enum, a cut index or an interrupted operation
 * that is 0 for a cut and not 0 without one, choices without a cut, a choice count without a
 * sequence, a violation operation without a rule, and a violated rule without details; NO_MEMORY,
 * COUNTER_OVERFLOW or IO_ERROR from the writer. */
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_record_write(FILE *stream, const struct maintenance_record *record);

#endif
