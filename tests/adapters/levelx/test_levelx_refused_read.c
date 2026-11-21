/* The read callback of the LevelX driver when the read is refused. A refused read must leave
 * defined words in the destination, so the callback fills the destination with zeros. The tests
 * refuse a read by a power cut that fires on it, by a read after the power loss, by a range that
 * starts at the end of the device, and by a range that starts inside the device and ends past it.
 * Statuses that no test returns: none. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flash_driver.h>
#include <flashsim/flashsim.h>
#include <lx_api.h>
#include <unity.h>

/* The buffer of a refused read: 4 words, with the words that the test puts there first. */
#define READ_WORDS  4U
#define STORED_WORD 0xA5A5A5A5UL

/* The device of the tests: 4 sectors of 4096 bytes, so that it holds 4096 words. */
#define SECTOR_SIZE_BYTES 4096U
#define SECTOR_COUNT      4U
#define DEVICE_WORDS      4096U

static struct fsim_device *test_device = NULL;
static struct levelx_flash_driver test_driver;
static LX_NOR_FLASH test_nor_flash;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Creates a device and the LevelX driver over it. */
static void create_driver(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = SECTOR_SIZE_BYTES,
                                           .sector_count = SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    test_driver.flash = test_device;
    test_driver.sector_size_bytes = SECTOR_SIZE_BYTES;
    test_driver.sector_count = SECTOR_COUNT;
    test_nor_flash = (LX_NOR_FLASH){0};
    test_nor_flash.lx_nor_flash_driver_info_ptr = &test_driver;
    TEST_ASSERT_EQUAL_UINT(LX_SUCCESS, levelx_flash_driver_initialize(&test_nor_flash));
}

/* Reads `READ_WORDS` words at the word offset `word_offset` of the device through the driver. */
static UINT read_words(ULONG word_offset, ULONG *destination)
{
    ULONG *flash_address = test_nor_flash.lx_nor_flash_base_address + word_offset;
    return test_nor_flash.lx_nor_flash_driver_read(&test_nor_flash, flash_address, destination,
                                                   READ_WORDS);
}

/* Fills the destination with the stored word, so that a read that leaves it unchanged is visible.
 */
static void store_pattern(ULONG *destination)
{
    for (size_t index = 0U; index < READ_WORDS; ++index) {
        destination[index] = STORED_WORD;
    }
}

/* Asserts that every word of the destination is zero. */
static void assert_words_are_zero(const ULONG *destination)
{
    for (size_t index = 0U; index < READ_WORDS; ++index) {
        TEST_ASSERT_EQUAL_UINT32(0U, (uint32_t)destination[index]);
    }
}

/* Arms a power cut on the next counted operation, which the read is, and refuses the first read
 * with the cut. The destination is zero and the device is interrupted. */
static void test_read_refused_by_power_cut_zero_fills_destination(void)
{
    ULONG destination[READ_WORDS];
    struct choice_driver *choices = NULL;
    struct fsim_stats stats = {0U, 0U};
    bool interrupted = false;

    create_driver();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    store_pattern(destination);
    TEST_ASSERT_EQUAL_UINT(LX_ERROR, read_words(0U, destination));
    assert_words_are_zero(destination);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(test_device, &interrupted));
    TEST_ASSERT_TRUE(interrupted);
    choice_driver_destroy(choices);
}

/* After the power loss, a read is refused as interrupted, and its destination is zero as well. */
static void test_read_after_power_loss_zero_fills_destination(void)
{
    ULONG destination[READ_WORDS];
    struct choice_driver *choices = NULL;
    struct fsim_stats stats = {0U, 0U};

    create_driver();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    TEST_ASSERT_EQUAL_UINT(LX_ERROR, read_words(0U, destination));
    store_pattern(destination);
    TEST_ASSERT_EQUAL_UINT(LX_ERROR, read_words(0U, destination));
    assert_words_are_zero(destination);
    choice_driver_destroy(choices);
}

/* A range that starts at the end of the device is refused by the range check, and its destination
 * is zero. */
static void test_read_at_device_end_zero_fills_destination(void)
{
    ULONG destination[READ_WORDS];

    create_driver();
    store_pattern(destination);
    TEST_ASSERT_EQUAL_UINT(LX_ERROR, read_words(DEVICE_WORDS, destination));
    assert_words_are_zero(destination);
}

/* A range that starts inside the device and ends past it is refused as a whole, and every word of
 * its destination is zero, including the words whose addresses lie inside the device. */
static void test_read_crossing_device_end_zero_fills_whole_destination(void)
{
    ULONG destination[READ_WORDS];

    create_driver();
    store_pattern(destination);
    TEST_ASSERT_EQUAL_UINT(LX_ERROR, read_words(DEVICE_WORDS - 2U, destination));
    assert_words_are_zero(destination);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_read_refused_by_power_cut_zero_fills_destination);
    RUN_TEST(test_read_after_power_loss_zero_fills_destination);
    RUN_TEST(test_read_at_device_end_zero_fills_destination);
    RUN_TEST(test_read_crossing_device_end_zero_fills_whole_destination);
    return UNITY_END();
}
