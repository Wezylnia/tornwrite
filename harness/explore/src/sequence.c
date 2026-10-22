#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <explore/explore.h>

/* Returns the index of the last value that can grow below its bound, or `count` when none can. */
static size_t explore_last_growable_index(const uint32_t *values, const uint32_t *bounds,
                                          size_t count)
{
    for (size_t index = count; index > 0U; --index) {
        const size_t position = index - 1U;
        if ((uint64_t)values[position] + 1U < (uint64_t)bounds[position]) {
            return position;
        }
    }
    return count;
}

enum scan_status explore_next_sequence(const uint32_t *values, const uint32_t *bounds, size_t count,
                                       uint32_t *values_out, size_t capacity, size_t *count_out,
                                       bool *done_out)
{
    if (values_out == NULL || count_out == NULL || done_out == NULL || capacity < count ||
        (count > 0U && (values == NULL || bounds == NULL))) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }

    const size_t index = explore_last_growable_index(values, bounds, count);
    *done_out = index == count;
    *count_out = *done_out ? 0U : index + 1U;
    if (*done_out) {
        return SCAN_STATUS_OK;
    }
    for (size_t position = 0U; position < index; ++position) {
        values_out[position] = values[position];
    }
    values_out[index] = values[index] + 1U;
    return SCAN_STATUS_OK;
}
