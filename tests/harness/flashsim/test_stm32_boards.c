#include <stddef.h>
#include <stdint.h>

#include <flashsim/board.h>
#include <flashsim/flashsim.h>
#include <unity.h>

/* The two STM32F407 board profiles: the regions of 16-Kbyte and of 128-Kbyte sectors of the main
 * block (RM0090 Rev 22, table 5), with the program rules of RM0090 section 3.6.4, the x32 maxima of
 * DS8626 Rev 12, table 40, and the endurance of its table 42.
 *
 * Statuses that no test returns: the statuses of fsim_board_create_device, which
 * test_board_profiles.c returns for every board. */

static struct fsim_device *device;

void setUp(void)
{
    device = NULL;
}

void tearDown(void)
{
    fsim_device_destroy(device);
}

static void create_board_device(const struct fsim_board *board)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_board_create_device(board, &device));
}

static void assert_stats(uint64_t operations, uint64_t time_ns)
{
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(operations, stats.operation_count, "operation count");
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(time_ns, stats.simulated_time_ns, "simulated time");
}

/* The values that both regions share: byte reads, 4-byte words at x32 parallelism (RM0090 table
 * 13), a read of 3 ns per byte, a word written in at most 100 us (25,000 ns per byte), no program
 * page, since an aligned word always lies in one 128-bit row (RM0090 section 3.6.4), 10,000 erases
 * per sector, the AND rule of the generic profile, and no pre-program step, which RM0090 does not
 * describe. */
static void assert_shared_values(const struct fsim_board *board)
{
    TEST_ASSERT_EQUAL_UINT64(1U, board->geometry.read_unit_bytes);
    TEST_ASSERT_EQUAL_UINT64(4U, board->geometry.program_unit_bytes);
    TEST_ASSERT_EQUAL_UINT64(3U, board->timing.read_ns_per_byte);
    TEST_ASSERT_EQUAL_UINT64(25000U, board->timing.program_ns_per_byte);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, board->profile.erased_value);
    TEST_ASSERT_EQUAL_UINT64(0U, board->profile.program_page_bytes);
    TEST_ASSERT_EQUAL_UINT64(10000U, board->profile.endurance_erases);
    TEST_ASSERT_TRUE(board->profile.program_bytes == fsim_profile_generic_nor.program_bytes);
    TEST_ASSERT_TRUE(board->profile.erase_bytes == fsim_profile_generic_nor.erase_bytes);
    TEST_ASSERT_NULL(board->profile.context);
    TEST_ASSERT_FALSE(board->profile.erase_starts_with_pre_program);
}

/* Sectors 0 to 3 of table 5, 16,384 bytes each, 64 Kbytes in all. A sector erase at x32 takes at
 * most 500 ms. */
static void test_stm32f407_16k_board_holds_the_source_values(void)
{
    const struct fsim_board *board = &fsim_board_stm32f407_16k_sectors;

    TEST_ASSERT_EQUAL_STRING("stm32f407-16k-sectors", board->name);
    TEST_ASSERT_EQUAL_UINT64(16384U, board->geometry.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT64(4U, board->geometry.sector_count);
    TEST_ASSERT_EQUAL_UINT64(500000000U, board->timing.erase_ns_per_sector);
    assert_shared_values(board);
}

/* Sectors 5 to 11 of table 5, 131,072 bytes each. A sector erase at x32 takes at most 2 s. */
static void test_stm32f407_128k_board_holds_the_source_values(void)
{
    const struct fsim_board *board = &fsim_board_stm32f407_128k_sectors;

    TEST_ASSERT_EQUAL_STRING("stm32f407-128k-sectors", board->name);
    TEST_ASSERT_EQUAL_UINT64(131072U, board->geometry.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT64(7U, board->geometry.sector_count);
    TEST_ASSERT_EQUAL_UINT64(2000000000U, board->timing.erase_ns_per_sector);
    assert_shared_values(board);
}

static void test_board_find_returns_both_stm32f407_boards_by_name(void)
{
    static const char *const other_names[] = {"stm32f407", "stm32f407-16k", "stm32f407-64k-sectors",
                                              "STM32F407-16K-SECTORS", "stm32f407-128k-sectors "};

    TEST_ASSERT_TRUE(fsim_board_find("stm32f407-16k-sectors") == &fsim_board_stm32f407_16k_sectors);
    TEST_ASSERT_TRUE(fsim_board_find("stm32f407-128k-sectors") ==
                     &fsim_board_stm32f407_128k_sectors);
    for (size_t index = 0U; index < sizeof(other_names) / sizeof(other_names[0]); ++index) {
        TEST_ASSERT_NULL_MESSAGE(fsim_board_find(other_names[index]), other_names[index]);
    }
}

/* A device of the 16-Kbyte board charges 3 ns for a read of one byte, 100,000 ns for a program of
 * one word, and 500,000,000 ns for a sector erase. */
static void test_stm32f407_16k_device_charges_its_times(void)
{
    static const uint8_t word[4] = {0x01U, 0x02U, 0x03U, 0x04U};
    uint8_t read_back = 0U;

    create_board_device(&fsim_board_stm32f407_16k_sectors);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, &read_back, 1U));
    assert_stats(1U, 3U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, word, 4U));
    assert_stats(2U, 100003U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 3U));
    assert_stats(3U, 500100003U);
}

