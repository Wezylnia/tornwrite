#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <choice/choice.h>
#include <flashsim/board.h>
#include <flashsim/flashsim.h>
#include <unity.h>

/* The board profiles, the program page of a profile, and the profile checks of device creation and
 * of the image.
 *
 * Statuses that no test returns: NO_MEMORY and COUNTER_OVERFLOW of device creation and of the
 * operations, which come only from an allocation that fails or a counter at its maximum, and which
 * the tests of flashsim.core and flashsim.access_limits reach. */

#define ESP32_SECTOR_BYTES 4096U
#define ESP32_SECTOR_COUNT 1024U

static const char image_path[] = "flashsim-board-profile-image.bin";
static int placeholder;

static struct fsim_device *device;
static struct choice_driver *driver;

void setUp(void)
{
    device = NULL;
    driver = NULL;
}

void tearDown(void)
{
    fsim_device_destroy(device);
    choice_driver_destroy(driver);
}

/* Removes the image file when it exists; any other failure fails the test. */
static void remove_image_file(void)
{
    if (remove(image_path) != 0 && errno != ENOENT) {
        TEST_FAIL_MESSAGE("could not remove the test image file");
    }
}

/* Returns true when the image file exists. */
static bool image_file_exists(void)
{
    FILE *file = fopen(image_path, "rb");
    const bool exists = file != NULL;

    if (exists && fclose(file) != 0) {
        TEST_FAIL_MESSAGE("could not close the test image file");
    }
    return exists;
}

static void assert_stats(uint64_t operations, uint64_t time_ns)
{
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(operations, stats.operation_count, "operation count");
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(time_ns, stats.simulated_time_ns, "simulated time");
}

static void assert_geometry(const struct fsim_geometry *expected)
{
    struct fsim_geometry geometry = {0U, 0U, 0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_geometry(device, &geometry));
    TEST_ASSERT_EQUAL_UINT64(expected->sector_size_bytes, geometry.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT64(expected->sector_count, geometry.sector_count);
    TEST_ASSERT_EQUAL_UINT64(expected->read_unit_bytes, geometry.read_unit_bytes);
    TEST_ASSERT_EQUAL_UINT64(expected->program_unit_bytes, geometry.program_unit_bytes);
}

static void create_board_device(const struct fsim_board *board)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_board_create_device(board, &device));
}

/* The values of the W25Q32JV datasheet. The bit rules are those of the
 * generic profile. */
static void test_esp32_board_holds_the_datasheet_values(void)
{
    const struct fsim_board *board = &fsim_board_esp32_spi_nor;

    TEST_ASSERT_EQUAL_STRING("esp32-spi-nor", board->name);
    TEST_ASSERT_EQUAL_UINT64(4096U, board->geometry.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT64(1024U, board->geometry.sector_count);
    TEST_ASSERT_EQUAL_UINT64(1U, board->geometry.read_unit_bytes);
    TEST_ASSERT_EQUAL_UINT64(1U, board->geometry.program_unit_bytes);
    TEST_ASSERT_EQUAL_UINT64(160U, board->timing.read_ns_per_byte);
    TEST_ASSERT_EQUAL_UINT64(11719U, board->timing.program_ns_per_byte);
    TEST_ASSERT_EQUAL_UINT64(400000000U, board->timing.erase_ns_per_sector);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, board->profile.erased_value);
    TEST_ASSERT_EQUAL_UINT64(256U, board->profile.program_page_bytes);
    TEST_ASSERT_EQUAL_UINT64(100000U, board->profile.endurance_erases);
    TEST_ASSERT_TRUE(board->profile.program_bytes == fsim_profile_generic_nor.program_bytes);
    TEST_ASSERT_TRUE(board->profile.erase_bytes == fsim_profile_generic_nor.erase_bytes);
    TEST_ASSERT_NULL(board->profile.context);
}

