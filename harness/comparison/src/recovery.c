#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <comparison/comparison.h>
#include <scan/scan.h>
#include <workload/workload.h>

#include "session.h"

/* The generation of the probe write that checks a recovered store. The probe key is the key id
 * after the workload keys, so the probe never touches a key of the workload. */
#define COMPARISON_PROBE_GENERATION 1U

/* Replays the steps before the cut step on `session`. Each operation must answer with the status
 * that the measured run recorded, and each restart must mount; any difference is an I/O error. */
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
    const struct wl_operation probe = {.kind = WL_OPERATION_PUT,
                                       .key_id = config->key_count,
                                       .generation = COMPARISON_PROBE_GENERATION};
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

/* Runs the cut of the step at `cut_step`: replays the steps before it, cuts its middle flash
 * operation, and recovers. */
static enum comparison_status
comparison_run_cut(struct comparison_session *session, const struct comparison_config *config,
                   const struct comparison_run *run, const struct wl_operation *operations,
                   size_t cut_step, struct comparison_recovery *recovery_out)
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
        status = comparison_recover_after_cut(session, config, recovery_out);
    }
    if (status == COMPARISON_STATUS_OK) {
        recovery_out->step_index = cut_step;
        recovery_out->cut_operation_index = cut_operation;
    }
    return status;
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
    operations = calloc(config->operation_count, sizeof(*operations));
    status = operations == NULL ? COMPARISON_STATUS_NO_MEMORY : COMPARISON_STATUS_OK;
    if (status == COMPARISON_STATUS_OK &&
        wl_generate(config->workload_seed, config->key_count, operations,
                    config->operation_count) != WL_STATUS_OK) {
        status = COMPARISON_STATUS_DEVICE_ERROR;
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_create(config, library->target, &session);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_format(&session);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_run_cut(&session, config, run, operations, cut_step, recovery_out);
    }
    free(operations);
    comparison_session_destroy(&session);
    return status;
}
