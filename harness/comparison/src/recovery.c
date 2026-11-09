#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <comparison/comparison.h>
#include <scan/scan.h>
#include <workload/workload.h>

#include "progress_oracle.h"
#include "session.h"

/* The generation of the probe write that checks a recovered store. The probe key is the key id
 * after the workload keys, so the probe never touches a key of the workload. */
#define COMPARISON_PROBE_GENERATION 1U

/* Returns the probe write of `config`. */
static struct wl_operation comparison_probe(const struct comparison_config *config)
{
    return (struct wl_operation){.kind = WL_OPERATION_PUT,
                                 .key_id = config->key_count,
                                 .generation = COMPARISON_PROBE_GENERATION};
}

/* Performs a cold restart of the replay: the library is mounted again, and a failed mount is an I/O
 * error. */
static enum comparison_status comparison_replay_restart(struct comparison_session *session)
{
    enum scan_status mount_status = SCAN_STATUS_OK;
    enum comparison_status status = comparison_session_remount(session, false, &mount_status);

    if (status == COMPARISON_STATUS_OK && mount_status != SCAN_STATUS_OK) {
        status = COMPARISON_STATUS_IO_ERROR;
    }
    return status;
}

/* Applies one replayed operation. Its status must equal the status that the measured run recorded
 * for the step; a different status is an I/O error. */
static enum comparison_status comparison_replay_operation(struct comparison_session *session,
                                                          const struct comparison_step *recorded,
                                                          const struct wl_operation *operation)
{
    enum kv_status status = KV_STATUS_OK;
    enum comparison_status result = comparison_session_apply(session, operation, &status);

    if (result == COMPARISON_STATUS_OK && status != recorded->status) {
        result = COMPARISON_STATUS_IO_ERROR;
    }
    return result;
}

/* Replays the steps before the cut step on `session`, in the order of the measured run. */
static enum comparison_status comparison_replay_before_cut(struct comparison_session *session,
                                                           const struct comparison_run *run,
                                                           const struct wl_operation *operations,
                                                           size_t cut_step)
{
    enum comparison_status status = COMPARISON_STATUS_OK;

    for (size_t step = 0U; status == COMPARISON_STATUS_OK && step < cut_step; ++step) {
        const struct comparison_step *recorded = &run->steps[step];

        if (recorded->kind == COMPARISON_STEP_RESTART) {
            status = comparison_replay_restart(session);
        } else {
            status = comparison_replay_operation(session, recorded,
                                                 &operations[recorded->operation_index]);
        }
    }
    return status;
}

/* Recovers the flash after the power cut: mounts the library on the device that the cut left, and
 * when the mount succeeds, writes the probe. Fills the mount and the probe of `recovery_out`. */
static enum comparison_status comparison_recover_after_cut(struct comparison_session *session,
                                                           const struct comparison_config *config,
                                                           struct comparison_recovery *recovery_out)
{
    const struct wl_operation probe = comparison_probe(config);
    struct comparison_work before = {0};
    struct comparison_work after = {0};
    enum comparison_status status = comparison_session_snapshot(session, &before);

    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_remount(session, true, &recovery_out->mount_status);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_snapshot(session, &after);
    }
    if (status == COMPARISON_STATUS_OK) {
        recovery_out->recovery_work = comparison_work_between(&after, &before);
    }
    if (status == COMPARISON_STATUS_OK && recovery_out->mount_status == SCAN_STATUS_OK) {
        recovery_out->probed = true;
        status = comparison_session_apply(session, &probe, &recovery_out->probe_status);
    }
    return status;
}

/* Cuts the power at the middle flash operation of the step at `cut_step`, after replaying the steps
 * before it. Fills the step, the cut operation and the interrupted operation of `recovery_out`. The
 * device is interrupted when the call succeeds. */
static enum comparison_status comparison_cut_step(struct comparison_session *session,
                                                  const struct comparison_run *run,
                                                  const struct wl_operation *operations,
                                                  size_t cut_step,
                                                  struct comparison_recovery *recovery_out)
{
    const struct comparison_step *cut = &run->steps[cut_step];
    const uint64_t cut_operation = comparison_cut_operation_index(cut);
    struct comparison_work base = {0};
    struct comparison_work before_cut = {0};
    struct comparison_work after_cut = {0};
    bool interrupted = false;
    enum comparison_status status = comparison_session_snapshot(session, &base);

    if (status == COMPARISON_STATUS_OK) {
        status = comparison_replay_before_cut(session, run, operations, cut_step);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_arm_clean_cut(session, base.operation_count + cut_operation);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_snapshot(session, &before_cut);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_apply(session, &operations[cut->operation_index],
                                          &recovery_out->interrupted_status);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_snapshot(session, &after_cut);
        recovery_out->interrupted_operation_count =
            comparison_work_between(&after_cut, &before_cut).operation_count;
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_interrupted(session, &interrupted);
    }
    if (status == COMPARISON_STATUS_OK && !interrupted) {
        status = COMPARISON_STATUS_DEVICE_ERROR;
    }
    if (status == COMPARISON_STATUS_OK) {
        recovery_out->step_index = cut_step;
        recovery_out->cut_operation_index = cut_operation;
    }
    return status;
}