/* A device of the 128-Kbyte board charges 2,000,000,000 ns for the erase of its last sector. */
static void test_stm32f407_128k_device_charges_its_erase_time(void)
{
    create_board_device(&fsim_board_stm32f407_128k_sectors);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 6U));
    assert_stats(1U, 2000000000U);
}

/* A write is a whole word, the access type of x32 parallelism (RM0090 section 3.6.4): one byte, a
 * word at address 2, and a word at address 14, which would cross the 128-bit row that starts at 16
 * (PGAERR), are misaligned, and a word at address 4 is written. */
static void test_stm32f407_program_is_a_whole_word(void)
{
    static const uint8_t word[4] = {0U};

    create_board_device(&fsim_board_stm32f407_16k_sectors);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_ALIGNMENT, fsim_program(device, 0U, word, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_ALIGNMENT, fsim_program(device, 2U, word, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_ALIGNMENT, fsim_program(device, 14U, word, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 4U, word, 4U));
    assert_stats(1U, 100000U);
}

/* A program of several words stands for the successive word writes of one programming sequence
 * (RM0090 section 3.6.4, step 3). Each aligned word lies in one 128-bit row, so twenty bytes at 60,
 * which run past the rows that start at 64 and 80, are written as five words in 500,000 ns and read
 * back as written. */
static void test_stm32f407_program_of_several_words_runs_past_rows(void)
{
    static const uint8_t pattern[20] = {0x00U, 0x01U, 0x02U, 0x03U, 0x04U, 0x05U, 0x06U,
                                        0x07U, 0x08U, 0x09U, 0x0AU, 0x0BU, 0x0CU, 0x0DU,
                                        0x0EU, 0x0FU, 0x10U, 0x11U, 0x12U, 0x13U};
    uint8_t bytes[20] = {0U};

    create_board_device(&fsim_board_stm32f407_16k_sectors);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 60U, pattern, 20U));
    assert_stats(1U, 500000U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 60U, bytes, 20U));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(pattern, bytes, 20U);
}

/* Writes change bits from 1 to 0 without an erase, and only an erase sets them to 1 again (RM0090
 * section 3.6.4): 0xA5 0x0F 0xFF 0x00, then 0x0F 0xF0 0x0F 0xFF, leave 0x05 0x00 0x0F 0x00. */
static void test_stm32f407_rewrite_clears_bits_and_an_erase_sets_them(void)
{
    static const uint8_t first[4] = {0xA5U, 0x0FU, 0xFFU, 0x00U};
    static const uint8_t second[4] = {0x0FU, 0xF0U, 0x0FU, 0xFFU};
    static const uint8_t combined[4] = {0x05U, 0x00U, 0x0FU, 0x00U};
    static const uint8_t erased[4] = {0xFFU, 0xFFU, 0xFFU, 0xFFU};
    uint8_t bytes[4] = {0U};

    create_board_device(&fsim_board_stm32f407_16k_sectors);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, first, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, second, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, bytes, 4U));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(combined, bytes, 4U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, bytes, 4U));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(erased, bytes, 4U);
}

/* The endurance is 10,000 erases: the 10,000th erase of a sector needs no choice, and the next one
 * draws the end-of-life outcome, which returns the choice status without a driver. The test runs on
 * two sectors of 256 bytes with the profile of the 16-Kbyte board, so that the erases stay fast. */
static void test_stm32f407_profile_asks_for_a_choice_after_10000_erases(void)
{
    const struct fsim_geometry geometry = {256U, 2U, 1U, 4U};
    uint64_t erase_count = 0U;

    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_create(&geometry, &fsim_board_stm32f407_16k_sectors.profile, &device));
    for (size_t erase = 0U; erase < 10000U; ++erase) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(device, 0U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64(10000U, erase_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 1U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_stm32f407_16k_board_holds_the_source_values);
    RUN_TEST(test_stm32f407_128k_board_holds_the_source_values);
    RUN_TEST(test_board_find_returns_both_stm32f407_boards_by_name);
    RUN_TEST(test_stm32f407_16k_device_charges_its_times);
    RUN_TEST(test_stm32f407_128k_device_charges_its_erase_time);
    RUN_TEST(test_stm32f407_program_is_a_whole_word);
    RUN_TEST(test_stm32f407_program_of_several_words_runs_past_rows);
    RUN_TEST(test_stm32f407_rewrite_clears_bits_and_an_erase_sets_them);
    RUN_TEST(test_stm32f407_profile_asks_for_a_choice_after_10000_erases);
    return UNITY_END();
}
