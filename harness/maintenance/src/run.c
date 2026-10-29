#include <string.h>

#include "executor.h"

enum maintenance_status maintenance_run(const struct scan_target *target,
                                        const struct maintenance_config *config,
                                        struct maintenance_summary *summary_out)
{
    struct maintenance_executor executor;

    if (summary_out == NULL) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    memset(summary_out, 0, sizeof(*summary_out));
    if (target == NULL || config == NULL || config->operation_count == 0U ||
        !target->supports_geometry(&config->geometry)) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    enum maintenance_status status =
        maintenance_executor_open(&executor, target, config, NULL, true);
    for (size_t index = 0U; status == MAINTENANCE_STATUS_OK && index < executor.operation_count &&
                            executor.summary.violation.rule == NULL;
         ++index) {
        status = maintenance_executor_step(&executor, index);
    }
    if (status == MAINTENANCE_STATUS_OK && executor.summary.violation.rule == NULL) {
        status = maintenance_executor_finish(&executor);
    }
    *summary_out = executor.summary;
    maintenance_executor_close(&executor);
    return status;
}
