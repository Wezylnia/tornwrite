#include <stdio.h>

#include <flashkv_kv/scan_target.h>
#include <flashsim/flashsim.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_scan_target_is_named_flashkv(void)
{
    TEST_ASSERT_EQUAL_STRING("flashkv", flashkv_scan_target()->name);
}

static void test_scan_target_supports_the_comparison_and_the_128k_layouts(void)
{
    const struct scan_target *target = flashkv_scan_target();
    const struct fsim_geometry comparison = {.sector_size_bytes = 4096U,
                                             .sector_count = 16U,
                                             .read_unit_bytes = 1U,
                                             .program_unit_bytes = 1U};
    const struct fsim_geometry large_sectors = {.sector_size_bytes = 131072U,
                                                .sector_count = 7U,
                                                .read_unit_bytes = 1U,
                                                .program_unit_bytes = 1U};
    /* The engine refuses 4 sectors at format: its 2 anchor sectors leave 2 data sectors, too few
     * for a chain limit that reaches the reserve of 1 (engine/src/sector_allocation.c). */
    const struct fsim_geometry small_sectors = {.sector_size_bytes = 16384U,
                                                .sector_count = 4U,
                                                .read_unit_bytes = 1U,
                                                .program_unit_bytes = 1U};
    const struct fsim_geometry other_sector_count = {.sector_size_bytes = 4096U,
                                                     .sector_count = 8U,
                                                     .read_unit_bytes = 1U,
                                                     .program_unit_bytes = 1U};
    const struct fsim_geometry wide_units = {.sector_size_bytes = 256U,
                                             .sector_count = 8U,
                                             .read_unit_bytes = 16U,
                                             .program_unit_bytes = 16U};
    TEST_ASSERT_TRUE(target->supports_geometry(&comparison));
    TEST_ASSERT_TRUE(target->supports_geometry(&large_sectors));
    TEST_ASSERT_FALSE(target->supports_geometry(&small_sectors));
    TEST_ASSERT_FALSE(target->supports_geometry(&other_sector_count));
    TEST_ASSERT_FALSE(target->supports_geometry(&wide_units));
}

/* The comparison layout also takes 4-byte program units, the word of the nRF52840 flash. The
 * 128-Kbyte layout takes one byte only. */
static void test_scan_target_takes_the_four_byte_unit_only_on_the_comparison_layout(void)
{
    const struct scan_target *target = flashkv_scan_target();
    const struct fsim_geometry word_program = {.sector_size_bytes = 4096U,
                                               .sector_count = 16U,
                                               .read_unit_bytes = 1U,
                                               .program_unit_bytes = 4U};
    const struct fsim_geometry large_word_program = {.sector_size_bytes = 131072U,
                                                     .sector_count = 7U,
                                                     .read_unit_bytes = 1U,
                                                     .program_unit_bytes = 4U};
    TEST_ASSERT_TRUE(target->supports_geometry(&word_program));
    TEST_ASSERT_FALSE(target->supports_geometry(&large_word_program));
}

/* The campaign for seed 0x20261018 writes these 8 records, in order.
 *
 * The case's store is formatted in 32 operations: the 14 data sector headers are read, the 16
 * sectors erased, and the initial anchor programmed and read back. The old value is then put in 7:
 * the erase, the header, the COMMIT, the anchor and its read-back of the session's first snapshot,
 * then the PUT and the COMMIT. The update, the put of the new value, writes its PUT at operation 40
 * and its COMMIT at operation 41. Each is cut clean, unstarted (choice 0) and completed (choice 1),
 * and torn, with choices drawn from a driver seeded with the workload seed plus the operation's
 * offset: the number of complete bytes, a state for each bit that the program clears in the next
 * byte, and a value for each read of a bit left unstable. Every cut recovers a complete update
 * state.
 *
 * The weak-sector case marks the 16 sectors weak with a torn erase each, operations 40 to 55, and
 * mounts. The open reads 691 times, operations 56 to 746: the 682 anchor slots, the headers of
 * sectors 0 and 1 on the walk from the anchor of sequence 1, and 7 reads of the records of sector
 * 0. Its snapshot then erases sector 1 and programs the header, the PUT, the COMMIT and the anchor,
 * operations 747 to 751. The anchor is a weak program in a weak sector, and its read-back,
 * operation 752, does not read the programmed bytes. The open then switches the anchor sector: it
 * erases the second anchor sector, which clears its weak mark, programs the anchor into its first
 * slot and reads it back, operations 753 to 755, and the store opens. The record's index is 756,
 * where the update starts. Its first 99 choices are the draws of the weak programs and unstable
 * reads of the mount up to the first read-back, and the 21 that follow are drawn after it, by the
 * update and the checks of the case. The update commits, so the campaign reports no violation.
 *
 * The nested recovery case cuts the update at operation 40, unstarted, and then the first mount at
 * its first operation, again 40, unstarted. The next mount recovers a complete update state.
 * Operation 40 of the update programs its operations record and operation 41 its commit, so the
 * torn program at 40 tears the record and the one at 41 tears the commit. The record of operation
 * 40 is 36 bytes (12 + 4 + 4 + 16), so its completed bytes are drawn below 36: the first choice of
 * the torn program at 40, 35, completes all but the last byte, and the next two choices, 2 and 0,
 * are the states of the two bits that the program clears in that byte. */
