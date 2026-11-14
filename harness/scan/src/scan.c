#include <stdlib.h>
#include <string.h>

#include "scan_internal.h"

/* Each cut point runs in both clean-cut phases: 0 cuts before the operation, 1 after it. */
#define SCAN_CUT_PHASE_COUNT 2U

void scan_record_update_operation(void *context, uint64_t operation_index,
                                  enum fsim_trace_operation operation, uint64_t address_bytes,
                                  uint64_t length_bytes)
{
    (void)operation_index;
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
        .length_bytes = length_bytes,
    };
    ++trace->count;
}

size_t scan_operation_sector(const struct scan_campaign *campaign,
                             const struct scan_update_operation *operation)
{
    return (size_t)(operation->address_bytes / (uint64_t)campaign->geometry.sector_size_bytes);
}

/* Returns true when the first erase of the update, in `trace`, lies in a sector that the residency
 * of `scan_case` marks. The marks are those of the case when its update begins. */
static bool scan_first_erase_resident(const struct scan_campaign *campaign,
                                      const struct scan_case *scan_case,
                                      const struct scan_update_trace *trace)
{
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].kind == FSIM_TRACE_OPERATION_ERASE) {
            return scan_residency_is_marked(
                &scan_case->residency, scan_operation_sector(campaign, &trace->operations[index]));
        }
    }
    return false;
}

/* Returns true when the byte at `address_bytes` is not in the erased state. A query that the device
 * refuses sets `observer->failed` and returns false. */
static bool scan_byte_is_programmed(struct scan_measure_observer *observer, size_t address_bytes)
{
    struct fsim_byte_state state = {0};
    if (fsim_device_get_byte_state(observer->device, address_bytes, &state) != FSIM_STATUS_OK) {
        observer->failed = true;
        return false;
    }
    return state.stored_value != observer->erased_value;
}

/* Marks the sector of each byte of the span of a completed program that is not in the erased state.
 */
static void scan_mark_programmed_span(struct scan_measure_observer *observer,
                                      uint64_t address_bytes, uint64_t length_bytes)
{
    const size_t sector_size = observer->sector_size_bytes;
    for (uint64_t offset = 0U; offset < length_bytes && !observer->failed; ++offset) {
        const size_t address = (size_t)(address_bytes + offset);
        if (scan_byte_is_programmed(observer, address)) {
            observer->sector_holds_programmed[address / sector_size] = true;
        }
    }
}

/* Marks `sector` when one of its bytes is not in the erased state. */
static void scan_mark_sector_if_programmed(struct scan_measure_observer *observer, size_t sector)
{
    const size_t sector_size = observer->sector_size_bytes;
    for (size_t offset = 0U; offset < sector_size && !observer->failed; ++offset) {
        if (scan_byte_is_programmed(observer, (sector * sector_size) + offset)) {
            observer->sector_holds_programmed[sector] = true;
            return;
        }
    }
}

/* Marks the sectors that hold a byte that is not erased when the update begins. */
enum scan_status scan_mark_preloaded_sectors(struct scan_measure_observer *observer)
{
    for (size_t sector = 0U; sector < observer->sector_count && !observer->failed; ++sector) {
        scan_mark_sector_if_programmed(observer, sector);
    }
    return observer->failed ? SCAN_STATUS_DEVICE_ERROR : SCAN_STATUS_OK;
}

/* The flash observer of scan_measure_update. It records the operation with
 * scan_record_update_operation and sets its erases_programmed_sector: an erase reports the state
 * its sector had before the erase, which the programs and erases before it left. */
void scan_record_measured_operation(void *context, uint64_t operation_index,
                                    enum fsim_trace_operation operation, uint64_t address_bytes,
                                    uint64_t length_bytes)
{
    struct scan_measure_observer *observer = context;
    bool erases_programmed_sector = false;
    if (operation == FSIM_TRACE_OPERATION_PROGRAM) {
        scan_mark_programmed_span(observer, address_bytes, length_bytes);
    } else if (operation == FSIM_TRACE_OPERATION_ERASE) {
        const size_t sector = (size_t)(address_bytes / observer->sector_size_bytes);
        if (sector >= observer->sector_count) {
            observer->failed = true;
            return;
        }
        erases_programmed_sector = observer->sector_holds_programmed[sector];
        observer->sector_holds_programmed[sector] = false;
    }
    const size_t operations_before = observer->trace->count;
    scan_record_update_operation(observer->trace, operation_index, operation, address_bytes,
                                 length_bytes);
    if (observer->trace->count > operations_before) {
        observer->trace->operations[operations_before].erases_programmed_sector =
            erases_programmed_sector;
    }
}

/* Runs the update of `scan_case` with `observer` attached to its device, and returns the status of
 * the run: a trace of no operation, a failed query or a failed growth of the trace is an error. */
