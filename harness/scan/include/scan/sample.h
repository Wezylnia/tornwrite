#ifndef SCAN_SAMPLE_H
#define SCAN_SAMPLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <scan/scan.h>
#include <scan/target.h>

/* The sampling model of a budget-matched baseline. `SCAN_SAMPLE_PER_BIT` draws the torn program's
 * bits at the cut, as the eager campaign does. `SCAN_SAMPLE_PER_BYTE` draws each deferred byte's
 * state and each unstable read on its first access, with the value-change bound of the
 * exploration. */
enum scan_sample_model { SCAN_SAMPLE_PER_BIT = 0, SCAN_SAMPLE_PER_BYTE = 1 };

/* The outcome of sampling one torn-program cut. `first_violation_sample` is one-based, and 0 when
 * no sample violated a rule. `violation_rule` and `details` are the static strings of the first
 * violating sample; `violation_rule` is NULL when none violated a rule, and `details` then says so.
 * `choices` holds the choices of the first violating sample, and it is owned by the result until
 * scan_sample_result_destroy. */
struct scan_sample_result {
    uint64_t sample_count;
    uint64_t violating_sample_count;
    uint64_t first_violation_sample;
    const char *violation_rule;
    const char *details;
    uint32_t *choices;
    size_t choice_count;
};

/* Samples `sample_count` runs of the torn-program case at `cut_operation_index` under `model`, with
 * the configuration `config` and, for the per-byte model, the value-change bound
 * `max_value_changes`. Sample `i`, counted from 0, draws from a random driver seeded with the
 * workload seed plus the operation's offset plus `i << 32`, so sample 0 is the eager campaign's
 * case. Stores the outcome in `result_out`, which the caller releases with
 * scan_sample_result_destroy. Returns INVALID_ARGUMENT for null arguments, a zero index or sample
 * count, a model that is neither of the two, a geometry the target does not support, an index that
 * is not a program operation of the update, and a preload whose plan is not reached; NO_MEMORY or
 * DEVICE_ERROR when a run fails. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_sample_cut(const struct scan_target *target, const struct scan_config *config,
                uint64_t cut_operation_index, enum scan_sample_model model,
                uint32_t max_value_changes, uint64_t sample_count,
                struct scan_sample_result *result_out);

/* Releases the choices of a sample result. Accepts a result whose choices are NULL. */
void scan_sample_result_destroy(struct scan_sample_result *result);

/* One sample_result record: a sampled cut with the identity of its run. */
struct scan_sample_record {
    /* Adapter identifier, such as "littlefs". NUL-terminated UTF-8. */
    const char *library;
    uint64_t workload_seed;
    uint64_t cut_operation_index;
    enum scan_sample_model model;
    uint32_t max_value_changes;
    const struct scan_sample_result *result;
};

/* Writes one sample_result record as a JSON Lines v1 line, followed by LF, to `stream`. The caller
 * owns and flushes the stream. Invalid records write no bytes. Returns INVALID_ARGUMENT for a NULL
 * input, a zero cut index, a model that is neither of the two, a missing library or details, or a
 * choice count without a sequence; NO_MEMORY, COUNTER_OVERFLOW, or IO_ERROR otherwise. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_sample_record_write(FILE *stream, const struct scan_sample_record *record);

#endif
