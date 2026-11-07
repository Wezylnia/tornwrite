#include "executor.h"

#include <stdlib.h>
#include <string.h>

#include <oracle/oracle.h>

static enum maintenance_status maintenance_from_workload(enum wl_status status)
{
    switch (status) {
    case WL_STATUS_OK:
        return MAINTENANCE_STATUS_OK;
    case WL_STATUS_NO_MEMORY:
        return MAINTENANCE_STATUS_NO_MEMORY;
    case WL_STATUS_INVALID_ARGUMENT:
    case WL_STATUS_COUNTER_OVERFLOW:
    case WL_STATUS_CHOICE_ERROR:
    default:
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
}

enum maintenance_status maintenance_model_create_tracked(uint32_t key_count,
                                                         struct ref_model **model_out)
{
    if (ref_model_create(key_count, WL_KEY_BYTES, WL_VALUE_BYTES, model_out) != REF_STATUS_OK) {
        return MAINTENANCE_STATUS_NO_MEMORY;
    }
    for (uint32_t key_id = 0U; key_id < key_count; ++key_id) {
        uint8_t key[WL_KEY_BYTES];

        if (wl_encode_key(key_id, key) != WL_STATUS_OK ||
            ref_model_track_key(*model_out, key, sizeof(key)) != REF_STATUS_OK) {
            return MAINTENANCE_STATUS_INVALID_ARGUMENT;
        }
    }
    return MAINTENANCE_STATUS_OK;
}

enum maintenance_status maintenance_executor_open(struct maintenance_executor *executor,
                                                  const struct scan_target *target,
                                                  const struct maintenance_config *config,
                                                  struct choice_driver *choices, bool checks)
{
    memset(executor, 0, sizeof(*executor));
    executor->target = target;
    executor->choices = choices;
    executor->checks = checks;
    executor->key_count = config->key_count;
    if (config->preload_key_count > config->key_count) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    const size_t preload = config->preload_key_count;
    executor->operation_count = preload + config->operation_count;
    executor->operations = calloc(executor->operation_count, sizeof(*executor->operations));
    if (executor->operations == NULL) {
        return MAINTENANCE_STATUS_NO_MEMORY;
    }
    for (size_t index = 0U; index < preload; ++index) {
        executor->operations[index] = (struct wl_operation){
            .kind = WL_OPERATION_PUT, .key_id = (uint32_t)index, .generation = 0U};
    }
    const enum maintenance_status status = maintenance_from_workload(
        wl_generate_mixed(config->workload_seed, config->key_count, &config->mix,
                          executor->operations + preload, config->operation_count));
    if (status != MAINTENANCE_STATUS_OK) {
        return status;
    }
    if (fsim_device_create(&config->geometry, &fsim_profile_generic_nor, &executor->device) !=
            FSIM_STATUS_OK ||
        fsim_device_set_choice_driver(executor->device, choices) != FSIM_STATUS_OK ||
        target->create(executor->device, &executor->adapter) != SCAN_STATUS_OK ||
        target->format_and_mount(executor->adapter) != SCAN_STATUS_OK) {
        return MAINTENANCE_STATUS_DEVICE_ERROR;
    }
    executor->store = target->as_store(executor->adapter);
    return maintenance_model_create_tracked(executor->key_count, &executor->model);
}

void maintenance_executor_close(struct maintenance_executor *executor)
{
    ref_model_destroy(executor->staged_model);
    ref_model_destroy(executor->snapshot_model);
    ref_model_destroy(executor->model);
    if (executor->target != NULL) {
        executor->target->destroy(executor->adapter);
    }
    fsim_device_destroy(executor->device);
    free(executor->operations);
    memset(executor, 0, sizeof(*executor));
}

/* The oracle's rule for a read that the model contradicts: a key that the model holds that the
 * library denies or changes is a missing write, and a value for a key that the model lacks is a
 * ghost. */
static const char *maintenance_contradiction_rule(const struct maintenance_executor *executor,
                                                  uint32_t key_id)
{
    return oracle_rule_name(maintenance_model_has(executor->model, key_id)
                                ? ORACLE_RULE_CONFIRMED_WRITE_MISSING
                                : ORACLE_RULE_GHOST_VALUE);
}

static enum maintenance_status maintenance_execute_get(struct maintenance_executor *executor,
                                                       const struct wl_operation *operation)
{
    uint8_t key[WL_KEY_BYTES];
    uint8_t value[WL_VALUE_BYTES] = {0U};
    size_t length = 0U;

    if (wl_encode_key(operation->key_id, key) != WL_STATUS_OK) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    const enum kv_status status = executor->store.get(executor->store.context, key, sizeof(key),
                                                      value, sizeof(value), &length);
    if (status != KV_STATUS_OK && status != KV_STATUS_NOT_FOUND) {
        return MAINTENANCE_STATUS_IO_ERROR;
    }
    ++executor->summary.executed_count[WL_OPERATION_GET];
    if (!maintenance_matches_model(executor->model, operation->key_id, status == KV_STATUS_OK,
                                   value, length)) {
        maintenance_note_violation(executor,
                                   maintenance_contradiction_rule(executor, operation->key_id),
                                   "a get contradicts the model");
    }
    return MAINTENANCE_STATUS_OK;
}

static enum maintenance_status maintenance_execute_put(struct maintenance_executor *executor,
                                                       const struct wl_operation *operation)
{
    uint8_t key[WL_KEY_BYTES];
    uint8_t value[WL_VALUE_BYTES];

    if (wl_encode_key(operation->key_id, key) != WL_STATUS_OK ||
        wl_encode_value(operation->key_id, operation->generation, value) != WL_STATUS_OK) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    const enum kv_status status =
        executor->store.put(executor->store.context, key, sizeof(key), value, sizeof(value));
    if (status == KV_STATUS_NO_SPACE) {
        ++executor->summary.refused_put_count;
    } else if (status != KV_STATUS_OK) {
        return MAINTENANCE_STATUS_IO_ERROR;
    } else if (maintenance_model_put(executor->model, operation->key_id, operation->generation) !=
               MAINTENANCE_STATUS_OK) {
        return MAINTENANCE_STATUS_NO_MEMORY;
    } else {
        executor->step_accepted = true;
    }
    ++executor->summary.executed_count[WL_OPERATION_PUT];
    return maintenance_check_state(executor, executor->model, NULL,
                                   "the state after a put differs from the model");
}

static enum maintenance_status maintenance_execute_delete(struct maintenance_executor *executor,
                                                          const struct wl_operation *operation)
{
    uint8_t key[WL_KEY_BYTES];

    if (wl_encode_key(operation->key_id, key) != WL_STATUS_OK) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    const enum kv_status status = executor->store.remove(executor->store.context, key, sizeof(key));
    if (status == KV_STATUS_NO_SPACE) {
        ++executor->refused_delete_count;
        ++executor->summary.executed_count[WL_OPERATION_DELETE];
        return maintenance_check_state(executor, executor->model, NULL,
                                       "the state after a refused delete differs from the model");
    }
    if (status != KV_STATUS_OK && status != KV_STATUS_NOT_FOUND) {
        return MAINTENANCE_STATUS_IO_ERROR;
    }
    ++executor->summary.executed_count[WL_OPERATION_DELETE];
    const bool held = maintenance_model_has(executor->model, operation->key_id);
    if (held != (status == KV_STATUS_OK)) {
        maintenance_note_violation(executor,
                                   maintenance_contradiction_rule(executor, operation->key_id),
                                   "a delete contradicts the model");
        return MAINTENANCE_STATUS_OK;
    }
    if (held &&
        maintenance_model_delete(executor->model, operation->key_id) != MAINTENANCE_STATUS_OK) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    executor->step_accepted = held;
    return maintenance_check_state(executor, executor->model, NULL,
                                   "the state after a delete differs from the model");
}

/* Drops the library instance and mounts the flash with a new one, which drops the held snapshot. */
static enum maintenance_status maintenance_execute_restart(struct maintenance_executor *executor)
{
    executor->target->destroy(executor->adapter);
    executor->adapter = NULL;
    if (executor->target->create(executor->device, &executor->adapter) != SCAN_STATUS_OK ||
        executor->target->mount(executor->adapter) != SCAN_STATUS_OK) {
        return MAINTENANCE_STATUS_DEVICE_ERROR;
    }
    executor->store = executor->target->as_store(executor->adapter);
    ref_model_destroy(executor->snapshot_model);
    executor->snapshot_model = NULL;
    ++executor->summary.executed_count[WL_OPERATION_RESTART];
    return maintenance_check_state(executor, executor->model, NULL,
                                   "the state after a restart differs from the model");
}

static enum maintenance_status maintenance_execute_collect(struct maintenance_executor *executor)
{
    const struct kv_maintenance *maintenance = executor->store.maintenance;

