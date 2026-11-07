#ifndef SCAN_WORKLOAD_INTERNAL_H
#define SCAN_WORKLOAD_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <scan/workload_sample.h>

#include "scan_internal.h"

/* Shared by the workload run (workload_run.c) and the sampled campaign (workload_sample.c). */

/* One step of the workload: an operation, or the restart after it. `last_operation` is the last
 * flash operation of the step, counted from the first after formatting; the steps are consecutive,
 * so a step holds the flash operations after the previous step's last one. `changes_state` is set
 * for a put or a delete that the library accepted. */
struct workload_step {
    uint64_t last_operation;
    uint64_t workload_operation;
    enum scan_workload_step kind;
    bool changes_state;
};

/* The uninterrupted workload: its operations, its steps, and the kind and address of each of its
 * flash operations after formatting, in `trace`. */
struct workload_measure {
    struct wl_operation *operations;
    struct workload_step *steps;
    size_t step_count;
    struct scan_update_trace trace;
    uint64_t refused_put_count;
    uint64_t restart_count;
    /* Whether each key id is live after the steps measured so far, and how many are. */
    bool *live;
    size_t live_count;
    /* The fewest live keys (at least one) at which the library refused a put of a new key or a
     * delete, or 0. */
    size_t full_key_count;
};

/* Runs the workload of `config` on `target` once without a fault and fills `measure_out`, which
 * the caller releases with workload_measure_destroy in every case. Returns the statuses of
 * scan_run_workload_sampling for the uninterrupted workload. */
SCAN_WARN_UNUSED_RESULT enum scan_status
workload_measure_run(const struct scan_target *target, const struct scan_workload_config *config,
                     struct workload_measure *measure_out);

void workload_measure_destroy(struct workload_measure *measure);

/* Creates the case of one sample: a freshly formatted flash attached to `choices`, with the models
 * and the probe key of the workload. The caller destroys it with scan_case_destroy. */
SCAN_WARN_UNUSED_RESULT enum scan_status
workload_case_create(const struct scan_target *target, const struct scan_workload_config *config,
                     struct choice_driver *choices, struct scan_case *scan_case);

/* Runs the steps of the workload on the case until the device is interrupted, and sets
 * `*interrupted_step_out` to the index of the step that the cut stopped. Returns DEVICE_ERROR when
 * the workload ends without an interruption. */
SCAN_WARN_UNUSED_RESULT enum scan_status
workload_run_until_cut(struct scan_case *scan_case, struct choice_driver *choices,
                       const struct scan_workload_config *config,
                       const struct workload_measure *measure, size_t *interrupted_step_out);

/* Fills the models of the case: `before` with the state after the steps before `step_index`, and
 * `after` with the state after that step; `key` becomes the step's key. */
SCAN_WARN_UNUSED_RESULT enum scan_status
workload_fill_models(struct scan_case *scan_case, const struct scan_workload_config *config,
                     const struct workload_measure *measure, size_t step_index);

#endif
