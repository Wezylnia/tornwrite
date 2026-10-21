#include <stdlib.h>

#include <oracle/oracle.h>
#include <scan/record.h>

#include "scan_internal.h"

static const char *scan_rule_name(enum oracle_rule rule)
{
    switch (rule) {
    case ORACLE_RULE_CONFIRMED_WRITE_MISSING:
        return "confirmed_write_missing";
    case ORACLE_RULE_GHOST_VALUE:
        return "ghost_value";
    case ORACLE_RULE_CUT_PARTIAL_VALUE:
        return "cut_partial_value";
    case ORACLE_RULE_DELETED_KEY_RESURRECTED:
        return "deleted_key_resurrected";
    case ORACLE_RULE_RECOVERY_NOT_WRITABLE:
        return "recovery_not_writable";
    case ORACLE_RULE_MOUNT_DIVERGENCE:
        return "mount_divergence";
    case ORACLE_RULE_NONE:
    default:
        return NULL;
    }
}

/* Applies the new value to a case whose flash may be cut. A rejected update is an error unless a
 * power cut interrupted it. */
static enum scan_status scan_apply_update(struct scan_case *scan_case)
{
    const enum scan_status update_status = scan_case_update(scan_case);
    bool interrupted = false;
    if (fsim_device_is_interrupted(scan_case->device, &interrupted) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return update_status != SCAN_STATUS_OK && !interrupted ? update_status : SCAN_STATUS_OK;
}

static enum scan_status scan_write_record(const struct scan_campaign *campaign, FILE *stream,
                                          uint64_t seed, uint64_t cut_index,
                                          enum scan_fault_model fault,
                                          const struct choice_driver *choices,
                                          const char *violation_rule, const char *details,
                                          struct scan_summary *summary)
{
    const uint32_t *choice_values = NULL;
    size_t choice_count = 0U;
    if (choices != NULL &&
        choice_get_recorded(choices, &choice_values, &choice_count) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (summary->record_count == UINT64_MAX ||
        (violation_rule != NULL && summary->violation_count == UINT64_MAX)) {
        return SCAN_STATUS_COUNTER_OVERFLOW;
    }
    const struct scan_record record = {.library = campaign->target->name,
                                       .workload_seed = seed,
                                       .cut_operation_index = cut_index,
                                       .fault_model = fault,
                                       .choice_sequence = choice_values,
                                       .choice_count = choice_count,
                                       .violation_rule = violation_rule,
                                       .details = details};
    const enum scan_status write_status = scan_record_write(stream, &record);
    if (write_status != SCAN_STATUS_OK) {
        return write_status;
    }
    ++summary->record_count;
    if (violation_rule != NULL) {
        ++summary->violation_count;
    }
    return SCAN_STATUS_OK;
}

static enum scan_status scan_check_uninterrupted(const struct scan_case *scan_case,
                                                 uint64_t target_operation_index,
                                                 const char **rule_out, const char **details_out)
{
    struct fsim_stats stats = {0U, 0U};
    if (fsim_device_get_stats(scan_case->device, &stats) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (stats.operation_count < target_operation_index) {
        *details_out = "fault target was not a matching operation type or sector";
        return SCAN_STATUS_OK;
    }
    const struct kv_store store = scan_case_store(scan_case);
    struct oracle_result oracle_result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    const enum oracle_status oracle_status =
        oracle_check_committed_state(&store, scan_case->after, &oracle_result);
    if (oracle_status == ORACLE_STATUS_VIOLATION) {
        *rule_out = scan_rule_name(oracle_result.rule);
        *details_out = "uninterrupted update differs from the expected state";
    } else if (oracle_status != ORACLE_STATUS_OK) {
        *rule_out = "oracle_execution_failed";
        *details_out = "oracle could not compare uninterrupted update";
    } else {
        *details_out = "target operation completed without an interruption; update committed";
    }
    return SCAN_STATUS_OK;
}

/* The library is restarted cold after the cut: a new instance mounts the flash, and nothing from
 * the interrupted instance is reused. */
static enum scan_status scan_check_interrupted(struct scan_case *scan_case,
                                               struct choice_driver *choices, const char **rule_out,
                                               const char **details_out)
{
    if (scan_restart_library(scan_case, choices) != SCAN_STATUS_OK) {
        *rule_out = "recovery_mount_failed";
        *details_out = "library did not mount after interruption";
        return SCAN_STATUS_OK;
    }
    const struct kv_store store = scan_case_store(scan_case);
    struct oracle_result oracle_result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    const enum oracle_status oracle_status =
        oracle_check_cut_atomicity(&store, scan_case->before, scan_case->after, scan_case->key,
                                   sizeof(scan_case->key), &oracle_result);
    if (oracle_status == ORACLE_STATUS_VIOLATION) {
        *rule_out = scan_rule_name(oracle_result.rule);
        *details_out = "recovered state is neither complete update state";
    } else if (oracle_status != ORACLE_STATUS_OK) {
        *rule_out = "oracle_execution_failed";
        *details_out = "oracle could not compare recovered state";
    } else {
        *rule_out = NULL;
        *details_out = "recovered state matches a complete update state";
    }
    return SCAN_STATUS_OK;
}

static enum scan_status scan_recover_and_check(struct scan_case *scan_case,
                                               struct choice_driver *choices,
                                               uint64_t target_operation_index, bool *triggered_out,
                                               const char **rule_out, const char **details_out)
{
    if (fsim_device_is_interrupted(scan_case->device, triggered_out) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return *triggered_out
               ? scan_check_interrupted(scan_case, choices, rule_out, details_out)
               : scan_check_uninterrupted(scan_case, target_operation_index, rule_out, details_out);
}

static void scan_count_case(struct scan_summary *summary, enum scan_fault_model fault_model)
{
    switch (fault_model) {
    case SCAN_FAULT_CLEAN_CUT:
        ++summary->clean_cut_cases;
        break;
    case SCAN_FAULT_TORN_PROGRAM:
        ++summary->torn_program_cases;
        break;
    case SCAN_FAULT_TORN_ERASE:
        ++summary->torn_erase_cases;
        break;
    case SCAN_FAULT_WEAK_SECTOR:
    case SCAN_FAULT_INVALID:
    default:
        break;
    }
}

/* Applies the update to a case armed with one fault, then checks the state that recovery finds.
 * `outcome_out->triggered` tells whether the cut happened; `rule` and `details` describe the check.
 */
enum scan_status scan_evaluate_fault(struct scan_case *scan_case, struct choice_driver *choices,
                                     uint64_t target_operation_index,
                                     struct scan_fault_outcome *outcome_out)
{
    const enum scan_status update_status = scan_apply_update(scan_case);
    if (update_status != SCAN_STATUS_OK) {
        return update_status;
    }
    return scan_recover_and_check(scan_case, choices, target_operation_index,
                                  &outcome_out->triggered, &outcome_out->rule,
                                  &outcome_out->details);
}

static enum scan_status scan_run_fault_target(const struct scan_campaign *campaign, FILE *stream,
                                              uint64_t seed, uint64_t target_operation_index,
                                              enum scan_fault_model fault_model,
                                              struct choice_driver *choices,
                                              struct scan_case *scan_case,
                                              struct scan_summary *summary, bool record_untriggered)
{
    struct scan_fault_outcome outcome = {false, NULL, NULL};
    enum scan_status status =
        scan_evaluate_fault(scan_case, choices, target_operation_index, &outcome);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    if (!outcome.triggered && !record_untriggered) {
        ++summary->skipped_target_count;
        return SCAN_STATUS_OK;
    }
    status = scan_write_record(campaign, stream, seed, target_operation_index, fault_model, choices,
                               outcome.rule, outcome.details, summary);
    if (status == SCAN_STATUS_OK) {
        scan_count_case(summary, fault_model);
        if (!outcome.triggered) {
            ++summary->skipped_target_count;
        }
    }
    return status;
}

enum scan_status scan_clean_target(const struct scan_campaign *campaign, FILE *stream,
                                   uint64_t seed, uint64_t offset, uint32_t phase,
                                   struct scan_summary *summary)
{
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    const uint32_t phase_value = phase;
    enum scan_status status = SCAN_STATUS_OK;
    if (choice_create_replay(&phase_value, 1U, &choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    status = scan_case_create(campaign, seed, choices, &scan_case);
    const uint64_t cut_index = scan_case.base_operation_count + offset;
    if (status == SCAN_STATUS_OK &&
        fsim_device_arm_clean_cut(scan_case.device, cut_index, choices) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_run_fault_target(campaign, stream, seed, cut_index, SCAN_FAULT_CLEAN_CUT,
                                       choices, &scan_case, summary, true);
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

enum scan_status scan_torn_program_target(const struct scan_campaign *campaign, FILE *stream,
                                          uint64_t seed, uint64_t offset,
                                          struct scan_summary *summary)
{
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    enum scan_status status = SCAN_STATUS_OK;
    if (choice_create_random(seed + offset, &choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    status = scan_case_create(campaign, seed, choices, &scan_case);
    const uint64_t target_index = scan_case.base_operation_count + offset;
    if (status == SCAN_STATUS_OK &&
        fsim_device_arm_torn_program(scan_case.device, target_index, choices) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_run_fault_target(campaign, stream, seed, target_index,
                                       SCAN_FAULT_TORN_PROGRAM, choices, &scan_case, summary, true);
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

enum scan_status scan_torn_erase_target(const struct scan_campaign *campaign, FILE *stream,
                                        uint64_t seed, uint64_t offset, size_t sector,
                                        struct scan_summary *summary)
{
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    enum scan_status status = SCAN_STATUS_OK;
    if (choice_create_random(seed + offset + sector, &choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    status = scan_case_create(campaign, seed, choices, &scan_case);
    const uint64_t cut_index = scan_case.base_operation_count + offset;
    if (status == SCAN_STATUS_OK && fsim_device_arm_torn_erase(scan_case.device, cut_index, sector,
                                                               choices) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_run_fault_target(campaign, stream, seed, cut_index, SCAN_FAULT_TORN_ERASE,
                                       choices, &scan_case, summary, false);
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

static enum scan_status scan_mark_all_sectors_weak(struct scan_case *scan_case,
                                                   struct choice_driver *choices)
{
    for (size_t sector = 0U; sector < scan_case->geometry.sector_count; ++sector) {
        struct fsim_stats stats = {0U, 0U};
        if (fsim_device_get_stats(scan_case->device, &stats) != FSIM_STATUS_OK ||
            fsim_device_arm_torn_erase(scan_case->device, stats.operation_count + 1U, sector,
                                       choices) != FSIM_STATUS_OK ||
            fsim_erase_sector(scan_case->device, sector) != FSIM_STATUS_POWER_CUT ||
            fsim_device_reopen(scan_case->device) != FSIM_STATUS_OK) {
            return SCAN_STATUS_DEVICE_ERROR;
        }
    }
    return SCAN_STATUS_OK;
}

static enum scan_status scan_mount_weak_device(struct scan_case *scan_case,
                                               struct choice_driver *choices)
{
    const enum scan_status status = scan_create_adapter(scan_case, choices);
    if (status != SCAN_STATUS_OK || scan_case_mount(scan_case) != SCAN_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return SCAN_STATUS_OK;
}

static enum scan_status scan_prepare_nested_case(const struct scan_campaign *campaign,
                                                 uint64_t seed, struct choice_driver *choices,
                                                 struct scan_case *scan_case)
{
    enum scan_status status = scan_case_create(campaign, seed, NULL, scan_case);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    const uint64_t cut_index = scan_case->base_operation_count + 1U;
    if (fsim_device_arm_clean_cut(scan_case->device, cut_index, choices) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    status = scan_apply_update(scan_case);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    bool interrupted = false;
    if (fsim_device_is_interrupted(scan_case->device, &interrupted) != FSIM_STATUS_OK ||
        !interrupted) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    scan_destroy_adapter(scan_case);
    return fsim_device_reopen(scan_case->device) == FSIM_STATUS_OK ? SCAN_STATUS_OK
                                                                   : SCAN_STATUS_DEVICE_ERROR;
}

static enum scan_status scan_check_nested_mount(struct scan_case *scan_case,
                                                struct choice_driver *choices, uint64_t *target_out,
                                                const char **rule_out, const char **details_out)
{
    struct fsim_stats stats = {0U, 0U};
    if (scan_create_adapter(scan_case, choices) != SCAN_STATUS_OK ||
        fsim_device_get_stats(scan_case->device, &stats) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *target_out = stats.operation_count + 1U;
    if (fsim_device_arm_clean_cut(scan_case->device, *target_out, choices) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const enum scan_status first_mount_status = scan_case_mount(scan_case);
    bool interrupted = false;
    if (fsim_device_is_interrupted(scan_case->device, &interrupted) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (!interrupted) {
        if (first_mount_status != SCAN_STATUS_OK) {
            *rule_out = "recovery_mount_failed";
            *details_out = "library did not mount during recovery without a power cut";
        } else {
            *rule_out = "recovery_cut_not_observed";
            *details_out = "the scheduled recovery cut did not interrupt the first mount";
        }
        return SCAN_STATUS_OK;
    }
    /* An interrupted first mount may succeed or fail; the cold restart below decides the outcome.
     */
    if (scan_restart_library(scan_case, choices) != SCAN_STATUS_OK) {
        *rule_out = "recovery_retry_mount_failed";
        *details_out = "library did not mount after the recovery interruption was cleared";
        return SCAN_STATUS_OK;
    }
    const struct kv_store store = scan_case_store(scan_case);
    struct oracle_result oracle_result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    const enum oracle_status oracle_status =
        oracle_check_cut_atomicity(&store, scan_case->before, scan_case->after, scan_case->key,
                                   sizeof(scan_case->key), &oracle_result);
    if (oracle_status == ORACLE_STATUS_VIOLATION) {
        *rule_out = scan_rule_name(oracle_result.rule);
        *details_out = "recovered state after a nested cut is neither complete update state";
    } else if (oracle_status != ORACLE_STATUS_OK) {
        *rule_out = "oracle_execution_failed";
        *details_out = "oracle could not compare state after a nested cut";
    } else {
        *rule_out = NULL;
        *details_out = "nested recovery cut interrupted first mount; retry restored atomic state";
    }
    return SCAN_STATUS_OK;
}

enum scan_status scan_nested_recovery_case(const struct scan_campaign *campaign, FILE *stream,
                                           uint64_t seed, struct scan_summary *summary)
{
    const uint32_t choices_sequence[2] = {0U, 0U};
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    if (choice_create_replay(choices_sequence, 2U, &choices) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    enum scan_status status = scan_prepare_nested_case(campaign, seed, choices, &scan_case);
    uint64_t cut_index = 0U;
    const char *rule = NULL;
    const char *details = NULL;
    if (status == SCAN_STATUS_OK) {
        status = scan_check_nested_mount(&scan_case, choices, &cut_index, &rule, &details);
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_write_record(campaign, stream, seed, cut_index, SCAN_FAULT_CLEAN_CUT, choices,
                                   rule, details, summary);
    }
    if (status == SCAN_STATUS_OK) {
        ++summary->nested_recovery_cases;
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

void scan_weak_case_update(struct scan_case *scan_case, const char **rule_out,
                           const char **details_out)
{
    const struct kv_store store = scan_case_store(scan_case);
    const enum kv_status put_status =
        store.put(store.context, scan_case->key, sizeof(scan_case->key), scan_case->new_value,
                  sizeof(scan_case->new_value));
    if (put_status != KV_STATUS_OK) {
        *rule_out = "weak_sector_update_failed";
        *details_out = "update failed with weak sectors present";
        return;
    }
    struct oracle_result oracle_result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    const enum oracle_status oracle_status =
        oracle_check_committed_state(&store, scan_case->after, &oracle_result);
    if (oracle_status == ORACLE_STATUS_VIOLATION) {
        *rule_out = scan_rule_name(oracle_result.rule);
        *details_out = "committed update differs from the expected state";
    } else if (oracle_status != ORACLE_STATUS_OK) {
        *rule_out = "oracle_execution_failed";
        *details_out = "oracle could not compare weak-sector result";
    } else {
        *rule_out = NULL;
        *details_out = "update committed with weak-sector choices";
    }
}

/* Runs the update of a prepared weak-sector case and writes its record. The record's index is the
 * update's first operation. */
static enum scan_status scan_weak_sector_record(const struct scan_campaign *campaign, FILE *stream,
                                                uint64_t seed, const struct choice_driver *choices,
                                                struct scan_case *scan_case,
                                                struct scan_summary *summary)
{
    uint64_t write_index = 0U;
    if (scan_next_operation_index(scan_case, &write_index) != SCAN_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const char *rule = NULL;
    const char *details = NULL;
    scan_weak_case_update(scan_case, &rule, &details);
    const enum scan_status status =
        scan_write_record(campaign, stream, seed, write_index, SCAN_FAULT_WEAK_SECTOR, choices,
                          rule, details, summary);
    if (status == SCAN_STATUS_OK) {
        ++summary->weak_sector_cases;
    }
    return status;
}

enum scan_status scan_weak_case_prepare(const struct scan_campaign *campaign, uint64_t seed,
                                        struct choice_driver *choices, struct scan_case *scan_case)
{
    enum scan_status status = scan_case_create(campaign, seed, NULL, scan_case);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    scan_destroy_adapter(scan_case);
    status = scan_mark_all_sectors_weak(scan_case, choices);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    return scan_mount_weak_device(scan_case, choices);
}

/* Returns how many replay choices a weak-sector case may draw: one per flash bit for erase, plus
 * SCAN_WRITE_CHOICE_CAPACITY for writes. Returns INVALID_ARGUMENT when that count, or its
 * allocation size, does not fit in size_t. */
enum scan_status scan_weak_choice_capacity(const struct fsim_geometry *geometry,
                                           size_t *capacity_out)
{
    if (geometry->sector_size_bytes > SIZE_MAX / SCAN_BITS_PER_BYTE) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    const size_t bits_per_sector = geometry->sector_size_bytes * SCAN_BITS_PER_BYTE;
    if (geometry->sector_count != 0U && bits_per_sector > SIZE_MAX / geometry->sector_count) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    const size_t erase_choice_count = bits_per_sector * geometry->sector_count;
    if (erase_choice_count > SIZE_MAX - SCAN_WRITE_CHOICE_CAPACITY) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    const size_t choice_capacity = erase_choice_count + SCAN_WRITE_CHOICE_CAPACITY;
    if (choice_capacity > SIZE_MAX / sizeof(uint32_t)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *capacity_out = choice_capacity;
    return SCAN_STATUS_OK;
}

enum scan_status scan_weak_sector_case(const struct scan_campaign *campaign, FILE *stream,
                                       uint64_t seed, size_t choice_capacity,
                                       struct scan_summary *summary)
{
    uint32_t *choice_values = malloc(choice_capacity * sizeof(*choice_values));
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    if (choice_values == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    for (size_t index = 0U; index < choice_capacity; ++index) {
        choice_values[index] = 1U;
    }
    if (choice_create_replay(choice_values, choice_capacity, &choices) != CHOICE_STATUS_OK) {
        free(choice_values);
        return SCAN_STATUS_NO_MEMORY;
    }
    free(choice_values);
    enum scan_status status = scan_weak_case_prepare(campaign, seed, choices, &scan_case);
    if (status == SCAN_STATUS_OK) {
        status = scan_weak_sector_record(campaign, stream, seed, choices, &scan_case, summary);
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}
