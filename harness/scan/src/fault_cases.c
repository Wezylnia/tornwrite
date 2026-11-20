#include "scan_internal.h"

static const struct scan_check_details scan_uninterrupted_details = {
    .violation = "uninterrupted update differs from the expected state",
    .oracle_failure = "oracle could not compare uninterrupted update",
    .pass = "target operation completed without an interruption; update committed",
};

static const struct scan_check_details scan_interrupted_details = {
    .violation = "recovered state is neither complete update state",
    .oracle_failure = "oracle could not compare recovered state",
    .pass = "recovered state matches a complete update state",
};

const struct scan_check_details scan_nested_details = {
    .violation = "recovered state after a nested cut is neither complete update state",
    .oracle_failure = "oracle could not compare state after a nested cut",
    .pass = "nested recovery cut interrupted first mount; retry restored atomic state",
};

/* Applies the new value to a case whose flash may be cut. A rejected update is an error unless a
 * power cut interrupted it. */
enum scan_status scan_apply_update(struct scan_case *scan_case)
{
    const enum scan_status update_status = scan_case_update(scan_case);
    bool interrupted = false;
    if (fsim_device_is_interrupted(scan_case->device, &interrupted) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return update_status != SCAN_STATUS_OK && !interrupted ? update_status : SCAN_STATUS_OK;
}

enum scan_status scan_write_record(const struct scan_campaign *campaign, FILE *stream,
                                   uint64_t seed, uint64_t cut_index, enum scan_fault_model fault,
                                   const struct choice_driver *choices, const char *violation_rule,
                                   const char *details, struct scan_summary *summary)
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
                                       .details = details,
                                       .retry = campaign->retry_interrupted_update,
                                       .preload = campaign->preload_before_update,
                                       .resident_keys = campaign->resident_keys};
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

static enum scan_status scan_check_uninterrupted(struct scan_case *scan_case,
                                                 struct choice_driver *choices,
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
    return scan_check_case_state(scan_case, choices, SCAN_STATE_AFTER, &scan_uninterrupted_details,
                                 rule_out, details_out);
}

enum scan_status scan_check_uncut(struct scan_case *scan_case, struct choice_driver *choices,
                                  uint64_t operation_count, const char **rule_out,
                                  const char **details_out)
{
    return scan_check_uninterrupted(scan_case, choices, operation_count, rule_out, details_out);
}

static const struct scan_check_details scan_retry_details = {
    .violation = "retried update does not hold the new value",
    .oracle_failure = "oracle could not compare the state after the retried update",
    .pass = "retried update committed; state matches the new state",
};

/* Checks an interrupted update that is put again after recovery, in this order: the recovered state
 * alone, which must be the state before or after the cut; the put of the new value on the same
 * instance; and the committed state, the second cold mount and the write probe. The first check
 * that fails is recorded. */
static enum scan_status scan_check_retried_update(struct scan_case *scan_case,
                                                  struct choice_driver *choices,
                                                  const char **rule_out, const char **details_out)
{
    scan_check_state_alone(scan_case, SCAN_STATE_BEFORE_OR_AFTER, &scan_interrupted_details,
                           rule_out, details_out);
    if (*rule_out != NULL) {
        return SCAN_STATUS_OK;
    }
    if (scan_case_update(scan_case) != SCAN_STATUS_OK) {
        *rule_out = "recovery_not_writable";
        *details_out = "the interrupted update could not be put again after recovery";
        return SCAN_STATUS_OK;
    }
    return scan_check_case_state(scan_case, choices, SCAN_STATE_AFTER, &scan_retry_details,
                                 rule_out, details_out);
}

/* The library is restarted cold after the cut: a new instance mounts the flash, and nothing from
 * the interrupted instance is reused. A retry campaign then checks the update that is put again. */