    if (maintenance == NULL || maintenance->collect == NULL) {
        ++executor->summary.skipped_count[WL_OPERATION_COLLECT];
        return MAINTENANCE_STATUS_OK;
    }
    const enum kv_status status = maintenance->collect(executor->store.context);
    if (status != KV_STATUS_OK && status != KV_STATUS_NO_SPACE) {
        return MAINTENANCE_STATUS_IO_ERROR;
    }
    ++executor->summary.executed_count[WL_OPERATION_COLLECT];
    return maintenance_check_state(executor, executor->model,
                                   MAINTENANCE_RULE_COLLECT_CHANGED_CONTENT,
                                   "the content after a collect differs from before");
}

static bool maintenance_snapshots_supported(const struct kv_store *store)
{
    return store->maintenance != NULL && store->maintenance->snapshot_take != NULL &&
           store->maintenance->snapshot_get != NULL;
}

/* Reads the held snapshot against the model at its take, then takes a new one and reads that
 * against the current model. */
static enum maintenance_status
maintenance_execute_snapshot_check(struct maintenance_executor *executor)
{
    if (!maintenance_snapshots_supported(&executor->store)) {
        ++executor->summary.skipped_count[WL_OPERATION_SNAPSHOT_CHECK];
        return MAINTENANCE_STATUS_OK;
    }
    ++executor->summary.executed_count[WL_OPERATION_SNAPSHOT_CHECK];
    if (executor->snapshot_model != NULL) {
        const enum maintenance_status status =
            maintenance_compare_snapshot(executor, executor->snapshot_model);
        if (status != MAINTENANCE_STATUS_OK || executor->summary.violation.rule != NULL) {
            return status;
        }
    }
    if (executor->store.maintenance->snapshot_take(executor->store.context) != KV_STATUS_OK) {
        return MAINTENANCE_STATUS_IO_ERROR;
    }
    ref_model_destroy(executor->snapshot_model);
    executor->snapshot_model = NULL;
    if (ref_model_clone(executor->model, &executor->snapshot_model) != REF_STATUS_OK) {
        return MAINTENANCE_STATUS_NO_MEMORY;
    }
    return maintenance_compare_snapshot(executor, executor->snapshot_model);
}

enum maintenance_status maintenance_executor_step(struct maintenance_executor *executor,
                                                  size_t index)
{
    const struct wl_operation *operation = &executor->operations[index];

    executor->current_operation = (uint64_t)index + 1U;
    executor->step_accepted = false;
    executor->step_in_transaction =
        executor->transaction_open &&
        (operation->kind == WL_OPERATION_PUT || operation->kind == WL_OPERATION_DELETE);
    switch (operation->kind) {
    case WL_OPERATION_GET:
        return maintenance_execute_get(executor, operation);
    case WL_OPERATION_PUT:
        return executor->transaction_open ? maintenance_transaction_operation(executor, operation)
                                          : maintenance_execute_put(executor, operation);
    case WL_OPERATION_DELETE:
        return executor->transaction_open ? maintenance_transaction_operation(executor, operation)
                                          : maintenance_execute_delete(executor, operation);
    case WL_OPERATION_RESTART:
        return maintenance_execute_restart(executor);
    case WL_OPERATION_COLLECT:
        return maintenance_execute_collect(executor);
    case WL_OPERATION_SNAPSHOT_CHECK:
        return maintenance_execute_snapshot_check(executor);
    case WL_OPERATION_TRANSACTION_BEGIN:
        return maintenance_transaction_begin(executor);
    case WL_OPERATION_TRANSACTION_COMMIT:
        return maintenance_transaction_end(executor, true);
    case WL_OPERATION_TRANSACTION_ABORT:
    default:
        return maintenance_transaction_end(executor, false);
    }
}

enum maintenance_status maintenance_executor_finish(struct maintenance_executor *executor)
{
    executor->current_operation = executor->operation_count;
    return maintenance_check_state(executor, executor->model, NULL,
                                   "the final state differs from the model");
}
