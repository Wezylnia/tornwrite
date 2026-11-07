#include <stdlib.h>
#include <string.h>

#include "workload_internal.h"

/* The generation of the write probe's value. */
#define WORKLOAD_PROBE_GENERATION 1U

void workload_measure_destroy(struct workload_measure *measure)
{
    free(measure->operations);
    free(measure->steps);
    free(measure->trace.operations);
    free(measure->live);
    memset(measure, 0, sizeof(*measure));
}

/* Reports whether a restart follows the operation at `index`, counted from 0: after every
 * restart interval of operations but the last. */
static bool workload_restart_due(const struct scan_workload_config *config, uint32_t index)
{
    return config->restart_interval > 0U && (index + 1U) % config->restart_interval == 0U &&
           index + 1U < config->operation_count;
}

static enum scan_workload_step workload_step_kind(enum wl_operation_kind kind)
{
    switch (kind) {
    case WL_OPERATION_GET:
        return SCAN_WORKLOAD_STEP_GET;
    case WL_OPERATION_DELETE:
        return SCAN_WORKLOAD_STEP_DELETE;
    case WL_OPERATION_PUT:
    default:
        return SCAN_WORKLOAD_STEP_PUT;
    }
}

/* Reports whether the uninterrupted workload accepts `status` for an operation of `kind`: OK,
 * NOT_FOUND for a get or a delete, and NO_SPACE for a put or a delete. */
static bool workload_status_expected(enum wl_operation_kind kind, enum kv_status status)
{
    if (status == KV_STATUS_OK) {
        return true;
    }
    if (status == KV_STATUS_NO_SPACE) {
        return kind == WL_OPERATION_PUT || kind == WL_OPERATION_DELETE;
    }
    return kind != WL_OPERATION_PUT && status == KV_STATUS_NOT_FOUND;
}

/* Applies one workload operation through kvapi and sets `*status_out` to the library's status. */
static enum scan_status workload_apply(const struct scan_case *scan_case,
                                       const struct wl_operation *operation,
                                       enum kv_status *status_out)
{
    const struct kv_store store = scan_case_store(scan_case);
    uint8_t key[WL_KEY_BYTES];
    uint8_t value[WL_VALUE_BYTES];
    size_t value_length = 0U;

