#ifndef MAINTENANCE_EXECUTOR_H
#define MAINTENANCE_EXECUTOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <maintenance/maintenance.h>
#include <refmodel/refmodel.h>
#include <scan/target.h>
#include <workload/workload.h>

/* The state of one run: the device and the library instance, the committed model, the model at
 * the take of the held snapshot (NULL when none is held), and the transaction in progress. */
struct maintenance_executor {
    const struct scan_target *target;
    struct fsim_device *device;
    void *adapter;
    struct kv_store store;
    uint32_t key_count;
    struct wl_operation *operations;
    size_t operation_count;
    uint64_t current_operation;
    struct ref_model *model;
    struct ref_model *snapshot_model;
    bool transaction_open;
    bool transaction_skipped;
    struct ref_model *staged_model;
    struct maintenance_summary summary;
    /* The deletions that the library refused with NO_SPACE. The summary keeps the fields of its
     * record, so the count is held here. */
    uint64_t refused_delete_count;
    /* The choice driver of the device, or NULL. */
    struct choice_driver *choices;
    /* Whether the run checks the store through the oracle and the held snapshot. A run without
     * checks makes the flash operations of the workload alone. */
    bool checks;
    /* Set by the last step: it put, deleted or committed what the library accepted, and the put
     * or delete ran inside a transaction. */
    bool step_accepted;
    bool step_in_transaction;
};

/* Builds the operations, the device with the choice driver `choices` (NULL for none), the library
 * instance and the models of a run; `checks` says whether the run checks the store. On failure
 * the executor holds what was built, and maintenance_executor_close releases it. */
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_executor_open(struct maintenance_executor *executor, const struct scan_target *target,
                          const struct maintenance_config *config, struct choice_driver *choices,
                          bool checks);

/* Creates in `*model_out` a model that tracks every workload key, so that the oracle checks each
 * key. The caller destroys it. */
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_model_create_tracked(uint32_t key_count, struct ref_model **model_out);

/* Releases everything that the executor holds. Accepts an executor that open left partly built. */
void maintenance_executor_close(struct maintenance_executor *executor);

/* Executes the operation at `index`, counted from 0, and checks it. A violation is recorded in the
 * summary and is not an error. */
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_executor_step(struct maintenance_executor *executor, size_t index);

/* Compares the final state with the model. */
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_executor_finish(struct maintenance_executor *executor);

/* Records the violation of the current operation. The run stops at the first one, so no step
 * records a second. */
void maintenance_note_violation(struct maintenance_executor *executor, const char *rule,
                                const char *details);

/* Compares every workload key of the store with `expected` through the oracle. A violation is
 * recorded under `override_rule`, or under the oracle's rule name when that is NULL. */
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_check_state(struct maintenance_executor *executor, const struct ref_model *expected,
                        const char *override_rule, const char *details);

/* Reads every workload key through the held snapshot and compares it with `expected`. A difference
 * is a snapshot_mismatch violation. */
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_compare_snapshot(struct maintenance_executor *executor,
                             const struct ref_model *expected);

/* Applies a put or a delete of one workload key to a model. */
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_model_put(struct ref_model *model, uint32_t key_id, uint32_t generation);
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_model_delete(struct ref_model *model, uint32_t key_id);

/* Reports whether a model holds a workload key. */
bool maintenance_model_has(const struct ref_model *model, uint32_t key_id);

/* Compares a value read from the store with the model: returns true when the model holds the key
 * with exactly these bytes, or lacks the key and `present` is false. */
bool maintenance_matches_model(const struct ref_model *model, uint32_t key_id, bool present,
                               const uint8_t *value, size_t value_length);

/* The transaction operations of the stream, in executor.c's dispatch: begin, a put or a delete
 * inside the transaction, and a commit or an abort. */
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_transaction_begin(struct maintenance_executor *executor);
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_transaction_operation(struct maintenance_executor *executor,
                                  const struct wl_operation *operation);
MAINTENANCE_WARN_UNUSED_RESULT enum maintenance_status
maintenance_transaction_end(struct maintenance_executor *executor, bool commit);

#endif
