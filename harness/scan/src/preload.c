#include <stdbool.h>
#include <stdlib.h>

#include <scan/scan.h>
#include <scan/target.h>

#include "scan_internal.h"

/* Returns true when the trace holds an erase of any sector. */
static bool scan_trace_has_erase(const struct scan_update_trace *trace)
{
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].kind == FSIM_TRACE_OPERATION_ERASE) {
            return true;
        }
    }
    return false;
}

/* Measures the uninterrupted update of `config` after `filler_put_count` filler puts, and stores in
 * `*erases_out` whether it erases a sector. */
static enum scan_status scan_update_erases_after(const struct scan_target *target,
                                                 const struct scan_config *config,
                                                 uint32_t filler_put_count, bool *erases_out)
{
    const struct scan_campaign campaign = {
        .target = target,
        .geometry = config->flash_geometry,
        .erase_starts_with_pre_program = config->erase_starts_with_pre_program,
        .filler_put_count = filler_put_count,
        .preload_before_update = true,
        .resident_keys = config->resident_keys,
    };
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U, false};
    const enum scan_status status = scan_measure_update(&campaign, config->workload_seed, &trace);
    if (campaign.resident_keys) {
        *erases_out = status == SCAN_STATUS_OK && trace.first_erase_resident;
    } else {
        *erases_out = status == SCAN_STATUS_OK && scan_trace_has_erase(&trace);
    }
    free(trace.operations);
    return status;
}

enum scan_status scan_plan_preload(const struct scan_target *target,
                                   const struct scan_config *config,
                                   struct scan_preload_plan *plan_out)
{
    if (target == NULL || config == NULL || plan_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *plan_out = (struct scan_preload_plan){.reached = true, .filler_put_count = 0U};
    if (config->resident_keys && !config->preload_before_update) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    if (!config->preload_before_update) {
        return SCAN_STATUS_OK;
    }
    if (!target->supports_geometry(&config->flash_geometry)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    plan_out->reached = false;
    for (uint32_t count = 0U; count <= SCAN_PRELOAD_MAX_FILLER_PUTS; ++count) {
        bool erases = false;
        const enum scan_status status = scan_update_erases_after(target, config, count, &erases);
        if (status == SCAN_STATUS_NOT_PLACED) {
            *plan_out = (struct scan_preload_plan){.reached = false, .filler_put_count = 0U};
            return SCAN_STATUS_OK;
        }
        if (status != SCAN_STATUS_OK) {
            *plan_out = (struct scan_preload_plan){.reached = false, .filler_put_count = 0U};
            return status;
        }
        if (erases) {
            plan_out->reached = true;
            plan_out->filler_put_count = count;
            return SCAN_STATUS_OK;
        }
    }
    return SCAN_STATUS_OK;
}
