#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <comparison/comparison.h>

/* Reports whether `step` is a put that succeeded, wrote flash operations and begins at or after the
 * workload operation `threshold`. Only such a step holds a cut. */
static bool comparison_is_cut_candidate(const struct comparison_step *step, uint64_t threshold)
{
    return step->kind == COMPARISON_STEP_PUT && step->status == KV_STATUS_OK &&
           step->work.operation_count > 0U && step->operation_index >= threshold;
}

uint64_t comparison_cut_threshold(uint32_t position, uint32_t operation_count)
{
    return (uint64_t)position * operation_count / COMPARISON_CUT_DIVISIONS;
}

enum comparison_status comparison_find_cut_step(const struct comparison_step *steps,
                                                size_t step_count, uint32_t operation_count,
                                                uint32_t position, size_t *step_index_out)
{
    if (step_index_out == NULL || (steps == NULL && step_count > 0U) || position == 0U ||
        position > COMPARISON_CUT_POSITION_COUNT) {
        return COMPARISON_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t threshold = comparison_cut_threshold(position, operation_count);

    for (size_t index = 0U; index < step_count; ++index) {
        if (comparison_is_cut_candidate(&steps[index], threshold)) {
            *step_index_out = index;
            return COMPARISON_STATUS_OK;
        }
    }
    return COMPARISON_STATUS_NO_CUT_STEP;
}

uint64_t comparison_cut_operation_index(const struct comparison_step *step)
{
    return step->first_operation + ((step->work.operation_count + 1U) / 2U);
}