/* The values of the nRF52840 product specification. */
static void test_nrf52_board_holds_the_specification_values(void)
{
    const struct fsim_board *board = &fsim_board_nrf52_flash;

    TEST_ASSERT_EQUAL_STRING("nrf52-flash", board->name);
    TEST_ASSERT_EQUAL_UINT64(4096U, board->geometry.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT64(256U, board->geometry.sector_count);
    TEST_ASSERT_EQUAL_UINT64(1U, board->geometry.read_unit_bytes);
    TEST_ASSERT_EQUAL_UINT64(4U, board->geometry.program_unit_bytes);
    TEST_ASSERT_EQUAL_UINT64(0U, board->timing.read_ns_per_byte);
    TEST_ASSERT_EQUAL_UINT64(10250U, board->timing.program_ns_per_byte);
    TEST_ASSERT_EQUAL_UINT64(85000000U, board->timing.erase_ns_per_sector);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, board->profile.erased_value);
    TEST_ASSERT_EQUAL_UINT64(0U, board->profile.program_page_bytes);
    TEST_ASSERT_EQUAL_UINT64(10000U, board->profile.endurance_erases);
    TEST_ASSERT_TRUE(board->profile.program_bytes == fsim_profile_generic_nor.program_bytes);
    TEST_ASSERT_TRUE(board->profile.erase_bytes == fsim_profile_generic_nor.erase_bytes);
    TEST_ASSERT_NULL(board->profile.context);
}

static void test_board_find_returns_the_named_board_and_nothing_for_any_other_name(void)
{
    static const char *const other_names[] = {
        "", "esp32", "esp32-spi-nor ", "ESP32-SPI-NOR", "nrf52", "nrf52-flash2", "8x256-prog16"};

    TEST_ASSERT_TRUE(fsim_board_find("esp32-spi-nor") == &fsim_board_esp32_spi_nor);
    TEST_ASSERT_TRUE(fsim_board_find("nrf52-flash") == &fsim_board_nrf52_flash);
    TEST_ASSERT_NULL(fsim_board_find(NULL));
    for (size_t index = 0U; index < sizeof(other_names) / sizeof(other_names[0]); ++index) {
        TEST_ASSERT_NULL_MESSAGE(fsim_board_find(other_names[index]), other_names[index]);
    }
}

/* A device of the ESP32 board has the board geometry and charges its times: 160 ns for a read of
 * one byte, 11,719 ns for a program of one byte, and 400,000,000 ns for an erase. */
static void test_esp32_device_has_the_board_geometry_and_charges_its_times(void)
{
    const uint8_t byte = 0xA5U;
    uint8_t read_back = 0U;

    create_board_device(&fsim_board_esp32_spi_nor);
    assert_geometry(&fsim_board_esp32_spi_nor.geometry);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, &read_back, 1U));
    assert_stats(1U, 160U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, &byte, 1U));
    assert_stats(2U, 11879U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    assert_stats(3U, 400011879U);
}

/* A device of the nRF52 board has the board geometry and charges its times: 0 ns for a read of
 * one byte, 41,000 ns for a program of one four-byte word, and 85,000,000 ns for an erase. The
 * program unit is four bytes, so a program of one byte or at address 2 is misaligned. */
static void test_nrf52_device_has_the_board_geometry_and_charges_its_times(void)
{
    static const uint8_t word[4] = {0x01U, 0x02U, 0x03U, 0x04U};
    uint8_t read_back = 0U;

    create_board_device(&fsim_board_nrf52_flash);
    assert_geometry(&fsim_board_nrf52_flash.geometry);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, &read_back, 1U));
    assert_stats(1U, 0U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_ALIGNMENT, fsim_program(device, 0U, word, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_ALIGNMENT, fsim_program(device, 2U, word, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, word, 4U));
    assert_stats(2U, 41000U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    assert_stats(3U, 85041000U);
}

static void test_board_device_creation_refuses_invalid_arguments_and_clears_the_output(void)
{
    struct fsim_device *output = (struct fsim_device *)&placeholder;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_board_create_device(NULL, &output));
    TEST_ASSERT_NULL(output);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_board_create_device(&fsim_board_esp32_spi_nor, NULL));
}

/* The bit rules of a board device are the generic ones: a program keeps a bit only when both the
 * stored and the requested bit are set, and an erase sets the sector to 0xFF. */
static void test_board_device_applies_the_generic_bit_rules(void)
{
    const uint8_t first = 0xA5U;
    const uint8_t second = 0x0FU;
    uint8_t byte = 0U;

    create_board_device(&fsim_board_esp32_spi_nor);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 8U, &first, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 8U, &second, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 8U, &byte, 1U));
    TEST_ASSERT_EQUAL_UINT8(0x05U, byte);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 8U, &byte, 1U));
    TEST_ASSERT_EQUAL_UINT8(0xFFU, byte);
}