static enum scan_status scan_run_measured_update(struct scan_case *scan_case,
                                                 struct scan_measure_observer *observer)
{
    enum scan_status status = scan_mark_preloaded_sectors(observer);
    if (status == SCAN_STATUS_OK &&
        fsim_device_set_operation_observer(scan_case->device, scan_record_measured_operation,
                                           observer) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_case_update(scan_case);
    }
    if (status == SCAN_STATUS_OK && observer->trace->growth_failed) {
        status = SCAN_STATUS_NO_MEMORY;
    }
    if (status == SCAN_STATUS_OK && (observer->failed || observer->trace->count == 0U)) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    return status;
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
    trace_out->first_erase_resident = false;
    struct scan_measure_observer observer = {
        .trace = trace_out,
        .device = scan_case.device,
        .erased_value = scan_campaign_profile(campaign)->erased_value,
        .sector_size_bytes = campaign->geometry.sector_size_bytes,
        .sector_count = campaign->geometry.sector_count,
        .sector_holds_programmed = calloc(campaign->geometry.sector_count, sizeof(bool)),
        .failed = false,
    };
    if (observer.sector_holds_programmed == NULL) {
        status = SCAN_STATUS_NO_MEMORY;
    } else {
        status = scan_run_measured_update(&scan_case, &observer);
    }
    free(observer.sector_holds_programmed);
    if (status == SCAN_STATUS_OK && campaign->resident_keys) {
        trace_out->first_erase_resident =
            scan_first_erase_resident(campaign, &scan_case, trace_out);
    }
    scan_case_destroy(&scan_case);
    return status;
}

/* Checks the flash of `config` and fills `campaign_out` with the campaign that it runs, its preload
 * included, and clears `summary_out`. A preload whose plan is not reached sets
 * `summary_out->preload_not_reached` and leaves `*runnable_out` false. */
