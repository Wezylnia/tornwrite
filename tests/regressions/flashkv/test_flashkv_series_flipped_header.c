#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/flashsim.h>
#include <unity.h>

#include "flashkv/series.h"

/* A power cut tears the sector header of the first sector while its last byte is programmed. The
 * header then reads as valid at one open and as torn at a later open, because its unstable bit is
 * drawn again. The choices replay the simulator's torn program and its unstable reads
 * (docs/fault-model.md, "Torn program" and "Unstable read"). A record appended between the two
 * opens must read back after the later open. */

static struct fsim_device *test_device;
static uint64_t now_ms;

static const uint8_t data_abc[3] = {0x61U, 0x62U, 0x63U};

void setUp(void)
{
    test_device = NULL;
    now_ms = 0U;
}

void tearDown(void)
{
    if (test_device != NULL) {
        fsim_device_destroy(test_device);
        test_device = NULL;
    }
}

static enum fkv_status fixed_clock(void *context, uint64_t *time_ms_out)
{
    (void)context;
    *time_ms_out = now_ms;
    return FKV_OK;
}

/* Creates the test device of four sectors of 4096 bytes with a program unit of one byte. */
static void create_device(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 4U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
}

/* Opens a series on the test device through its plain port, with the clock of now_ms. */
static enum fkv_status open_series(struct fkv_series *series, const struct fkv_time_port *time)
{
    struct fkv_flash_port port = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    return fkv_series_open(series, &port, time);
}

static void test_series_record_survives_a_header_that_reads_torn_at_a_later_open(void)
{
    /* The torn program of the first header draws, in order: 15 completes the first 15 bytes, so
     * the interrupted unit is byte 15, the last byte of the header. Its bits 0, 1, 5 and 6 are the
     * eligible 1 to 0 transitions. Bit 0 takes state 2, unstable, and bits 1, 5 and 6 take state 1,
     * programmed. */
    const uint32_t torn_choices[5] = {15U, 2U, 1U, 1U, 1U};
    /* The open that follows the cut reads the header in its repair and again in its scan, and draws
     * 0 both times, so the header reads valid. That open erases the sector and programs the header
     * again, so the later opens read a header with no unstable bit and draw nothing. */
    const uint32_t read_choices[2] = {0U, 0U};
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;
    struct fkv_series_cursor cursor = {0};
    struct fkv_series_entry entry = {0};
    struct fsim_stats stats = {0};
    struct choice_driver *torn = NULL;
    struct choice_driver *reads = NULL;
    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;
    uint8_t data[64] = {0U};

    create_device();
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(torn_choices, 5U, &torn));
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(read_choices, 2U, &reads));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(test_device, reads));
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    /* The open of a fresh device reads the eight sector headers. The first append erases sector 0
     * as the next operation and programs its header as the one after, which is the torn program. */
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_UINT64(8U, stats.operation_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              test_device, stats.operation_count + 2U, torn));
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_series_read_next(&series, &cursor, 0U, &entry, data, sizeof(data)));
    TEST_ASSERT_EQUAL_UINT32(1U, entry.sequence);
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(1000), entry.timestamp_ms);
    TEST_ASSERT_EQUAL_UINT(sizeof(data_abc), entry.data_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(data_abc, data, sizeof(data_abc));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_get_recorded(reads, &recorded, &recorded_count));
    TEST_ASSERT_EQUAL_UINT(2U, recorded_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(read_choices, recorded, 2U);
    choice_driver_destroy(reads);
    choice_driver_destroy(torn);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_series_record_survives_a_header_that_reads_torn_at_a_later_open);
    return UNITY_END();
}
