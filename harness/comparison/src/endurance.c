#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <comparison/endurance.h>
#include <scan/scan.h>
#include <workload/workload.h>

#include "endurance_model.h"
#include "session.h"

/* The weights of the kinds that the measure runs: GET, PUT and DELETE. */
#define ENDURANCE_KEY_KIND_COUNT 3U

/* The observer that counts the flash operations that the device failed, and passes every
 * operation on to the observer of the library under measure. */
struct endurance_observer {
    comparison_operation_observer next;
    void *next_context;
    uint64_t failed_flash_operation_count;
};

/* The state of one measure. The session holds the address of the observer, so the run must not
 * move while it lasts. */
struct endurance_run {
    struct comparison_session session;
    struct comparison_endurance *result;
    struct endurance_observer observer;
    const struct wl_operation *operations;
    struct endurance_key *keys;
    uint32_t key_count;
    uint64_t payload_bytes;
    uint64_t consecutive_errors;
    bool stopped;
};

static void endurance_observe(void *context, uint64_t operation_index,
                              enum fsim_trace_operation operation, uint64_t address_bytes,
                              uint64_t length_bytes, enum fsim_status status)
{
    struct endurance_observer *observer = context;

    observer->failed_flash_operation_count += status == FSIM_STATUS_OPERATION_FAILED ? 1U : 0U;
    if (observer->next != NULL) {
        observer->next(observer->next_context, operation_index, operation, address_bytes,
                       length_bytes, status);
    }
}

/* Records the event `kind` at the operation `index`, with the payload so far and the erase counts
 * of the sectors, unless it already happened. */
static enum comparison_status endurance_capture(struct endurance_run *run,
                                                enum comparison_endurance_event_kind kind,
                                                uint64_t index)
{
    struct comparison_endurance_event *event = &run->result->events[kind];

    if (event->reached) {
        return COMPARISON_STATUS_OK;
    }
    event->reached = true;
    event->operation_index = index;
    event->payload_bytes = run->payload_bytes;
    return comparison_session_erase_counts(
        &run->session, &run->result->event_erase_counts[(size_t)kind * run->result->sector_count]);
}

static enum comparison_status endurance_stop(struct endurance_run *run,
                                             enum comparison_endurance_stop reason, uint64_t index)
{
    run->result->stop_reason = reason;
    run->stopped = true;
    return endurance_capture(run, COMPARISON_ENDURANCE_EVENT_STOP, index);
}

/* Records the first failed flash operation once the device has failed one. */
static enum comparison_status endurance_note_failed_flash(struct endurance_run *run, uint64_t index)
{
    if (run->observer.failed_flash_operation_count == 0U) {
        return COMPARISON_STATUS_OK;
    }
    return endurance_capture(run, COMPARISON_ENDURANCE_EVENT_FAILED_FLASH_OPERATION, index);
}

/* Compares a read of a key with the model of the key. An answer that no allowed state explains is
 * the lost acknowledgement; an error is not a read. */
static enum comparison_status endurance_note_read(struct endurance_run *run, uint32_t key_id,
                                                  enum kv_status status, const uint8_t *value,
                                                  size_t value_length, uint64_t index)
{
    if (status != KV_STATUS_OK && status != KV_STATUS_NOT_FOUND) {
        return COMPARISON_STATUS_OK;
    }
    if (endurance_key_observe(&run->keys[key_id], key_id, status, value, value_length) ==
        ENDURANCE_OBSERVED_LOST) {
        return endurance_capture(run, COMPARISON_ENDURANCE_EVENT_LOST_ACKNOWLEDGEMENT, index);
    }
    return COMPARISON_STATUS_OK;
}

/* Applies the answer of a put or a delete to the model of its key and to the totals. A delete
 * answered with NOT_FOUND is a read of an absent key. */
static enum comparison_status endurance_note_update(struct endurance_run *run,
                                                    const struct wl_operation *operation,
                                                    enum kv_status status, uint64_t index)
{
    struct endurance_key *key = &run->keys[operation->key_id];

    if (operation->kind == WL_OPERATION_PUT) {
        endurance_key_put(key, status, operation->generation);
        run->payload_bytes += status == KV_STATUS_OK ? WL_KEY_BYTES + WL_VALUE_BYTES : 0U;
        run->result->refused_put_count += status == KV_STATUS_NO_SPACE ? 1U : 0U;
        return COMPARISON_STATUS_OK;
    }
    if (status == KV_STATUS_NOT_FOUND) {
        return endurance_note_read(run, operation->key_id, status, NULL, 0U, index);
    }
    endurance_key_remove(key, status);
    return COMPARISON_STATUS_OK;
}

