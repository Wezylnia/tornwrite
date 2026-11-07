#include "session.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <comparison/comparison.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <workload/workload.h>

/* The value of a clean-cut choice that leaves the cut operation unstarted. */
#define COMPARISON_CUT_NOT_STARTED 0U

/* Counts one completed flash operation of the session `context`, then passes it to the library's
 * observer with the status that the device returned for it. The device reports the one-based index
 * of each operation, so the operation count equals the index of the last one. */
static void comparison_count_operation(void *context, uint64_t operation_index,
                                       enum fsim_trace_operation operation, uint64_t address_bytes,
                                       uint64_t length_bytes)
{
    struct comparison_session *session = context;
    struct comparison_counter *counter = &session->counter;
    enum fsim_status status = FSIM_STATUS_OK;

    counter->operation_count = operation_index;
    switch (operation) {
    case FSIM_TRACE_OPERATION_READ:
        ++counter->flash.read_count;
        counter->flash.read_bytes += length_bytes;
        break;
    case FSIM_TRACE_OPERATION_PROGRAM:
        ++counter->flash.program_count;
        counter->flash.program_bytes += length_bytes;
        break;
    case FSIM_TRACE_OPERATION_ERASE:
        ++counter->flash.erase_count;
        break;
    case FSIM_TRACE_OPERATION_INVALID:
    default:
        break;
    }
    if (session->observer != NULL &&
        fsim_device_get_last_operation_status(session->device, &status) == FSIM_STATUS_OK) {
        session->observer(session->observer_context, operation_index, operation, address_bytes,
                          length_bytes, status);
    }
}

enum comparison_status comparison_status_from_scan(enum scan_status status)
{
    switch (status) {
    case SCAN_STATUS_OK:
        return COMPARISON_STATUS_OK;
    case SCAN_STATUS_INVALID_ARGUMENT:
        return COMPARISON_STATUS_INVALID_ARGUMENT;
    case SCAN_STATUS_NO_MEMORY:
        return COMPARISON_STATUS_NO_MEMORY;
    case SCAN_STATUS_DEVICE_ERROR:
        return COMPARISON_STATUS_DEVICE_ERROR;
    case SCAN_STATUS_COUNTER_OVERFLOW:
        return COMPARISON_STATUS_COUNTER_OVERFLOW;
    case SCAN_STATUS_IO_ERROR:
    default:
        return COMPARISON_STATUS_IO_ERROR;
    }
}

/* Maps a flashsim status of a device call to the comparison status. */
static enum comparison_status comparison_status_from_fsim(enum fsim_status status)
{
    switch (status) {
    case FSIM_STATUS_OK:
        return COMPARISON_STATUS_OK;
    case FSIM_STATUS_INVALID_ARGUMENT:
        return COMPARISON_STATUS_INVALID_ARGUMENT;
    case FSIM_STATUS_NO_MEMORY:
        return COMPARISON_STATUS_NO_MEMORY;
    default:
        return COMPARISON_STATUS_DEVICE_ERROR;
    }
}

/* Binds a new instance of the library to the device. */
static enum comparison_status comparison_session_bind(struct comparison_session *session)
{
    return comparison_status_from_scan(session->target->create(session->device, &session->adapter));
}

enum comparison_status comparison_session_create(const struct comparison_config *config,
                                                 const struct comparison_library *library,
                                                 struct comparison_session *session_out)
{
    enum comparison_status status = COMPARISON_STATUS_OK;

    if (config == NULL || library == NULL || library->target == NULL || session_out == NULL) {
        return COMPARISON_STATUS_INVALID_ARGUMENT;
    }
    memset(session_out, 0, sizeof(*session_out));
    session_out->config = config;
    session_out->target = library->target;
    session_out->observer = library->observer;
    session_out->observer_context = library->observer_context;
    status = comparison_status_from_fsim(
        fsim_device_create(&config->geometry, &config->profile, &session_out->device));
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_status_from_fsim(
            fsim_device_set_timing(session_out->device, &config->timing));
    }
    if (status == COMPARISON_STATUS_OK &&
        choice_create_random_unrecorded(config->workload_seed, &session_out->choices) !=
            CHOICE_STATUS_OK) {
        status = COMPARISON_STATUS_NO_MEMORY;
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_status_from_fsim(
            fsim_device_set_choice_driver(session_out->device, session_out->choices));
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_status_from_fsim(fsim_device_set_operation_observer(
            session_out->device, comparison_count_operation, session_out));
    }
    if (status != COMPARISON_STATUS_OK) {
        comparison_session_destroy(session_out);
    }
    return status;
}

void comparison_session_destroy(struct comparison_session *session)
{
    if (session->adapter != NULL) {
        session->target->destroy(session->adapter);
    }
    if (session->device != NULL) {
        fsim_device_destroy(session->device);
    }
    if (session->choices != NULL) {
        choice_driver_destroy(session->choices);
    }
    if (session->cut_choices != NULL) {
        choice_driver_destroy(session->cut_choices);
    }
    memset(session, 0, sizeof(*session));
}

enum comparison_status comparison_session_format(struct comparison_session *session)
{
    enum comparison_status status = comparison_session_bind(session);

    if (status != COMPARISON_STATUS_OK) {
        return status;
    }
    return comparison_status_from_scan(session->target->format_and_mount(session->adapter)) ==
                   COMPARISON_STATUS_OK
               ? COMPARISON_STATUS_OK
               : COMPARISON_STATUS_IO_ERROR;
}

enum comparison_status comparison_session_remount(struct comparison_session *session, bool reopen,
                                                  enum scan_status *mount_status_out)
{
    enum comparison_status status = COMPARISON_STATUS_OK;