/* Creates a session for `config` on freshly formatted flash and cuts the step at `cut_step`, as
 * comparison_cut_step does. The caller destroys the session, also on failure. */
static enum comparison_status
comparison_open_cut(const struct comparison_config *config,
                    const struct comparison_library *library, const struct comparison_run *run,
                    const struct wl_operation *operations, size_t cut_step,
                    struct comparison_session *session, struct comparison_recovery *recovery_out)
{
    enum comparison_status status = comparison_session_create(config, library, session);

    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_format(session);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_cut_step(session, run, operations, cut_step, recovery_out);
    }
    return status;
}

/* Generates the operations of the workload of `config` into a new array that the caller frees. */
static enum comparison_status comparison_generate_operations(const struct comparison_config *config,
                                                             struct wl_operation **operations_out)
{
    *operations_out = calloc(config->operation_count, sizeof(**operations_out));
    if (*operations_out == NULL) {
        return COMPARISON_STATUS_NO_MEMORY;
    }
    if (wl_generate(config->workload_seed, config->key_count, *operations_out,
                    config->operation_count) != WL_STATUS_OK) {
        return COMPARISON_STATUS_DEVICE_ERROR;
    }
    return COMPARISON_STATUS_OK;
}

enum comparison_status comparison_measure_recovery(const struct comparison_config *config,
                                                   const struct comparison_library *library,
                                                   const struct comparison_run *run,
                                                   uint32_t cut_position,
                                                   struct comparison_recovery *recovery_out)
{
    struct comparison_session session = {0};
    struct wl_operation *operations = NULL;
    size_t cut_step = 0U;
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (config == NULL || library == NULL || library->target == NULL || run == NULL ||
        run->steps == NULL || recovery_out == NULL) {
        return status;
    }
    status = comparison_find_cut_step(run->steps, run->step_count, config->operation_count,
                                      cut_position, &cut_step);
    if (status != COMPARISON_STATUS_OK) {
        return status;
    }
    memset(recovery_out, 0, sizeof(*recovery_out));
    recovery_out->cut_position = cut_position;
    status = comparison_generate_operations(config, &operations);
    if (status == COMPARISON_STATUS_OK) {
        status =
            comparison_open_cut(config, library, run, operations, cut_step, &session, recovery_out);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_recover_after_cut(&session, config, recovery_out);
    }
    free(operations);
    comparison_session_destroy(&session);
    return status;
}

/* One recovery of the progress measure: whether the power cut it, its work, and its mount and
 * probe write. */
struct comparison_boot {
    bool interrupted;
    struct comparison_work work;
    enum scan_status mount_status;
    bool probed;
    enum kv_status probe_status;
};

/* Arms the cut of a recovery that may do `budget` flash operations, counted from the snapshot
 * `before`. */
static enum comparison_status comparison_arm_budget(struct comparison_session *session,
                                                    const struct comparison_work *before,
                                                    uint64_t budget)
{
    if (budget > UINT64_MAX - 1U - before->operation_count) {
        return COMPARISON_STATUS_COUNTER_OVERFLOW;
    }
    return comparison_session_arm_clean_cut(session, before->operation_count + budget + 1U);
}

/* Runs one recovery on the interrupted device of `session`: reopens it, mounts a new library
 * instance and, when the mount succeeds, writes the probe. With a budget above zero the power is
 * cut after that many flash operations. */
static enum comparison_status comparison_boot(struct comparison_session *session,
                                              const struct comparison_config *config,
                                              uint64_t budget, struct comparison_boot *boot_out)
{
    const struct wl_operation probe = comparison_probe(config);
    struct comparison_work before = {0};
    struct comparison_work after = {0};
    enum comparison_status status = comparison_session_reopen(session);

    memset(boot_out, 0, sizeof(*boot_out));
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_snapshot(session, &before);
    }
    if (status == COMPARISON_STATUS_OK && budget > 0U) {
        status = comparison_arm_budget(session, &before, budget);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_remount(session, false, &boot_out->mount_status);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_interrupted(session, &boot_out->interrupted);
    }
    if (status == COMPARISON_STATUS_OK && !boot_out->interrupted &&
        boot_out->mount_status == SCAN_STATUS_OK) {
        boot_out->probed = true;
        status = comparison_session_apply(session, &probe, &boot_out->probe_status);
        if (status == COMPARISON_STATUS_OK) {
            status = comparison_session_interrupted(session, &boot_out->interrupted);
        }
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_snapshot(session, &after);
        boot_out->work = comparison_work_between(&after, &before);
    }
    return status;
}

/* Copies the final recovery into the outcome. */
static void comparison_keep_final(const struct comparison_boot *boot,
                                  struct comparison_recovery_progress *progress_out)
{
    progress_out->final_work = boot->work;
    progress_out->mount_status = boot->mount_status;
    progress_out->probed = boot->probed;
    progress_out->probe_status = boot->probe_status;
}

