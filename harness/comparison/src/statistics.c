#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include <comparison/comparison.h>

/* Orders two samples for qsort. */
static int comparison_compare_samples(const void *left, const void *right)
{
    const uint64_t left_sample = *(const uint64_t *)left;
    const uint64_t right_sample = *(const uint64_t *)right;

    return (left_sample > right_sample) - (left_sample < right_sample);
}

/* Adds the samples into `sum_out`. Returns COUNTER_OVERFLOW when the sum does not fit in 64 bits.
 */
static enum comparison_status comparison_sum_samples(const uint64_t *samples, size_t sample_count,
                                                     uint64_t *sum_out)
{
    uint64_t sum = 0U;

    for (size_t index = 0U; index < sample_count; ++index) {
        if (samples[index] > UINT64_MAX - sum) {
            return COMPARISON_STATUS_COUNTER_OVERFLOW;
        }
        sum += samples[index];
    }
    *sum_out = sum;
    return COMPARISON_STATUS_OK;
}

/* Returns the sample of rank ceil(NUMERATOR * count / DENOMINATOR) of `sorted`, which holds
 * `sample_count` samples in order and must not be empty. */
static uint64_t comparison_percentile_of_sorted(const uint64_t *sorted, size_t sample_count)
{
    const size_t rank =
        (COMPARISON_PERCENTILE_NUMERATOR * sample_count + COMPARISON_PERCENTILE_DENOMINATOR - 1U) /
        COMPARISON_PERCENTILE_DENOMINATOR;

    return sorted[rank - 1U];
}

enum comparison_status comparison_latency_from_samples(uint64_t *samples, size_t sample_count,
                                                       struct comparison_latency *latency_out)
{
    uint64_t sum = 0U;

    if (latency_out == NULL || (samples == NULL && sample_count > 0U)) {
        return COMPARISON_STATUS_INVALID_ARGUMENT;
    }
    const enum comparison_status status = comparison_sum_samples(samples, sample_count, &sum);
    if (status != COMPARISON_STATUS_OK) {
        return status;
    }
    *latency_out = (struct comparison_latency){0};
    latency_out->count = sample_count;
    if (sample_count == 0U) {
        return COMPARISON_STATUS_OK;
    }
    qsort(samples, sample_count, sizeof(*samples), comparison_compare_samples);
    latency_out->mean_ns = sum / sample_count;
    latency_out->p99_ns = comparison_percentile_of_sorted(samples, sample_count);
    latency_out->worst_ns = samples[sample_count - 1U];
    return COMPARISON_STATUS_OK;
}

enum comparison_status comparison_write_amplification_milli(uint64_t program_bytes,
                                                            uint64_t payload_bytes,
                                                            uint64_t *milli_out)
{
    if (milli_out == NULL || payload_bytes == 0U) {
        return COMPARISON_STATUS_INVALID_ARGUMENT;
    }
    if (program_bytes > UINT64_MAX / COMPARISON_MILLI) {
        return COMPARISON_STATUS_COUNTER_OVERFLOW;
    }
    *milli_out = program_bytes * COMPARISON_MILLI / payload_bytes;
    return COMPARISON_STATUS_OK;
}

enum comparison_status comparison_erases_per_mib_milli(uint64_t erase_count, uint64_t payload_bytes,
                                                       uint64_t *milli_out)
{
    const uint64_t scale = (uint64_t)COMPARISON_MILLI * COMPARISON_MIB_BYTES;

    if (milli_out == NULL || payload_bytes == 0U) {
        return COMPARISON_STATUS_INVALID_ARGUMENT;
    }
    if (erase_count > UINT64_MAX / scale) {
        return COMPARISON_STATUS_COUNTER_OVERFLOW;
    }
    *milli_out = erase_count * scale / payload_bytes;
    return COMPARISON_STATUS_OK;
}

enum comparison_status comparison_lifetime_operations(uint64_t endurance_erases,
                                                      uint64_t operation_count,
                                                      uint64_t max_sector_erase_count,
                                                      uint64_t *lifetime_out, bool *bounded_out)
{
    if (lifetime_out == NULL || bounded_out == NULL) {
        return COMPARISON_STATUS_INVALID_ARGUMENT;
    }
    if (max_sector_erase_count == 0U) {
        *lifetime_out = 0U;
        *bounded_out = false;
        return COMPARISON_STATUS_OK;
    }
    if (operation_count > 0U && endurance_erases > UINT64_MAX / operation_count) {
        return COMPARISON_STATUS_COUNTER_OVERFLOW;
    }
    *lifetime_out = endurance_erases * operation_count / max_sector_erase_count;
    *bounded_out = true;
    return COMPARISON_STATUS_OK;
}
