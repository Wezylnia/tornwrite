/* Tests of the EasyFlash preload of the scan campaign on its one layout: the filler puts of the
 * erase plan and of the collection plan, and the uncut update that each plan sets up. Each filler
 * put replaces the filler key, and each count is measured from a freshly formatted store.
 *
 * The two plans cannot be told apart on this layout. The first erase of the uncut update is a
 * collection of a sector that holds programmed bytes, so the first erase and the first collection
 * come at the same filler put count. The tests pin that count for each plan. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include <easyflash_kv/scan_target.h>
#include <flashsim/flashsim.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "scan_internal.h"

#define CAMPAIGN_SEED UINT64_C(0x20261018)

void setUp(void)
{
}

void tearDown(void)
{
}

static struct fsim_geometry test_layout(void)
{
    return (struct fsim_geometry){.sector_size_bytes = 4096U,
                                  .sector_count = 16U,
                                  .read_unit_bytes = 1U,
                                  .program_unit_bytes = 1U};
}

static struct scan_config preload_config(void)
{
    return (struct scan_config){.flash_geometry = test_layout(),
                                .workload_seed = CAMPAIGN_SEED,
                                .preload_before_update = true};
}

/* The erase plan of the layout. A record is the 28-byte env header (ef_env.c:177-184), the name of
 * the 4-byte key in hexadecimal, 8 characters, and the 16-byte value: 52 bytes. The 4076 bytes
 * after the 20-byte sector header (ef_env.c:152-158) take 78 records. A sector is full once fewer
 * than 61 bytes are left after a placement. The threshold is the env header plus the name maximum
 * (ef_env.c:59), and the adapter's configuration sets the name maximum to 33 (ef_cfg.h:29) in place
 * of the library default of 32 (ef_def.h:50). The check is in update_sec_status (ef_env.c:964-975).
 * Sector 0 takes the 39-byte default variable first (easyflash_kv.c:25-26 names it "ef-default"
 * with the value "0"), then the workload key's 52-byte record, then 76 filler records, which is 78
 * placements again. Fifteen sectors are in use, since one empty sector is kept for collection
 * (EF_GC_EMPTY_SEC_THRESHOLD, ef_env.c:63-64). So the store takes 15 * 78 = 1170 placements: 2
 * before the fillers, then the 1167 filler puts, and the update's put is the 1170th. */
static void test_erase_plan_of_the_layout_is_1167_filler_puts(void)
{
    const struct scan_config config = preload_config();
    struct scan_preload_plan plan = {false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(easyflash_scan_target(), &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(1167U, plan.filler_put_count);
}

/* The collection plan: the filler put count after which the first collection of the uncut update
 * erases a sector. The first erase of that update is its collection (see the header of this file),
 * so the count is the erase plan's count. */
static void test_collection_plan_of_the_layout_is_1167_filler_puts(void)
{
    const struct scan_config config = preload_config();
    struct scan_preload_plan plan = {false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_collection(easyflash_scan_target(), &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(1167U, plan.filler_put_count);
}

/* Measures the uninterrupted update of the target after `filler_put_count` filler puts. The caller
 * frees the operations of the returned trace. */
static struct scan_update_trace measure_update_after(uint32_t filler_put_count)
{
    const struct scan_campaign campaign = {
        .target = easyflash_scan_target(),
        .geometry = test_layout(),
        .erase_starts_with_pre_program = false,
        .retry_interrupted_update = false,
        .filler_put_count = filler_put_count,
        .preload_before_update = true,
        .resident_keys = false,
    };
    struct scan_update_trace trace = {.operations = NULL,
                                      .count = 0U,
                                      .capacity = 0U,
                                      .growth_failed = false,
                                      .base_operation_count = 0U,
                                      .first_erase_resident = false};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_measure_update(&campaign, CAMPAIGN_SEED, &trace));
    return trace;
}

/* Counts the erases of the trace. */
static size_t count_erases(const struct scan_update_trace *trace)
{
    size_t count = 0U;
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].kind == FSIM_TRACE_OPERATION_ERASE) {
            ++count;
        }
    }
    return count;
}

/* Counts the erases of the trace whose sector held a programmed byte: the collections. */
static size_t count_programmed_erases(const struct scan_update_trace *trace)
{
    size_t count = 0U;
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].kind == FSIM_TRACE_OPERATION_ERASE &&
            trace->operations[index].erases_programmed_sector) {
            ++count;
        }
    }
    return count;
}

/* After 1166 filler puts the update's put takes slot 1169, the second to last of sector 14. It
 * leaves 72 bytes in the sector, which is not below the 61-byte threshold (ef_env.c:59 and
 * ef_env.c:964-975), so no sector is marked full and the update erases nothing. */
static void test_update_after_1166_filler_puts_erases_nothing(void)
{
    struct scan_update_trace trace = measure_update_after(1166U);
    TEST_ASSERT_EQUAL_UINT64(0U, count_erases(&trace));
    free(trace.operations);
}

/* After 1167 filler puts the update's put takes slot 1170, the last slot of sector 14. It leaves 20
 * bytes, so sector 14 is marked full (ef_env.c:964-975). The collection check of the allocation
 * (ef_env.c:1057) then runs gc_collect (ef_env.c:1257-1269): once the empty sectors are at or below
 * the threshold (ef_env.c:1267), sector_iterator runs do_gc (ef_env.c:1226) over the sectors. Each
 * of the 15 sectors in use holds obsolete filler records, so each is dirty and is erased. Every one
 * of them held programmed bytes. */
static void test_update_after_1167_filler_puts_collects_the_fifteen_sectors_in_use(void)
{
    struct scan_update_trace trace = measure_update_after(1167U);
    TEST_ASSERT_EQUAL_UINT64(15U, count_erases(&trace));
    TEST_ASSERT_EQUAL_UINT64(15U, count_programmed_erases(&trace));
    free(trace.operations);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_erase_plan_of_the_layout_is_1167_filler_puts);
    RUN_TEST(test_collection_plan_of_the_layout_is_1167_filler_puts);
    RUN_TEST(test_update_after_1166_filler_puts_erases_nothing);
    RUN_TEST(test_update_after_1167_filler_puts_collects_the_fifteen_sectors_in_use);
    return UNITY_END();
}
