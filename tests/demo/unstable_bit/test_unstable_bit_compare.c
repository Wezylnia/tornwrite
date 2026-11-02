#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <scan/scan.h>
#include <unity.h>
#include <unstable_bit/unstable_bit_compare.h>

/* The default campaign of FlashDB and of the flashkv engine for seed 0x20261018 on the
 * 16x4096-prog1 geometry, as the demo runs it. The counts and the violating records of FlashDB are
 * pinned: each record is the campaign's own JSON Lines line, compared whole. The engine's count of
 * zero is over the cuts of its update under this seed and geometry, not over every state. */

static const struct scan_config demo_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

/* The torn program at cut 156: the recorded violation of the one unstable bit. */
static const char flashdb_cut_156_record[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashdb\",\"workload_"
    "seed\":539365400,\"c"
    "ut_operation_index\":156,\"fault_model\":\"torn_program\",\"choice_sequence\":[0,2,0,1,1,0,0],"
    "\"violatio"
    "n_rule\":\"cut_partial_value\",\"details\":\"recovered state is neither complete update "
    "state\"}";

/* The weak-sector case at cut 338: the stress case, with every sector weak. */
static const char flashdb_cut_338_record[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashdb\",\"workload_"
    "seed\":539365400,\"c"
    "ut_operation_index\":338,\"fault_model\":\"weak_sector\",\"choice_sequence\":[1,2,1,1,1,1,0,1,"
    "0,1,1,0,2"
    ",1,2,1,1,0,0,0,1,2,0,0,0,2,0,2,0,2,2,1,0,2,2,2,0,1,0,1,2,2,1,1,0,1,0,0,0,1,0,2,2,1,0,0,2,2,0,"
    "0,0"
    ",2,0,2,1,1,0,1,1,1,0,1,1,1,2,1,2,1,1,2,1,1,1,2,0,2,0,1,0,0,2,1,0,0,0,1,0,1,0,1,1,2,0,0,1,1,1,"
    "0,2"
    ",2,0,0,0,2,1,1,2,1,2,2,2,0,2,1,0,1,2,0,1,2,1,1,1,1,2,0,1,1,2,0,2,0,1,0,2,0,1,1,0,2,0,2,0,2,2,"
    "2,1"
    ",2,0,2,0,2,1,0,1,1,0,2,2,2,1,0,1,2,1,2,2,1,2,2,1,0,1,0,0,2,2,1,1,0,0,1,0,1,2,2,0,0,2,1,2,2,0,"
    "1,2"
    ",0,1,0,2,1,2,2,0,2,0,0,0,0,0,0,2,2,2,0,0,0,1,1,2,0,2,0,0,1,0,0,0,0,0,1,0,0,0,1,1,1,1,1,1,0,0,"
    "0,1"
    ",1,0,0,1,0,1,0,0,0,0,1,0,0,1,1,0,1,1,0,1,0,0,0,1,1,0,1,1,0,0,1,1,0,0,1,0,1,1,1,0,1,1,1,1,1,0,"
    "0,0"
    ",1,0,0,1,1,1,0,0,1,1,1,0,0,1,1,1,1,0,0,0,0,1,0,1,1,1,1,1,1,0,0,1,1,0,0,0,0,0,0,0,0,1,1,1,0,0,"
    "1,0"
    ",1,0,0,1,0,0,0],\"violation_rule\":\"confirmed_write_missing\",\"details\":\"committed update "
    "differs f"
    "rom the expected state\"}";

static struct unstable_bit_comparison comparison;

void setUp(void)
{
    TEST_ASSERT_EQUAL_INT(UNSTABLE_BIT_STATUS_OK, unstable_bit_compare(&demo_config, &comparison));
}

void tearDown(void)
{
}

static void test_flashdb_campaign_pins_its_counts_and_violating_records(void)
{
    TEST_ASSERT_EQUAL_UINT64(54U, comparison.flashdb.record_count);
    TEST_ASSERT_EQUAL_UINT64(2U, comparison.flashdb.violation_count);
    TEST_ASSERT_EQUAL_UINT(2U, comparison.flashdb.kept_record_count);
    TEST_ASSERT_EQUAL_STRING(flashdb_cut_156_record, comparison.flashdb.kept_records[0]);
    TEST_ASSERT_EQUAL_STRING(flashdb_cut_338_record, comparison.flashdb.kept_records[1]);
}

static void test_flashkv_campaign_of_the_same_workload_has_no_violation(void)
{
    TEST_ASSERT_EQUAL_UINT64(8U, comparison.engine.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, comparison.engine.violation_count);
    TEST_ASSERT_EQUAL_UINT(0U, comparison.engine.kept_record_count);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_flashdb_campaign_pins_its_counts_and_violating_records);
    RUN_TEST(test_flashkv_campaign_of_the_same_workload_has_no_violation);
    return UNITY_END();
}
