/* Statuses that no test returns: NO_MEMORY, from the host allocations of the campaign and of the
 * record builder; DEVICE_ERROR, which a run returns when the simulator fails on a device that it
 * created itself; and COUNTER_OVERFLOW, a 64-bit counter overflow that no campaign reaches. The
 * summary flag preload_not_reached is not set by any test: no geometry that a target supports
 * leaves the plan of the preload unreached. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <littlefs_kv/scan_target.h>
#include <scan/degradation_campaign.h>
#include <scan/scan.h>
#include <unity.h>

/* The campaign of littlefs on 8 sectors of 256 bytes, read and programmed 16 bytes at a time, with
 * the workload seed 0x20261018 (539365400). Its update has three program operations, 33, 193 and
 * 216, and the campaign runs each with the read values 0 and 1. The outcomes of the six runs are
 * those that tests/harness/scan/test_degradation_case.c derives. */

static const struct scan_config littlefs_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
};

#define STREAM_CAPACITY 4096U

/* The record of one run of the campaign without the retry and the preload; every run passes. */
#define RECORD_LINE(cut, read, units, operations, settled)                                         \
    "{\"schema_version\":1,\"record_type\":\"degradation_result\",\"library\":\"littlefs\","       \
    "\"workload_seed\":539365400,\"cut_operation_index\":" cut ",\"read_value\":" read             \
    ",\"retry_interrupted_update\":false,\"preload_before_update\":false,"                         \
    "\"completed_unit_count\":" units ",\"settled_byte_count\":" settled                           \
    ",\"operations_after_checkpoint\":" operations                                                 \
    ",\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n"

/* The record of one run of the campaign with the retry: the details are those of the retried update
 * that commits. */
#define RETRY_LINE(cut, read, units, operations, settled)                                          \
    "{\"schema_version\":1,\"record_type\":\"degradation_result\",\"library\":\"littlefs\","       \
    "\"workload_seed\":539365400,\"cut_operation_index\":" cut ",\"read_value\":" read             \
    ",\"retry_interrupted_update\":true,\"preload_before_update\":false,"                          \
    "\"completed_unit_count\":" units ",\"settled_byte_count\":" settled                           \
    ",\"operations_after_checkpoint\":" operations ",\"violation_rule\":null,"                     \
    "\"details\":\"retried update committed; state matches the new state\"}\n"

/* The record of one run of the preloaded campaign, whose interrupted unit is one byte. */
#define PRELOAD_LINE(cut, read, units, operations)                                                 \
    "{\"schema_version\":1,\"record_type\":\"degradation_result\",\"library\":\"littlefs\","       \
    "\"workload_seed\":539365400,\"cut_operation_index\":" cut ",\"read_value\":" read             \
    ",\"retry_interrupted_update\":false,\"preload_before_update\":true,"                          \
    "\"completed_unit_count\":" units ",\"settled_byte_count\":1,"                                 \
    "\"operations_after_checkpoint\":" operations                                                  \
    ",\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n"

void setUp(void)
{
}

void tearDown(void)
{
}

