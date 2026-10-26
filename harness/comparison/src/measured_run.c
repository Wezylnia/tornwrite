#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <comparison/comparison.h>
#include <scan/scan.h>
#include <workload/workload.h>

#include "session.h"

/* The comparison step kind of a workload operation kind. */
static enum comparison_step_kind comparison_step_kind_of(enum wl_operation_kind kind)
{
    switch (kind) {
    case WL_OPERATION_GET:
        return COMPARISON_STEP_GET;
    case WL_OPERATION_DELETE:
        return COMPARISON_STEP_DELETE;
    case WL_OPERATION_PUT:
    default:
        return COMPARISON_STEP_PUT;
    }
}

/* Reports whether the workload accepts `status` for an operation of `kind`: OK, NOT_FOUND for a
 * get or a delete, and NO_SPACE for a put. */
static bool comparison_status_expected(enum wl_operation_kind kind, enum kv_status status)
{
    if (status == KV_STATUS_OK) {
        return true;
    }
    return kind == WL_OPERATION_PUT ? status == KV_STATUS_NO_SPACE : status == KV_STATUS_NOT_FOUND;
}

/* Reports whether the arguments of a measured run are usable. */
static bool comparison_run_arguments_valid(const struct comparison_config *config,
                                           const struct comparison_library *library,
                                           const struct comparison_run *run)
{
    return config != NULL && library != NULL && library->target != NULL && run != NULL &&
           config->operation_count > 0U;
}

/* Counts the operations that a cold restart follows. */
static size_t comparison_count_restarts(const struct comparison_config *config)
{
    size_t restarts = 0U;

    for (uint32_t index = 0U; index < config->operation_count; ++index) {
        restarts += comparison_restart_due(config, index) ? 1U : 0U;
    }
    return restarts;
}

/* Allocates the steps of a run, one per operation and one per restart. */
static enum comparison_status comparison_allocate_steps(const struct comparison_config *config,
                                                        struct comparison_run *run)
{
    run->steps = calloc((size_t)config->operation_count + comparison_count_restarts(config),
                        sizeof(*run->steps));
    return run->steps == NULL ? COMPARISON_STATUS_NO_MEMORY : COMPARISON_STATUS_OK;
}

/* Appends a step that ran from the snapshot `before` to the snapshot `after`. */
static void comparison_append_step(struct comparison_run *run, enum comparison_step_kind kind,
                                   uint64_t operation_index, enum kv_status status,
                                   uint64_t base_operation_count,
                                   const struct comparison_work *before,
                                   const struct comparison_work *after)
{
    struct comparison_step *step = &run->steps[run->step_count];

    step->kind = kind;
    step->operation_index = operation_index;
    step->status = status;
    step->first_operation = before->operation_count - base_operation_count;
    step->work = comparison_work_between(after, before);
    ++run->step_count;
}

/* Runs the cold restart that follows an operation, and records it as a restart step. */
static enum comparison_status comparison_execute_restart(struct comparison_session *session,
                                                         uint64_t operation_index,
                                                         uint64_t base_operation_count,
                                                         struct comparison_run *run)
{
    struct comparison_work before = {0};
    struct comparison_work after = {0};
    enum scan_status mount_status = SCAN_STATUS_OK;
    enum comparison_status status = comparison_session_snapshot(session, &before);

    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_remount(session, false, &mount_status);
    }
    if (status == COMPARISON_STATUS_OK && mount_status != SCAN_STATUS_OK) {
        status = COMPARISON_STATUS_IO_ERROR;
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_snapshot(session, &after);
    }
    if (status == COMPARISON_STATUS_OK) {
        comparison_append_step(run, COMPARISON_STEP_RESTART, operation_index, KV_STATUS_OK,
                               base_operation_count, &before, &after);
        ++run->restart_count;
    }
    return status;
}

/* Runs the workload operation at `index`, records its step and runs the restart after it when one
 * is due. */