    if (reopen) {
        status = comparison_status_from_fsim(fsim_device_reopen(session->device));
    }
    if (status == COMPARISON_STATUS_OK) {
        session->target->destroy(session->adapter);
        session->adapter = NULL;
        status = comparison_session_bind(session);
    }
    if (status == COMPARISON_STATUS_OK) {
        *mount_status_out = session->target->mount(session->adapter);
    }
    return status;
}

enum comparison_status comparison_session_snapshot(const struct comparison_session *session,
                                                   struct comparison_work *work_out)
{
    struct fsim_stats stats = {0};
    enum comparison_status status =
        comparison_status_from_fsim(fsim_device_get_stats(session->device, &stats));

    if (status != COMPARISON_STATUS_OK) {
        return status;
    }
    work_out->flash = session->counter.flash;
    work_out->operation_count = session->counter.operation_count;
    work_out->simulated_time_ns = stats.simulated_time_ns;
    return COMPARISON_STATUS_OK;
}

enum comparison_status comparison_session_get(struct comparison_session *session, uint32_t key_id,
                                              uint8_t value_out[WL_VALUE_BYTES], size_t *length_out,
                                              enum kv_status *status_out)
{
    const struct kv_store store = session->target->as_store(session->adapter);
    uint8_t key[WL_KEY_BYTES];

    if (wl_encode_key(key_id, key) != WL_STATUS_OK) {
        return COMPARISON_STATUS_DEVICE_ERROR;
    }
    *status_out = store.get(store.context, key, sizeof(key), value_out, WL_VALUE_BYTES, length_out);
    return COMPARISON_STATUS_OK;
}

bool comparison_status_expected(enum wl_operation_kind kind, enum kv_status status)
{
    if (status == KV_STATUS_OK) {
        return true;
    }
    if (status == KV_STATUS_NO_SPACE) {
        return kind == WL_OPERATION_PUT || kind == WL_OPERATION_DELETE;
    }
    return kind != WL_OPERATION_PUT && status == KV_STATUS_NOT_FOUND;
}

enum comparison_status comparison_session_apply(struct comparison_session *session,
                                                const struct wl_operation *operation,
                                                enum kv_status *status_out)
{
    const struct kv_store store = session->target->as_store(session->adapter);
    uint8_t key[WL_KEY_BYTES];
    uint8_t value[WL_VALUE_BYTES];
    size_t value_length = 0U;

    if (operation->kind == WL_OPERATION_GET) {
        return comparison_session_get(session, operation->key_id, value, &value_length, status_out);
    }
    if (wl_encode_key(operation->key_id, key) != WL_STATUS_OK) {
        return COMPARISON_STATUS_DEVICE_ERROR;
    }
    switch (operation->kind) {
    case WL_OPERATION_DELETE:
        *status_out = store.remove(store.context, key, sizeof(key));
        return COMPARISON_STATUS_OK;
    case WL_OPERATION_GET:
    case WL_OPERATION_PUT:
    default:
        break;
    }
    if (wl_encode_value(operation->key_id, operation->generation, value) != WL_STATUS_OK) {
        return COMPARISON_STATUS_DEVICE_ERROR;
    }
    *status_out = store.put(store.context, key, sizeof(key), value, sizeof(value));
    return COMPARISON_STATUS_OK;
}

enum comparison_status comparison_session_erase_counts(const struct comparison_session *session,
                                                       uint64_t *counts)
{
    for (size_t sector = 0U; sector < session->config->geometry.sector_count; ++sector) {
        if (fsim_get_erase_count(session->device, sector, &counts[sector]) != FSIM_STATUS_OK) {
            return COMPARISON_STATUS_DEVICE_ERROR;
        }
    }
    return COMPARISON_STATUS_OK;
}

enum comparison_status comparison_session_arm_clean_cut(struct comparison_session *session,
                                                        uint64_t operation_index)
{
    const uint32_t not_started[1] = {COMPARISON_CUT_NOT_STARTED};

    /* The device reads the driver only while it arms the cut, so the driver of an earlier cut is
     * released here. */
    choice_driver_destroy(session->cut_choices);
    session->cut_choices = NULL;
    if (choice_create_replay(not_started, 1U, &session->cut_choices) != CHOICE_STATUS_OK) {
        return COMPARISON_STATUS_NO_MEMORY;
    }
    return comparison_status_from_fsim(
        fsim_device_arm_clean_cut(session->device, operation_index, session->cut_choices));
}

enum comparison_status comparison_session_reopen(struct comparison_session *session)
{
    return comparison_status_from_fsim(fsim_device_reopen(session->device));
}

enum comparison_status comparison_session_interrupted(const struct comparison_session *session,
                                                      bool *interrupted_out)
{
    return comparison_status_from_fsim(
        fsim_device_is_interrupted(session->device, interrupted_out));
}

struct comparison_work comparison_work_between(const struct comparison_work *after,
                                               const struct comparison_work *before)
{
    struct comparison_work delta = {0};

    delta.flash.erase_count = after->flash.erase_count - before->flash.erase_count;
    delta.flash.program_count = after->flash.program_count - before->flash.program_count;
    delta.flash.program_bytes = after->flash.program_bytes - before->flash.program_bytes;
    delta.flash.read_count = after->flash.read_count - before->flash.read_count;
    delta.flash.read_bytes = after->flash.read_bytes - before->flash.read_bytes;
    delta.operation_count = after->operation_count - before->operation_count;
    delta.simulated_time_ns = after->simulated_time_ns - before->simulated_time_ns;
    return delta;
}

bool comparison_restart_due(const struct comparison_config *config, uint32_t index)
{
    return config->restart_interval > 0U && (index + 1U) % config->restart_interval == 0U &&
           index + 1U < config->operation_count;
}