/* Counts the consecutive operations answered with an I/O error, and stops the run when the library
 * is unusable. */
static enum comparison_status endurance_count_errors(struct endurance_run *run,
                                                     enum kv_status status, uint64_t index)
{
    run->consecutive_errors = status == KV_STATUS_IO_ERROR ? run->consecutive_errors + 1U : 0U;
    if (run->consecutive_errors >= COMPARISON_ENDURANCE_UNUSABLE_ERROR_COUNT) {
        return endurance_stop(run, COMPARISON_ENDURANCE_STOP_UNUSABLE, index);
    }
    return COMPARISON_STATUS_OK;
}

/* Runs the workload operation at `index` and applies its answer to the model and the events. */
static enum comparison_status endurance_run_operation(struct endurance_run *run, uint64_t index)
{
    const struct wl_operation *operation = &run->operations[index];
    uint8_t value[WL_VALUE_BYTES];
    size_t value_length = 0U;
    enum kv_status status = KV_STATUS_OK;
    enum comparison_status result =
        operation->kind == WL_OPERATION_GET
            ? comparison_session_get(&run->session, operation->key_id, value, &value_length,
                                     &status)
            : comparison_session_apply(&run->session, operation, &status);

    if (result == COMPARISON_STATUS_OK) {
        result =
            operation->kind == WL_OPERATION_GET
                ? endurance_note_read(run, operation->key_id, status, value, value_length, index)
                : endurance_note_update(run, operation, status, index);
    }
    if (result == COMPARISON_STATUS_OK && !comparison_status_expected(operation->kind, status)) {
        result = endurance_capture(run, COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR, index);
    }
    if (result == COMPARISON_STATUS_OK) {
        result = endurance_count_errors(run, status, index);
    }
    return result;
}

/* Reads every key and compares it with its model, as the check that a restart lost nothing. */
static enum comparison_status endurance_audit(struct endurance_run *run, uint64_t index)
{
    enum comparison_status result = COMPARISON_STATUS_OK;

    for (uint32_t key_id = 0U; result == COMPARISON_STATUS_OK && key_id < run->key_count;
         ++key_id) {
        uint8_t value[WL_VALUE_BYTES];
        size_t value_length = 0U;
        enum kv_status status = KV_STATUS_OK;

        result = comparison_session_get(&run->session, key_id, value, &value_length, &status);
        if (result == COMPARISON_STATUS_OK) {
            result = endurance_note_read(run, key_id, status, value, value_length, index);
        }
        if (result == COMPARISON_STATUS_OK &&
            !comparison_status_expected(WL_OPERATION_GET, status)) {
            result = endurance_capture(run, COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR, index);
        }
    }
    return result;
}

/* Restarts the library cold after the operation at `index`. A restart that does not mount stops
 * the run; a restart that mounts is followed by the read of every key. */
static enum comparison_status endurance_restart(struct endurance_run *run, uint64_t index)
{
    enum scan_status mount_status = SCAN_STATUS_OK;
    const enum comparison_status status =
        comparison_session_remount(&run->session, false, &mount_status);

    if (status != COMPARISON_STATUS_OK) {
        return status;
    }
    if (mount_status != SCAN_STATUS_OK) {
        return endurance_stop(run, COMPARISON_ENDURANCE_STOP_MOUNT_FAILED, index);
    }
    return endurance_audit(run, index);
}

/* Runs the operations in order until the cap or a stop, and records the stop. */
static enum comparison_status endurance_execute(struct endurance_run *run,
                                                const struct comparison_config *config)
{
    enum comparison_status status = COMPARISON_STATUS_OK;
    uint64_t index = 0U;

    while (status == COMPARISON_STATUS_OK && !run->stopped && index < config->operation_count) {
        status = endurance_run_operation(run, index);
        run->result->operations_run = index + 1U;
        if (status == COMPARISON_STATUS_OK && !run->stopped &&
            comparison_restart_due(config, (uint32_t)index)) {
            status = endurance_restart(run, index);
        }
        if (status == COMPARISON_STATUS_OK) {
            status = endurance_note_failed_flash(run, index);
        }
        ++index;
    }
    if (status == COMPARISON_STATUS_OK && !run->stopped) {
        status = endurance_stop(run, COMPARISON_ENDURANCE_STOP_OPERATION_CAP, index - 1U);
    }
    run->result->failed_flash_operation_count = run->observer.failed_flash_operation_count;
    return status;
}

