#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <unity.h>

#include "inexact_assertions.h"
#include "input_generator.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_next_gives_the_splitmix64_sequence_of_seed_zero(void)
{
    struct input_generator generator = {UINT64_C(0)};
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0xE220A8397B1DCDAF), input_generator_next(&generator));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0x6E789E6AA1B965F4), input_generator_next(&generator));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0x06C45D188009454F), input_generator_next(&generator));
}

static void test_next_gives_the_sequence_of_the_project_seed(void)
{
    struct input_generator generator = {UINT64_C(0x20261018)};
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0xB5AFCB079A8D6435), input_generator_next(&generator));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0x5D8A8257FAF10078), input_generator_next(&generator));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0x5DAC5F9C74EAC38C), input_generator_next(&generator));
}

static void test_next_wraps_around_from_the_largest_seed(void)
{
    struct input_generator generator = {UINT64_C(0xFFFFFFFFFFFFFFFF)};
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0xE4D971771B652C20), input_generator_next(&generator));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0xE99FF867DBF682C9), input_generator_next(&generator));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0x382FF84CB27281E9), input_generator_next(&generator));
}

static void test_below_follows_the_draws_of_the_sequence_under_a_bound_of_ten(void)
{
    struct input_generator generator = {UINT64_C(0x20261018)};
    static const uint64_t expected[] = {9U, 4U, 6U, 1U, 4U, 2U, 4U, 1U};
    for (size_t index = 0U; index < sizeof(expected) / sizeof(expected[0]); ++index) {
        TEST_ASSERT_EQUAL_UINT64(expected[index], input_generator_below(&generator, 10U));
    }
}

static void test_below_under_a_bound_of_three_reaches_every_value(void)
{
    struct input_generator generator = {UINT64_C(0)};
    static const uint64_t expected[] = {1U, 0U, 1U, 1U, 1U, 0U, 2U, 2U};
    for (size_t index = 0U; index < sizeof(expected) / sizeof(expected[0]); ++index) {
        TEST_ASSERT_EQUAL_UINT64(expected[index], input_generator_below(&generator, 3U));
    }
}

static void test_below_under_a_bound_of_two_alternates_over_the_wrapped_seed(void)
{
    struct input_generator generator = {UINT64_C(0xFFFFFFFFFFFFFFFF)};
    static const uint64_t expected[] = {0U, 1U, 1U, 0U, 0U, 1U, 1U, 0U};
    for (size_t index = 0U; index < sizeof(expected) / sizeof(expected[0]); ++index) {
        TEST_ASSERT_EQUAL_UINT64(expected[index], input_generator_below(&generator, 2U));
    }
}

static void test_below_with_a_bound_of_one_returns_zero(void)
{
    struct input_generator generator = {UINT64_C(0x20261018)};
    for (size_t draw = 0U; draw < 16U; ++draw) {
        TEST_ASSERT_EQUAL_UINT64(0U, input_generator_below(&generator, 1U));
    }
}

static void test_below_with_a_bound_of_zero_returns_zero(void)
{
    struct input_generator generator = {UINT64_C(0x20261018)};
    TEST_ASSERT_EQUAL_UINT64(0U, input_generator_below(&generator, 0U));
}

static void test_below_with_the_largest_bound_follows_the_sequence(void)
{
    struct input_generator generator = {UINT64_C(0)};
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0xE220A8397B1DCDAF),
                             input_generator_below(&generator, UINT64_MAX));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0x6E789E6AA1B965F4),
                             input_generator_below(&generator, UINT64_MAX));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0x06C45D188009454F),
                             input_generator_below(&generator, UINT64_MAX));
}

/* Checks 64 draws under each bound from 1 to 64 for the generator of `seed`. */
static void expect_draws_under_each_bound_for_seed(uint64_t seed)
{
    struct input_generator generator = {seed};
    for (uint64_t bound = 1U; bound <= 64U; ++bound) {
        for (size_t draw = 0U; draw < 64U; ++draw) {
            char message[96];
            /* The message holds a seed, a bound and a draw, which fit its 96 bytes. */
            (void)snprintf(message, sizeof(message), "seed %llu, bound %llu, draw %zu",
                           (unsigned long long)seed, (unsigned long long)bound, draw);
            ASSERT_INVARIANT(input_generator_below(&generator, bound) < bound, message);
        }
    }
}

static void test_below_stays_under_the_bound_for_three_seeds(void)
{
    expect_draws_under_each_bound_for_seed(UINT64_C(0));
    expect_draws_under_each_bound_for_seed(UINT64_C(0x20261018));
    expect_draws_under_each_bound_for_seed(UINT64_C(0xFFFFFFFFFFFFFFFF));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_next_gives_the_splitmix64_sequence_of_seed_zero);
    RUN_TEST(test_next_gives_the_sequence_of_the_project_seed);
    RUN_TEST(test_next_wraps_around_from_the_largest_seed);
    RUN_TEST(test_below_follows_the_draws_of_the_sequence_under_a_bound_of_ten);
    RUN_TEST(test_below_under_a_bound_of_three_reaches_every_value);
    RUN_TEST(test_below_under_a_bound_of_two_alternates_over_the_wrapped_seed);
    RUN_TEST(test_below_with_a_bound_of_one_returns_zero);
    RUN_TEST(test_below_with_a_bound_of_zero_returns_zero);
    RUN_TEST(test_below_with_the_largest_bound_follows_the_sequence);
    RUN_TEST(test_below_stays_under_the_bound_for_three_seeds);
    return UNITY_END();
}
