#ifndef MAINTENANCE_SAMPLE_H
#define MAINTENANCE_SAMPLE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <choice/choice.h>
#include <maintenance/maintenance.h>
#include <maintenance/record.h>
#include <scan/target.h>

/* The outcome of one sample. `rule` is NULL when no rule was violated; `rule` and `details` are
 * static strings. `choices` holds the sample's recorded choices, owned by the outcome until
 * maintenance_sample_outcome_destroy. */
struct maintenance_sample_outcome {
    uint64_t cut_operation_index;
    enum maintenance_fault_model fault_model;
    /* One-based index of the interrupted operation in the run's operation list, which holds the
     * preloaded puts first and then the workload operations. */
    uint64_t interrupted_operation;
    /* The kind of that operation. */
    enum wl_operation_kind interrupted_kind;
    const char *rule;
    const char *details;
    uint32_t *choices;
    size_t choice_count;
};

/* What a sampled campaign measured and wrote. `run` is the summary of the uninterrupted run, which
 * carries the counts of every record and, when a rule was violated, the violation that stopped the
 * campaign before any sample; that campaign wrote one record, the uninterrupted run's, and counts
 * it as a violation. `flash_operation_count` is the number of flash operations of the workload
 * after formatting, the range of the cut draw; it is 0 when the campaign stopped before sampling.
 */
struct maintenance_sampling_summary {
    struct maintenance_summary run;
    uint64_t flash_operation_count;
    uint64_t record_count;
    uint64_t violation_count;
};

/* Runs the uninterrupted run of `config` on the library of `target` with maintenance_run. When it
 * violates a rule, it writes the uninterrupted run's maintenance_result record, with the
 * operation whose check failed, to `results_stream` and stops before any sample. When it violates
 * no rule, it runs the workload once more without checks to number its flash operations
 * from 1 to `F`, and then draws `sample_count` cuts and writes one maintenance_result record per
 * sample to `results_stream`. Sample i, counted from 0, draws from a random choice driver seeded
 * with the workload seed plus i times 2^32: first the cut, uniform over 1 to `F`, then, on a
 * program or an erase, whether the cut is clean or tears that operation; a read gets a clean cut.
 * The record's choice sequence replays the sample with maintenance_run_sample.
 *
 * A sample runs the workload again on freshly formatted flash with the cut armed, until the cut
 * stops it, restarts the library, and checks the recovered store against the interrupted operation
 * of the workload:
 * - a put or a delete outside a transaction that the library accepted leaves the state before it or
 *   the state after it, one key at a time;
 * - a commit that the library accepted leaves the state before the transaction or the state after
 *   it, all keys at once (rule transaction_partial);
 * - any other operation leaves the committed state before it, and a collect, a put or a delete
 *   inside a transaction, an abort and a refused commit name their own rules when it does not
 *   (collect_changed_content, aborted_transaction_visible).
 * Mount determinism and the write probe follow, as the scan campaigns apply them. The probe key is
 * the id equal to the key count, which the workload never uses. A recovered store that holds at
 * least the full-store threshold of the run may refuse the probe's new key with NO_SPACE, and the
 * threshold is the smaller of the target's declared key limit and the fewest live keys (at least
 * one) at a refused put or delete of the uncut run, or 0 when neither is known (the threshold is
 * `full_key_count` of the measure).
 *
 * Returns INVALID_ARGUMENT for NULL arguments, a geometry the target does not support, a zero
 * operation count or sample count, and the refusals of wl_generate_mixed; COUNTER_OVERFLOW when the
 * workload has more flash operations than a choice can draw; IO_ERROR and DEVICE_ERROR as
 * maintenance_run does for the uninterrupted workload, and IO_ERROR when a record cannot be
 * written; NO_MEMORY. Fills `summary_out` whenever it returns a status other than
 * INVALID_ARGUMENT. */
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_run_sampling(const struct scan_target *target, const struct maintenance_config *config,
                         uint64_t sample_count, FILE *results_stream,
                         struct maintenance_sampling_summary *summary_out);

/* Runs one sample of `config` with the choices of `choices`, a random driver or the replay of a
 * recorded sequence, and stores its outcome in `outcome_out`, which the caller releases with
 * maintenance_sample_outcome_destroy. The uninterrupted run is measured without checks. Returns
 * the statuses of maintenance_run_sampling, and INVALID_ARGUMENT for a replay whose choices do not
 * name a cut of the workload. */
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_run_sample(const struct scan_target *target, const struct maintenance_config *config,
                       struct choice_driver *choices,
                       struct maintenance_sample_outcome *outcome_out);

/* Replays the sample that `choices` record, `choice_count` values as the record of a sampled run
 * holds them, and writes its maintenance_result record to `results_stream`: the record that
 * maintenance_run_sampling wrote for that sample, with the counts of the uninterrupted run of
 * `config`. Returns INVALID_ARGUMENT for NULL arguments (`choices` may be NULL only for a
 * `choice_count` of zero), for choices that do not name a cut of the workload, and for a workload
 * whose uninterrupted run violates a rule, which has no sample; COUNTER_OVERFLOW when the workload
 * has more flash operations than a choice can draw; IO_ERROR and DEVICE_ERROR as maintenance_run
 * does for the uninterrupted workload, and IO_ERROR when the record cannot be written;
 * NO_MEMORY. A failure other than IO_ERROR writes no byte. */
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_replay_record(const struct scan_target *target, const struct maintenance_config *config,
                          const uint32_t *choices, size_t choice_count, FILE *results_stream);

/* Releases the choices of an outcome. Accepts an outcome whose choices are NULL. */
void maintenance_sample_outcome_destroy(struct maintenance_sample_outcome *outcome);

#endif
