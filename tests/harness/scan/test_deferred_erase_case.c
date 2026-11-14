/* Deferred torn-erase cases of the scan layer: the erase operations of an update, the refusals of a
 * case that does not name an erase, and a run that interrupts the erase. The layout is LittleFS on
 * 8 sectors of 256 bytes with 16-byte programs at seed 0x20261018. Its update makes 188 operations,
 * 3 of them programs and one erase, at operation 105, which erases a sector without a pre-program
 * step. */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include <choice/choice.h>
#include <littlefs_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <unity.h>

static const struct scan_config erase_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
};

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_lists_the_one_erase_of_the_littlefs_update(void)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_list_erase_targets(littlefs_scan_target(),
                                                                  &erase_config, &indices, &count));
    TEST_ASSERT_EQUAL_UINT(1U, count);
    TEST_ASSERT_EQUAL_UINT64(105U, indices[0]);
    free(indices);
}

static void test_erase_case_refuses_a_program_operation(void)
{
    const struct scan_target *target = littlefs_scan_target();
    uint64_t *program_indices = NULL;
    size_t program_count = 0U;
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_list_program_targets(target, &erase_config, &program_indices, &program_count));
    TEST_ASSERT_EQUAL_UINT(3U, program_count);
    const uint64_t program_index = program_indices[0];
    free(program_indices);

    struct scan_preload_plan plan = {false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(target, &erase_config, &plan));
    struct choice_driver *choices = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(1U, &choices));
    struct scan_deferred_result result = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_deferred_erase_case_watched(target, &erase_config, &plan,
                                                               program_index, 0U, choices, NULL,
                                                               NULL, &result));
    choice_driver_destroy(choices);
}

static void test_erase_case_refuses_a_null_result(void)
{
    const struct scan_target *target = littlefs_scan_target();
    struct scan_preload_plan plan = {false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(target, &erase_config, &plan));
    struct choice_driver *choices = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(1U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_deferred_erase_case_watched(littlefs_scan_target(),
                                                               &erase_config, &plan, 105U, 0U,
                                                               choices, NULL, NULL, NULL));
    choice_driver_destroy(choices);
}

static void test_erase_case_completes_under_a_random_driver_with_no_completed_units(void)
{
    const struct scan_target *target = littlefs_scan_target();
    struct scan_preload_plan plan = {false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(target, &erase_config, &plan));
    struct choice_driver *choices = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(1U, &choices));
    struct scan_deferred_result result = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_erase_case_watched(target, &erase_config, &plan, 105U,
                                                               0U, choices, NULL, NULL, &result));
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_EQUAL_UINT64(0U, result.completed_unit_count);
    choice_driver_destroy(choices);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_lists_the_one_erase_of_the_littlefs_update);
    RUN_TEST(test_erase_case_refuses_a_program_operation);
    RUN_TEST(test_erase_case_refuses_a_null_result);
    RUN_TEST(test_erase_case_completes_under_a_random_driver_with_no_completed_units);
    return UNITY_END();
}