static const char *const expected_rows[8] = {
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashkv\",\"work"
    "load_seed\":539365400,\"cut_operation_index\":40,\"fault_model\":\"clean_cut\",\"cho"
    "ice_sequence\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a c"
    "omplete update state\"}\n",
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashkv\",\"work"
    "load_seed\":539365400,\"cut_operation_index\":40,\"fault_model\":\"clean_cut\",\"cho"
    "ice_sequence\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a c"
    "omplete update state\"}\n",
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashkv\",\"work"
    "load_seed\":539365400,\"cut_operation_index\":40,\"fault_model\":\"torn_program\",\""
    "choice_sequence\":[35,2,0],\"violation_rule\":null,\"details\":\""
    "recovered state matches a complete update state\"}\n",
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashkv\",\"work"
    "load_seed\":539365400,\"cut_operation_index\":41,\"fault_model\":\"clean_cut\",\"cho"
    "ice_sequence\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a c"
    "omplete update state\"}\n",
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashkv\",\"work"
    "load_seed\":539365400,\"cut_operation_index\":41,\"fault_model\":\"clean_cut\",\"cho"
    "ice_sequence\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a c"
    "omplete update state\"}\n",
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashkv\",\"work"
    "load_seed\":539365400,\"cut_operation_index\":41,\"fault_model\":\"torn_program\",\""
    "choice_sequence\":[13,0,0,0,0,2,1,0,1,0],\"violation_rule\":null,\"details\":\"recov"
    "ered state matches a complete update state\"}\n",
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashkv\",\"work"
    "load_seed\":539365400,\"cut_operation_index\":756,\"fault_model\":\"weak_sector\",\""
    "choice_sequence\":[1,2,1,1,1,1,0,1,0,1,1,0,2,1,2,1,1,0,0,0,1,2,0,0,0,2,0,2,0,2,2,1,0"
    ",2,2,2,0,1,0,1,2,2,1,1,0,1,0,0,0,1,0,2,2,1,0,0,2,2,0,0,0,2,0,2,1,1,0,1,1,1,0,1,1,1,2"
    ",1,2,1,0,0,0,0,1,0,0,0,0,1,0,1,0,0,1,0,0,0,1,1,0,1,1,1,1,1,0,1,0,0,1,0,0,1,0,0,1,0,1"
    ",0,1,0],\"violation_rule\":null,\"details\":\"update committed with weak-sector choi"
    "ces\"}\n",
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashkv\",\"work"
    "load_seed\":539365400,\"cut_operation_index\":40,\"fault_model\":\"clean_cut\",\"cho"
    "ice_sequence\":[0,0],\"violation_rule\":null,\"details\":\"nested recovery cut inter"
    "rupted first mount; retry restored atomic state\"}\n",
};

