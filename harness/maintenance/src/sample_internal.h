#ifndef MAINTENANCE_SAMPLE_INTERNAL_H
#define MAINTENANCE_SAMPLE_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashsim/trace.h>
#include <maintenance/sample.h>

#include "executor.h"

/* Shared by the measured run (measure.c), the models of its steps (models.c), the checks of a
 * recovered store (recovery.c) and the sampled campaign (sample.c). */

/* One flash operation of the workload after formatting, in completion order. */
struct maintenance_trace_entry {
    enum fsim_trace_operation kind;
    uint64_t address_bytes;
};

/* One operation of the workload as the measured run executed it. `accepted` is set for a put, a
 * delete, a transaction put or delete, or a commit that the library accepted and that changes the
 * staged or the committed state, and `in_transaction` for a put or a delete that ran inside a
 * transaction. */
struct maintenance_step {
    enum wl_operation_kind kind;
    uint32_t key_id;
    uint32_t generation;
    bool accepted;
    bool in_transaction;
};

/* The uninterrupted workload without checks: its steps, and the kind and address of each of its
 * flash operations after formatting. `base_operation_count` is the number of flash operations that
 * formatting took. `full_key_count` is the fewest live keys (at least one) at which the library
 * refused a put or a delete, or 0. `summary` holds the counts of the run. */
struct maintenance_measure {
    struct maintenance_step *steps;
    struct maintenance_trace_entry *trace;
    size_t trace_count;
    size_t trace_capacity;
    bool trace_growth_failed;
    uint64_t base_operation_count;
    size_t full_key_count;
    struct maintenance_summary summary;
};

/* Runs the workload of `config` on `target` once without a fault and without checks, and fills
 * `measure_out`, which the caller releases with maintenance_measure_destroy in every case. Returns
 * the statuses of maintenance_run for the uninterrupted workload, and DEVICE_ERROR when that run
 * violates a rule that the checked run did not. */
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_measure_run(const struct scan_target *target, const struct maintenance_config *config,
                        struct maintenance_measure *measure_out);

void maintenance_measure_destroy(struct maintenance_measure *measure);

/* Builds in `*model_out` the committed state after the first `end` steps of `measure`, with every
 * workload key tracked: a put or a delete outside a transaction that the library accepted applies
 * when it runs, and the puts and deletes of a transaction apply together at the commit that the
 * library accepted. The caller destroys the model. */
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_models_after_steps(const struct maintenance_measure *measure, uint32_t key_count,
                               size_t end, struct ref_model **model_out);

/* The number of keys that a model holds. */
size_t maintenance_model_live_count(const struct ref_model *model);

/* The state that a recovered store is checked against, and the names of the violation. */
enum maintenance_recovery_state {
    /* The store holds the committed state before the interrupted operation. */
    MAINTENANCE_RECOVERY_COMMITTED,
    /* The store holds the state before or after it, differing at one key. */
    MAINTENANCE_RECOVERY_KEY_ATOMIC,
    /* The store holds the state before or after it, differing at any keys. */
    MAINTENANCE_RECOVERY_GROUP_ATOMIC
};

/* What the recovered store of one interrupted operation is checked for. `override_rule`, when not
 * NULL, names a violation of the state check in place of the oracle's rule. */
struct maintenance_recovery_check {
    enum maintenance_recovery_state state;
    const char *override_rule;
    const char *violation_details;
    const uint8_t *key;
    size_t key_length;
};

/* Checks the library instance of `executor`, which holds the recovered store, against `before` and
 * `after` as `check` says, then mount determinism by a second cold mount of the same flash, then
 * the write probe on the instance of the second mount. The second mount replaces the instance of
 * the executor. Sets `*rule_out` to the first check that fails, or NULL when all pass, and
 * `*details_out` to its details. `full_key_count` is the key count at which a store may refuse the
 * probe's new key. Returns NO_MEMORY or DEVICE_ERROR when the harness itself fails. */
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_check_recovery(struct maintenance_executor *executor, struct choice_driver *choices,
                           const struct maintenance_recovery_check *check,
                           const struct ref_model *before, const struct ref_model *after,
                           size_t full_key_count, const char **rule_out, const char **details_out);

#endif
