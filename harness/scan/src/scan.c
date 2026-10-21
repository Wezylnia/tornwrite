#include <stdlib.h>
#include <string.h>

#include "scan_internal.h"

/* Each cut point runs in both clean-cut phases: 0 cuts before the operation, 1 after it. */
#define SCAN_CUT_PHASE_COUNT 2U

/* Appends one completed operation of the measured update. Operations complete in index order, so
 * the order of observation gives each entry its index. A list that cannot double without
 * overflowing its allocation size marks the growth as failed. */
static void scan_record_update_operation(void *context, uint64_t operation_index,
                                         enum fsim_trace_operation operation,
                                         uint64_t address_bytes, uint64_t length_bytes)
{
    (void)operation_index;
    (void)length_bytes;
    struct scan_update_trace *trace = context;
    if (trace->count == trace->capacity) {
        if (trace->capacity > SIZE_MAX / 2U / sizeof(*trace->operations)) {
            trace->growth_failed = true;
            return;
        }
        const size_t grown_capacity =
            trace->capacity == 0U ? SCAN_INITIAL_TRACE_CAPACITY : trace->capacity * 2U;
        struct scan_update_operation *grown =
            realloc(trace->operations, grown_capacity * sizeof(*grown));
        if (grown == NULL) {
            trace->growth_failed = true;
            return;
        }
        trace->operations = grown;
        trace->capacity = grown_capacity;
    }
    trace->operations[trace->count] = (struct scan_update_operation){
        .kind = operation,
        .address_bytes = address_bytes,
    };
    ++trace->count;
}

size_t scan_operation_sector(const struct scan_campaign *campaign,
                             const struct scan_update_operation *operation)
{
    return (size_t)(operation->address_bytes / (uint64_t)campaign->geometry.sector_size_bytes);
}

enum scan_status scan_measure_update(const struct scan_campaign *campaign, uint64_t seed,
                                     struct scan_update_trace *trace_out)
{
    struct scan_case scan_case = {0};
    enum scan_status status = scan_case_create(campaign, seed, NULL, &scan_case);
    if (status != SCAN_STATUS_OK) {
        scan_case_destroy(&scan_case);
        return status;
    }
    trace_out->base_operation_count = scan_case.base_operation_count;
    if (fsim_device_set_operation_observer(scan_case.device, scan_record_update_operation,
                                           trace_out) != FSIM_STATUS_OK) {
        scan_case_destroy(&scan_case);
        return SCAN_STATUS_DEVICE_ERROR;
    }
    status = scan_case_update(&scan_case);
    if (status == SCAN_STATUS_OK && trace_out->growth_failed) {
        status = SCAN_STATUS_NO_MEMORY;
    }
    if (status == SCAN_STATUS_OK && trace_out->count == 0U) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    scan_case_destroy(&scan_case);
    return status;
}

SCAN_WARN_UNUSED_RESULT enum scan_status scan_run_campaign(const struct scan_target *target,
                                                           const struct scan_config *config,
                                                           FILE *results_stream,
                                                           struct scan_summary *summary_out)
{
    if (target == NULL || config == NULL || results_stream == NULL || summary_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    if (!target->supports_geometry(&config->flash_geometry)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    size_t sector_bit_count = 0U;
    if (scan_sector_bit_count(&config->flash_geometry, &sector_bit_count) != SCAN_STATUS_OK) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    memset(summary_out, 0, sizeof(*summary_out));
    const struct scan_campaign campaign = {.target = target, .geometry = config->flash_geometry};
    const uint64_t workload_seed = config->workload_seed;
    struct scan_update_trace trace = {
        .operations = NULL, .count = 0U, .capacity = 0U, .growth_failed = false};
    enum scan_status status = scan_measure_update(&campaign, workload_seed, &trace);
    if (status == SCAN_STATUS_OK) {
        summary_out->flash_operations_per_update = trace.count;
    }
    for (uint64_t offset = 1U; offset <= trace.count && status == SCAN_STATUS_OK; ++offset) {
        const struct scan_update_operation operation = trace.operations[offset - 1U];
        for (uint32_t phase = 0U; phase < SCAN_CUT_PHASE_COUNT && status == SCAN_STATUS_OK;
             ++phase) {
            status = scan_clean_target(&campaign, results_stream, workload_seed, offset, phase,
                                       summary_out);
        }
        if (status == SCAN_STATUS_OK && operation.kind == FSIM_TRACE_OPERATION_PROGRAM) {
            status = scan_torn_program_target(&campaign, results_stream, workload_seed, offset,
                                              summary_out);
        }
        if (status == SCAN_STATUS_OK && operation.kind == FSIM_TRACE_OPERATION_ERASE) {
            status =
                scan_torn_erase_target(&campaign, results_stream, workload_seed, offset,
                                       scan_operation_sector(&campaign, &operation), summary_out);
        }
    }
    free(trace.operations);
    if (status == SCAN_STATUS_OK) {
        status = scan_weak_sector_case(&campaign, results_stream, workload_seed, summary_out);
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_nested_recovery_case(&campaign, results_stream, workload_seed, summary_out);
    }
    return status;
}
