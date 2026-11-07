#ifndef SCAN_WORKLOAD_SAMPLE_H
#define SCAN_WORKLOAD_SAMPLE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <scan/record.h>
#include <scan/scan.h>
#include <scan/target.h>

/* A sampled campaign over a multi-key workload: the operations of wl_generate over `key_count`
 * keys, a cold restart of the library after every `restart_interval` operations but the last, and
 * `sample_count` cuts drawn at random over the flash operations of the uninterrupted workload. A
 * restart interval of 0 restarts nothing. */
struct scan_workload_config {
    struct fsim_geometry flash_geometry;
    uint64_t workload_seed;
    uint32_t key_count;
    uint32_t operation_count;
    uint32_t restart_interval;
    uint64_t sample_count;
};

/* The kind of the workload step that a cut interrupts. */
enum scan_workload_step {
    SCAN_WORKLOAD_STEP_INVALID = -1,
    SCAN_WORKLOAD_STEP_GET = 0,
    SCAN_WORKLOAD_STEP_PUT = 1,
    SCAN_WORKLOAD_STEP_DELETE = 2,
    SCAN_WORKLOAD_STEP_RESTART = 3
};

/* The outcome of one sample. `rule` is NULL when no oracle rule was violated; `rule` and `details`
 * are static strings. `choices` holds the sample's recorded choices, owned by the outcome until
 * scan_workload_outcome_destroy. */
struct scan_workload_outcome {
    uint64_t cut_operation_index;
    enum scan_fault_model fault_model;
    /* One-based number of the workload operation that the cut interrupts, or after which the
     * interrupted restart runs. */
    uint64_t interrupted_operation;
    enum scan_workload_step interrupted_step;
    const char *rule;
    const char *details;
    uint32_t *choices;
    size_t choice_count;
};

/* The flash work of a step: erase calls, program calls and the bytes they program, and read calls
 * and the bytes they read. */
struct scan_flash_work {
    uint64_t erase_count;
    uint64_t program_count;
    uint64_t program_bytes;
    uint64_t read_count;
    uint64_t read_bytes;
};

/* What a campaign measured and wrote. `flash_operation_count` is the number of flash operations of
 * the uninterrupted workload after formatting, the range of the cut draw. `largest_write_work`
 * holds, field by field, the most work of one put or delete of the uninterrupted workload, and
 * `largest_restart_work` the most work of one restart; each field is the largest over the steps of
 * its kind, which may come from different steps. */
struct scan_workload_summary {
    uint64_t flash_operation_count;
    uint64_t refused_put_count;
    uint64_t restart_count;
    uint64_t record_count;
    uint64_t violation_count;
    struct scan_flash_work largest_write_work;
    struct scan_flash_work largest_restart_work;
};

/* Runs the sampled campaign of `config` on the library of `target` and writes one
 * workload_sample_result record per sample to `results_stream`. Sample i, counted from 0, draws
 * from a random choice driver seeded with the workload seed plus i times 2^32: first the cut index,
 * uniform over 1 to the flash operation count, then, on a program or an erase, whether the cut is
 * clean or tears that operation. Returns INVALID_ARGUMENT for NULL arguments, a geometry the target
 * does not support, or a zero key count, operation count or sample count; COUNTER_OVERFLOW when the
 * workload has more flash operations than a choice can draw; IO_ERROR when the library fails an
 * operation of the uninterrupted workload with a status other than NOT_FOUND for a get or a delete
 * and NO_SPACE for a put or a delete, or when a record cannot be written; NO_MEMORY or
 * DEVICE_ERROR when the harness fails. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_run_workload_sampling(const struct scan_target *target,
                           const struct scan_workload_config *config, FILE *results_stream,
                           struct scan_workload_summary *summary_out);

/* Runs one sample of the campaign of `config` with the choices of `choices`, a random driver or the
 * replay of a recorded sequence, and stores its outcome in `outcome_out`, which the caller releases
 * with scan_workload_outcome_destroy. Returns the statuses of scan_run_workload_sampling, and
 * INVALID_ARGUMENT for a replay whose choices do not name a cut of the workload. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_run_workload_sample(const struct scan_target *target,
                         const struct scan_workload_config *config, struct choice_driver *choices,
                         struct scan_workload_outcome *outcome_out);

/* Releases the choices of an outcome. Accepts an outcome whose choices are NULL. */
void scan_workload_outcome_destroy(struct scan_workload_outcome *outcome);

/* One workload_sample_result record. */
struct scan_workload_record {
    /* Adapter identifier, such as "flashkv". NUL-terminated UTF-8. */
    const char *library;
    uint64_t workload_seed;
    uint32_t key_count;
    uint32_t operation_count;
    uint32_t restart_interval;
    uint64_t sample_index;
    const struct scan_workload_outcome *outcome;
};

/* Writes one workload_sample_result record as a JSON Lines v1 line, followed by LF, to `stream`.
 * The caller owns and flushes the stream. Invalid records write no bytes. Returns INVALID_ARGUMENT
 * for a NULL input, a zero cut index or interrupted operation, a fault model other than a clean
 * cut, a torn program and a torn erase, an unknown step, missing details or library, or a choice
 * count without a sequence; NO_MEMORY, COUNTER_OVERFLOW, or IO_ERROR otherwise. */
SCAN_WARN_UNUSED_RESULT enum scan_status
scan_workload_record_write(FILE *stream, const struct scan_workload_record *record);

#endif