static enum scan_status scan_check_interrupted(struct scan_case *scan_case,
                                               struct choice_driver *choices, const char **rule_out,
                                               const char **details_out)
{
    const enum scan_status restart_status = scan_restart_library(scan_case, choices);
    if (restart_status == SCAN_STATUS_READ_BUDGET_EXCEEDED) {
        *rule_out = "recovery_did_not_end";
        *details_out = scan_read_budget_details(scan_case);
        return SCAN_STATUS_OK;
    }
    if (restart_status != SCAN_STATUS_OK) {
        *rule_out = "recovery_mount_failed";
        *details_out = "library did not mount after interruption";
        return SCAN_STATUS_OK;
    }
    if (scan_case->retry_interrupted_update) {
        return scan_check_retried_update(scan_case, choices, rule_out, details_out);
    }
    return scan_check_case_state(scan_case, choices, SCAN_STATE_BEFORE_OR_AFTER,
                                 &scan_interrupted_details, rule_out, details_out);
}

static enum scan_status scan_recover_and_check(struct scan_case *scan_case,
                                               struct choice_driver *choices,
                                               uint64_t target_operation_index, bool *triggered_out,
                                               const char **rule_out, const char **details_out)
{
    if (fsim_device_is_interrupted(scan_case->device, triggered_out) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return *triggered_out ? scan_check_interrupted(scan_case, choices, rule_out, details_out)
                          : scan_check_uninterrupted(scan_case, choices, target_operation_index,
                                                     rule_out, details_out);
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
    return scan_evaluate_applied_fault(scan_case, choices, target_operation_index, outcome_out);
}

enum scan_status scan_evaluate_applied_fault(struct scan_case *scan_case,
                                             struct choice_driver *choices,
                                             uint64_t target_operation_index,
                                             struct scan_fault_outcome *outcome_out)
{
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

enum scan_status scan_prepare_nested_case(const struct scan_campaign *campaign, uint64_t seed,
                                          uint64_t cut_offset, struct choice_driver *choices,
                                          struct scan_case *scan_case)
{
    enum scan_status status = scan_case_create(campaign, seed, NULL, scan_case);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    const uint64_t cut_index = scan_case->base_operation_count + cut_offset;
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

enum scan_status scan_check_nested_mount(struct scan_case *scan_case, struct choice_driver *choices,
                                         uint64_t offset, uint64_t *target_out,
                                         const char **rule_out, const char **details_out)
{
    struct fsim_stats stats = {0U, 0U};
    if (scan_create_adapter(scan_case, choices) != SCAN_STATUS_OK ||
        fsim_device_get_stats(scan_case->device, &stats) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *target_out = stats.operation_count + offset;
    if (fsim_device_arm_clean_cut(scan_case->device, *target_out, choices) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const enum scan_status first_mount_status = scan_case_mount(scan_case);
    bool interrupted = false;
    if (fsim_device_is_interrupted(scan_case->device, &interrupted) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (!interrupted) {
        if (first_mount_status == SCAN_STATUS_READ_BUDGET_EXCEEDED) {
            *rule_out = "recovery_did_not_end";
            *details_out = scan_read_budget_details(scan_case);
        } else if (first_mount_status != SCAN_STATUS_OK) {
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
    const enum scan_status restart_status = scan_restart_library(scan_case, choices);
    if (restart_status == SCAN_STATUS_READ_BUDGET_EXCEEDED) {
        *rule_out = "recovery_did_not_end";
        *details_out = scan_read_budget_details(scan_case);
        return SCAN_STATUS_OK;
    }
    if (restart_status != SCAN_STATUS_OK) {
        *rule_out = "recovery_retry_mount_failed";
        *details_out = "library did not mount after the recovery interruption was cleared";
        return SCAN_STATUS_OK;
    }
    return scan_check_case_state(scan_case, choices, SCAN_STATE_BEFORE_OR_AFTER,
                                 &scan_nested_details, rule_out, details_out);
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
    enum scan_status status = scan_prepare_nested_case(campaign, seed, 1U, choices, &scan_case);
    uint64_t cut_index = 0U;
    const char *rule = NULL;
    const char *details = NULL;
    if (status == SCAN_STATUS_OK) {
        status = scan_check_nested_mount(&scan_case, choices, 1U, &cut_index, &rule, &details);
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