/* Reads the whole stream into `text`, which holds STREAM_CAPACITY bytes, and closes the stream. */
static void read_stream(FILE *stream, char *text)
{
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    memset(text, 0, STREAM_CAPACITY);
    (void)fread(text, 1U, STREAM_CAPACITY - 1U, stream);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_campaign_writes_the_two_runs_of_each_program_operation_in_order(void)
{
    static char text[STREAM_CAPACITY];
    struct scan_degradation_summary summary = {99U, 99U, true};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_run_degradation_campaign(littlefs_scan_target(), &littlefs_config, stream, &summary));
    read_stream(stream, text);
    TEST_ASSERT_EQUAL_STRING(
        RECORD_LINE("33", "0", "1", "31", "13") RECORD_LINE("33", "1", "1", "31", "13")
            RECORD_LINE("193", "0", "4", "34", "16") RECORD_LINE("193", "1", "4", "34", "16")
                RECORD_LINE("216", "0", "0", "326", "15") RECORD_LINE("216", "1", "0", "165", "15"),
        text);
    TEST_ASSERT_EQUAL_UINT64(6U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    TEST_ASSERT_FALSE(summary.preload_not_reached);
}

/* The campaign with the retry. The interrupted update is put again after recovery and its
 * committed state is checked before the checkpoint, so each run ends with the details of the retry.
 * The completed units are those of the campaign without the retry. The retried put erases sectors,
 * and an erase clears the unstable masks and the last read values of its sector, so a run settles
 * no byte when the erases that the first instance makes after the cut (the operation watch's erases
 * by instance 2) include the sector of the interrupted unit:
 * - cut 33, read value 1: the erases are of sectors 0 and 1 (addresses 0 and 256), and the unit,
 * bytes 496 to 511, is in sector 1: 0 settled bytes;
 * - cut 193: the erase is of sector 0, and the unit, bytes 64 to 79, is in sector 0: 0;
 * - cut 33, read value 0: the erase is of sector 0 alone: the 13 bytes settle;
 * - cut 216: the erase is of sector 1, and the unit, bytes 144 to 159, is in sector 0: 15.
 * With the read value 1, cuts 193 and 216 give the counts of the read value 0. The operations after
 * the checkpoint are those of the second cold mount and the write probe, which the watch reports
 * for the third instance: 171 reads, 4 programs and 1 erase, 176 in all; 172, 4 and 1, 177 in all.
 */
static void test_campaign_with_the_retry_writes_the_retry_details_and_its_switch(void)
{
    static char text[STREAM_CAPACITY];
    struct scan_config retry = littlefs_config;
    struct scan_degradation_summary summary = {99U, 99U, true};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    retry.retry_interrupted_update = true;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_run_degradation_campaign(littlefs_scan_target(),
                                                                        &retry, stream, &summary));
    read_stream(stream, text);
    TEST_ASSERT_EQUAL_STRING(
        RETRY_LINE("33", "0", "1", "176", "13") RETRY_LINE("33", "1", "1", "177", "0")
            RETRY_LINE("193", "0", "4", "176", "0") RETRY_LINE("193", "1", "4", "176", "0")
                RETRY_LINE("216", "0", "0", "177", "15") RETRY_LINE("216", "1", "0", "177", "15"),
        text);
    TEST_ASSERT_EQUAL_UINT64(6U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    TEST_ASSERT_FALSE(summary.preload_not_reached);
}

/* The campaign with the preload on littlefs with 16 sectors of 4096 bytes, read and programmed one
 * byte at a time. The filler puts come before the update, so its program operations are 23865,
 * 23867 and 34187, as scan_list_program_targets reports them. The program unit is one byte, so each
 * run has one interrupted byte and settles 1. The completed units, 4, 20 and 45, are the first draw
 * of the seeded driver of each cut. The operations after the checkpoint are those of the second
 * cold mount and the write probe of the preloaded store, which the watch reports for the third
 * instance: 8379 reads, 4 programs and 2 erases, 8385 in all; 8422, 4 and 2, 8428; 8492, 4 and 1,
 * 8497. Both runs of a cut give the same count. */
static void test_campaign_with_the_preload_writes_its_switch_and_the_preloaded_cuts(void)
{
    static const struct scan_config preload = {
        .flash_geometry = {.sector_size_bytes = 4096U,
                           .sector_count = 16U,
                           .read_unit_bytes = 1U,
                           .program_unit_bytes = 1U},
        .workload_seed = UINT64_C(0x20261018),
        .preload_before_update = true,
    };
    static const uint64_t expected_cuts[3] = {23865U, 23867U, 34187U};
    static char text[STREAM_CAPACITY];
    uint64_t *cuts = NULL;
    size_t cut_count = 0U;
    struct scan_degradation_summary summary = {99U, 99U, true};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_list_program_targets(littlefs_scan_target(),
                                                                    &preload, &cuts, &cut_count));
    TEST_ASSERT_EQUAL_UINT(3U, cut_count);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(expected_cuts, cuts, 3U);
    free(cuts);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_run_degradation_campaign(
                                              littlefs_scan_target(), &preload, stream, &summary));
    read_stream(stream, text);
    TEST_ASSERT_EQUAL_STRING(
        PRELOAD_LINE("23865", "0", "4", "8385") PRELOAD_LINE("23865", "1", "4", "8385")
            PRELOAD_LINE("23867", "0", "20", "8428") PRELOAD_LINE("23867", "1", "20", "8428")
                PRELOAD_LINE("34187", "0", "45", "8497") PRELOAD_LINE("34187", "1", "45", "8497"),
        text);
    TEST_ASSERT_EQUAL_UINT64(6U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    TEST_ASSERT_FALSE(summary.preload_not_reached);
}

