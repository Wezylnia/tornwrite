#include "scan_cli_trace.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include <flashsim/flashsim.h>
#include <flashsim/trace.h>

/* The operations that a recorder has room for before it grows. */
#define SCAN_CLI_TRACE_INITIAL_CAPACITY 256U

struct scan_cli_trace_entry {
    uint64_t operation_index;
    enum fsim_trace_operation operation;
    uint64_t address_bytes;
    uint64_t length_bytes;
    int32_t result;
};

/* The recorder: the wrapped target, the traced target that forwards to it, and the operations of
 * the last device that had run no operation when it was given to create. `device` is the device
 * that the observer was last attached to. `failed` is set when an operation could not be kept. */
struct scan_cli_trace {
    const struct scan_target *inner;
    struct scan_target traced;
    struct fsim_device *device;
    struct scan_cli_trace_entry *entries;
    size_t count;
    size_t capacity;
    bool failed;
};

/* One adapter of the traced target: the adapter of the wrapped target. */
struct scan_cli_traced_adapter {
    void *inner_adapter;
};

/* The one bound recorder. The scan target interface passes no context to its functions. */
static struct scan_cli_trace *bound_trace;

/* Doubles the room of the recorder, or gives it the initial room. Returns false when the room
 * cannot be had. */
static bool scan_cli_trace_grow(struct scan_cli_trace *trace)
{
    if (trace->capacity > SIZE_MAX / 2U / sizeof(*trace->entries)) {
        return false;
    }
    const size_t grown_capacity =
        trace->capacity == 0U ? SCAN_CLI_TRACE_INITIAL_CAPACITY : trace->capacity * 2U;
    struct scan_cli_trace_entry *grown = realloc(trace->entries, grown_capacity * sizeof(*grown));
    if (grown == NULL) {
        return false;
    }
    trace->entries = grown;
    trace->capacity = grown_capacity;
    return true;
}

/* Keeps one completed operation with the status that the device returned for it: 0, the power-cut
 * status for an operation that left the device interrupted, or the operation-failed status. */
static void scan_cli_trace_observe(void *context, uint64_t operation_index,
                                   enum fsim_trace_operation operation, uint64_t address_bytes,
                                   uint64_t length_bytes)
{
    struct scan_cli_trace *trace = context;
    enum fsim_status status = FSIM_STATUS_OK;
    if (trace->failed ||
        fsim_device_get_last_operation_status(trace->device, &status) != FSIM_STATUS_OK ||
        (trace->count == trace->capacity && !scan_cli_trace_grow(trace))) {
        trace->failed = true;
        return;
    }
    trace->entries[trace->count] = (struct scan_cli_trace_entry){
        .operation_index = operation_index,
        .operation = operation,
        .address_bytes = address_bytes,
        .length_bytes = length_bytes,
        .result = status,
    };
    ++trace->count;
}

static bool scan_cli_traced_supports_geometry(const struct fsim_geometry *geometry)
{
    return bound_trace->inner->supports_geometry(geometry);
}

/* Creates the adapter of the wrapped target. A device that has run no operation starts a trace and
 * gets the observer of the trace. A device that has run operations keeps the observer attached to
 * it, so that a restart does not replace the observer of the harness. A device that the trace does
 * not observe yet gets the observer of the trace. */