/* The ESP32 program page is 256 bytes: a whole page, its first byte and its last byte are accepted,
 * and a program that crosses a page or a sector boundary, or the device end, is refused. */
static void test_esp32_program_page_refuses_the_programs_that_cross_a_boundary(void)
{
    static const uint8_t zeros[257] = {0U};
    const size_t device_bytes = (size_t)ESP32_SECTOR_BYTES * ESP32_SECTOR_COUNT;

    create_board_device(&fsim_board_esp32_spi_nor);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, zeros, 256U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 256U, zeros, 256U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 511U, zeros, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, device_bytes - 256U, zeros, 256U));
    /* 769 bytes at 11,719 ns each. */
    assert_stats(4U, 9011911U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_program(device, 255U, zeros, 2U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_program(device, 0U, zeros, 257U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_program(device, 4095U, zeros, 2U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE,
                          fsim_program(device, device_bytes - 1U, zeros, 2U));
    assert_stats(4U, 9011911U);
}

/* The device of the page tests has two sectors of 8 bytes, byte-sized read units, program units of
 * `unit_bytes` and a program page of `page_bytes`. */
static enum fsim_status create_paged_device(size_t unit_bytes, size_t page_bytes)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 8U,
                                           .sector_count = 2U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = unit_bytes};
    struct fsim_profile profile = fsim_profile_generic_nor;

    profile.program_page_bytes = page_bytes;
    fsim_device_destroy(device);
    device = NULL;
    return fsim_device_create(&geometry, &profile, &device);
}

/* A model of the rule: a program is refused when its first and last byte are in different pages of
 * four bytes. Every address and length that fits the 16 bytes is run, with the data 0xFF, which
 * changes no byte, and each status is compared with the model's. */
static void test_page_refusal_matches_the_model_for_every_span_of_the_device(void)
{
    static const uint8_t ones[16] = {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
                                     0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
    size_t refused = 0U;
    size_t accepted = 0U;
    char message[48];

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_paged_device(1U, 4U));
    for (size_t address = 0U; address < 16U; ++address) {
        for (size_t length = 1U; length <= 16U - address; ++length) {
            const bool crosses = address / 4U != (address + length - 1U) / 4U;
            (void)snprintf(message, sizeof(message), "address %zu, length %zu", address, length);
            TEST_ASSERT_EQUAL_INT_MESSAGE(crosses ? FSIM_STATUS_INVALID_ARGUMENT : FSIM_STATUS_OK,
                                          fsim_program(device, address, ones, length), message);
            refused += crosses ? 1U : 0U;
            accepted += crosses ? 0U : 1U;
        }
    }
    /* 136 spans: each of the 4 pages holds 4 + 3 + 2 + 1 spans of 1 to 4 bytes. */
    TEST_ASSERT_EQUAL_UINT64(96U, refused);
    TEST_ASSERT_EQUAL_UINT64(40U, accepted);
    assert_stats(40U, 0U);
}

