#include <scan/replay.h>

#include "scan_internal.h"

/* Arms the cut for the replayed fault. The index is absolute, as in a scan record. */
static enum scan_status scan_arm_replay_fault(struct scan_case *scan_case,
                                              enum scan_fault_model fault_model,
                                              uint64_t cut_operation_index,
                                              struct choice_driver *choices)
{
    const enum fsim_status armed =
        fault_model == SCAN_FAULT_CLEAN_CUT
            ? fsim_device_arm_clean_cut(scan_case->device, cut_operation_index, choices)
            : fsim_device_arm_torn_program(scan_case->device, cut_operation_index, choices);
    if (armed == FSIM_STATUS_INVALID_ARGUMENT) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    return armed == FSIM_STATUS_OK ? SCAN_STATUS_OK : SCAN_STATUS_DEVICE_ERROR;
}

SCAN_WARN_UNUSED_RESULT enum scan_status
scan_replay_case(const struct scan_target *target, const struct scan_config *config,
                 enum scan_fault_model fault_model, uint64_t cut_operation_index,
                 const uint32_t *choices, size_t choice_count,
                 struct scan_replay_result *result_out)
{
    if (target == NULL || config == NULL || result_out == NULL || cut_operation_index == 0U ||
        (choice_count > 0U && choices == NULL)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    if ((fault_model != SCAN_FAULT_CLEAN_CUT && fault_model != SCAN_FAULT_TORN_PROGRAM) ||
        !target->supports_geometry(&config->flash_geometry)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *result_out = (struct scan_replay_result){0};
    struct choice_driver *driver = NULL;
    if (choice_create_replay(choices, choice_count, &driver) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    const struct scan_campaign campaign = {.target = target, .geometry = config->flash_geometry};
    struct scan_case scan_case = {0};
    enum scan_status status =
        scan_case_create(&campaign, config->workload_seed, driver, &scan_case);
    if (status == SCAN_STATUS_OK) {
        status = scan_arm_replay_fault(&scan_case, fault_model, cut_operation_index, driver);
    }
    if (status == SCAN_STATUS_OK) {
        struct scan_fault_outcome outcome = {false, NULL, NULL};
        status = scan_evaluate_fault(&scan_case, driver, cut_operation_index, &outcome);
        if (status == SCAN_STATUS_OK) {
            result_out->cut_triggered = outcome.triggered;
            result_out->violation_rule = outcome.rule;
            result_out->details = outcome.details;
        }
    }
    result_out->choices_exhausted = choice_replay_exhausted(driver);
    scan_case_destroy(&scan_case);
    choice_driver_destroy(driver);
    return status;
}