/* Reports whether the mix gives a weight to GET, PUT and DELETE only. */
static bool endurance_mix_valid(const struct wl_mix *mix)
{
    for (size_t kind = ENDURANCE_KEY_KIND_COUNT; kind < WL_OPERATION_KIND_COUNT; ++kind) {
        if (mix->weights[kind] != 0U) {
            return false;
        }
    }
    return true;
}

const char *comparison_endurance_stop_name(enum comparison_endurance_stop reason)
{
    switch (reason) {
    case COMPARISON_ENDURANCE_STOP_OPERATION_CAP:
        return "operation_cap";
    case COMPARISON_ENDURANCE_STOP_MOUNT_FAILED:
        return "mount_failed";
    case COMPARISON_ENDURANCE_STOP_UNUSABLE:
        return "unusable";
    default:
        return NULL;
    }
}

void comparison_endurance_destroy(struct comparison_endurance *endurance)
{
    if (endurance != NULL) {
        free(endurance->event_erase_counts);
        memset(endurance, 0, sizeof(*endurance));
    }
}

/* Maps a workload status to the comparison status with the same meaning. */
static enum comparison_status endurance_status_from_workload(enum wl_status status)
{
    switch (status) {
    case WL_STATUS_OK:
        return COMPARISON_STATUS_OK;
    case WL_STATUS_INVALID_ARGUMENT:
        return COMPARISON_STATUS_INVALID_ARGUMENT;
    case WL_STATUS_COUNTER_OVERFLOW:
        return COMPARISON_STATUS_COUNTER_OVERFLOW;
    case WL_STATUS_NO_MEMORY:
        return COMPARISON_STATUS_NO_MEMORY;
    case WL_STATUS_CHOICE_ERROR:
    default:
        return COMPARISON_STATUS_DEVICE_ERROR;
    }
}

/* Allocates the models of the keys and the operations, and starts the session on a formatted
 * flash. */
static enum comparison_status endurance_prepare(struct endurance_run *run,
                                                const struct comparison_config *config,
                                                const struct wl_mix *mix,
                                                const struct comparison_library *library,
                                                struct wl_operation **operations_out)
{
    struct comparison_library chained = *library;
    struct wl_operation *operations = calloc(config->operation_count, sizeof(*operations));

    run->keys = calloc(config->key_count, sizeof(*run->keys));
    *operations_out = operations;
    if (operations == NULL || run->keys == NULL) {
        return COMPARISON_STATUS_NO_MEMORY;
    }
    const enum comparison_status generated = endurance_status_from_workload(wl_generate_mixed(
        config->workload_seed, config->key_count, mix, operations, config->operation_count));
    if (generated != COMPARISON_STATUS_OK) {
        return generated;
    }
    run->operations = operations;
    run->key_count = config->key_count;
    for (uint32_t key_id = 0U; key_id < config->key_count; ++key_id) {
        endurance_key_init(&run->keys[key_id]);
    }
    run->observer.next = library->observer;
    run->observer.next_context = library->observer_context;
    chained.observer = endurance_observe;
    chained.observer_context = &run->observer;
    const enum comparison_status status =
        comparison_session_create(config, &chained, &run->session);
    return status == COMPARISON_STATUS_OK ? comparison_session_format(&run->session) : status;
}

enum comparison_status comparison_measure_endurance(const struct comparison_config *config,
                                                    const struct wl_mix *mix,
                                                    const struct comparison_library *library,
                                                    struct comparison_endurance *endurance_out)
{
    struct endurance_run run = {0};
    struct wl_operation *operations = NULL;
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (config == NULL || mix == NULL || library == NULL || endurance_out == NULL ||
        config->operation_count == 0U || config->key_count == 0U || !endurance_mix_valid(mix)) {
        return status;
    }
    memset(endurance_out, 0, sizeof(*endurance_out));
    endurance_out->sector_count = config->geometry.sector_count;
    endurance_out->endurance_erases = config->profile.endurance_erases;
    endurance_out->operation_cap = config->operation_count;
    endurance_out->event_erase_counts =
        calloc((size_t)COMPARISON_ENDURANCE_EVENT_COUNT * config->geometry.sector_count,
               sizeof(*endurance_out->event_erase_counts));
    run.result = endurance_out;
    status = endurance_out->event_erase_counts == NULL
                 ? COMPARISON_STATUS_NO_MEMORY
                 : endurance_prepare(&run, config, mix, library, &operations);
    if (status == COMPARISON_STATUS_OK) {
        status = endurance_execute(&run, config);
    }
    comparison_session_destroy(&run.session);
    free(run.keys);
    free(operations);
    if (status != COMPARISON_STATUS_OK) {
        comparison_endurance_destroy(endurance_out);
    }
    return status;
}
