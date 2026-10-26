/* The flashkv worst-case bound of the comparison, set beside the observed worst work of each kind
 * of operation. The bound of each kind is the engine's own figure for the flash geometry. The close
 * row is not run by the adapter, so it carries the bound alone. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <comparison/comparison.h>
#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/flashsim.h>

#include "unity.h"

static struct fsim_device *device;
static struct fkv_flash_port port;
static struct comparison_run run;
static struct comparison_flashkv_bound bound;

void setUp(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};

    memset(&run, 0, sizeof(run));
    memset(&bound, 0, sizeof(bound));
    TEST_ASSERT_EQUAL(FSIM_STATUS_OK,
                      fsim_device_create(&geometry, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &port));
}

void tearDown(void)
{
    fsim_device_destroy(device);
    device = NULL;
}

static void compute_bound(const struct comparison_recovery *recoveries, size_t recovery_count)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_flashkv_bound_compute(
                                                &port, &run, recoveries, recovery_count, &bound));
}

/* Compares one bound row with the engine's cost of the same operation. */
static void expect_engine_bound(const struct comparison_flash_work *expected,
                                const struct fkv_operation_cost *engine)
{
    TEST_ASSERT_EQUAL_UINT64(engine->erase_count, expected->erase_count);
    TEST_ASSERT_EQUAL_UINT64(engine->program_count, expected->program_count);
    TEST_ASSERT_EQUAL_UINT64(engine->program_bytes, expected->program_bytes);
    TEST_ASSERT_EQUAL_UINT64(engine->read_count, expected->read_count);
    TEST_ASSERT_EQUAL_UINT64(engine->read_bytes, expected->read_bytes);
}

void test_every_bound_row_is_the_engine_worst_case_for_the_geometry(void)
{
    struct fkv_worst_case engine = {0};

    TEST_ASSERT_EQUAL(FKV_OK, fkv_worst_case_cost(&port, &engine));
    compute_bound(NULL, 0U);
    expect_engine_bound(&bound.write.bound, &engine.write);
    expect_engine_bound(&bound.close.bound, &engine.close);
    expect_engine_bound(&bound.open.bound, &engine.open);
    expect_engine_bound(&bound.open_any_content.bound, &engine.open_any_content);
}

void test_close_row_is_not_run_and_has_no_observed_work(void)
{
    compute_bound(NULL, 0U);
    TEST_ASSERT_FALSE(bound.close.observed_run);
    TEST_ASSERT_EQUAL_UINT64(0U, bound.close.observed_worst.erase_count);
    TEST_ASSERT_EQUAL_UINT64(0U, bound.close.observed_worst.program_bytes);
}

void test_write_observed_worst_is_the_largest_put_work_of_the_run(void)
{
    run.largest_put_work = (struct comparison_flash_work){1U, 2U, 3U, 4U, 5U};
    compute_bound(NULL, 0U);
    TEST_ASSERT_TRUE(bound.write.observed_run);
    TEST_ASSERT_EQUAL_UINT64(1U, bound.write.observed_worst.erase_count);
    TEST_ASSERT_EQUAL_UINT64(2U, bound.write.observed_worst.program_count);
    TEST_ASSERT_EQUAL_UINT64(3U, bound.write.observed_worst.program_bytes);
    TEST_ASSERT_EQUAL_UINT64(4U, bound.write.observed_worst.read_count);
    TEST_ASSERT_EQUAL_UINT64(5U, bound.write.observed_worst.read_bytes);
}

void test_open_observed_worst_is_the_largest_restart_work_of_the_run(void)
{
    run.largest_restart_work = (struct comparison_flash_work){0U, 0U, 0U, 6U, 7U};
    compute_bound(NULL, 0U);
    TEST_ASSERT_TRUE(bound.open.observed_run);
    TEST_ASSERT_EQUAL_UINT64(6U, bound.open.observed_worst.read_count);
    TEST_ASSERT_EQUAL_UINT64(7U, bound.open.observed_worst.read_bytes);
}

void test_open_any_content_observed_worst_is_the_field_maximum_over_the_recoveries(void)
{
    struct comparison_recovery recoveries[2];

    memset(recoveries, 0, sizeof(recoveries));
    recoveries[0].recovery_work.flash.erase_count = 2U;
    recoveries[0].recovery_work.flash.program_bytes = 7U;
    recoveries[1].recovery_work.flash.erase_count = 1U;
    recoveries[1].recovery_work.flash.program_bytes = 9U;
    compute_bound(recoveries, 2U);
    TEST_ASSERT_TRUE(bound.open_any_content.observed_run);
    TEST_ASSERT_EQUAL_UINT64(2U, bound.open_any_content.observed_worst.erase_count);
    TEST_ASSERT_EQUAL_UINT64(9U, bound.open_any_content.observed_worst.program_bytes);
}

void test_null_arguments_are_rejected(void)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_flashkv_bound_compute(NULL, &run, NULL, 0U, &bound));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_flashkv_bound_compute(&port, NULL, NULL, 0U, &bound));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_flashkv_bound_compute(&port, &run, NULL, 0U, NULL));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_every_bound_row_is_the_engine_worst_case_for_the_geometry);
    RUN_TEST(test_close_row_is_not_run_and_has_no_observed_work);
    RUN_TEST(test_write_observed_worst_is_the_largest_put_work_of_the_run);
    RUN_TEST(test_open_observed_worst_is_the_largest_restart_work_of_the_run);
    RUN_TEST(test_open_any_content_observed_worst_is_the_field_maximum_over_the_recoveries);
    RUN_TEST(test_null_arguments_are_rejected);
    return UNITY_END();
}
