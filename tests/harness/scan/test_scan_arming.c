#include <stdint.h>
#include <stdio.h>

#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <littlefs_kv/scan_target.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "scan_internal.h"

/* Statuses that no test returns: NO_MEMORY from the choice drivers and from the trace list, which
 * the campaign reaches only through an allocation failure; DEVICE_ERROR from arming a valid index,
 * which the simulator does not refuse. */

/* Counts the programs and erases of one measured update. */
struct operation_counts {
    uint64_t programs;
    uint64_t erases;
};

static void count_operation(void *context, uint64_t operation_index,
                            enum fsim_trace_operation operation, uint64_t address_bytes,
                            uint64_t length_bytes)
{
    struct operation_counts *counts = context;
    (void)operation_index;
    (void)address_bytes;
    (void)length_bytes;
    if (operation == FSIM_TRACE_OPERATION_PROGRAM) {
        ++counts->programs;
    } else if (operation == FSIM_TRACE_OPERATION_ERASE) {
        ++counts->erases;
    }
}

void setUp(void)
{
}

void tearDown(void)
{
}

/* Every program of the uninterrupted update gets a torn-program case and every erase gets a
 * torn-erase case, and no target is skipped. The counts come from an observer of this test, not
 * from the campaign. */
static void test_campaign_arms_torn_faults_only_on_matching_operations(void)
{
    const struct scan_config config = {
        .flash_geometry = {.sector_size_bytes = 256U,
                           .sector_count = 8U,
                           .read_unit_bytes = 16U,
                           .program_unit_bytes = 16U},
        .workload_seed = UINT64_C(0x20261018),
    };
    const struct scan_campaign campaign = {.target = littlefs_scan_target(),
                                           .geometry = config.flash_geometry};
    struct scan_case scan_case = {0};
    struct operation_counts counts = {0U, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_case_create(&campaign, config.workload_seed, NULL, &scan_case));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_operation_observer(
                                              scan_case.device, count_operation, &counts));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_case_update(&scan_case));
    scan_case_destroy(&scan_case);
    /* The uninterrupted update of this layout and seed makes 188 flash operations, from operation
     * 30 to 217 of the flash: 184 reads, the programs 33, 193 and 216, and the erase 105. */
    TEST_ASSERT_EQUAL_UINT64(3U, counts.programs);
    TEST_ASSERT_EQUAL_UINT64(1U, counts.erases);

    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_campaign(littlefs_scan_target(), &config, stream, &summary));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    TEST_ASSERT_EQUAL_UINT64(0U, summary.skipped_target_count);
    TEST_ASSERT_EQUAL_UINT64(counts.programs, summary.torn_program_cases);
    TEST_ASSERT_EQUAL_UINT64(counts.erases, summary.torn_erase_cases);
}

/* Each operation of the update gets a clean cut in both phases, and none is skipped. The clean-cut
 * case count is therefore twice the operation count of the measured update. */
static void test_campaign_cuts_each_update_operation_in_both_phases(void)
{
    const struct scan_config config = {
        .flash_geometry = {.sector_size_bytes = 256U,
                           .sector_count = 8U,
                           .read_unit_bytes = 16U,
                           .program_unit_bytes = 16U},
        .workload_seed = UINT64_C(0x20261018),
    };
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_campaign(littlefs_scan_target(), &config, stream, &summary));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    /* The campaign measures the 188 flash operations of the update, 184 reads, 3 programs and 1
     * erase (see the test above), and cuts each of them before and after it: 376 clean cuts. */
    TEST_ASSERT_EQUAL_UINT64(188U, summary.flash_operations_per_update);
    TEST_ASSERT_EQUAL_UINT64(376U, summary.clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.skipped_target_count);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_campaign_arms_torn_faults_only_on_matching_operations);
    RUN_TEST(test_campaign_cuts_each_update_operation_in_both_phases);
    return UNITY_END();
}