/* A refused program changes nothing: the state digest, the operation count and the clock stay. */
static void test_refused_page_crossing_changes_nothing(void)
{
    static const uint8_t zeros[6] = {0U};
    uint64_t before = 0U;
    uint64_t after = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_paged_device(1U, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_state_digest(device, &before));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_program(device, 2U, zeros, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_program(device, 3U, zeros, 6U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_state_digest(device, &after));
    TEST_ASSERT_EQUAL_UINT64(before, after);
    assert_stats(0U, 0U);
}

/* The range and alignment checks come before the page check: a span past the device end is out of
 * range, a misaligned span is misaligned although it crosses a page, and only an aligned span that
 * crosses a page is an invalid argument. */
static void test_page_refusal_comes_after_the_range_and_alignment_checks(void)
{
    static const uint8_t zeros[8] = {0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_paged_device(2U, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, fsim_program(device, 14U, zeros, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_ALIGNMENT, fsim_program(device, 3U, zeros, 2U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_program(device, 2U, zeros, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 2U, zeros, 2U));
}

/* The page limits programs only: a zero-length program at a page boundary is a no-op, and a read
 * or an erase across pages is accepted. */
static void test_page_limits_programs_only(void)
{
    static const uint8_t zeros[1] = {0U};
    uint8_t bytes[8];

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_paged_device(1U, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 4U, zeros, 0U));
    assert_stats(0U, 0U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 2U, bytes, 8U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 1U));
    assert_stats(2U, 0U);
}

/* A table row of the profile checks: the program unit, the page size and the creation status. */
struct page_case {
    size_t unit_bytes;
    size_t page_bytes;
    enum fsim_status expected;
};

/* The sector of 8 bytes. A page must be 0, or a multiple of the program unit that divides the
 * sector: the unit, a divisor and the sector itself are accepted; a page below the unit, one that
 * is not a multiple of it, one that does not divide the sector, and one beyond the sector are not.
 */
static const struct page_case page_cases[] = {
    {2U, 0U, FSIM_STATUS_OK},
    {2U, 2U, FSIM_STATUS_OK},
    {2U, 4U, FSIM_STATUS_OK},
    {2U, 8U, FSIM_STATUS_OK},
    {1U, 1U, FSIM_STATUS_OK},
    {2U, 1U, FSIM_STATUS_INVALID_GEOMETRY},
    {2U, 3U, FSIM_STATUS_INVALID_GEOMETRY},
    {2U, 6U, FSIM_STATUS_INVALID_GEOMETRY},
    {2U, 10U, FSIM_STATUS_INVALID_GEOMETRY},
    {2U, 16U, FSIM_STATUS_INVALID_GEOMETRY},
};

static void test_device_creation_checks_the_program_page_against_the_geometry(void)
{
    char message[48];

    for (size_t index = 0U; index < sizeof(page_cases) / sizeof(page_cases[0]); ++index) {
        (void)snprintf(message, sizeof(message), "unit %zu, page %zu", page_cases[index].unit_bytes,
                       page_cases[index].page_bytes);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            page_cases[index].expected,
            create_paged_device(page_cases[index].unit_bytes, page_cases[index].page_bytes),
            message);
        if (page_cases[index].expected != FSIM_STATUS_OK) {
            TEST_ASSERT_NULL_MESSAGE(device, message);
        }
    }
}

/* The image holds a geometry and the generic profile, not an endurance or a program page, so a
 * device that has either is refused and no file is written. A device with neither is saved. */
static void test_image_refuses_a_device_with_an_endurance_or_a_program_page(void)
{
    const struct fsim_geometry geometry = {8U, 2U, 1U, 1U};
    struct fsim_profile profile = fsim_profile_generic_nor;

    remove_image_file();
    profile.endurance_erases = 5U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_create(&geometry, &profile, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_UNSUPPORTED_PROFILE,
                          fsim_device_save_image(device, image_path));
    TEST_ASSERT_FALSE(image_file_exists());
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_paged_device(1U, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_UNSUPPORTED_PROFILE,
                          fsim_device_save_image(device, image_path));
    TEST_ASSERT_FALSE(image_file_exists());
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_paged_device(1U, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_save_image(device, image_path));
    remove_image_file();
}

/* The generic profile and both board profiles leave the erase without a pre-program step. */
static void test_generic_and_board_profiles_keep_the_pre_program_erase_off(void)
{
    TEST_ASSERT_FALSE(fsim_profile_generic_nor.erase_starts_with_pre_program);
    TEST_ASSERT_FALSE(fsim_board_esp32_spi_nor.profile.erase_starts_with_pre_program);
    TEST_ASSERT_FALSE(fsim_board_nrf52_flash.profile.erase_starts_with_pre_program);
}

/* The image does not hold the pre-program flag, so it refuses a device of the pre-programming
 * profile and writes no file. */
static void test_image_refuses_a_device_with_a_pre_program_erase(void)
{
    const struct fsim_geometry geometry = {8U, 2U, 1U, 1U};

    remove_image_file();
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_create(&geometry, &fsim_profile_pre_programming_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_UNSUPPORTED_PROFILE,
                          fsim_device_save_image(device, image_path));
    TEST_ASSERT_FALSE(image_file_exists());
    remove_image_file();
}

/* A device with a board profile accepts torn faults: the torn erase of its sector returns the power
 * cut and counts the erase. The driver gives every one of the 2,048 bits of the 256-byte sector the
 * state 0, erased. */
static void test_board_profile_accepts_a_torn_erase_and_a_torn_program(void)
{
    const struct fsim_geometry geometry = {256U, 2U, 1U, 1U};
    static const uint8_t zeros[4] = {0U};
    uint64_t erase_count = 0U;

    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_create(&geometry, &fsim_board_esp32_spi_nor.profile, &device));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(device, 1U, driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 0U, zeros, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_erase(device, 2U, 0U, driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(device, 0U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64(1U, erase_count);
}

/* The endurance of the nRF52 board is 10,000 erases: the 10,000th erase of a sector needs no
 * choice, and the next one does and, with no driver, returns the choice status. */
static void test_nrf52_sector_asks_for_a_choice_after_10000_erases(void)
{
    uint64_t erase_count = 0U;

    create_board_device(&fsim_board_nrf52_flash);
    for (size_t erase = 0U; erase < 10000U; ++erase) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(device, 0U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64(10000U, erase_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 1U));
}

/* The endurance of the ESP32 profile is 100,000 erases. The test runs on a device of two sectors of
 * 256 bytes with the profile of the board, so that 100,000 erases stay fast. */
static void test_esp32_profile_asks_for_a_choice_after_100000_erases(void)
{
    const struct fsim_geometry geometry = {256U, 2U, 1U, 1U};
    uint64_t erase_count = 0U;

    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_create(&geometry, &fsim_board_esp32_spi_nor.profile, &device));
    for (size_t erase = 0U; erase < 100000U; ++erase) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(device, 0U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64(100000U, erase_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_erase_sector(device, 0U));
}

/* The program page of a device is the page of its profile: 256 bytes on the ESP32 part, none on the
 * nRF52 part, and 0 for a NULL device. */
static void test_device_reports_the_program_page_of_its_profile(void)
{
    struct fsim_geometry geometry = fsim_board_esp32_spi_nor.geometry;
    struct fsim_device *page_device = NULL;

    geometry.sector_count = 4U;
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_create(&geometry, &fsim_board_esp32_spi_nor.profile, &page_device));
    TEST_ASSERT_EQUAL_UINT64(256U, fsim_device_get_program_page_bytes(page_device));
    fsim_device_destroy(page_device);
    geometry = fsim_board_nrf52_flash.geometry;
    geometry.sector_count = 4U;
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_create(&geometry, &fsim_board_nrf52_flash.profile, &page_device));
    TEST_ASSERT_EQUAL_UINT64(0U, fsim_device_get_program_page_bytes(page_device));
    fsim_device_destroy(page_device);
    TEST_ASSERT_EQUAL_UINT64(0U, fsim_device_get_program_page_bytes(NULL));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_esp32_board_holds_the_datasheet_values);
    RUN_TEST(test_nrf52_board_holds_the_specification_values);
    RUN_TEST(test_board_find_returns_the_named_board_and_nothing_for_any_other_name);
    RUN_TEST(test_esp32_device_has_the_board_geometry_and_charges_its_times);
    RUN_TEST(test_nrf52_device_has_the_board_geometry_and_charges_its_times);
    RUN_TEST(test_board_device_creation_refuses_invalid_arguments_and_clears_the_output);
    RUN_TEST(test_board_device_applies_the_generic_bit_rules);
    RUN_TEST(test_esp32_program_page_refuses_the_programs_that_cross_a_boundary);
    RUN_TEST(test_page_refusal_matches_the_model_for_every_span_of_the_device);
    RUN_TEST(test_refused_page_crossing_changes_nothing);
    RUN_TEST(test_page_refusal_comes_after_the_range_and_alignment_checks);
    RUN_TEST(test_page_limits_programs_only);
    RUN_TEST(test_generic_and_board_profiles_keep_the_pre_program_erase_off);
    RUN_TEST(test_image_refuses_a_device_with_a_pre_program_erase);
    RUN_TEST(test_device_creation_checks_the_program_page_against_the_geometry);
    RUN_TEST(test_image_refuses_a_device_with_an_endurance_or_a_program_page);
    RUN_TEST(test_board_profile_accepts_a_torn_erase_and_a_torn_program);
    RUN_TEST(test_nrf52_sector_asks_for_a_choice_after_10000_erases);
    RUN_TEST(test_esp32_profile_asks_for_a_choice_after_100000_erases);
    RUN_TEST(test_device_reports_the_program_page_of_its_profile);
    return UNITY_END();
}
