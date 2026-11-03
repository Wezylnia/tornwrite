/* The flashkv worst-case bound of the comparison, set beside the observed worst work of each kind
 * of operation. The bound of each kind is the engine's own figure for the flash geometry. The close
 * row is not run by the adapter, so it carries the bound alone. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <comparison/comparison.h>
#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/board.h>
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
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_flashkv_bound_compute(&port, &run, recoveries, recovery_count,
                                                       &fsim_board_esp32_spi_nor.timing, &bound));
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

/* Compares the counts and the bound time of one row with their literal values. */
static void expect_row_literals(const struct comparison_bound_row *row, uint64_t erase_count,
                                uint64_t program_count, uint64_t program_bytes, uint64_t read_count,
                                uint64_t read_bytes, uint64_t time_ns)
{
    TEST_ASSERT_EQUAL_UINT64(erase_count, row->bound.erase_count);
    TEST_ASSERT_EQUAL_UINT64(program_count, row->bound.program_count);
    TEST_ASSERT_EQUAL_UINT64(program_bytes, row->bound.program_bytes);
    TEST_ASSERT_EQUAL_UINT64(read_count, row->bound.read_count);
    TEST_ASSERT_EQUAL_UINT64(read_bytes, row->bound.read_bytes);
    TEST_ASSERT_EQUAL_UINT64(time_ns, row->bound_simulated_time_ns);
}

/* The bound of each row on the comparison's geometry, 16 sectors of 4096 bytes with a program unit
 * and a read unit of 1 byte, under the timing of the esp32-spi-nor board: 400,000,000 ns per erase,
 * 11,719 ns per programmed byte and 160 ns per read byte. Each count is derived by hand from
 * worst_case_cost.c.
 *
 * Sizes: a sector header is 16 bytes, a record header 12 bytes, an entry at most 84 bytes (4 + 16 +
 * 64), an anchor record 12 bytes, a seal 12 bytes and a commit 16 bytes (a record header and 4
 * value bytes). Sectors: 16 sectors leave 14 data sectors, since 2 sectors hold the anchors. The
 * reserve is 1 sector, because 16 + (4 * 12 + 32 * 84 + 16) + (12 + 8 * 84 + 16) = 3468 fits in
 * 4096 bytes. The chain limit is 4, the cap of FKV_MAX_CHAIN_SECTORS, which is below half of the 14
 * data sectors, so the sequence span is 2 * 4 + 2 = 10. A transaction of 32 keys takes 4 operations
 * records, so 4 + 1 programs, and 4 * 12 + 32 * 84 + 16 = 2752 bytes; one of 8 entries takes 1
 * record, so 1 + 1 programs, and 12 + 8 * 84 + 16 = 700 bytes. An anchor sector has 4096 / 12 = 341
 * slots, and a data sector's record area of 4080 bytes has (4080 + 11) / 12 = 340 seal-sized slots,
 * each read in 2 calls.
 *
 * write: erases 1 (sector) + 1 (anchor switch) = 2; programs 1 + 5 + 2 + 1 = 9; program bytes
 *   16 + 2752 + 700 + 12 = 3480; reads 1, of 12 bytes (the anchor read-back).
 *   time 2 * 400,000,000 + 3480 * 11,719 + 12 * 160 = 840,784,040 ns.
 * close: erases 1 + 1 = 2; programs 1 + 5 + 1 (seal) + 1 (anchor) = 8; program bytes
 *   16 + 2752 + 12 + 12 = 2792; reads 1, of 12 bytes.
 *   time 2 * 400,000,000 + 2792 * 11,719 + 12 * 160 = 832,721,368 ns.
 * open: erases 1 (sector) + 1 (anchor switch) + 1 (read-back switch) = 3; programs 1 + 5 + 1 + 1 =
 * 8; program bytes 16 + 2752 + 12 + 12 = 2792; reads: 2 * 341 = 682 anchor slots of 12 bytes (8184
 * bytes), two walks of 11 sectors, 22 sectors each read in 1 + 2 * 340 = 681 calls and 4096 bytes
 * (14982 reads, 90112 bytes), and the anchor read-back and the read-back switch, 1 + 1 reads of 12
 * bytes. Total 15666 reads, 98320 bytes. time 3 * 400,000,000 + 2792 * 11,719 + 98320 * 160 =
 * 1,248,450,648 ns. open_any_content: the open, and each of the 14 data sectors read once: 14 * 681
 * = 9534 reads and 14 * 4096 = 57344 bytes. Total 25200 reads, 155664 bytes. time 3 * 400,000,000 +
 * 2792 * 11,719 + 155664 * 160 = 1,257,625,688 ns.
 */
void test_bound_times_on_the_sixteen_sector_esp32_geometry_are_the_derived_literals(void)
{
    compute_bound(NULL, 0U);
    expect_row_literals(&bound.write, 2U, 9U, 3480U, 1U, 12U, 840784040U);
    expect_row_literals(&bound.close, 2U, 8U, 2792U, 1U, 12U, 832721368U);
    expect_row_literals(&bound.open, 3U, 8U, 2792U, 15666U, 98320U, 1248450648U);
    expect_row_literals(&bound.open_any_content, 3U, 8U, 2792U, 25200U, 155664U, 1257625688U);
}

void test_null_arguments_are_rejected(void)
{
    const struct fsim_timing *timing = &fsim_board_esp32_spi_nor.timing;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_flashkv_bound_compute(NULL, &run, NULL, 0U, timing, &bound));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_flashkv_bound_compute(&port, NULL, NULL, 0U, timing, &bound));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_flashkv_bound_compute(&port, &run, NULL, 0U, timing, NULL));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_every_bound_row_is_the_engine_worst_case_for_the_geometry);
    RUN_TEST(test_bound_times_on_the_sixteen_sector_esp32_geometry_are_the_derived_literals);
    RUN_TEST(test_close_row_is_not_run_and_has_no_observed_work);
    RUN_TEST(test_write_observed_worst_is_the_largest_put_work_of_the_run);
    RUN_TEST(test_open_observed_worst_is_the_largest_restart_work_of_the_run);
    RUN_TEST(test_open_any_content_observed_worst_is_the_field_maximum_over_the_recoveries);
    RUN_TEST(test_null_arguments_are_rejected);
    return UNITY_END();
}
