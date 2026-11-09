/* The oracle check of the store after the final recovery of a progress measure. */

#ifndef COMPARISON_PROGRESS_ORACLE_H
#define COMPARISON_PROGRESS_ORACLE_H

#include <stddef.h>

#include <comparison/comparison.h>
#include <workload/workload.h>

#include "session.h"

/* Checks the store of `session`, which holds the final recovery of the cut at `cut_step` of `run`,
 * with oracle_check_cut_atomicity: each workload key is read once, and the store must hold exactly
 * the state before or after the cut operation. `operations` are the operations of the run, as
 * comparison_generate_operations gives them. The reference of the check accepts a put or a delete
 * that the run accepted, and skips a refused put and every get. Writes the outcome to `oracle_out`
 * and sets its `checked` field. Returns INVALID_ARGUMENT for NULL pointers, a cut step outside the
 * run, and an operation index outside the workload; NO_MEMORY; and DEVICE_ERROR when a key or a
 * value cannot be encoded or the reference refuses a put. A store read that fails is not a status
 * of the call: the call returns OK, sets `execution_failed` and copies the status of the failed
 * read to `store_status`, and the check still reads every key. */
COMPARISON_WARN_UNUSED_RESULT enum comparison_status comparison_check_final_state(
    const struct comparison_session *session, const struct comparison_config *config,
    const struct comparison_run *run, const struct wl_operation *operations, size_t cut_step,
    struct comparison_progress_oracle *oracle_out);

#endif