static enum scan_status scan_cli_traced_create(struct fsim_device *device, void **adapter_out)
{
    struct fsim_stats stats = {0U, 0U};
    struct scan_cli_traced_adapter *adapter = malloc(sizeof(*adapter));
    if (adapter == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    if (fsim_device_get_stats(device, &stats) != FSIM_STATUS_OK) {
        free(adapter);
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (stats.operation_count == 0U || bound_trace->device != device) {
        if (fsim_device_set_operation_observer(device, scan_cli_trace_observe, bound_trace) !=
            FSIM_STATUS_OK) {
            free(adapter);
            return SCAN_STATUS_DEVICE_ERROR;
        }
    }
    if (stats.operation_count == 0U) {
        bound_trace->count = 0U;
        bound_trace->failed = false;
    }
    bound_trace->device = device;
    const enum scan_status status = bound_trace->inner->create(device, &adapter->inner_adapter);
    if (status != SCAN_STATUS_OK) {
        free(adapter);
        return status;
    }
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static void scan_cli_traced_destroy(void *adapter)
{
    struct scan_cli_traced_adapter *traced_adapter = adapter;
    if (traced_adapter == NULL) {
        return;
    }
    bound_trace->inner->destroy(traced_adapter->inner_adapter);
    free(traced_adapter);
}

static enum scan_status scan_cli_traced_format_and_mount(void *adapter)
{
    const struct scan_cli_traced_adapter *traced_adapter = adapter;
    return bound_trace->inner->format_and_mount(traced_adapter->inner_adapter);
}

static enum scan_status scan_cli_traced_mount(void *adapter)
{
    const struct scan_cli_traced_adapter *traced_adapter = adapter;
    return bound_trace->inner->mount(traced_adapter->inner_adapter);
}

static struct kv_store scan_cli_traced_as_store(void *adapter)
{
    const struct scan_cli_traced_adapter *traced_adapter = adapter;
    return bound_trace->inner->as_store(traced_adapter->inner_adapter);
}

enum scan_cli_trace_status scan_cli_trace_begin(const struct scan_target *target,
                                                struct scan_cli_trace **trace_out)
{
    if (trace_out != NULL) {
        *trace_out = NULL;
    }
    if (target == NULL || trace_out == NULL) {
        return SCAN_CLI_TRACE_STATUS_INVALID_ARGUMENT;
    }
    if (bound_trace != NULL) {
        return SCAN_CLI_TRACE_STATUS_BUSY;
    }
    struct scan_cli_trace *trace = calloc(1U, sizeof(*trace));
    if (trace == NULL) {
        return SCAN_CLI_TRACE_STATUS_NO_MEMORY;
    }
    trace->inner = target;
    trace->traced = (struct scan_target){
        .name = target->name,
        .supports_geometry = scan_cli_traced_supports_geometry,
        .create = scan_cli_traced_create,
        .destroy = scan_cli_traced_destroy,
        .format_and_mount = scan_cli_traced_format_and_mount,
        .mount = scan_cli_traced_mount,
        .as_store = scan_cli_traced_as_store,
        .key_limit = target->key_limit,
    };
    bound_trace = trace;
    *trace_out = trace;
    return SCAN_CLI_TRACE_STATUS_OK;
}

const struct scan_target *scan_cli_trace_target(const struct scan_cli_trace *trace)
{
    return trace == NULL ? NULL : &trace->traced;
}

enum scan_cli_trace_status scan_cli_trace_write(const struct scan_cli_trace *trace, FILE *stream)
{
    if (trace == NULL || stream == NULL) {
        return SCAN_CLI_TRACE_STATUS_INVALID_ARGUMENT;
    }
    if (trace->failed) {
        return SCAN_CLI_TRACE_STATUS_NO_MEMORY;
    }
    for (size_t index = 0U; index < trace->count; ++index) {
        const struct scan_cli_trace_entry *entry = &trace->entries[index];
        if (fsim_trace_write_flash_operation(stream, entry->operation_index, entry->operation,
                                             entry->address_bytes, entry->length_bytes,
                                             entry->result) != FSIM_STATUS_OK) {
            return SCAN_CLI_TRACE_STATUS_IO_ERROR;
        }
    }
    return SCAN_CLI_TRACE_STATUS_OK;
}

void scan_cli_trace_end(struct scan_cli_trace *trace)
{
    if (trace == NULL) {
        return;
    }
    if (bound_trace == trace) {
        bound_trace = NULL;
    }
    free(trace->entries);
    free(trace);
}
