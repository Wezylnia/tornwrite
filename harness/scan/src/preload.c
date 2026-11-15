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

/* Returns true when the trace holds a collection: an erase of a sector that held a programmed byte.
 */
static bool scan_trace_has_collection(const struct scan_update_trace *trace)
{
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].erases_programmed_sector) {
            return true;
        }
    }
    return false;
}

/* Measures the uninterrupted update of `config` after `filler_put_count` filler puts, and stores in
 * `*met_out` whether it meets the plan: a collection when `collection` is true, an erase of a
 * sector otherwise, and an erase of a sector that holds a resident when `config` has resident keys.
 */
static enum scan_status scan_update_meets_plan_after(const struct scan_target *target,
                                                     const struct scan_config *config,
                                                     uint32_t filler_put_count, bool collection,
                                                     bool *met_out)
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
        *met_out = status == SCAN_STATUS_OK && trace.first_erase_resident;
    } else if (collection) {
        *met_out = status == SCAN_STATUS_OK && scan_trace_has_collection(&trace);
    } else {
        *met_out = status == SCAN_STATUS_OK && scan_trace_has_erase(&trace);
    }
    free(trace.operations);
    return status;
}

/* Searches from 0 for the smallest filler count, up to SCAN_PRELOAD_MAX_FILLER_PUTS, whose update
 * meets the plan of `scan_update_meets_plan_after`, and stores it in `plan_out`. */
static enum scan_status scan_search_plan(const struct scan_target *target,
                                         const struct scan_config *config, bool collection,
                                         struct scan_preload_plan *plan_out)
{
    plan_out->reached = false;
    for (uint32_t count = 0U; count <= SCAN_PRELOAD_MAX_FILLER_PUTS; ++count) {
        bool met = false;
        const enum scan_status status =
            scan_update_meets_plan_after(target, config, count, collection, &met);
        if (status == SCAN_STATUS_NOT_PLACED) {
            *plan_out = (struct scan_preload_plan){.reached = false, .filler_put_count = 0U};
            return SCAN_STATUS_OK;
        }
        if (status != SCAN_STATUS_OK) {
            *plan_out = (struct scan_preload_plan){.reached = false, .filler_put_count = 0U};
            return status;
        }
        if (met) {
            plan_out->reached = true;
            plan_out->filler_put_count = count;
            return SCAN_STATUS_OK;
        }
    }
    return SCAN_STATUS_OK;
}

/* Returns true when `target` names a known plan for the seed of `config`, and `config` has no
 * resident keys, which the known plan does not describe. */
static bool scan_has_known_plan(const struct scan_target *target, const struct scan_config *config)
{
    return target->known_preload != NULL &&
           target->known_preload->workload_seed == config->workload_seed && !config->resident_keys;
}

enum scan_status scan_plan_preload(const struct scan_target *target,
                                   const struct scan_config *config,
                                   struct scan_preload_plan *plan_out)
{
    if (target == NULL || config == NULL || plan_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    if (config->preload_collection) {
        return scan_plan_collection(target, config, plan_out);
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
    if (scan_has_known_plan(target, config)) {
        *plan_out = (struct scan_preload_plan){
            .reached = true, .filler_put_count = target->known_preload->filler_put_count};
        return SCAN_STATUS_OK;
    }
    return scan_search_plan(target, config, false, plan_out);
}

enum scan_status scan_plan_collection(const struct scan_target *target,
                                      const struct scan_config *config,
                                      struct scan_preload_plan *plan_out)
{
    if (target == NULL || config == NULL || plan_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *plan_out = (struct scan_preload_plan){.reached = false, .filler_put_count = 0U};
    if (config->resident_keys || !config->preload_before_update) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    if (!target->supports_geometry(&config->flash_geometry)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    return scan_search_plan(target, config, true, plan_out);
}