static enum comparison_status comparison_execute_operation(struct comparison_session *session,
                                                           const struct wl_operation *operations,
                                                           uint32_t index,
                                                           uint64_t base_operation_count,
                                                           struct comparison_run *run)
{
    const struct wl_operation *operation = &operations[index];
    struct comparison_work before = {0};
    struct comparison_work after = {0};
    enum kv_status status = KV_STATUS_OK;
    enum comparison_status result = comparison_session_snapshot(session, &before);

    if (result == COMPARISON_STATUS_OK) {
        result = comparison_session_apply(session, operation, &status);
    }
    if (result == COMPARISON_STATUS_OK && !comparison_status_expected(operation->kind, status)) {
        result = COMPARISON_STATUS_IO_ERROR;
    }
    if (result == COMPARISON_STATUS_OK) {
        result = comparison_session_snapshot(session, &after);
    }
    if (result == COMPARISON_STATUS_OK) {
        comparison_append_step(run, comparison_step_kind_of(operation->kind), index, status,
                               base_operation_count, &before, &after);
    }
    if (result == COMPARISON_STATUS_OK && comparison_restart_due(session->config, index)) {
        result = comparison_execute_restart(session, index, base_operation_count, run);
    }
    return result;
}

/* Runs every operation of the workload in order. */
static enum comparison_status comparison_execute_workload(struct comparison_session *session,
                                                          const struct wl_operation *operations,
                                                          uint64_t base_operation_count,
                                                          struct comparison_run *run)
{
    for (uint32_t index = 0U; index < session->config->operation_count; ++index) {
        const enum comparison_status status =
            comparison_execute_operation(session, operations, index, base_operation_count, run);

        if (status != COMPARISON_STATUS_OK) {
            return status;
        }
    }
    return COMPARISON_STATUS_OK;
}

/* Keeps the largest value of each field of `work` in `largest`. */
static void comparison_track_largest(struct comparison_flash_work *largest,
                                     const struct comparison_flash_work *work)
{
    largest->erase_count =
        work->erase_count > largest->erase_count ? work->erase_count : largest->erase_count;
    largest->program_count =
        work->program_count > largest->program_count ? work->program_count : largest->program_count;
    largest->program_bytes =
        work->program_bytes > largest->program_bytes ? work->program_bytes : largest->program_bytes;
    largest->read_count =
        work->read_count > largest->read_count ? work->read_count : largest->read_count;
    largest->read_bytes =
        work->read_bytes > largest->read_bytes ? work->read_bytes : largest->read_bytes;
}

/* Computes the latency of one kind of step from the simulated times of the steps of that kind. */
static enum comparison_status comparison_latency_of_kind(const struct comparison_run *run,
                                                         enum comparison_step_kind kind,
                                                         uint64_t *samples,
                                                         struct comparison_latency *latency_out)
{
    size_t count = 0U;

    for (size_t step = 0U; step < run->step_count; ++step) {
        if (run->steps[step].kind == kind) {
            samples[count] = run->steps[step].work.simulated_time_ns;
            ++count;
        }
    }
    return comparison_latency_from_samples(samples, count, latency_out);
}

/* Fills the latency of each kind, the largest work of a put and of a restart, and the payload and
 * refused puts. */
static enum comparison_status comparison_summarize(struct comparison_run *run)
{
    uint64_t *samples = calloc(run->step_count, sizeof(*samples));
    enum comparison_status status =
        samples == NULL ? COMPARISON_STATUS_NO_MEMORY : COMPARISON_STATUS_OK;

    for (size_t step = 0U; status == COMPARISON_STATUS_OK && step < run->step_count; ++step) {
        const struct comparison_step *entry = &run->steps[step];

        if (entry->kind == COMPARISON_STEP_PUT) {
            comparison_track_largest(&run->largest_put_work, &entry->work.flash);
            run->payload_bytes +=
                entry->status == KV_STATUS_OK ? WL_KEY_BYTES + WL_VALUE_BYTES : 0U;
            run->refused_put_count += entry->status == KV_STATUS_NO_SPACE ? 1U : 0U;
        }
        if (entry->kind == COMPARISON_STEP_RESTART) {
            comparison_track_largest(&run->largest_restart_work, &entry->work.flash);
        }
    }
    for (size_t kind = 0U; status == COMPARISON_STATUS_OK && kind < COMPARISON_STEP_KIND_COUNT;
         ++kind) {
        status = comparison_latency_of_kind(run, (enum comparison_step_kind)kind, samples,
                                            &run->latency[kind]);
    }
    free(samples);
    return status;
}

