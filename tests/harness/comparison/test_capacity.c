/* The usable capacity of the comparison, measured on the real flashkv adapter at the workload
 * sizes. Keys are filled in order until the library refuses one. flashkv holds at most 32 keys, and
 * its 33rd put is refused with the capacity status, which the adapter reports as NO_SPACE. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <comparison/comparison.h>
#include <flashkv_kv/scan_target.h>
#include <flashsim/board.h>
#include <workload/workload.h>

#include "unity.h"

/* The engine key limit of the flashkv build that the adapter links, from
 * engine/include/flashkv/config.h. */
#define TEST_FLASHKV_KEY_LIMIT 32U

static struct comparison_config config;
static struct comparison_library library;
static struct scan_target no_limit_target;
static struct comparison_capacity capacity;

void setUp(void)
{
    const struct fsim_board *board = fsim_board_find("esp32-spi-nor");

    memset(&config, 0, sizeof(config));
    memset(&capacity, 0, sizeof(capacity));
    config.geometry = (struct fsim_geometry){.sector_size_bytes = 4096U,
                                             .sector_count = 16U,
                                             .read_unit_bytes = 1U,
                                             .program_unit_bytes = 1U};
    config.profile = fsim_profile_generic_nor;
    config.profile.program_page_bytes = 0U;
    config.profile.endurance_erases = board->profile.endurance_erases;
    config.timing = board->timing;
    config.workload_seed = 1U;
    config.key_count = 24U;
    config.operation_count = 2000U;
    config.restart_interval = 50U;
    library.target = flashkv_scan_target();
}

void tearDown(void)
{
}

void test_flashkv_stops_at_its_key_limit_with_no_space(void)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_capacity(&config, &library, &capacity));
    TEST_ASSERT_EQUAL_UINT64(TEST_FLASHKV_KEY_LIMIT, capacity.keys_stored);
    TEST_ASSERT_EQUAL(KV_STATUS_NO_SPACE, capacity.status_at_stop);
    TEST_ASSERT_EQUAL_UINT32(TEST_FLASHKV_KEY_LIMIT, capacity.key_limit);
}

void test_usable_bytes_are_stored_keys_times_key_and_value_bytes(void)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_capacity(&config, &library, &capacity));
    TEST_ASSERT_EQUAL_UINT64(TEST_FLASHKV_KEY_LIMIT * (WL_KEY_BYTES + WL_VALUE_BYTES),
                             capacity.usable_bytes);
}

/* A target that declares no key limit reports zero. The target below is the flashkv target with its
 * limit set to 0. */
void test_library_without_a_key_limit_reports_zero(void)
{
    no_limit_target = *flashkv_scan_target();
    no_limit_target.key_limit = 0U;
    library.target = &no_limit_target;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_capacity(&config, &library, &capacity));
    TEST_ASSERT_EQUAL_UINT32(0U, capacity.key_limit);
}

void test_null_arguments_are_rejected(void)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_capacity(NULL, &library, &capacity));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_capacity(&config, NULL, &capacity));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_capacity(&config, &library, NULL));
}

/* The capacity measure of flashkv reports the key cap of the comparison: 4096 keys, above the most
 * pairs that the standard flash holds, so no measure stops at the cap. */
void test_measure_reports_the_key_cap_of_4096_keys(void)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_capacity(&config, &library, &capacity));
    TEST_ASSERT_EQUAL_UINT64(4096U, capacity.key_cap);
}

/* The standard flash of 16 sectors of 4096 bytes holds at most 3276 pairs of the workload's key and
 * value sizes, before any overhead. */
void test_standard_flash_holds_at_most_3276_pairs_of_the_workload_sizes(void)
{
    TEST_ASSERT_EQUAL_UINT64(3276U, (16U * 4096U) / (WL_KEY_BYTES + WL_VALUE_BYTES));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_flashkv_stops_at_its_key_limit_with_no_space);
    RUN_TEST(test_usable_bytes_are_stored_keys_times_key_and_value_bytes);
    RUN_TEST(test_library_without_a_key_limit_reports_zero);
    RUN_TEST(test_null_arguments_are_rejected);
    RUN_TEST(test_measure_reports_the_key_cap_of_4096_keys);
    RUN_TEST(test_standard_flash_holds_at_most_3276_pairs_of_the_workload_sizes);
    return UNITY_END();
}