static void test_campaign_reports_no_violation(void)
{
    const struct scan_config config = {
        .flash_geometry = {.sector_size_bytes = 4096U,
                           .sector_count = 16U,
                           .read_unit_bytes = 1U,
                           .program_unit_bytes = 1U},
        .workload_seed = UINT64_C(0x20261018),
    };
    struct scan_summary summary = {0};
    char row[1024];
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    const enum scan_status status =
        scan_run_campaign(flashkv_scan_target(), &config, output, &summary);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(8U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(4U, summary.clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(2U, summary.torn_program_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.torn_erase_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.nested_recovery_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.skipped_target_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(2U, summary.flash_operations_per_update);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fseek(output, 0L, SEEK_SET));
    for (size_t index = 0U; index < 8U; ++index) {
        // cppcheck-suppress nullPointerOutOfResources
        TEST_ASSERT_NOT_NULL(fgets(row, sizeof(row), output));
        TEST_ASSERT_EQUAL_STRING(expected_rows[index], row);
    }
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_NULL(fgets(row, sizeof(row), output));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
}

/* The campaign for seed 0x20261018 on the 128-Kbyte layout, 7 sectors of 131,072 bytes, writes
 * these 8 records, in order. The format takes 14 operations: the 5 data sector headers are read,
 * the 7 sectors are erased, and the initial anchor is programmed and read back. The old value is
 * then put in 7 operations, as on the 16-sector layout, so the update writes its PUT at operation
 * 22 and its COMMIT at operation 23, and the nested recovery case cuts the update at operation 22.
 * The weak-sector case marks the 7 sectors weak with a torn erase each, operations 22 to 28, and
 * mounts. Its open reads one anchor slot per 6 bytes of the anchor sector: 21,845 slots in a sector
 * of 131,072 bytes, against 682 in a sector of 4096 bytes. The update starts at operation 21,891,
 * and it commits, so the campaign reports no violation. */
static const char *const expected_rows_128k[8] = {
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashkv\",\""
    "workload_seed\":539365400,\"cut_operation_index\":22,\"fault_model\":\"clean_cut"
    "\",\"choice_sequence\":[0],\"violation_rule\":null,\"details\":\"recovered state"
    " matches a complete update state\"}\n",
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashkv\",\""
    "workload_seed\":539365400,\"cut_operation_index\":22,\"fault_model\":\"clean_cut"
    "\",\"choice_sequence\":[1],\"violation_rule\":null,\"details\":\"recovered state"
    " matches a complete update state\"}\n",
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashkv\",\""
    "workload_seed\":539365400,\"cut_operation_index\":22,\"fault_model\":\"torn_prog"
    "ram\",\"choice_sequence\":[35,2,0],\"violation_rule\":null,\"details\":\"recover"
    "ed state matches a complete update state\"}\n",
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashkv\",\""
    "workload_seed\":539365400,\"cut_operation_index\":23,\"fault_model\":\"clean_cut"
    "\",\"choice_sequence\":[0],\"violation_rule\":null,\"details\":\"recovered state"
    " matches a complete update state\"}\n",
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashkv\",\""
    "workload_seed\":539365400,\"cut_operation_index\":23,\"fault_model\":\"clean_cut"
    "\",\"choice_sequence\":[1],\"violation_rule\":null,\"details\":\"recovered state"
    " matches a complete update state\"}\n",
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashkv\",\""
    "workload_seed\":539365400,\"cut_operation_index\":23,\"fault_model\":\"torn_prog"
    "ram\",\"choice_sequence\":[13,0,0,0,0,2,1,0,1,0],\"violation_rule\":null,\"detai"
    "ls\":\"recovered state matches a complete update state\"}\n",
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashkv\",\""
    "workload_seed\":539365400,\"cut_operation_index\":21891,\"fault_model\":\"weak_s"
    "ector\",\"choice_sequence\":[1,2,1,1,1,1,0,1,0,1,1,0,2,1,2,1,1,0,0,0,1,2,0,0,0,2"
    ",0,2,0,2,2,1,0,2,2,2,0,1,0,1,2,2,1,1,0,1,0,0,0,1,0,2,2,1,0,0,2,2,0,0,0,2,0,2,1,1"
    ",0,1,1,1,0,1,1,1,2,1,2,1,1,2,1,1,1,2,0,0,0,1,0,1,0,0,1,0,0,0,1,1,0,1,1,1,1,1,0,1"
    ",0,0,1,0,0,1,0,0,1,0,1,0,1,0,0,1,1,0,0,0,0,1,0,0],\"violation_rule\":null,\"deta"
    "ils\":\"update committed with weak-sector choices\"}\n",
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashkv\",\""
    "workload_seed\":539365400,\"cut_operation_index\":22,\"fault_model\":\"clean_cut"
    "\",\"choice_sequence\":[0,0],\"violation_rule\":null,\"details\":\"nested recove"
    "ry cut interrupted first mount; retry restored atomic state\"}\n",
};

static void test_campaign_on_the_128k_stm32f407_layout_has_exact_counts(void)
{
    const struct scan_config config = {
        .flash_geometry = {.sector_size_bytes = 131072U,
                           .sector_count = 7U,
                           .read_unit_bytes = 1U,
                           .program_unit_bytes = 1U},
        .workload_seed = UINT64_C(0x20261018),
    };
    struct scan_summary summary = {0};
    char row[1024];
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    const enum scan_status status =
        scan_run_campaign(flashkv_scan_target(), &config, output, &summary);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(8U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(4U, summary.clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(2U, summary.torn_program_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.torn_erase_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.nested_recovery_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.skipped_target_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(2U, summary.flash_operations_per_update);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fseek(output, 0L, SEEK_SET));
    for (size_t index = 0U; index < 8U; ++index) {
        // cppcheck-suppress nullPointerOutOfResources
        TEST_ASSERT_NOT_NULL(fgets(row, sizeof(row), output));
        TEST_ASSERT_EQUAL_STRING(expected_rows_128k[index], row);
    }
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_NULL(fgets(row, sizeof(row), output));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_scan_target_is_named_flashkv);
    RUN_TEST(test_scan_target_supports_the_comparison_and_the_128k_layouts);
    RUN_TEST(test_scan_target_takes_the_four_byte_unit_only_on_the_comparison_layout);
    RUN_TEST(test_campaign_reports_no_violation);
    RUN_TEST(test_campaign_on_the_128k_stm32f407_layout_has_exact_counts);
    return UNITY_END();
}