/* A configuration that chooses the completed units is refused by the first run, so no record is
 * written. */
static void test_campaign_refuses_a_configuration_that_chooses_the_completed_units(void)
{
    static char text[STREAM_CAPACITY];
    struct scan_config chosen = littlefs_config;
    struct scan_degradation_summary summary = {99U, 99U, true};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    chosen.choose_completed_units = true;
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_degradation_campaign(littlefs_scan_target(), &chosen, stream, &summary));
    read_stream(stream, text);
    TEST_ASSERT_EQUAL_STRING("", text);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    TEST_ASSERT_FALSE(summary.preload_not_reached);
}

/* A flash of one sector is not a geometry that littlefs supports. */
static void test_campaign_refuses_a_geometry_that_the_target_does_not_support(void)
{
    static char text[STREAM_CAPACITY];
    struct scan_config one_sector = littlefs_config;
    struct scan_degradation_summary summary = {99U, 99U, true};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    one_sector.flash_geometry.sector_count = 1U;
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_degradation_campaign(littlefs_scan_target(), &one_sector, stream, &summary));
    read_stream(stream, text);
    TEST_ASSERT_EQUAL_STRING("", text);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
}

static void test_campaign_refuses_null_arguments(void)
{
    struct scan_degradation_summary summary = {99U, 99U, true};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_degradation_campaign(littlefs_scan_target(), &littlefs_config, stream, NULL));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_degradation_campaign(NULL, &littlefs_config, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    summary = (struct scan_degradation_summary){99U, 99U, true};
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_degradation_campaign(littlefs_scan_target(), NULL, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    summary = (struct scan_degradation_summary){99U, 99U, true};
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_degradation_campaign(littlefs_scan_target(), &littlefs_config, NULL, &summary));
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A stream that cannot be written fails the first record, so the campaign stops with IO_ERROR and
 * has written none. */
static void test_campaign_reports_a_stream_that_cannot_be_written(void)
{
    struct scan_degradation_summary summary = {99U, 99U, true};
    FILE *stream = fopen("/dev/null", "r");
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_IO_ERROR,
        scan_run_degradation_campaign(littlefs_scan_target(), &littlefs_config, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_campaign_writes_the_two_runs_of_each_program_operation_in_order);
    RUN_TEST(test_campaign_with_the_retry_writes_the_retry_details_and_its_switch);
    RUN_TEST(test_campaign_with_the_preload_writes_its_switch_and_the_preloaded_cuts);
    RUN_TEST(test_campaign_refuses_a_configuration_that_chooses_the_completed_units);
    RUN_TEST(test_campaign_refuses_a_geometry_that_the_target_does_not_support);
    RUN_TEST(test_campaign_refuses_null_arguments);
    RUN_TEST(test_campaign_reports_a_stream_that_cannot_be_written);
    return UNITY_END();
}
