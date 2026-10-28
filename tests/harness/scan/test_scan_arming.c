#include <stdint.h>
#include <stdio.h>

#include <choice/choice.h>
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

/* Arms a torn erase of sector 0 at the next operation of `device`, with `choices` as its driver,
 * and returns the status of the erase. */
static enum fsim_status erase_sector_zero_torn(struct fsim_device *device,
                                               struct choice_driver *choices)
{
    struct fsim_stats stats = {0U, 0U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_erase(
                                              device, stats.operation_count + 1U, 0U, choices));
    return fsim_erase_sector(device, 0U);
}

/* The campaign's switch reaches the devices of its cases. The first draw of the torn erase is the
 * recovery phase of the pre-programming profile, which draws no bit state: the erase returns the
 * power cut, and the byte at 0 holds 0xFF with no unstable bit. The same draw starts the per-bit
 * draws of the generic profile, and the sequence has no second value, so its erase returns
 * CHOICE_ERROR. */
static void test_campaign_switch_reaches_the_devices_of_its_cases(void)
{
    const uint32_t recovery_phase[1] = {2U};
    const struct scan_config config = {
        .flash_geometry = {.sector_size_bytes = 256U,
                           .sector_count = 8U,
                           .read_unit_bytes = 16U,
                           .program_unit_bytes = 16U},
        .workload_seed = UINT64_C(0x20261018),
    };
    const struct scan_campaign pre_campaign = {.target = littlefs_scan_target(),
                                               .geometry = config.flash_geometry,
                                               .erase_starts_with_pre_program = true};
    const struct scan_campaign generic_campaign = {.target = littlefs_scan_target(),
                                                   .geometry = config.flash_geometry};
    struct scan_case pre_case = {0};
    struct scan_case generic_case = {0};
    struct choice_driver *pre_choices = NULL;
    struct choice_driver *generic_choices = NULL;
    struct fsim_byte_state state = {0U, 0U, 0U, FSIM_LAST_READ_NONE};
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(recovery_phase, 1U, &pre_choices));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(recovery_phase, 1U, &generic_choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_case_create(&pre_campaign, config.workload_seed, NULL, &pre_case));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_case_create(&generic_campaign, config.workload_seed,
                                                           NULL, &generic_case));

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT,
                          erase_sector_zero_torn(pre_case.device, pre_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(pre_case.device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_byte_state(pre_case.device, 0U, &state));
    TEST_ASSERT_EQUAL_UINT8(0xFFU, state.stored_value);
    TEST_ASSERT_EQUAL_UINT8(0x00U, state.unstable_mask);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR,
                          erase_sector_zero_torn(generic_case.device, generic_choices));

    scan_case_destroy(&generic_case);
    scan_case_destroy(&pre_case);
    choice_driver_destroy(generic_choices);
    choice_driver_destroy(pre_choices);
}

/* A switched campaign completes its weak-sector case. The case marks each sector weak with a torn
 * erase whose draws are those of the pre-program erase: the phase 0 and one keep per bit. The
 * campaign writes one record for each of the 376 clean cuts, the 3 torn programs, the torn erase,
 * the weak-sector case and the nested case, which is 382 records. */
static void test_switched_campaign_completes_its_weak_sector_case(void)
{
    const struct scan_config config = {
        .flash_geometry = {.sector_size_bytes = 256U,
                           .sector_count = 8U,
                           .read_unit_bytes = 16U,
                           .program_unit_bytes = 16U},
        .erase_starts_with_pre_program = true,
        .workload_seed = UINT64_C(0x20261018),
    };
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_campaign(littlefs_scan_target(), &config, stream, &summary));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    TEST_ASSERT_EQUAL_UINT64(382U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.torn_erase_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.weak_sector_cases);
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
    RUN_TEST(test_campaign_switch_reaches_the_devices_of_its_cases);
    RUN_TEST(test_switched_campaign_completes_its_weak_sector_case);
    return UNITY_END();
}
