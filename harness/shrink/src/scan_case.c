#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <scan/replay.h>
#include <shrink/shrink.h>

enum shrink_status shrink_replay_scan_case(void *context, const uint32_t *choices,
                                           size_t choice_count, struct shrink_outcome *outcome_out)
{
    const struct shrink_scan_case *scan_case = context;
    if (scan_case == NULL || outcome_out == NULL) {
        return SHRINK_STATUS_INVALID_ARGUMENT;
    }

    struct scan_replay_result result = {false, NULL, NULL, false, false};
    const enum scan_status status =
        scan_replay_case(scan_case->target, scan_case->config, scan_case->fault_model,
                         scan_case->cut_operation_index, choices, choice_count, &result);
    if (result.choice_rejected) {
        outcome_out->violation_rule = NULL;
        outcome_out->choices_exhausted = false;
        return SHRINK_STATUS_OK;
    }
    if (status != SCAN_STATUS_OK && !result.choices_exhausted) {
        return SHRINK_STATUS_REPLAY_ERROR;
    }
    outcome_out->violation_rule = result.violation_rule;
    outcome_out->choices_exhausted = result.choices_exhausted;
    return SHRINK_STATUS_OK;
}
