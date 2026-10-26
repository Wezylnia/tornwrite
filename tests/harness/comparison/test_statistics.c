/* The statistics of the comparison: latency percentiles, the write amplification, the erases per
 * mebibyte of payload and the estimated lifetime. Every expected value is derived by hand. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <comparison/comparison.h>

#include "unity.h"

void setUp(void)
{
}

void tearDown(void)
{
}

void test_latency_of_one_to_hundred_has_mean_fifty_p99_ninety_nine_and_worst_hundred(void)
{
    uint64_t samples[100];
    struct comparison_latency latency = {0};

    for (size_t index = 0U; index < 100U; ++index) {
        samples[index] = index + 1U;
    }
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_latency_from_samples(samples, 100U, &latency));
    TEST_ASSERT_EQUAL_UINT64(100U, latency.count);
    TEST_ASSERT_EQUAL_UINT64(50U, latency.mean_ns);
    TEST_ASSERT_EQUAL_UINT64(99U, latency.p99_ns);
    TEST_ASSERT_EQUAL_UINT64(100U, latency.worst_ns);
}

void test_latency_of_five_samples_takes_the_largest_for_the_percentile(void)
{
    uint64_t samples[5] = {5U, 1U, 4U, 2U, 3U};
    struct comparison_latency latency = {0};

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_latency_from_samples(samples, 5U, &latency));
    TEST_ASSERT_EQUAL_UINT64(5U, latency.count);
    TEST_ASSERT_EQUAL_UINT64(3U, latency.mean_ns);
    TEST_ASSERT_EQUAL_UINT64(5U, latency.p99_ns);
    TEST_ASSERT_EQUAL_UINT64(5U, latency.worst_ns);
}

void test_latency_mean_of_two_samples_is_rounded_down(void)
{
    uint64_t samples[2] = {1U, 2U};
    struct comparison_latency latency = {0};

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_latency_from_samples(samples, 2U, &latency));
    TEST_ASSERT_EQUAL_UINT64(1U, latency.mean_ns);
    TEST_ASSERT_EQUAL_UINT64(2U, latency.p99_ns);
    TEST_ASSERT_EQUAL_UINT64(2U, latency.worst_ns);
}

void test_latency_of_one_sample_is_that_sample(void)
{
    uint64_t samples[1] = {7U};
    struct comparison_latency latency = {0};

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_latency_from_samples(samples, 1U, &latency));
    TEST_ASSERT_EQUAL_UINT64(7U, latency.mean_ns);
    TEST_ASSERT_EQUAL_UINT64(7U, latency.p99_ns);
    TEST_ASSERT_EQUAL_UINT64(7U, latency.worst_ns);
}

void test_latency_without_samples_is_all_zero(void)
{
    struct comparison_latency latency = {9U, 9U, 9U, 9U};

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_latency_from_samples(NULL, 0U, &latency));
    TEST_ASSERT_EQUAL_UINT64(0U, latency.count);
    TEST_ASSERT_EQUAL_UINT64(0U, latency.mean_ns);
    TEST_ASSERT_EQUAL_UINT64(0U, latency.p99_ns);
    TEST_ASSERT_EQUAL_UINT64(0U, latency.worst_ns);
}

void test_latency_whose_sum_overflows_is_rejected(void)
{
    uint64_t samples[2] = {UINT64_MAX, 1U};
    struct comparison_latency latency = {0};

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_COUNTER_OVERFLOW,
                      comparison_latency_from_samples(samples, 2U, &latency));
}

void test_latency_null_arguments_are_rejected(void)
{
    uint64_t samples[1] = {1U};
    struct comparison_latency latency = {0};

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_latency_from_samples(samples, 1U, NULL));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_latency_from_samples(NULL, 1U, &latency));
}

void test_write_amplification_is_program_bytes_per_payload_byte_in_thousandths(void)
{
    uint64_t milli = 0U;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_write_amplification_milli(3000U, 1000U, &milli));
    TEST_ASSERT_EQUAL_UINT64(3000U, milli);
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_write_amplification_milli(1500U, 1000U, &milli));
    TEST_ASSERT_EQUAL_UINT64(1500U, milli);
}

void test_write_amplification_without_payload_is_rejected(void)
{
    uint64_t milli = 99U;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_amplification_milli(5U, 0U, &milli));
    TEST_ASSERT_EQUAL_UINT64(99U, milli);
}

void test_write_amplification_overflow_is_rejected(void)
{
    uint64_t milli = 99U;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_COUNTER_OVERFLOW,
                      comparison_write_amplification_milli(UINT64_MAX, 1U, &milli));
    TEST_ASSERT_EQUAL_UINT64(99U, milli);
}

void test_erases_per_mebibyte_of_payload_are_counted_in_thousandths(void)
{
    uint64_t milli = 0U;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_erases_per_mib_milli(3U, 1048576U, &milli));
    TEST_ASSERT_EQUAL_UINT64(3000U, milli);
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_erases_per_mib_milli(1U, 2097152U, &milli));
    TEST_ASSERT_EQUAL_UINT64(500U, milli);
}

void test_erases_per_mebibyte_without_payload_is_rejected(void)
{
    uint64_t milli = 99U;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_erases_per_mib_milli(1U, 0U, &milli));
    TEST_ASSERT_EQUAL_UINT64(99U, milli);
}

void test_erases_per_mebibyte_overflow_is_rejected(void)
{
    uint64_t milli = 99U;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_COUNTER_OVERFLOW,
                      comparison_erases_per_mib_milli(UINT64_MAX, 1U, &milli));
    TEST_ASSERT_EQUAL_UINT64(99U, milli);
}

void test_lifetime_is_endurance_times_operations_over_the_most_worn_sector(void)
{
    uint64_t lifetime = 0U;
    bool bounded = false;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_lifetime_operations(100000U, 2000U, 4U, &lifetime, &bounded));
    TEST_ASSERT_TRUE(bounded);
    TEST_ASSERT_EQUAL_UINT64(50000000U, lifetime);
}

void test_lifetime_without_any_erase_is_unbounded(void)
{
    uint64_t lifetime = 99U;
    bool bounded = true;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_lifetime_operations(100000U, 2000U, 0U, &lifetime, &bounded));
    TEST_ASSERT_FALSE(bounded);
    TEST_ASSERT_EQUAL_UINT64(0U, lifetime);
}

void test_lifetime_overflow_is_rejected(void)
{
    uint64_t lifetime = 99U;
    bool bounded = false;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_COUNTER_OVERFLOW,
                      comparison_lifetime_operations(UINT64_MAX, 2U, 1U, &lifetime, &bounded));
    TEST_ASSERT_EQUAL_UINT64(99U, lifetime);
}

void test_lifetime_null_outputs_are_rejected(void)
{
    bool bounded = false;
    uint64_t lifetime = 0U;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_lifetime_operations(1U, 1U, 1U, NULL, &bounded));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_lifetime_operations(1U, 1U, 1U, &lifetime, NULL));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_latency_of_one_to_hundred_has_mean_fifty_p99_ninety_nine_and_worst_hundred);
    RUN_TEST(test_latency_of_five_samples_takes_the_largest_for_the_percentile);
    RUN_TEST(test_latency_mean_of_two_samples_is_rounded_down);
    RUN_TEST(test_latency_of_one_sample_is_that_sample);
    RUN_TEST(test_latency_without_samples_is_all_zero);
    RUN_TEST(test_latency_whose_sum_overflows_is_rejected);
    RUN_TEST(test_latency_null_arguments_are_rejected);
    RUN_TEST(test_write_amplification_is_program_bytes_per_payload_byte_in_thousandths);
    RUN_TEST(test_write_amplification_without_payload_is_rejected);
    RUN_TEST(test_write_amplification_overflow_is_rejected);
    RUN_TEST(test_erases_per_mebibyte_of_payload_are_counted_in_thousandths);
    RUN_TEST(test_erases_per_mebibyte_without_payload_is_rejected);
    RUN_TEST(test_erases_per_mebibyte_overflow_is_rejected);
    RUN_TEST(test_lifetime_is_endurance_times_operations_over_the_most_worn_sector);
    RUN_TEST(test_lifetime_without_any_erase_is_unbounded);
    RUN_TEST(test_lifetime_overflow_is_rejected);
    RUN_TEST(test_lifetime_null_outputs_are_rejected);
    return UNITY_END();
}