static enum scan_status scan_prepare_campaign(const struct scan_target *target,
                                              const struct scan_config *config,
                                              struct scan_summary *summary_out,
                                              struct scan_campaign *campaign_out,
                                              bool *runnable_out)
{
    if (!target->supports_geometry(&config->flash_geometry)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    size_t sector_bit_count = 0U;
    if (scan_sector_bit_count(&config->flash_geometry, &sector_bit_count) != SCAN_STATUS_OK) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    memset(summary_out, 0, sizeof(*summary_out));
    struct scan_preload_plan plan = {false, 0U};
    const enum scan_status plan_status = scan_plan_preload(target, config, &plan);
    if (plan_status != SCAN_STATUS_OK) {
        return plan_status;
    }
    *runnable_out = plan.reached;
    summary_out->preload_not_reached = !plan.reached;
    *campaign_out = (struct scan_campaign){
        .target = target,
        .geometry = config->flash_geometry,
        .erase_starts_with_pre_program = config->erase_starts_with_pre_program,
        .retry_interrupted_update = config->retry_interrupted_update,
        .filler_put_count = plan.filler_put_count,
        .preload_before_update = config->preload_before_update,
        .resident_keys = config->resident_keys,
    };
    return SCAN_STATUS_OK;
}

/* Runs the cases of one operation of the update: the clean cuts in both phases, and the torn cut
 * of the operation's kind, which is a program or an erase. `offset` is the operation's offset. */
static enum scan_status scan_run_operation_cases(const struct scan_campaign *campaign,
                                                 FILE *results_stream, uint64_t workload_seed,
                                                 uint64_t offset,
                                                 const struct scan_update_operation *operation,
                                                 struct scan_summary *summary_out)
{
    enum scan_status status = SCAN_STATUS_OK;
    for (uint32_t phase = 0U; phase < SCAN_CUT_PHASE_COUNT && status == SCAN_STATUS_OK; ++phase) {
        status =
            scan_clean_target(campaign, results_stream, workload_seed, offset, phase, summary_out);
    }
    if (status == SCAN_STATUS_OK && operation->kind == FSIM_TRACE_OPERATION_PROGRAM) {
        status =
            scan_torn_program_target(campaign, results_stream, workload_seed, offset, summary_out);
    }
    if (status == SCAN_STATUS_OK && operation->kind == FSIM_TRACE_OPERATION_ERASE) {
        status = scan_torn_erase_target(campaign, results_stream, workload_seed, offset,
                                        scan_operation_sector(campaign, operation), summary_out);
    }
    return status;
}

/* Runs the update of the uncut run on the case of `campaign` seeded with `seed`, and checks the
 * result with the uninterrupted check. Sets `rule_out` and `details_out` as that check does. The
 * caller destroys `scan_case`. Returns the status of the run or of its check. */
static enum scan_status scan_run_uncut_case(const struct scan_campaign *campaign, uint64_t seed,
                                            struct choice_driver *choices,
                                            struct scan_case *scan_case, const char **rule_out,
                                            const char **details_out)
{
    enum scan_status status = scan_case_create(campaign, seed, choices, scan_case);
    if (status == SCAN_STATUS_OK) {
        status = scan_apply_update(scan_case);
    }
    struct fsim_stats stats = {0U, 0U};
    if (status == SCAN_STATUS_OK &&
        fsim_device_get_stats(scan_case->device, &stats) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_check_uncut(scan_case, choices, stats.operation_count, rule_out, details_out);
    }
    return status;
}

/* Writes the uncut record of the run that `choices` drove, with the family flags of `config` and
 * the rule and details of its check, and counts the record in `summary_out`. Returns DEVICE_ERROR
 * when the choices cannot be read back. */
static enum scan_status
scan_write_uncut_record(const struct scan_target *target, const struct scan_config *config,
                        const struct choice_driver *choices, const char *rule, const char *details,
                        FILE *results_stream, struct scan_summary *summary_out)
{
    const uint32_t *choice_values = NULL;
    size_t choice_count = 0U;
    if (choice_get_recorded(choices, &choice_values, &choice_count) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const struct scan_uncut_record record = {
        .library = target->name,
        .workload_seed = config->workload_seed,
        .choice_sequence = choice_values,
        .choice_count = choice_count,
        .violation_rule = rule,
        .details = details,
        .retry = config->retry_interrupted_update,
        .preload = config->preload_before_update,
        .units = config->choose_completed_units,
        .resident_keys = config->resident_keys,
        .collection = config->preload_collection,
    };
    enum scan_status status = scan_uncut_record_write(results_stream, &record);
    if (status == SCAN_STATUS_OK) {
        ++summary_out->record_count;
        if (rule != NULL) {
            ++summary_out->violation_count;
        }
    }
    return status;
}

SCAN_WARN_UNUSED_RESULT enum scan_status scan_uncut_target(const struct scan_target *target,
                                                           const struct scan_config *config,
                                                           FILE *results_stream,
                                                           struct scan_summary *summary_out)
{
    if (target == NULL || config == NULL || results_stream == NULL || summary_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    struct scan_campaign campaign = {0};
    bool runnable = false;
    enum scan_status status =
        scan_prepare_campaign(target, config, summary_out, &campaign, &runnable);
    if (status != SCAN_STATUS_OK || !runnable) {
        return status;
    }
    struct choice_driver *choices = NULL;
    if (choice_create_random(config->workload_seed, &choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    struct scan_case scan_case = {0};
    const char *rule = NULL;
    const char *details = NULL;
    status =
        scan_run_uncut_case(&campaign, config->workload_seed, choices, &scan_case, &rule, &details);
    if (status == SCAN_STATUS_OK) {
        status = scan_write_uncut_record(target, config, choices, rule, details, results_stream,
                                         summary_out);
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

/* Returns true when `config` sets a cut range: either bound is not zero. */
static bool scan_cut_range_is_set(const struct scan_config *config)
{
    return config->first_cut_operation != 0U || config->last_cut_operation != 0U;
}

/* Returns true when the cut range of `config` is valid for an update of `operation_count`
 * operations: either no range is set, or 1 <= first <= last <= operation_count. */
static bool scan_cut_range_is_valid(const struct scan_config *config, uint64_t operation_count)
{
    return !scan_cut_range_is_set(config) ||
           (config->first_cut_operation >= 1U &&
            config->first_cut_operation <= config->last_cut_operation &&
            config->last_cut_operation <= operation_count);
}

SCAN_WARN_UNUSED_RESULT enum scan_status scan_run_campaign(const struct scan_target *target,
                                                           const struct scan_config *config,
                                                           FILE *results_stream,
                                                           struct scan_summary *summary_out)
{
    if (target == NULL || config == NULL || results_stream == NULL || summary_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    struct scan_campaign campaign = {0};
    bool runnable = false;
    enum scan_status status =
        scan_prepare_campaign(target, config, summary_out, &campaign, &runnable);
    if (status != SCAN_STATUS_OK || !runnable) {
        return status;
    }
    const uint64_t workload_seed = config->workload_seed;
    struct scan_update_trace trace = {
        .operations = NULL, .count = 0U, .capacity = 0U, .growth_failed = false};
    status = scan_measure_update(&campaign, workload_seed, &trace);
    if (status == SCAN_STATUS_OK) {
        summary_out->flash_operations_per_update = trace.count;
    }
    if (status == SCAN_STATUS_OK && !scan_cut_range_is_valid(config, trace.count)) {
        status = SCAN_STATUS_INVALID_ARGUMENT;
    }
    const bool ranged = scan_cut_range_is_set(config);
    for (uint64_t offset = 1U; offset <= trace.count && status == SCAN_STATUS_OK; ++offset) {
        if (ranged &&
            (offset < config->first_cut_operation || offset > config->last_cut_operation)) {
            continue;
        }
        status = scan_run_operation_cases(&campaign, results_stream, workload_seed, offset,
                                          &trace.operations[offset - 1U], summary_out);
    }
    free(trace.operations);
    if (status == SCAN_STATUS_OK && !ranged && !config->retry_interrupted_update) {
        status = scan_weak_sector_case(&campaign, results_stream, workload_seed, summary_out);
    }
    if (status == SCAN_STATUS_OK && !ranged && !config->retry_interrupted_update) {
        status = scan_nested_recovery_case(&campaign, results_stream, workload_seed, summary_out);
    }
    return status;
}
