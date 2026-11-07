#include <stdlib.h>
#include <string.h>

#include "sample_internal.h"

#define MAINTENANCE_INITIAL_TRACE_CAPACITY 64U

void maintenance_measure_destroy(struct maintenance_measure *measure)
{
    free(measure->steps);
    free(measure->trace);
    memset(measure, 0, sizeof(*measure));
}

/* The flash observer of the measured run: appends each completed operation to the trace. A trace
 * that cannot double without overflowing its allocation size marks the growth as failed. */
static void measure_record_operation(void *context, uint64_t operation_index,
                                     enum fsim_trace_operation operation, uint64_t address_bytes,
                                     uint64_t length_bytes)
{
    struct maintenance_measure *measure = context;

    (void)operation_index;
    (void)length_bytes;
    if (measure->trace_growth_failed) {
        return;
    }
    if (measure->trace_count == measure->trace_capacity) {
        const size_t capacity = measure->trace_capacity == 0U ? MAINTENANCE_INITIAL_TRACE_CAPACITY
                                                              : measure->trace_capacity * 2U;
        struct maintenance_trace_entry *grown = NULL;

        if (capacity > SIZE_MAX / sizeof(*grown) || capacity < measure->trace_capacity) {
            measure->trace_growth_failed = true;
            return;
        }
        grown = realloc(measure->trace, capacity * sizeof(*grown));
        if (grown == NULL) {
            measure->trace_growth_failed = true;
            return;
        }
        measure->trace = grown;
        measure->trace_capacity = capacity;
    }
    measure->trace[measure->trace_count] =
        (struct maintenance_trace_entry){.kind = operation, .address_bytes = address_bytes};
    ++measure->trace_count;
}

/* The number of puts and deletions that the library refused with NO_SPACE so far, outside or inside
 * a transaction. */
static uint64_t measure_refusal_count(const struct maintenance_executor *executor)
{
    return executor->summary.refused_put_count + executor->refused_delete_count;
}

/* Notes the live key count at which the library refused a put or a delete in the last step: the
 * committed keys, or the keys of the open transaction. A refused delete changes no key, so the
 * model that it is counted against holds the keys that the store holds. */
static void measure_note_refusal(const struct maintenance_executor *executor,
                                 struct maintenance_measure *measure, uint64_t refused_before)
{
    if (measure_refusal_count(executor) == refused_before) {
        return;
    }
    const struct ref_model *model =
        executor->step_in_transaction ? executor->staged_model : executor->model;
    const size_t live = maintenance_model_live_count(model);

    if (live > 0U && (measure->full_key_count == 0U || live < measure->full_key_count)) {
        measure->full_key_count = live;
    }
}

/* Executes the step at `index` and records it. */
static enum maintenance_status measure_step(struct maintenance_executor *executor,
                                            struct maintenance_measure *measure, size_t index)
{
    const uint64_t refused_before = measure_refusal_count(executor);
    const enum maintenance_status status = maintenance_executor_step(executor, index);

    if (status != MAINTENANCE_STATUS_OK) {
        return status;
    }
    const struct wl_operation *operation = &executor->operations[index];

    measure->steps[index] =
        (struct maintenance_step){.kind = operation->kind,
                                  .key_id = operation->key_id,
                                  .generation = operation->generation,
                                  .accepted = executor->step_accepted,
                                  .in_transaction = executor->step_in_transaction};
    measure_note_refusal(executor, measure, refused_before);
    return MAINTENANCE_STATUS_OK;
}

/* Allocates the steps and starts the trace after the operations of formatting. */
static enum maintenance_status measure_attach(struct maintenance_executor *executor,
                                              struct maintenance_measure *measure)
{
    struct fsim_stats stats = {0U, 0U};

    measure->steps = calloc(executor->operation_count, sizeof(*measure->steps));
    if (measure->steps == NULL) {
        return MAINTENANCE_STATUS_NO_MEMORY;
    }
    if (fsim_device_get_stats(executor->device, &stats) != FSIM_STATUS_OK ||
        fsim_device_set_operation_observer(executor->device, measure_record_operation, measure) !=
            FSIM_STATUS_OK) {
        return MAINTENANCE_STATUS_DEVICE_ERROR;
    }
    measure->base_operation_count = stats.operation_count;
    measure->full_key_count = executor->target->key_limit;
    return MAINTENANCE_STATUS_OK;
}

enum maintenance_status maintenance_measure_run(const struct scan_target *target,
                                                const struct maintenance_config *config,
                                                struct maintenance_measure *measure_out)
{
    struct maintenance_executor executor;

    memset(measure_out, 0, sizeof(*measure_out));
    enum maintenance_status status =
        maintenance_executor_open(&executor, target, config, NULL, false);
    if (status == MAINTENANCE_STATUS_OK) {
        status = measure_attach(&executor, measure_out);
    }
    for (size_t index = 0U; status == MAINTENANCE_STATUS_OK && index < executor.operation_count;
         ++index) {
        status = measure_step(&executor, measure_out, index);
    }
    if (status == MAINTENANCE_STATUS_OK && measure_out->trace_growth_failed) {
        status = MAINTENANCE_STATUS_NO_MEMORY;
    }
    if (status == MAINTENANCE_STATUS_OK && executor.summary.violation.rule != NULL) {
        status = MAINTENANCE_STATUS_DEVICE_ERROR;
    }
    measure_out->summary = executor.summary;
    maintenance_executor_close(&executor);
    return status;
}