/* Fills the wear of the run from the erase counts before and after the workload. */
static void comparison_measure_wear(const struct comparison_config *config,
                                    const uint64_t *erases_before, const uint64_t *erases_after,
                                    struct comparison_run *run)
{
    struct comparison_wear *wear = &run->wear;

    wear->sector_count = config->geometry.sector_count;
    wear->endurance_erases = config->profile.endurance_erases;
    wear->min_sector_erase_count = UINT64_MAX;
    for (size_t sector = 0U; sector < wear->sector_count; ++sector) {
        const uint64_t erased = erases_after[sector] - erases_before[sector];

        wear->total_erase_count += erased;
        wear->min_sector_erase_count =
            erased < wear->min_sector_erase_count ? erased : wear->min_sector_erase_count;
        wear->max_sector_erase_count =
            erased > wear->max_sector_erase_count ? erased : wear->max_sector_erase_count;
    }
}

void comparison_run_destroy(struct comparison_run *run)
{
    if (run != NULL) {
        free(run->steps);
        memset(run, 0, sizeof(*run));
    }
}

/* Runs the workload on a formatted session and fills the steps, the totals, the wear and the
 * summaries of the run. */
static enum comparison_status comparison_measure_workload(struct comparison_session *session,
                                                          const struct comparison_config *config,
                                                          struct wl_operation *operations,
                                                          uint64_t *erases_before,
                                                          uint64_t *erases_after,
                                                          struct comparison_run *run)
{
    struct comparison_work base = {0};
    struct comparison_work end = {0};
    enum comparison_status status = comparison_session_snapshot(session, &base);

    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_erase_counts(session, erases_before);
    }
    if (status == COMPARISON_STATUS_OK &&
        wl_generate(config->workload_seed, config->key_count, operations,
                    config->operation_count) != WL_STATUS_OK) {
        status = COMPARISON_STATUS_DEVICE_ERROR;
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_execute_workload(session, operations, base.operation_count, run);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_snapshot(session, &end);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_erase_counts(session, erases_after);
    }
    if (status == COMPARISON_STATUS_OK) {
        run->total = comparison_work_between(&end, &base);
        comparison_measure_wear(config, erases_before, erases_after, run);
        status = comparison_summarize(run);
    }
    return status;
}

enum comparison_status comparison_measure_run(const struct comparison_config *config,
                                              const struct comparison_library *library,
                                              struct comparison_run *run_out)
{
    struct comparison_session session = {0};
    struct wl_operation *operations = NULL;
    uint64_t *erases_before = NULL;
    uint64_t *erases_after = NULL;
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (!comparison_run_arguments_valid(config, library, run_out)) {
        return status;
    }
    memset(run_out, 0, sizeof(*run_out));
    operations = calloc(config->operation_count, sizeof(*operations));
    erases_before = calloc(config->geometry.sector_count, sizeof(*erases_before));
    erases_after = calloc(config->geometry.sector_count, sizeof(*erases_after));
    status = operations == NULL || erases_before == NULL || erases_after == NULL
                 ? COMPARISON_STATUS_NO_MEMORY
                 : COMPARISON_STATUS_OK;
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_allocate_steps(config, run_out);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_create(config, library->target, &session);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_format(&session);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_measure_workload(&session, config, operations, erases_before,
                                             erases_after, run_out);
    }
    free(operations);
    free(erases_before);
    free(erases_after);
    comparison_session_destroy(&session);
    if (status != COMPARISON_STATUS_OK) {
        comparison_run_destroy(run_out);
    }
    return status;
}