/* Runs the interrupted recoveries on the cut device of `session`, then the final recovery, and
 * checks the store after the final recovery. */
static enum comparison_status
comparison_run_interrupted(struct comparison_session *session,
                           const struct comparison_config *config, const struct comparison_run *run,
                           const struct wl_operation *operations, size_t cut_step,
                           struct comparison_recovery_progress *progress_out)
{
    struct comparison_work first = {0};
    struct comparison_work last = {0};
    struct comparison_boot boot = {0};
    enum comparison_status status = comparison_session_snapshot(session, &first);

    last = first;
    while (status == COMPARISON_STATUS_OK &&
           progress_out->interrupted_count < progress_out->interruption_count) {
        status = comparison_boot(session, config, progress_out->budget_operation_count, &boot);
        if (status != COMPARISON_STATUS_OK || !boot.interrupted) {
            break;
        }
        progress_out->interrupted_works[progress_out->interrupted_count] = boot.work;
        ++progress_out->interrupted_count;
        status = comparison_session_snapshot(session, &last);
    }
    progress_out->interrupted_work = comparison_work_between(&last, &first);
    if (status == COMPARISON_STATUS_OK &&
        progress_out->interrupted_count < progress_out->interruption_count) {
        progress_out->finished_within_budget = true;
    } else if (status == COMPARISON_STATUS_OK) {
        status = comparison_boot(session, config, 0U, &boot);
    }
    if (status == COMPARISON_STATUS_OK) {
        comparison_keep_final(&boot, progress_out);
    }
    if (status == COMPARISON_STATUS_OK && progress_out->mount_status == SCAN_STATUS_OK) {
        status = comparison_check_final_state(session, config, run, operations, cut_step,
                                              &progress_out->oracle);
    }
    return status;
}

/* Measures the reference recovery of the cut at `cut_step` on its own session, and sets the cut
 * fields, the reference work and the budget of `progress_out`. */
static enum comparison_status comparison_measure_reference(
    const struct comparison_config *config, const struct comparison_library *library,
    const struct comparison_run *run, const struct wl_operation *operations, size_t cut_step,
    struct comparison_recovery_progress *progress_out)
{
    struct comparison_session session = {0};
    struct comparison_recovery cut = {0};
    struct comparison_boot boot = {0};
    enum comparison_status status =
        comparison_open_cut(config, library, run, operations, cut_step, &session, &cut);

    if (status == COMPARISON_STATUS_OK) {
        status = comparison_boot(&session, config, 0U, &boot);
    }
    if (status == COMPARISON_STATUS_OK) {
        const uint64_t operations_of_reference = boot.work.operation_count;

        progress_out->step_index = cut.step_index;
        progress_out->cut_operation_index = cut.cut_operation_index;
        progress_out->reference_work = boot.work;
        const uint32_t divisor = progress_out->budget_divisor;

        progress_out->budget_operation_count =
            operations_of_reference / divisor + (operations_of_reference % divisor != 0U ? 1U : 0U);
    }
    comparison_session_destroy(&session);
    return status;
}

/* Cuts the step at `cut_step` on a new session and runs the interrupted and the final recoveries.
 */
static enum comparison_status comparison_measure_interrupted(
    const struct comparison_config *config, const struct comparison_library *library,
    const struct comparison_run *run, const struct wl_operation *operations, size_t cut_step,
    struct comparison_recovery_progress *progress_out)
{
    struct comparison_session session = {0};
    struct comparison_recovery cut = {0};
    enum comparison_status status =
        comparison_open_cut(config, library, run, operations, cut_step, &session, &cut);

    if (status == COMPARISON_STATUS_OK) {
        status =
            comparison_run_interrupted(&session, config, run, operations, cut_step, progress_out);
    }
    comparison_session_destroy(&session);
    return status;
}

enum comparison_status comparison_measure_recovery_progress(
    const struct comparison_config *config, const struct comparison_library *library,
    const struct comparison_run *run, uint32_t cut_position, uint32_t interruption_count,
    uint32_t budget_divisor, struct comparison_recovery_progress *progress_out)
{
    struct wl_operation *operations = NULL;
    size_t cut_step = 0U;
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (config == NULL || library == NULL || library->target == NULL || run == NULL ||
        run->steps == NULL || progress_out == NULL ||
        interruption_count > COMPARISON_PROGRESS_MAX_INTERRUPTIONS || budget_divisor == 0U) {
        return status;
    }
    status = comparison_find_cut_step(run->steps, run->step_count, config->operation_count,
                                      cut_position, &cut_step);
    if (status != COMPARISON_STATUS_OK) {
        return status;
    }
    memset(progress_out, 0, sizeof(*progress_out));
    progress_out->cut_position = cut_position;
    progress_out->interruption_count = interruption_count;
    progress_out->budget_divisor = budget_divisor;
    status = comparison_generate_operations(config, &operations);
    if (status == COMPARISON_STATUS_OK) {
        status =
            comparison_measure_reference(config, library, run, operations, cut_step, progress_out);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_measure_interrupted(config, library, run, operations, cut_step,
                                                progress_out);
    }
    free(operations);
    return status;
}