    if (wl_encode_key(operation->key_id, key) != WL_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (operation->kind == WL_OPERATION_GET) {
        *status_out =
            store.get(store.context, key, sizeof(key), value, sizeof(value), &value_length);
        return SCAN_STATUS_OK;
    }
    if (operation->kind == WL_OPERATION_DELETE) {
        *status_out = store.remove(store.context, key, sizeof(key));
        return SCAN_STATUS_OK;
    }
    if (wl_encode_value(operation->key_id, operation->generation, value) != WL_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *status_out = store.put(store.context, key, sizeof(key), value, sizeof(value));
    return SCAN_STATUS_OK;
}

/* Drops the instance and mounts the flash with a new one. */
static enum scan_status workload_restart(struct scan_case *scan_case, struct choice_driver *choices)
{
    scan_destroy_adapter(scan_case);
    const enum scan_status status = scan_create_adapter(scan_case, choices);
    return status == SCAN_STATUS_OK ? scan_case_mount(scan_case) : status;
}

enum scan_status workload_case_create(const struct scan_target *target,
                                      const struct scan_workload_config *config,
                                      struct choice_driver *choices, struct scan_case *scan_case)
{
    const struct scan_campaign campaign = {.target = target,
                                           .geometry = config->flash_geometry,
                                           .retry_interrupted_update = false,
                                           .filler_put_count = 0U,
                                           .preload_before_update = false};
    enum scan_status status = scan_case_mount_empty(&campaign, choices, scan_case);

    if (status != SCAN_STATUS_OK) {
        return status;
    }
    if (ref_model_create(config->key_count, WL_KEY_BYTES, WL_VALUE_BYTES, &scan_case->before) !=
            REF_STATUS_OK ||
        ref_model_create(config->key_count, WL_KEY_BYTES, WL_VALUE_BYTES, &scan_case->after) !=
            REF_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    if (wl_encode_key(config->key_count, scan_case->probe_key) != WL_STATUS_OK ||
        wl_encode_value(config->key_count, WORKLOAD_PROBE_GENERATION, scan_case->probe_value) !=
            WL_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return SCAN_STATUS_OK;
}

/* Allocates the operations and the steps of a measure and generates the operations. */
static enum scan_status workload_measure_allocate(const struct scan_workload_config *config,
                                                  struct workload_measure *measure)
{
    const size_t restarts = config->restart_interval == 0U
                                ? 0U
                                : (config->operation_count - 1U) / config->restart_interval;

    measure->operations = calloc(config->operation_count, sizeof(*measure->operations));
    measure->steps = calloc((size_t)config->operation_count + restarts, sizeof(*measure->steps));
    measure->live = calloc(config->key_count, sizeof(*measure->live));
    if (measure->operations == NULL || measure->steps == NULL || measure->live == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    switch (wl_generate(config->workload_seed, config->key_count, measure->operations,
                        config->operation_count)) {
    case WL_STATUS_OK:
        return SCAN_STATUS_OK;
    case WL_STATUS_NO_MEMORY:
        return SCAN_STATUS_NO_MEMORY;
    default:
        return SCAN_STATUS_DEVICE_ERROR;
    }
}

/* Records a step that ends at the device's current operation. */
static enum scan_status workload_add_step(const struct scan_case *scan_case,
                                          struct workload_measure *measure,
                                          uint32_t workload_operation, enum scan_workload_step kind,
                                          bool changes_state)
{
    uint64_t next = 0U;

    if (scan_next_operation_index(scan_case, &next) != SCAN_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    measure->steps[measure->step_count] =
        (struct workload_step){.last_operation = next - 1U - measure->trace.base_operation_count,
                               .workload_operation = workload_operation,
                               .kind = kind,
                               .changes_state = changes_state};
    ++measure->step_count;
    return SCAN_STATUS_OK;
}

/* Follows the live keys through an operation that the library answered with `status`, and notes
 * the live count at which it refused a put of a new key or a delete. A refusal with no live key
 * leaves the threshold unchanged, as in the maintenance measure. */
static void workload_note_live_keys(struct workload_measure *measure,
                                    const struct wl_operation *operation, enum kv_status status)
{
    bool *live = &measure->live[operation->key_id];
    const bool refused_new_key = operation->kind == WL_OPERATION_PUT && !*live;
    const bool refused_delete = operation->kind == WL_OPERATION_DELETE;

    if (status == KV_STATUS_NO_SPACE && (refused_new_key || refused_delete) &&
        measure->live_count > 0U &&
        (measure->full_key_count == 0U || measure->live_count < measure->full_key_count)) {
        measure->full_key_count = measure->live_count;
    }
    if (status != KV_STATUS_OK || operation->kind == WL_OPERATION_GET ||
        *live == (operation->kind == WL_OPERATION_PUT)) {
        return;
    }
    *live = operation->kind == WL_OPERATION_PUT;
    measure->live_count = *live ? measure->live_count + 1U : measure->live_count - 1U;
}

/* Applies the operation at `index` of the uninterrupted workload and records its step, then the
 * restart after it when one is due. */
static enum scan_status workload_measure_step(struct scan_case *scan_case,
                                              const struct scan_workload_config *config,
                                              struct workload_measure *measure, uint32_t index)
{
    const struct wl_operation *operation = &measure->operations[index];
    enum kv_status kv_status = KV_STATUS_OK;
    enum scan_status status = workload_apply(scan_case, operation, &kv_status);

    if (status != SCAN_STATUS_OK) {
        return status;
    }
    if (!workload_status_expected(operation->kind, kv_status)) {
        return SCAN_STATUS_IO_ERROR;
    }
    measure->refused_put_count +=
        operation->kind == WL_OPERATION_PUT && kv_status == KV_STATUS_NO_SPACE ? 1U : 0U;
    workload_note_live_keys(measure, operation, kv_status);
    status = workload_add_step(scan_case, measure, index + 1U, workload_step_kind(operation->kind),
                               operation->kind != WL_OPERATION_GET && kv_status == KV_STATUS_OK);
    if (status != SCAN_STATUS_OK || !workload_restart_due(config, index)) {
        return status;
    }
    status = workload_restart(scan_case, NULL);
    if (status == SCAN_STATUS_OK) {
        ++measure->restart_count;
        status =
            workload_add_step(scan_case, measure, index + 1U, SCAN_WORKLOAD_STEP_RESTART, false);
    }
    return status;
}

enum scan_status workload_measure_run(const struct scan_target *target,
                                      const struct scan_workload_config *config,
                                      struct workload_measure *measure_out)
{
    struct scan_case scan_case = {0};
    uint64_t next = 0U;

    memset(measure_out, 0, sizeof(*measure_out));
    measure_out->full_key_count = target->key_limit;
    enum scan_status status = workload_measure_allocate(config, measure_out);
    if (status == SCAN_STATUS_OK) {
        status = workload_case_create(target, config, NULL, &scan_case);
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_next_operation_index(&scan_case, &next);
    }
    if (status == SCAN_STATUS_OK) {
        measure_out->trace.base_operation_count = next - 1U;
        status = fsim_device_set_operation_observer(scan_case.device, scan_record_update_operation,
                                                    &measure_out->trace) == FSIM_STATUS_OK
                     ? SCAN_STATUS_OK
                     : SCAN_STATUS_DEVICE_ERROR;
    }
    for (uint32_t index = 0U; status == SCAN_STATUS_OK && index < config->operation_count;
         ++index) {
        status = workload_measure_step(&scan_case, config, measure_out, index);
    }
    if (status == SCAN_STATUS_OK && measure_out->trace.growth_failed) {
        status = SCAN_STATUS_NO_MEMORY;
    }
    scan_case_destroy(&scan_case);
    return status;
}

/* Sets `*stopped_out` when the device is interrupted, and then `*interrupted_step_out` to
 * `step_index`. */
static enum scan_status workload_note_cut(const struct scan_case *scan_case, size_t step_index,
                                          size_t *interrupted_step_out, bool *stopped_out)
{
    if (fsim_device_is_interrupted(scan_case->device, stopped_out) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (*stopped_out) {
        *interrupted_step_out = step_index;
    }
    return SCAN_STATUS_OK;
}

enum scan_status workload_run_until_cut(struct scan_case *scan_case, struct choice_driver *choices,
                                        const struct scan_workload_config *config,
                                        const struct workload_measure *measure,
                                        size_t *interrupted_step_out)
{
    size_t step_index = 0U;
    bool stopped = false;
    enum scan_status status = SCAN_STATUS_OK;

    for (uint32_t index = 0U;
         status == SCAN_STATUS_OK && !stopped && index < config->operation_count; ++index) {
        enum kv_status kv_status = KV_STATUS_OK;

        status = workload_apply(scan_case, &measure->operations[index], &kv_status);
        if (status == SCAN_STATUS_OK) {
            status = workload_note_cut(scan_case, step_index, interrupted_step_out, &stopped);
        }
        ++step_index;
        if (status == SCAN_STATUS_OK && !stopped && workload_restart_due(config, index)) {
            const enum scan_status restart_status = workload_restart(scan_case, choices);

            status = workload_note_cut(scan_case, step_index, interrupted_step_out, &stopped);
            status = status == SCAN_STATUS_OK && !stopped ? restart_status : status;
            ++step_index;
        }
    }
    return status == SCAN_STATUS_OK && !stopped ? SCAN_STATUS_DEVICE_ERROR : status;
}

/* Applies the state change of each step before `end` to `model`, and tracks every workload key. */
static enum scan_status workload_apply_steps(struct ref_model *model,
                                             const struct scan_workload_config *config,
                                             const struct workload_measure *measure, size_t end)
{
    uint8_t key[WL_KEY_BYTES];
    uint8_t value[WL_VALUE_BYTES];

    for (uint32_t key_id = 0U; key_id < config->key_count; ++key_id) {
        if (wl_encode_key(key_id, key) != WL_STATUS_OK ||
            ref_model_track_key(model, key, sizeof(key)) != REF_STATUS_OK) {
            return SCAN_STATUS_DEVICE_ERROR;
        }
    }
    for (size_t index = 0U; index < end; ++index) {
        const struct workload_step *step = &measure->steps[index];
        const struct wl_operation *operation = &measure->operations[step->workload_operation - 1U];
        enum ref_status status = REF_STATUS_OK;

        if (!step->changes_state) {
            continue;
        }
        if (wl_encode_key(operation->key_id, key) != WL_STATUS_OK ||
            wl_encode_value(operation->key_id, operation->generation, value) != WL_STATUS_OK) {
            return SCAN_STATUS_DEVICE_ERROR;
        }
        status = operation->kind == WL_OPERATION_PUT
                     ? ref_model_put(model, key, sizeof(key), value, sizeof(value))
                     : ref_model_delete(model, key, sizeof(key));
        if (status != REF_STATUS_OK) {
            return SCAN_STATUS_DEVICE_ERROR;
        }
    }
    return SCAN_STATUS_OK;
}

enum scan_status workload_fill_models(struct scan_case *scan_case,
                                      const struct scan_workload_config *config,
                                      const struct workload_measure *measure, size_t step_index)
{
    const struct workload_step *step = &measure->steps[step_index];
    const struct wl_operation *operation = &measure->operations[step->workload_operation - 1U];
    enum scan_status status = workload_apply_steps(scan_case->before, config, measure, step_index);

    if (status == SCAN_STATUS_OK) {
        status = workload_apply_steps(scan_case->after, config, measure,
                                      step->changes_state ? step_index + 1U : step_index);
    }
    if (status == SCAN_STATUS_OK &&
        wl_encode_key(operation->key_id, scan_case->key) != WL_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    return status;
}
