/* scan_cli_diagnose has no test: its only failure path is a write error on standard error, which
 * the tests do not produce. Each other function has a test for each of its documented results. */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <scan/target.h>
#include <unity.h>

#include "input_generator.h"
#include "scan_cli.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_parse_uint64_reads_decimal_octal_and_hexadecimal(void)
{
    uint64_t decimal = 0U;
    uint64_t octal = 0U;
    uint64_t hexadecimal = 0U;
    uint64_t largest = 0U;

    TEST_ASSERT_TRUE(scan_cli_parse_uint64("42", &decimal));
    TEST_ASSERT_TRUE(scan_cli_parse_uint64("052", &octal));
    TEST_ASSERT_TRUE(scan_cli_parse_uint64("0x20261018", &hexadecimal));
    TEST_ASSERT_TRUE(scan_cli_parse_uint64("18446744073709551615", &largest));
    TEST_ASSERT_EQUAL_UINT64(42U, decimal);
    TEST_ASSERT_EQUAL_UINT64(42U, octal);
    TEST_ASSERT_EQUAL_UINT64(539365400U, hexadecimal);
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, largest);
}

/* Every refused text leaves the output unchanged. */
static void assert_refused(const char *text)
{
    uint64_t value = 7U;
    TEST_ASSERT_FALSE_MESSAGE(scan_cli_parse_uint64(text, &value), text);
    TEST_ASSERT_EQUAL_UINT64(7U, value);
}

static void test_parse_uint64_refuses_a_sign_and_leading_white_space(void)
{
    assert_refused("-1");
    assert_refused("+42");
    assert_refused(" 42");
    assert_refused("\t42");
}

static void test_parse_uint64_refuses_empty_trailing_and_overflowing_text(void)
{
    assert_refused("");
    assert_refused("42x");
    assert_refused("42 ");
    assert_refused("0x");
    assert_refused("18446744073709551616");
}

static void test_find_target_returns_each_scan_target_by_its_name(void)
{
    static const char *const names[] = {
        "littlefs", "littlefs_in_place", "littlefs_cross_pair", "flashdb", "spiffs", "spiffs_check",
        "flashkv",  "zephyr_nvs",        "zephyr_settings",     "zms",     "levelx"};

    for (size_t index = 0U; index < sizeof(names) / sizeof(names[0]); ++index) {
        const struct scan_target *target = scan_cli_find_target(names[index]);
        TEST_ASSERT_NOT_NULL_MESSAGE(target, names[index]);
        // cppcheck-suppress nullPointerRedundantCheck
        TEST_ASSERT_EQUAL_STRING(names[index], target->name);
    }
    TEST_ASSERT_NULL(scan_cli_find_target("LittleFS"));
    TEST_ASSERT_NULL(scan_cli_find_target(""));
}

static void test_find_geometry_returns_each_named_geometry(void)
{
    const struct fsim_geometry *small = scan_cli_find_geometry("8x256-prog16");
    const struct fsim_geometry *large = scan_cli_find_geometry("16x4096-prog1");

    TEST_ASSERT_NOT_NULL(small);
    TEST_ASSERT_NOT_NULL(large);
    TEST_ASSERT_EQUAL_UINT(256U, small->sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT(8U, small->sector_count);
    TEST_ASSERT_EQUAL_UINT(16U, small->read_unit_bytes);
    TEST_ASSERT_EQUAL_UINT(16U, small->program_unit_bytes);
    // cppcheck-suppress nullPointerRedundantCheck
    TEST_ASSERT_EQUAL_UINT(4096U, large->sector_size_bytes);
    // cppcheck-suppress nullPointerRedundantCheck
    TEST_ASSERT_EQUAL_UINT(16U, large->sector_count);
    // cppcheck-suppress nullPointerRedundantCheck
    TEST_ASSERT_EQUAL_UINT(1U, large->read_unit_bytes);
    // cppcheck-suppress nullPointerRedundantCheck
    TEST_ASSERT_EQUAL_UINT(1U, large->program_unit_bytes);
    TEST_ASSERT_NULL(scan_cli_find_geometry("8x256"));
}

/* The geometries of the two STM32F407 boards: 4 sectors of 16,384 bytes and 7 sectors of 131,072
 * bytes, with read and program units of one byte. A name with another unit, without its unit, or
 * with a trailing space is unknown. */
static void test_find_geometry_returns_the_stm32f407_board_geometries(void)
{
    static const char *const other_names[] = {"4x16384", "4x16384-prog4", "7x131072-prog4",
                                              "7x131072-prog1 "};
    const struct fsim_geometry *small = scan_cli_find_geometry("4x16384-prog1");
    const struct fsim_geometry *large = scan_cli_find_geometry("7x131072-prog1");

    TEST_ASSERT_NOT_NULL(small);
    TEST_ASSERT_NOT_NULL(large);
    TEST_ASSERT_EQUAL_UINT(16384U, small->sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT(4U, small->sector_count);
    TEST_ASSERT_EQUAL_UINT(1U, small->read_unit_bytes);
    TEST_ASSERT_EQUAL_UINT(1U, small->program_unit_bytes);
    // cppcheck-suppress nullPointerRedundantCheck
    TEST_ASSERT_EQUAL_UINT(131072U, large->sector_size_bytes);
    // cppcheck-suppress nullPointerRedundantCheck
    TEST_ASSERT_EQUAL_UINT(7U, large->sector_count);
    // cppcheck-suppress nullPointerRedundantCheck
    TEST_ASSERT_EQUAL_UINT(1U, large->read_unit_bytes);
    // cppcheck-suppress nullPointerRedundantCheck
    TEST_ASSERT_EQUAL_UINT(1U, large->program_unit_bytes);
    for (size_t index = 0U; index < sizeof(other_names) / sizeof(other_names[0]); ++index) {
        TEST_ASSERT_NULL_MESSAGE(scan_cli_find_geometry(other_names[index]), other_names[index]);
    }
}

/* The geometry of the nRF52840 flash in the fault model: 16 sectors of 4096 bytes, read one byte at
 * a time and programmed one 4-byte word at a time. A name with another program unit, without its
 * unit, or with a trailing space is unknown. */
static void test_find_geometry_returns_the_nrf52840_word_geometry(void)
{
    static const char *const other_names[] = {"16x4096", "16x4096-prog8", "16x4096-prog4 "};
    const struct fsim_geometry *word = scan_cli_find_geometry("16x4096-prog4");

    TEST_ASSERT_NOT_NULL(word);
    // cppcheck-suppress nullPointerRedundantCheck
    TEST_ASSERT_EQUAL_UINT(4096U, word->sector_size_bytes);
    // cppcheck-suppress nullPointerRedundantCheck
    TEST_ASSERT_EQUAL_UINT(16U, word->sector_count);
    // cppcheck-suppress nullPointerRedundantCheck
    TEST_ASSERT_EQUAL_UINT(1U, word->read_unit_bytes);
    // cppcheck-suppress nullPointerRedundantCheck
    TEST_ASSERT_EQUAL_UINT(4U, word->program_unit_bytes);
    for (size_t index = 0U; index < sizeof(other_names) / sizeof(other_names[0]); ++index) {
        TEST_ASSERT_NULL_MESSAGE(scan_cli_find_geometry(other_names[index]), other_names[index]);
    }
}

/* The profile of a geometry name is the generic profile: no program page and no endurance. */
static void test_device_spec_of_a_geometry_name_has_the_generic_profile(void)
{
    struct scan_cli_device_spec spec = {0};

    TEST_ASSERT_TRUE(scan_cli_find_device_spec("8x256-prog16", &spec));
    TEST_ASSERT_EQUAL_UINT(256U, spec.geometry.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT(8U, spec.geometry.sector_count);
    TEST_ASSERT_EQUAL_UINT(16U, spec.geometry.read_unit_bytes);
    TEST_ASSERT_EQUAL_UINT(16U, spec.geometry.program_unit_bytes);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, spec.profile.erased_value);
    TEST_ASSERT_EQUAL_UINT(0U, spec.profile.program_page_bytes);
    TEST_ASSERT_EQUAL_UINT64(0U, spec.profile.endurance_erases);
    TEST_ASSERT_TRUE(spec.profile.program_bytes == fsim_profile_generic_nor.program_bytes);
    TEST_ASSERT_TRUE(spec.profile.erase_bytes == fsim_profile_generic_nor.erase_bytes);
    TEST_ASSERT_TRUE(scan_cli_find_device_spec("16x4096-prog1", &spec));
    TEST_ASSERT_EQUAL_UINT(4096U, spec.geometry.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT(16U, spec.geometry.sector_count);
}

/* The ESP32 and nRF52 board names give the geometry and the profile of the board, and the scan
 * tools, which build their devices with the generic profile, do not take them as geometry names. */
static void test_device_spec_of_a_board_name_has_the_board_geometry_and_profile(void)
{
    struct scan_cli_device_spec spec = {0};

    TEST_ASSERT_TRUE(scan_cli_find_device_spec("esp32-spi-nor", &spec));
    TEST_ASSERT_EQUAL_UINT(4096U, spec.geometry.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT(1024U, spec.geometry.sector_count);
    TEST_ASSERT_EQUAL_UINT(1U, spec.geometry.read_unit_bytes);
    TEST_ASSERT_EQUAL_UINT(1U, spec.geometry.program_unit_bytes);
    TEST_ASSERT_EQUAL_UINT(256U, spec.profile.program_page_bytes);
    TEST_ASSERT_EQUAL_UINT64(100000U, spec.profile.endurance_erases);
    TEST_ASSERT_TRUE(scan_cli_find_device_spec("nrf52-flash", &spec));
    TEST_ASSERT_EQUAL_UINT(4096U, spec.geometry.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT(256U, spec.geometry.sector_count);
    TEST_ASSERT_EQUAL_UINT(1U, spec.geometry.read_unit_bytes);
    TEST_ASSERT_EQUAL_UINT(4U, spec.geometry.program_unit_bytes);
    TEST_ASSERT_EQUAL_UINT(0U, spec.profile.program_page_bytes);
    TEST_ASSERT_EQUAL_UINT64(10000U, spec.profile.endurance_erases);
    TEST_ASSERT_NULL(scan_cli_find_geometry("esp32-spi-nor"));
    TEST_ASSERT_NULL(scan_cli_find_geometry("nrf52-flash"));
}

/* The two STM32F407 board names give the geometry and the profile of the board, and are not
 * geometry names: the scan tools take the board geometries as 4x16384-prog1 and 7x131072-prog1. */
static void test_device_spec_of_an_stm32f407_board_name_has_the_board_geometry_and_profile(void)
{
    struct scan_cli_device_spec spec = {0};

    TEST_ASSERT_TRUE(scan_cli_find_device_spec("stm32f407-16k-sectors", &spec));
    TEST_ASSERT_EQUAL_UINT(16384U, spec.geometry.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT(4U, spec.geometry.sector_count);
    TEST_ASSERT_EQUAL_UINT(1U, spec.geometry.read_unit_bytes);
    TEST_ASSERT_EQUAL_UINT(1U, spec.geometry.program_unit_bytes);
    TEST_ASSERT_EQUAL_UINT(0U, spec.profile.program_page_bytes);
    TEST_ASSERT_EQUAL_UINT64(10000U, spec.profile.endurance_erases);
    TEST_ASSERT_TRUE(scan_cli_find_device_spec("stm32f407-128k-sectors", &spec));
    TEST_ASSERT_EQUAL_UINT(131072U, spec.geometry.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT(7U, spec.geometry.sector_count);
    TEST_ASSERT_EQUAL_UINT(1U, spec.geometry.read_unit_bytes);
    TEST_ASSERT_EQUAL_UINT(1U, spec.geometry.program_unit_bytes);
    TEST_ASSERT_EQUAL_UINT(0U, spec.profile.program_page_bytes);
    TEST_ASSERT_EQUAL_UINT64(10000U, spec.profile.endurance_erases);
    TEST_ASSERT_NULL(scan_cli_find_geometry("stm32f407-16k-sectors"));
    TEST_ASSERT_NULL(scan_cli_find_geometry("stm32f407-128k-sectors"));
}

static void test_device_spec_refuses_an_unknown_name_and_leaves_the_output(void)
{
    static const char *const names[] = {"", "esp32", "nrf52-flash ", "8x256", "ESP32-SPI-NOR"};
    struct scan_cli_device_spec spec = {0};

    spec.geometry.sector_count = 77U;
    spec.profile.endurance_erases = 55U;
    for (size_t index = 0U; index < sizeof(names) / sizeof(names[0]); ++index) {
        TEST_ASSERT_FALSE_MESSAGE(scan_cli_find_device_spec(names[index], &spec), names[index]);
        TEST_ASSERT_EQUAL_UINT_MESSAGE(77U, spec.geometry.sector_count, names[index]);
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(55U, spec.profile.endurance_erases, names[index]);
    }
}

static void test_parse_uint32_accepts_values_up_to_the_largest_uint32(void)
{
    uint32_t value = 0U;

    TEST_ASSERT_TRUE(scan_cli_parse_uint32("4294967295", &value));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, value);
    TEST_ASSERT_TRUE(scan_cli_parse_uint32("0x10", &value));
    TEST_ASSERT_EQUAL_UINT32(16U, value);
}

static void test_parse_uint32_refuses_values_above_the_range_and_leaves_the_output(void)
{
    uint32_t value = 7U;

    TEST_ASSERT_FALSE(scan_cli_parse_uint32("4294967296", &value));
    TEST_ASSERT_FALSE(scan_cli_parse_uint32("-1", &value));
    TEST_ASSERT_FALSE(scan_cli_parse_uint32("", &value));
    TEST_ASSERT_EQUAL_UINT32(7U, value);
}

static void test_parse_switch_reads_on_as_enabled(void)
{
    bool enabled = false;

    TEST_ASSERT_TRUE(scan_cli_parse_switch("on", &enabled));
    TEST_ASSERT_TRUE(enabled);
}

static void test_parse_switch_reads_off_as_disabled(void)
{
    bool enabled = true;

    TEST_ASSERT_TRUE(scan_cli_parse_switch("off", &enabled));
    TEST_ASSERT_FALSE(enabled);
}

/* Every other spelling is refused and leaves the output unchanged. */
static void assert_switch_refused(const char *text)
{
    bool enabled = true;

    TEST_ASSERT_FALSE_MESSAGE(scan_cli_parse_switch(text, &enabled), text);
    TEST_ASSERT_TRUE(enabled);
}

static void test_parse_switch_refuses_other_spellings(void)
{
    assert_switch_refused("ON");
    assert_switch_refused("true");
    assert_switch_refused("");
}

static void test_choice_argument_reads_a_comma_separated_sequence(void)
{
    const uint32_t expected[4] = {0U, 2U, 0U, 1U};
    uint32_t *values = NULL;
    size_t count = 0U;

    TEST_ASSERT_TRUE(scan_cli_parse_choice_argument("0,2,0,1", &values, &count));
    TEST_ASSERT_EQUAL_UINT(4U, count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, values, 4U);
    free(values);
}

static void test_choice_argument_reads_the_empty_sequence_as_no_values(void)
{
    uint32_t *values = NULL;
    size_t count = 9U;

    TEST_ASSERT_TRUE(scan_cli_parse_choice_argument("", &values, &count));
    TEST_ASSERT_NULL(values);
    TEST_ASSERT_EQUAL_UINT(0U, count);
}

static void test_choice_argument_refuses_malformed_sequences(void)
{
    static const char *const malformed[] = {"1,,2", "1,", ",1", "-1", "4294967296", "1 2", "1x"};
    uint32_t *values = NULL;
    size_t count = 0U;

    for (size_t index = 0U; index < sizeof(malformed) / sizeof(malformed[0]); ++index) {
        TEST_ASSERT_FALSE_MESSAGE(scan_cli_parse_choice_argument(malformed[index], &values, &count),
                                  malformed[index]);
        TEST_ASSERT_NULL(values);
        TEST_ASSERT_EQUAL_UINT(0U, count);
    }
}

static void test_choice_argument_reads_a_file_named_after_the_at_sign(void)
{
    static const char path[] = "scan-cli-choices-test.txt";
    const uint32_t expected[3] = {3U, 1U, 4U};
    char argument[sizeof(path) + 1U] = {0};
    uint32_t *values = NULL;
    size_t count = 0U;
    FILE *file = fopen(path, "wb");

    TEST_ASSERT_NOT_NULL(file);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_UINT(7U, fwrite("3,1,4\r\n", 1U, 7U, file));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(file));
    argument[0] = '@';
    memcpy(&argument[1], path, sizeof(path));
    TEST_ASSERT_TRUE(scan_cli_parse_choice_argument(argument, &values, &count));
    TEST_ASSERT_EQUAL_UINT(3U, count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, values, 3U);
    free(values);
    TEST_ASSERT_EQUAL_INT(0, remove(path));
}

static void test_choice_argument_refuses_a_missing_file(void)
{
    uint32_t *values = NULL;
    size_t count = 9U;

    TEST_ASSERT_FALSE(
        scan_cli_parse_choice_argument("@scan-cli-no-such-file.txt", &values, &count));
    TEST_ASSERT_NULL(values);
    TEST_ASSERT_EQUAL_UINT(0U, count);
}

/* Writes `text` to the file at `path`. The caller removes the file. */
static void write_text_file(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL_MESSAGE(file, "the test file cannot be written");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_UINT(strlen(text), fwrite(text, 1U, strlen(text), file));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(file));
}

static void test_parse_uint64_reads_zero_and_the_largest_hexadecimal_value(void)
{
    uint64_t value = 7U;

    TEST_ASSERT_TRUE(scan_cli_parse_uint64("0", &value));
    TEST_ASSERT_EQUAL_UINT64(0U, value);
    TEST_ASSERT_TRUE(scan_cli_parse_uint64("0xFFFFFFFFFFFFFFFF", &value));
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, value);
    assert_refused("0x10000000000000000");
}

static void test_parse_uint64_refuses_a_digit_outside_the_octal_base(void)
{
    assert_refused("08");
    assert_refused("0129");
}

static void test_parse_uint32_accepts_zero(void)
{
    uint32_t value = 7U;

    TEST_ASSERT_TRUE(scan_cli_parse_uint32("0", &value));
    TEST_ASSERT_EQUAL_UINT32(0U, value);
}

static void test_choice_argument_reads_one_value_and_the_largest_value(void)
{
    uint32_t *values = NULL;
    size_t count = 0U;

    TEST_ASSERT_TRUE(scan_cli_parse_choice_argument("0", &values, &count));
    TEST_ASSERT_EQUAL_UINT(1U, count);
    TEST_ASSERT_EQUAL_UINT32(0U, values[0]);
    free(values);
    values = NULL;
    TEST_ASSERT_TRUE(scan_cli_parse_choice_argument("4294967295", &values, &count));
    TEST_ASSERT_EQUAL_UINT(1U, count);
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, values[0]);
    free(values);
}

/* A sign and a white space before a value are refused, as the 64-bit parser refuses them. */
static void test_choice_argument_refuses_a_sign_and_leading_white_space(void)
{
    static const char *const refused[] = {"+1", " 1", "\t1", "1,+2", "1, 2"};
    uint32_t *values = NULL;
    size_t count = 9U;

    for (size_t index = 0U; index < sizeof(refused) / sizeof(refused[0]); ++index) {
        TEST_ASSERT_FALSE_MESSAGE(scan_cli_parse_choice_argument(refused[index], &values, &count),
                                  refused[index]);
        TEST_ASSERT_NULL(values);
        TEST_ASSERT_EQUAL_UINT(0U, count);
    }
}

static void test_choice_argument_refuses_an_at_sign_without_a_path(void)
{
    uint32_t *values = NULL;
    size_t count = 9U;

    TEST_ASSERT_FALSE(scan_cli_parse_choice_argument("@", &values, &count));
    TEST_ASSERT_NULL(values);
    TEST_ASSERT_EQUAL_UINT(0U, count);
}

static void test_choice_argument_reads_an_empty_file_as_the_empty_sequence(void)
{
    static const char path[] = "scan-cli-empty-choices-test.txt";
    char argument[sizeof(path) + 1U] = {0};
    uint32_t *values = NULL;
    size_t count = 9U;

    write_text_file(path, "");
    argument[0] = '@';
    memcpy(&argument[1], path, sizeof(path));
    TEST_ASSERT_TRUE(scan_cli_parse_choice_argument(argument, &values, &count));
    TEST_ASSERT_NULL(values);
    TEST_ASSERT_EQUAL_UINT(0U, count);
    TEST_ASSERT_EQUAL_INT(0, remove(path));
}

static void test_choice_argument_refuses_a_file_with_malformed_content(void)
{
    static const char path[] = "scan-cli-malformed-choices-test.txt";
    char argument[sizeof(path) + 1U] = {0};
    uint32_t *values = NULL;
    size_t count = 9U;

    write_text_file(path, "1,,2\n");
    argument[0] = '@';
    memcpy(&argument[1], path, sizeof(path));
    TEST_ASSERT_FALSE(scan_cli_parse_choice_argument(argument, &values, &count));
    TEST_ASSERT_NULL(values);
    TEST_ASSERT_EQUAL_UINT(0U, count);
    TEST_ASSERT_EQUAL_INT(0, remove(path));
}

/* Generated tests draw this many cases per seed, and this many values per choice sequence. */
#define GENERATED_SEED_COUNT     3U
#define GENERATED_CASES_PER_SEED 200U
#define GENERATED_MAX_CHOICES    4U
#define GENERATED_TEXT_BYTES     48U

/* Fails the test with the seed and the case index of a generated case that breaks its rule. */
static void fail_generated_case(uint64_t seed, size_t case_index)
{
    char message[64];
    (void)snprintf(message, sizeof(message), "seed %llu, case %zu", (unsigned long long)seed,
                   case_index);
    TEST_FAIL_MESSAGE(message);
}

/* Draws a value of a random width: a full 64-bit value shifted right by a random amount. */
static uint64_t draw_magnitude(struct input_generator *generator)
{
    return input_generator_next(generator) >> input_generator_below(generator, 64U);
}

/* Draws a 32-bit choice value: zero, one, the largest value, or a random magnitude. */
static uint32_t draw_choice_value(struct input_generator *generator)
{
    switch (input_generator_below(generator, 4U)) {
    case 0U:
        return 0U;
    case 1U:
        return 1U;
    case 2U:
        return UINT32_MAX;
    default:
        return (uint32_t)draw_magnitude(generator);
    }
}

/* Parses `text` as a 64-bit value and fails the case unless it reads back as `expected`. */
static void expect_reads_back(uint64_t seed, size_t case_index, const char *text, uint64_t expected)
{
    uint64_t parsed = 0U;
    if (!scan_cli_parse_uint64(text, &parsed) || parsed != expected) {
        fail_generated_case(seed, case_index);
    }
}

/* Reads one generated value back from its decimal, octal and hexadecimal text, and checks the
 * 32-bit parser against the 32-bit range. Returns true when the value fits in 32 bits. */
static bool check_generated_value(uint64_t seed, size_t case_index, uint64_t value)
{
    char text[GENERATED_TEXT_BYTES];
    const bool fits = value <= UINT32_MAX;
    uint32_t narrow = 7U;

    (void)snprintf(text, sizeof(text), "%" PRIu64, value);
    expect_reads_back(seed, case_index, text, value);
    (void)snprintf(text, sizeof(text), "0%" PRIo64, value);
    expect_reads_back(seed, case_index, text, value);
    (void)snprintf(text, sizeof(text), "0x%" PRIx64, value);
    expect_reads_back(seed, case_index, text, value);
    (void)snprintf(text, sizeof(text), "%" PRIu64, value);
    if (scan_cli_parse_uint32(text, &narrow) != fits || (fits && narrow != (uint32_t)value) ||
        (!fits && narrow != 7U)) {
        fail_generated_case(seed, case_index);
    }
    return fits;
}

/* Reads generated values from three fixed seeds in each base. The text comes from printf, which the
 * parsers do not use. The draws reach a value that fits in 32 bits and one that does not. */
static void test_parsers_read_generated_values_in_each_base(void)
{
    const uint64_t seeds[GENERATED_SEED_COUNT] = {UINT64_C(0x20261018), UINT64_C(0),
                                                  UINT64_C(0xFFFFFFFFFFFFFFFF)};
    bool reached_32_bit = false;
    bool reached_wider = false;
    for (size_t seed_index = 0U; seed_index < GENERATED_SEED_COUNT; ++seed_index) {
        struct input_generator generator = {seeds[seed_index]};
        for (size_t case_index = 0U; case_index < GENERATED_CASES_PER_SEED; ++case_index) {
            if (check_generated_value(seeds[seed_index], case_index, draw_magnitude(&generator))) {
                reached_32_bit = true;
            } else {
                reached_wider = true;
            }
        }
    }
    TEST_ASSERT_TRUE(reached_32_bit);
    TEST_ASSERT_TRUE(reached_wider);
}

/* Writes `values` as comma-separated decimal text into `text`. */
static void format_sequence(const uint32_t *values, size_t count, char *text)
{
    size_t length = 0U;
    for (size_t index = 0U; index < count; ++index) {
        const int written = snprintf(&text[length], GENERATED_TEXT_BYTES - length, "%s%" PRIu32,
                                     index == 0U ? "" : ",", values[index]);
        if (written < 0 || (size_t)written >= GENERATED_TEXT_BYTES - length) {
            TEST_FAIL_MESSAGE("the generated choice text does not fit its buffer");
        }
        length += (size_t)written;
    }
}

/* Reads back the text of a generated choice sequence, and fails the case unless every value
 * matches. */
static void check_generated_sequence(uint64_t seed, size_t case_index, const uint32_t *values,
                                     size_t count)
{
    char text[GENERATED_TEXT_BYTES] = {0};
    uint32_t *parsed = NULL;
    size_t parsed_count = 0U;
    format_sequence(values, count, text);
    bool same =
        scan_cli_parse_choice_argument(text, &parsed, &parsed_count) && parsed_count == count;
    for (size_t index = 0U; same && index < count; ++index) {
        same = parsed[index] == values[index];
    }
    free(parsed);
    if (!same) {
        fail_generated_case(seed, case_index);
    }
}

/* Reads generated choice sequences of one to four values from three fixed seeds. The draws reach
 * the values zero and UINT32_MAX. */
static void test_choice_argument_reads_generated_sequences(void)
{
    const uint64_t seeds[GENERATED_SEED_COUNT] = {UINT64_C(0x20261018), UINT64_C(0),
                                                  UINT64_C(0xFFFFFFFFFFFFFFFF)};
    bool reached_zero = false;
    bool reached_largest = false;
    for (size_t seed_index = 0U; seed_index < GENERATED_SEED_COUNT; ++seed_index) {
        struct input_generator generator = {seeds[seed_index]};
        for (size_t case_index = 0U; case_index < GENERATED_CASES_PER_SEED; ++case_index) {
            uint32_t values[GENERATED_MAX_CHOICES] = {0U};
            const size_t count =
                1U + (size_t)input_generator_below(&generator, GENERATED_MAX_CHOICES);
            for (size_t index = 0U; index < count; ++index) {
                values[index] = draw_choice_value(&generator);
                reached_zero = reached_zero || values[index] == 0U;
                reached_largest = reached_largest || values[index] == UINT32_MAX;
            }
            check_generated_sequence(seeds[seed_index], case_index, values, count);
        }
    }
    TEST_ASSERT_TRUE(reached_zero);
    TEST_ASSERT_TRUE(reached_largest);
}

/* Absent option words leave the three options off. */
static void test_absent_option_words_leave_both_options_off(void)
{
    char *no_options[] = {"tool", "a", "b", "c", "d"};
    bool retry = true;
    bool preload = true;
    bool units = true;

    TEST_ASSERT_TRUE(scan_cli_parse_options(5, 5, no_options, &retry, &preload, &units));
    TEST_ASSERT_FALSE(retry);
    TEST_ASSERT_FALSE(preload);
    TEST_ASSERT_FALSE(units);
}

/* The options that a set of option words gives. */
struct option_words {
    bool retry;
    bool preload;
    bool units;
};

/* Parses the `argc` words of `argv` from index 5 and checks the options they give. Each output
 * starts at the opposite of its expected value, so the call must write it. */
static void expect_option_words(int argc, char **argv, struct option_words expected)
{
    bool retry = !expected.retry;
    bool preload = !expected.preload;
    bool units = !expected.units;
    TEST_ASSERT_TRUE(scan_cli_parse_options(5, argc, argv, &retry, &preload, &units));
    TEST_ASSERT_EQUAL_INT(expected.retry, retry);
    TEST_ASSERT_EQUAL_INT(expected.preload, preload);
    TEST_ASSERT_EQUAL_INT(expected.units, units);
}

/* The word retry turns on the retry alone. */
static void test_retry_option_word_turns_on_the_retry_alone(void)
{
    char *retry_word[] = {"tool", "a", "b", "c", "d", "retry"};
    expect_option_words(6, retry_word, (struct option_words){true, false, false});
}

/* The word preload turns on the preload alone. */
static void test_preload_option_word_turns_on_the_preload_alone(void)
{
    char *preload_word[] = {"tool", "a", "b", "c", "d", "preload"};
    expect_option_words(6, preload_word, (struct option_words){false, true, false});
}

/* The word units turns on the chosen completed units alone. */
static void test_units_option_word_turns_on_the_units_alone(void)
{
    char *units_word[] = {"tool", "a", "b", "c", "d", "units"};
    expect_option_words(6, units_word, (struct option_words){false, false, true});
}

/* The two words turn on both options, in either order. */
static void test_both_option_words_turn_on_both_options_in_either_order(void)
{
    char *both_words[] = {"tool", "a", "b", "c", "d", "preload", "retry"};
    char *reversed_words[] = {"tool", "a", "b", "c", "d", "retry", "preload"};
    expect_option_words(7, both_words, (struct option_words){true, true, false});
    expect_option_words(7, reversed_words, (struct option_words){true, true, false});
}

/* The three words turn on the three options, with units first, in the middle and last. */
static void test_three_option_words_turn_on_the_three_options_in_any_order(void)
{
    char *units_first[] = {"tool", "a", "b", "c", "d", "units", "retry", "preload"};
    char *units_middle[] = {"tool", "a", "b", "c", "d", "preload", "units", "retry"};
    char *units_last[] = {"tool", "a", "b", "c", "d", "retry", "preload", "units"};
    expect_option_words(8, units_first, (struct option_words){true, true, true});
    expect_option_words(8, units_middle, (struct option_words){true, true, true});
    expect_option_words(8, units_last, (struct option_words){true, true, true});
}

/* A tool that does not take the word units passes no output for it, and refuses the word; the
 * outputs keep their values. */
static void test_units_word_is_refused_by_a_tool_without_its_output(void)
{
    char *units_word[] = {"tool", "a", "b", "c", "d", "retry", "units"};
    bool retry = false;
    bool preload = true;

    TEST_ASSERT_FALSE(scan_cli_parse_options(5, 7, units_word, &retry, &preload, NULL));
    TEST_ASSERT_FALSE(retry);
    TEST_ASSERT_TRUE(preload);
}

/* A tool that does not take the word units still reads the other words. */
static void test_tool_without_the_units_output_reads_the_other_words(void)
{
    char *retry_word[] = {"tool", "a", "b", "c", "d", "retry"};
    bool retry = false;
    bool preload = true;

    TEST_ASSERT_TRUE(scan_cli_parse_options(5, 6, retry_word, &retry, &preload, NULL));
    TEST_ASSERT_TRUE(retry);
    TEST_ASSERT_FALSE(preload);
}

/* A repeated word and a word in another case are refused, and the outputs keep the values they had
 * before the call. */
static void test_repeated_or_unknown_option_words_are_refused_and_leave_outputs(void)
{
    char *repeated_word[] = {"tool", "a", "b", "c", "d", "retry", "retry"};
    char *other_case[] = {"tool", "a", "b", "c", "d", "Retry"};
    bool retry = true;
    bool preload = true;
    bool units = true;

    TEST_ASSERT_FALSE(scan_cli_parse_options(5, 7, repeated_word, &retry, &preload, &units));
    TEST_ASSERT_FALSE(scan_cli_parse_options(5, 6, other_case, &retry, &preload, &units));
    TEST_ASSERT_TRUE(retry);
    TEST_ASSERT_TRUE(preload);
    TEST_ASSERT_TRUE(units);
}

/* An empty word is refused, and the outputs keep the values they had before the call. */
static void test_empty_option_word_is_refused_and_leaves_outputs(void)
{
    char *empty_word[] = {"tool", "a", "b", "c", "d", ""};
    bool retry = false;
    bool preload = true;
    bool units = true;

    TEST_ASSERT_FALSE(scan_cli_parse_options(5, 6, empty_word, &retry, &preload, &units));
    TEST_ASSERT_FALSE(retry);
    TEST_ASSERT_TRUE(preload);
    TEST_ASSERT_TRUE(units);
}

/* A repeated word units is refused, and the outputs keep their values. */
static void test_repeated_units_word_is_refused_and_leaves_outputs(void)
{
    char *repeated_units[] = {"tool", "a", "b", "c", "d", "units", "units"};
    bool retry = true;
    bool preload = false;
    bool units = false;

    TEST_ASSERT_FALSE(scan_cli_parse_options(5, 7, repeated_units, &retry, &preload, &units));
    TEST_ASSERT_TRUE(retry);
    TEST_ASSERT_FALSE(preload);
    TEST_ASSERT_FALSE(units);
}

/* The options and the trace path that a set of words gives. */
struct traced_words {
    bool retry;
    bool preload;
    const char *trace_path;
};

/* Parses the words of `argv` from index 5 with the traced parser and checks the options and the
 * trace path they give. Each output starts at the opposite of its expected value, so the call must
 * write it. */
static void expect_traced_words(int argc, char **argv, struct traced_words expected)
{
    bool retry = !expected.retry;
    bool preload = !expected.preload;
    const char *trace_path = expected.trace_path == NULL ? "unset" : NULL;
    TEST_ASSERT_TRUE(scan_cli_parse_traced_options(5, argc, argv, &retry, &preload, &trace_path));
    TEST_ASSERT_EQUAL_INT(expected.retry, retry);
    TEST_ASSERT_EQUAL_INT(expected.preload, preload);
    TEST_ASSERT_EQUAL_STRING(expected.trace_path, trace_path);
}

/* No word leaves the options off and the trace path unset. */
static void test_traced_options_without_words_leave_everything_off(void)
{
    char *no_words[] = {"tool", "a", "b", "c", "d"};
    expect_traced_words(5, no_words, (struct traced_words){false, false, NULL});
}

/* The word trace takes the next word as the path of the trace file. */
static void test_trace_word_takes_the_next_word_as_the_trace_path(void)
{
    char *trace_word[] = {"tool", "a", "b", "c", "d", "trace", "case-trace.jsonl"};
    expect_traced_words(7, trace_word, (struct traced_words){false, false, "case-trace.jsonl"});
}

/* The trace pair and the two option words come in any order. */
static void test_trace_pair_and_option_words_come_in_any_order(void)
{
    char *trace_first[] = {"tool", "a", "b", "c", "d", "trace", "t.jsonl", "retry", "preload"};
    char *trace_middle[] = {"tool", "a", "b", "c", "d", "preload", "trace", "t.jsonl", "retry"};
    char *trace_last[] = {"tool", "a", "b", "c", "d", "retry", "preload", "trace", "t.jsonl"};
    expect_traced_words(9, trace_first, (struct traced_words){true, true, "t.jsonl"});
    expect_traced_words(9, trace_middle, (struct traced_words){true, true, "t.jsonl"});
    expect_traced_words(9, trace_last, (struct traced_words){true, true, "t.jsonl"});
}

/* The word after trace is its path, whatever it says: here an option word. */
static void test_word_after_trace_is_its_path_even_when_it_is_an_option_word(void)
{
    char *retry_path[] = {"tool", "a", "b", "c", "d", "trace", "retry"};
    expect_traced_words(7, retry_path, (struct traced_words){false, false, "retry"});
}

/* A trace word with no path, a repeated trace word, an empty path, the word units and an unknown
 * word are refused, and the outputs keep the values they had before the call. */
static void test_traced_options_refuse_bad_words_and_leave_outputs(void)
{
    char *no_path[] = {"tool", "a", "b", "c", "d", "retry", "trace"};
    char *repeated[] = {"tool", "a", "b", "c", "d", "trace", "x", "trace", "y"};
    char *empty_path[] = {"tool", "a", "b", "c", "d", "trace", ""};
    char *units_word[] = {"tool", "a", "b", "c", "d", "units"};
    char *unknown[] = {"tool", "a", "b", "c", "d", "tracing"};
    char **const refused[] = {no_path, repeated, empty_path, units_word, unknown};
    const int refused_argc[] = {7, 9, 7, 6, 6};

    for (size_t index = 0U; index < sizeof(refused) / sizeof(refused[0]); ++index) {
        bool retry = true;
        bool preload = false;
        const char *trace_path = "before";
        TEST_ASSERT_FALSE(scan_cli_parse_traced_options(5, refused_argc[index], refused[index],
                                                        &retry, &preload, &trace_path));
        TEST_ASSERT_TRUE(retry);
        TEST_ASSERT_FALSE(preload);
        TEST_ASSERT_EQUAL_STRING("before", trace_path);
    }
}

/* The parser that has no trace output refuses the word trace, as it refuses units. */
static void test_options_without_a_trace_output_refuse_the_trace_word(void)
{
    char *trace_word[] = {"tool", "a", "b", "c", "d", "trace", "t.jsonl"};
    bool retry = true;
    bool preload = true;
    bool units = true;

    TEST_ASSERT_FALSE(scan_cli_parse_options(5, 7, trace_word, &retry, &preload, &units));
    TEST_ASSERT_TRUE(retry);
    TEST_ASSERT_TRUE(preload);
    TEST_ASSERT_TRUE(units);
}

/* The campaign words set the pre-programming output from the word pre-programming-nor, and leave
 * retry and preload to their own words. */
static void test_campaign_word_sets_the_pre_programming_output(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "pre-programming-nor"};
    bool retry = true;
    bool preload = true;
    bool pre_programming = false;

    TEST_ASSERT_TRUE(
        scan_cli_parse_campaign_options(5, 6, words, &retry, &preload, &pre_programming));
    TEST_ASSERT_FALSE(retry);
    TEST_ASSERT_FALSE(preload);
    TEST_ASSERT_TRUE(pre_programming);
}

/* Without the word, the pre-programming output is written as false. */
static void test_campaign_options_without_the_word_write_false(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "preload"};
    bool retry = true;
    bool preload = false;
    bool pre_programming = true;

    TEST_ASSERT_TRUE(
        scan_cli_parse_campaign_options(5, 6, words, &retry, &preload, &pre_programming));
    TEST_ASSERT_FALSE(retry);
    TEST_ASSERT_TRUE(preload);
    TEST_ASSERT_FALSE(pre_programming);
}

/* The word combines with retry and preload in any order. */
static void test_campaign_word_combines_with_retry_and_preload_in_any_order(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "preload", "pre-programming-nor", "retry"};
    bool retry = false;
    bool preload = false;
    bool pre_programming = false;

    TEST_ASSERT_TRUE(
        scan_cli_parse_campaign_options(5, 8, words, &retry, &preload, &pre_programming));
    TEST_ASSERT_TRUE(retry);
    TEST_ASSERT_TRUE(preload);
    TEST_ASSERT_TRUE(pre_programming);
}

/* The word is given at most once, and a tool without the word refuses it. */
static void test_pre_programming_word_is_refused_when_repeated_or_untaken(void)
{
    char *repeated[] = {"tool", "a", "b", "c", "d", "pre-programming-nor", "pre-programming-nor"};
    char *untaken[] = {"tool", "a", "b", "c", "d", "pre-programming-nor"};
    bool retry = false;
    bool preload = false;
    bool pre_programming = false;

    TEST_ASSERT_FALSE(
        scan_cli_parse_campaign_options(5, 7, repeated, &retry, &preload, &pre_programming));
    TEST_ASSERT_FALSE(scan_cli_parse_options(5, 6, untaken, &retry, &preload, NULL));
}

/* The resident word is read with the preload, and it sets the resident output. */
static void test_resident_word_with_the_preload_sets_the_resident_output(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "preload", "resident-keys"};
    bool retry = true;
    bool preload = false;
    bool pre_programming = true;
    bool resident = false;

    TEST_ASSERT_TRUE(scan_cli_parse_resident_campaign_options(5, 7, words, &retry, &preload,
                                                              &pre_programming, &resident));
    TEST_ASSERT_FALSE(retry);
    TEST_ASSERT_TRUE(preload);
    TEST_ASSERT_FALSE(pre_programming);
    TEST_ASSERT_TRUE(resident);
}

/* The resident word alone is refused: resident keys exist only in a preloaded campaign. */
static void test_resident_word_alone_is_refused(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "resident-keys"};
    bool retry = false;
    bool preload = false;
    bool pre_programming = false;
    bool resident = false;

    TEST_ASSERT_FALSE(scan_cli_parse_resident_campaign_options(5, 6, words, &retry, &preload,
                                                               &pre_programming, &resident));
}

/* A tool without the resident word refuses it, even with the preload. */
static void test_resident_word_is_refused_by_a_tool_without_it(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "preload", "resident-keys"};
    bool retry = false;
    bool preload = false;
    bool pre_programming = false;

    TEST_ASSERT_FALSE(
        scan_cli_parse_campaign_options(5, 7, words, &retry, &preload, &pre_programming));
}

/* The resident word is given at most once. */
static void test_repeated_resident_word_is_refused(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "preload", "resident-keys", "resident-keys"};
    bool retry = false;
    bool preload = false;
    bool pre_programming = false;
    bool resident = false;

    TEST_ASSERT_FALSE(scan_cli_parse_resident_campaign_options(5, 8, words, &retry, &preload,
                                                               &pre_programming, &resident));
}

/* The units word is read by the scan campaign words without the preload, and it sets the units
 * output. */
static void test_scan_campaign_units_word_sets_the_units_output(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "units"};
    struct scan_cli_campaign_words parsed = {0};

    TEST_ASSERT_TRUE(scan_cli_parse_scan_campaign_options(5, 6, words, &parsed));
    TEST_ASSERT_TRUE(parsed.units);
    TEST_ASSERT_FALSE(parsed.collection);
    TEST_ASSERT_FALSE(parsed.retry);
}

/* The collection word is read with the preload, and it sets the collection output. */
static void test_scan_campaign_collection_word_with_the_preload_sets_the_collection_output(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "preload", "collection"};
    struct scan_cli_campaign_words parsed = {0};

    TEST_ASSERT_TRUE(scan_cli_parse_scan_campaign_options(5, 7, words, &parsed));
    TEST_ASSERT_TRUE(parsed.preload);
    TEST_ASSERT_TRUE(parsed.collection);
    TEST_ASSERT_FALSE(parsed.units);
    TEST_ASSERT_FALSE(parsed.resident);
}

/* The collection word alone is refused: the collection plan needs the preload. */
static void test_scan_campaign_collection_word_alone_is_refused(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "collection"};
    struct scan_cli_campaign_words parsed = {0};

    TEST_ASSERT_FALSE(scan_cli_parse_scan_campaign_options(5, 6, words, &parsed));
}

/* The collection word is refused with resident keys, which the collection plan does not measure. */
static void test_scan_campaign_collection_word_is_refused_with_resident_keys(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "preload", "resident-keys", "collection"};
    struct scan_cli_campaign_words parsed = {0};

    TEST_ASSERT_FALSE(scan_cli_parse_scan_campaign_options(5, 8, words, &parsed));
}

/* The units word is given at most once. */
static void test_scan_campaign_repeated_units_word_is_refused(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "units", "units"};
    struct scan_cli_campaign_words parsed = {0};

    TEST_ASSERT_FALSE(scan_cli_parse_scan_campaign_options(5, 7, words, &parsed));
}

/* The erase word is an exploration word, and the scan campaign words refuse it. */
static void test_scan_campaign_erase_word_is_refused(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "erase"};
    struct scan_cli_campaign_words parsed = {0};

    TEST_ASSERT_FALSE(scan_cli_parse_scan_campaign_options(5, 6, words, &parsed));
}

/* The retry, preload and units words set their config flags. */
static void test_scan_campaign_words_set_the_retry_preload_and_units_config_flags(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "retry", "preload", "units"};
    struct scan_cli_campaign_words parsed = {0};
    struct scan_config config = {0};

    TEST_ASSERT_TRUE(scan_cli_parse_scan_campaign_options(5, 8, words, &parsed));
    scan_cli_apply_campaign_words(&parsed, &config);
    TEST_ASSERT_TRUE(config.retry_interrupted_update);
    TEST_ASSERT_TRUE(config.preload_before_update);
    TEST_ASSERT_TRUE(config.choose_completed_units);
}

/* The collection word sets its config flag, and an absent resident or pre-programming word clears
 * the flag that the config held. */
static void test_scan_campaign_words_set_the_collection_flag_and_clear_the_absent_ones(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "preload", "collection"};
    struct scan_cli_campaign_words parsed = {0};
    struct scan_config config = {0};
    config.resident_keys = true;
    config.erase_starts_with_pre_program = true;

    TEST_ASSERT_TRUE(scan_cli_parse_scan_campaign_options(5, 7, words, &parsed));
    scan_cli_apply_campaign_words(&parsed, &config);
    TEST_ASSERT_TRUE(config.preload_collection);
    TEST_ASSERT_FALSE(config.resident_keys);
    TEST_ASSERT_FALSE(config.erase_starts_with_pre_program);
}

/* The replay words read the trace pair together with the preload, units and collection words. */
static void test_replay_campaign_words_read_the_trace_pair_with_units_and_collection(void)
{
    char *words[] = {"tool",    "a",     "b",          "c",     "d",
                     "preload", "units", "collection", "trace", "trace.txt"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;

    TEST_ASSERT_TRUE(scan_cli_parse_replay_campaign_options(5, 10, words, &parsed, &trace_path));
    TEST_ASSERT_TRUE(parsed.preload);
    TEST_ASSERT_TRUE(parsed.units);
    TEST_ASSERT_TRUE(parsed.collection);
    TEST_ASSERT_FALSE(parsed.resident);
    TEST_ASSERT_EQUAL_STRING("trace.txt", trace_path);
}

/* The replay words read the resident-keys word with the preload word and the trace pair. */
static void test_replay_resident_word_reads_with_the_preload_and_the_trace_pair(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "trace", "trace.txt", "preload", "resident-keys"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;

    TEST_ASSERT_TRUE(scan_cli_parse_replay_campaign_options(5, 9, words, &parsed, &trace_path));
    TEST_ASSERT_TRUE(parsed.preload);
    TEST_ASSERT_TRUE(parsed.resident);
    TEST_ASSERT_FALSE(parsed.collection);
    TEST_ASSERT_EQUAL_STRING("trace.txt", trace_path);
}

/* The replay word units sets the units output and clears the others. Every other output starts
 * true, so a parser that leaves one of them unwritten fails here. The outputs are compared in the
 * order retry, preload, pre-programming-nor, resident-keys, units, collection. */
static void test_replay_units_word_sets_the_units_output_alone(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "units"};
    struct scan_cli_campaign_words parsed = {.retry = true,
                                             .preload = true,
                                             .pre_programming = true,
                                             .resident = true,
                                             .collection = true};
    const char *trace_path = "unset";

    TEST_ASSERT_TRUE(scan_cli_parse_replay_campaign_options(5, 6, words, &parsed, &trace_path));
    const bool outputs[] = {parsed.retry,    parsed.preload, parsed.pre_programming,
                            parsed.resident, parsed.units,   parsed.collection};
    const bool expected[] = {false, false, false, false, true, false};
    TEST_ASSERT_EQUAL_MEMORY(expected, outputs, sizeof(expected));
    TEST_ASSERT_NULL(trace_path);
}

/* The replay word retry sets the retry output alone. Every output starts false, so a parser that
 * does not write the retry output fails here. */
static void test_replay_retry_word_sets_the_retry_output_alone(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "retry"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;

    TEST_ASSERT_TRUE(scan_cli_parse_replay_campaign_options(5, 6, words, &parsed, &trace_path));
    const bool outputs[] = {parsed.retry,    parsed.preload, parsed.pre_programming,
                            parsed.resident, parsed.units,   parsed.collection};
    const bool expected[] = {true, false, false, false, false, false};
    TEST_ASSERT_EQUAL_MEMORY(expected, outputs, sizeof(expected));
    TEST_ASSERT_NULL(trace_path);
}

/* The replay word pre-programming-nor sets the pre-programming output alone. Every output starts
 * false, so a parser that does not write the pre-programming output fails here. */
static void test_replay_pre_programming_word_sets_the_pre_programming_output_alone(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "pre-programming-nor"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;

    TEST_ASSERT_TRUE(scan_cli_parse_replay_campaign_options(5, 6, words, &parsed, &trace_path));
    const bool outputs[] = {parsed.retry,    parsed.preload, parsed.pre_programming,
                            parsed.resident, parsed.units,   parsed.collection};
    const bool expected[] = {false, false, true, false, false, false};
    TEST_ASSERT_EQUAL_MEMORY(expected, outputs, sizeof(expected));
    TEST_ASSERT_NULL(trace_path);
}

static void assert_replay_outputs_are_the_sentinels(const struct scan_cli_campaign_words *parsed,
                                                    const char *trace_path);

/* The replay parser refuses a trace word without a path, and its outputs keep the values they had.
 */
static void test_replay_trace_word_without_a_path_is_refused_and_leaves_the_outputs(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "trace"};
    struct scan_cli_campaign_words parsed = {.preload = true, .units = true};
    const char *trace_path = "unset";

    TEST_ASSERT_FALSE(scan_cli_parse_replay_campaign_options(5, 6, words, &parsed, &trace_path));
    assert_replay_outputs_are_the_sentinels(&parsed, trace_path);
}

/* The replay parser refuses a repeated trace word, and its outputs keep the values they had. */
static void test_replay_repeated_trace_word_is_refused_and_leaves_the_outputs(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "trace", "first.txt", "trace", "second.txt"};
    struct scan_cli_campaign_words parsed = {.preload = true, .units = true};
    const char *trace_path = "unset";

    TEST_ASSERT_FALSE(scan_cli_parse_replay_campaign_options(5, 9, words, &parsed, &trace_path));
    assert_replay_outputs_are_the_sentinels(&parsed, trace_path);
}

/* The replay word collection sets the collection output, with the preload word it needs. */
static void test_replay_collection_word_with_the_preload_sets_the_collection_output(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "preload", "collection"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;

    TEST_ASSERT_TRUE(scan_cli_parse_replay_campaign_options(5, 7, words, &parsed, &trace_path));
    TEST_ASSERT_TRUE(parsed.collection);
    TEST_ASSERT_TRUE(parsed.preload);
    TEST_ASSERT_FALSE(parsed.units);
}

/* The replay word collection is refused without the preload word. */
static void test_replay_collection_word_alone_is_refused(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "collection"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;

    TEST_ASSERT_FALSE(scan_cli_parse_replay_campaign_options(5, 6, words, &parsed, &trace_path));
}

/* The replay word collection is refused with the resident-keys word. */
static void test_replay_collection_word_is_refused_with_resident_keys(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "preload", "resident-keys", "collection"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;

    TEST_ASSERT_FALSE(scan_cli_parse_replay_campaign_options(5, 8, words, &parsed, &trace_path));
}

/* The replay word units is refused when it is given twice. */
static void test_replay_repeated_units_word_is_refused(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "units", "units"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;

    TEST_ASSERT_FALSE(scan_cli_parse_replay_campaign_options(5, 7, words, &parsed, &trace_path));
}

/* The units and collection words of a replay reach the flags of the replayed configuration. */
static void test_replay_units_and_collection_words_set_the_config_flags(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "preload", "units", "collection"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;
    struct scan_config config = {0};

    TEST_ASSERT_TRUE(scan_cli_parse_replay_campaign_options(5, 8, words, &parsed, &trace_path));
    scan_cli_apply_campaign_words(&parsed, &config);
    TEST_ASSERT_TRUE(config.choose_completed_units);
    TEST_ASSERT_TRUE(config.preload_collection);
    TEST_ASSERT_TRUE(config.preload_before_update);
}

/* The replay word bytes takes the address and the length of the range that the replay reads. */
static void test_replay_bytes_word_takes_the_address_and_the_length(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "bytes", "65520", "16"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;

    TEST_ASSERT_TRUE(scan_cli_parse_replay_campaign_options(5, 8, words, &parsed, &trace_path));
    TEST_ASSERT_TRUE(parsed.byte_range.given);
    TEST_ASSERT_EQUAL_UINT64(65520U, parsed.byte_range.address_bytes);
    TEST_ASSERT_EQUAL_UINT64(16U, parsed.byte_range.length_bytes);
    TEST_ASSERT_NULL(trace_path);
}

/* The replay word bytes is refused without its length. */
static void test_replay_bytes_word_without_its_length_is_refused(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "bytes", "65520"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;

    TEST_ASSERT_FALSE(scan_cli_parse_replay_campaign_options(5, 7, words, &parsed, &trace_path));
}

/* The replay word bytes is refused with a length of zero. */
static void test_replay_bytes_word_with_zero_length_is_refused(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "bytes", "65520", "0"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;

    TEST_ASSERT_FALSE(scan_cli_parse_replay_campaign_options(5, 8, words, &parsed, &trace_path));
}

/* The replay word bytes is refused when it is given twice. */
static void test_replay_repeated_bytes_word_is_refused(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "bytes", "65520", "16", "bytes", "0", "16"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;

    TEST_ASSERT_FALSE(scan_cli_parse_replay_campaign_options(5, 11, words, &parsed, &trace_path));
}

/* The scan campaign words refuse the word bytes, which only the replay reads. */
static void test_scan_campaign_refuses_the_bytes_word(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "bytes", "65520", "16"};
    struct scan_cli_campaign_words parsed = {0};

    TEST_ASSERT_FALSE(scan_cli_parse_scan_campaign_options(5, 8, words, &parsed));
}

/* Checks that a refused word left the replay outputs as the test set them: preload and units true,
 * the byte range not given, and the trace path unchanged. */
static void assert_replay_outputs_are_the_sentinels(const struct scan_cli_campaign_words *parsed,
                                                    const char *trace_path)
{
    const bool outputs[] = {parsed->retry,           parsed->preload, parsed->pre_programming,
                            parsed->resident,        parsed->units,   parsed->collection,
                            parsed->byte_range.given};
    const bool expected[] = {false, true, false, false, true, false, false};
    TEST_ASSERT_EQUAL_MEMORY(expected, outputs, sizeof(expected));
    TEST_ASSERT_EQUAL_STRING("unset", trace_path);
}

/* The replay word bytes is refused when its address is not a number, and the outputs keep their
 * values. */
static void test_replay_bytes_word_with_a_non_number_address_is_refused_and_leaves_the_outputs(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "bytes", "x", "16"};
    struct scan_cli_campaign_words parsed = {.preload = true, .units = true};
    const char *trace_path = "unset";

    TEST_ASSERT_FALSE(scan_cli_parse_replay_campaign_options(5, 8, words, &parsed, &trace_path));
    assert_replay_outputs_are_the_sentinels(&parsed, trace_path);
}

/* The replay word bytes is refused when its length is not a number, and the outputs keep their
 * values. */
static void test_replay_bytes_word_with_a_non_number_length_is_refused_and_leaves_the_outputs(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "bytes", "65520", "x"};
    struct scan_cli_campaign_words parsed = {.preload = true, .units = true};
    const char *trace_path = "unset";

    TEST_ASSERT_FALSE(scan_cli_parse_replay_campaign_options(5, 8, words, &parsed, &trace_path));
    assert_replay_outputs_are_the_sentinels(&parsed, trace_path);
}

/* The replay word bytes is refused when its address is 2^64, and the outputs keep their values. */
static void
test_replay_bytes_word_with_an_address_past_64_bits_is_refused_and_leaves_the_outputs(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "bytes", "18446744073709551616", "16"};
    struct scan_cli_campaign_words parsed = {.preload = true, .units = true};
    const char *trace_path = "unset";

    TEST_ASSERT_FALSE(scan_cli_parse_replay_campaign_options(5, 8, words, &parsed, &trace_path));
    assert_replay_outputs_are_the_sentinels(&parsed, trace_path);
}

/* The replay word bytes is refused when its length is 2^64, and the outputs keep their values. */
static void
test_replay_bytes_word_with_a_length_past_64_bits_is_refused_and_leaves_the_outputs(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "bytes", "65520", "18446744073709551616"};
    struct scan_cli_campaign_words parsed = {.preload = true, .units = true};
    const char *trace_path = "unset";

    TEST_ASSERT_FALSE(scan_cli_parse_replay_campaign_options(5, 8, words, &parsed, &trace_path));
    assert_replay_outputs_are_the_sentinels(&parsed, trace_path);
}

/* Checks that a parse which sets no word leaves every replay flag false and the trace path NULL.
 * The byte range is checked by its caller. */
static void assert_replay_flags_are_clear(const struct scan_cli_campaign_words *parsed,
                                          const char *trace_path)
{
    const bool flags[] = {parsed->retry,    parsed->preload, parsed->pre_programming,
                          parsed->resident, parsed->units,   parsed->collection};
    const bool expected[] = {false, false, false, false, false, false};
    TEST_ASSERT_EQUAL_MEMORY(expected, flags, sizeof(expected));
    TEST_ASSERT_NULL(trace_path);
}

/* The replay word bytes accepts the largest 64-bit address and length, and no other value changes.
 */
static void test_replay_bytes_word_accepts_the_largest_64_bit_numbers(void)
{
    char *words[] = {
        "tool", "a", "b", "c", "d", "bytes", "18446744073709551615", "18446744073709551615"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;

    TEST_ASSERT_TRUE(scan_cli_parse_replay_campaign_options(5, 8, words, &parsed, &trace_path));
    TEST_ASSERT_TRUE(parsed.byte_range.given);
    TEST_ASSERT_EQUAL_UINT64(18446744073709551615ULL, parsed.byte_range.address_bytes);
    TEST_ASSERT_EQUAL_UINT64(18446744073709551615ULL, parsed.byte_range.length_bytes);
    assert_replay_flags_are_clear(&parsed, trace_path);
}

/* The replay word bytes accepts a length of one. */
static void test_replay_bytes_word_accepts_a_length_of_one(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "bytes", "65520", "1"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;

    TEST_ASSERT_TRUE(scan_cli_parse_replay_campaign_options(5, 8, words, &parsed, &trace_path));
    TEST_ASSERT_EQUAL_UINT64(65520U, parsed.byte_range.address_bytes);
    TEST_ASSERT_EQUAL_UINT64(1U, parsed.byte_range.length_bytes);
    assert_replay_flags_are_clear(&parsed, trace_path);
}

/* The replay word bytes accepts an address of zero with a length of 16, and no other output
 * changes. */
static void test_replay_bytes_word_accepts_an_address_of_zero(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "bytes", "0", "16"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;

    TEST_ASSERT_TRUE(scan_cli_parse_replay_campaign_options(5, 8, words, &parsed, &trace_path));
    TEST_ASSERT_TRUE(parsed.byte_range.given);
    TEST_ASSERT_EQUAL_UINT64(0U, parsed.byte_range.address_bytes);
    TEST_ASSERT_EQUAL_UINT64(16U, parsed.byte_range.length_bytes);
    assert_replay_flags_are_clear(&parsed, trace_path);
}

/* The replay word bytes accepts an address of one with a length of 16, and no other output changes.
 */
static void test_replay_bytes_word_accepts_an_address_of_one(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "bytes", "1", "16"};
    struct scan_cli_campaign_words parsed = {0};
    const char *trace_path = NULL;

    TEST_ASSERT_TRUE(scan_cli_parse_replay_campaign_options(5, 8, words, &parsed, &trace_path));
    TEST_ASSERT_TRUE(parsed.byte_range.given);
    TEST_ASSERT_EQUAL_UINT64(1U, parsed.byte_range.address_bytes);
    TEST_ASSERT_EQUAL_UINT64(16U, parsed.byte_range.length_bytes);
    assert_replay_flags_are_clear(&parsed, trace_path);
}

/* The exploration words refuse the bytes word, which only the replay reads, and leave every output
 * as it was. Each output holds a value other than its default, so a write to any of them shows. */
static void test_exploration_words_refuse_the_bytes_word_and_leave_the_outputs(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "bytes", "65520", "16"};
    struct scan_cli_exploration_words parsed = {.retry = true,
                                                .preload = true,
                                                .units = true,
                                                .resident = true,
                                                .collection = true,
                                                .settle = true,
                                                .hold_reads = true,
                                                .erase_cut = true,
                                                .mixed_bytes = 7U,
                                                .erase_deviations = 3U};
    const struct scan_cli_exploration_words before = parsed;

    TEST_ASSERT_FALSE(scan_cli_parse_exploration_words(5, 8, words, &parsed));
    TEST_ASSERT_EQUAL_MEMORY(&before, &parsed, sizeof(parsed));
}

/* The traced campaign words refuse the bytes word, which only the replay reads, and keep their
 * outputs. */
static void test_traced_campaign_words_refuse_the_bytes_word(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "bytes", "65520", "16"};
    bool retry = true;
    bool preload = true;
    bool pre_programming = true;
    const char *trace_path = "unset";

    TEST_ASSERT_FALSE(scan_cli_parse_traced_campaign_options(5, 8, words, &retry, &preload,
                                                             &trace_path, &pre_programming));
    TEST_ASSERT_TRUE(retry);
    TEST_ASSERT_TRUE(preload);
    TEST_ASSERT_TRUE(pre_programming);
    TEST_ASSERT_EQUAL_STRING("unset", trace_path);
}

/* The traced campaign words read the trace pair and the pre-programming word together. */
static void test_traced_campaign_word_reads_the_trace_pair_and_the_word(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "trace", "trace.txt", "pre-programming-nor"};
    bool retry = true;
    bool preload = true;
    bool pre_programming = false;
    const char *trace_path = NULL;

    TEST_ASSERT_TRUE(scan_cli_parse_traced_campaign_options(5, 8, words, &retry, &preload,
                                                            &trace_path, &pre_programming));
    TEST_ASSERT_FALSE(retry);
    TEST_ASSERT_FALSE(preload);
    TEST_ASSERT_TRUE(pre_programming);
    TEST_ASSERT_EQUAL_STRING("trace.txt", trace_path);
}

/* A tool whose arguments have no preload word reads every argument as a positional word. */
static void test_take_preload_without_the_word_keeps_every_argument(void)
{
    char *words[] = {"tool", "a", "b"};
    int positional = -1;
    uint32_t preload_key_count = 9U;

    TEST_ASSERT_TRUE(scan_cli_take_preload(3, words, &positional, &preload_key_count));
    TEST_ASSERT_EQUAL_INT(3, positional);
    TEST_ASSERT_EQUAL_UINT32(0U, preload_key_count);
}

/* A preload word at the end is removed from the positional count, and its key count is read. */
static void test_take_preload_reads_the_last_word_and_removes_it(void)
{
    char *words[] = {"tool", "a", "b", "preload=12"};
    int positional = -1;
    uint32_t preload_key_count = 0U;

    TEST_ASSERT_TRUE(scan_cli_take_preload(4, words, &positional, &preload_key_count));
    TEST_ASSERT_EQUAL_INT(3, positional);
    TEST_ASSERT_EQUAL_UINT32(12U, preload_key_count);
}

/* A preload word that is not the last word is an ordinary positional word. */
static void test_take_preload_ignores_a_preload_word_before_the_last_word(void)
{
    char *words[] = {"tool", "preload=3", "b"};
    int positional = -1;
    uint32_t preload_key_count = 9U;

    TEST_ASSERT_TRUE(scan_cli_take_preload(3, words, &positional, &preload_key_count));
    TEST_ASSERT_EQUAL_INT(3, positional);
    TEST_ASSERT_EQUAL_UINT32(0U, preload_key_count);
}

/* The program name is never read as a preload word, even when it has the prefix. */
static void test_take_preload_never_reads_the_program_name(void)
{
    char *words[] = {"preload=3"};
    int positional = -1;
    uint32_t preload_key_count = 9U;

    TEST_ASSERT_TRUE(scan_cli_take_preload(1, words, &positional, &preload_key_count));
    TEST_ASSERT_EQUAL_INT(1, positional);
    TEST_ASSERT_EQUAL_UINT32(0U, preload_key_count);
}

/* The largest 32-bit key count is read as itself. */
static void test_take_preload_accepts_the_largest_32_bit_key_count(void)
{
    char *words[] = {"tool", "preload=4294967295"};
    int positional = -1;
    uint32_t preload_key_count = 0U;

    TEST_ASSERT_TRUE(scan_cli_take_preload(2, words, &positional, &preload_key_count));
    TEST_ASSERT_EQUAL_INT(1, positional);
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, preload_key_count);
}

/* Each refused preload word leaves both outputs unchanged. */
static void assert_preload_refused(char *word)
{
    char *words[] = {"tool", "a", word};
    int positional = 77;
    uint32_t preload_key_count = 5U;

    TEST_ASSERT_FALSE_MESSAGE(scan_cli_take_preload(3, words, &positional, &preload_key_count),
                              word);
    TEST_ASSERT_EQUAL_INT(77, positional);
    TEST_ASSERT_EQUAL_UINT32(5U, preload_key_count);
}

/* A preload word whose key count is empty, signed, non-numeric or above 32 bits is refused. */
static void test_take_preload_refuses_a_key_count_that_is_not_a_32_bit_number(void)
{
    assert_preload_refused("preload=");
    assert_preload_refused("preload=abc");
    assert_preload_refused("preload=-1");
    assert_preload_refused("preload=4294967296");
}

/* A tool whose arguments have no cut-range word reads every argument as a positional word, and both
 * bounds are 0. */
static void test_take_cut_range_without_the_word_keeps_every_argument(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "e"};
    int positional = -1;
    uint64_t first = 9U;
    uint64_t last = 9U;

    TEST_ASSERT_TRUE(scan_cli_take_cut_range(6, words, 5, &positional, &first, &last));
    TEST_ASSERT_EQUAL_INT(6, positional);
    TEST_ASSERT_EQUAL_UINT64(0U, first);
    TEST_ASSERT_EQUAL_UINT64(0U, last);
}

/* A cut-range word at the end is removed from the positional count, and its bounds are read. */
static void test_take_cut_range_reads_the_last_word_and_removes_it(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "cuts=2-9"};
    int positional = -1;
    uint64_t first = 0U;
    uint64_t last = 0U;

    TEST_ASSERT_TRUE(scan_cli_take_cut_range(6, words, 5, &positional, &first, &last));
    TEST_ASSERT_EQUAL_INT(5, positional);
    TEST_ASSERT_EQUAL_UINT64(2U, first);
    TEST_ASSERT_EQUAL_UINT64(9U, last);
}

/* The smallest range is one operation, and the largest 64-bit operation index is accepted. */
static void test_take_cut_range_accepts_one_operation_and_the_largest_index(void)
{
    char *single[] = {"tool", "a", "b", "c", "d", "cuts=1-1"};
    char *largest[] = {"tool", "a", "b", "c", "d", "cuts=1-18446744073709551615"};
    int positional = -1;
    uint64_t first = 0U;
    uint64_t last = 0U;

    TEST_ASSERT_TRUE(scan_cli_take_cut_range(6, single, 5, &positional, &first, &last));
    TEST_ASSERT_EQUAL_INT(5, positional);
    TEST_ASSERT_EQUAL_UINT64(1U, first);
    TEST_ASSERT_EQUAL_UINT64(1U, last);
    TEST_ASSERT_TRUE(scan_cli_take_cut_range(6, largest, 5, &positional, &first, &last));
    TEST_ASSERT_EQUAL_UINT64(1U, first);
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, last);
}

/* A word before the first optional position is never read, and neither is the word at the index
 * just before that position, so the positional arguments of a tool are not taken for the range. */
static void test_take_cut_range_never_reads_a_word_before_the_first_optional_position(void)
{
    char *words[] = {"tool", "a", "b", "cuts=2-9"};
    char *just_before[] = {"tool", "a", "b", "c", "cuts=2-9"};
    int positional = -1;
    uint64_t first = 7U;
    uint64_t last = 7U;

    TEST_ASSERT_TRUE(scan_cli_take_cut_range(4, words, 5, &positional, &first, &last));
    TEST_ASSERT_EQUAL_INT(4, positional);
    TEST_ASSERT_EQUAL_UINT64(0U, first);
    TEST_ASSERT_EQUAL_UINT64(0U, last);

    positional = -1;
    first = 7U;
    last = 7U;
    TEST_ASSERT_TRUE(scan_cli_take_cut_range(5, just_before, 5, &positional, &first, &last));
    TEST_ASSERT_EQUAL_INT(5, positional);
    TEST_ASSERT_EQUAL_UINT64(0U, first);
    TEST_ASSERT_EQUAL_UINT64(0U, last);
}

/* Refuses one word and leaves the outputs of the call unchanged. */
static void assert_cut_range_refused(const char *word)
{
    char *words[] = {"tool", "a", "b", "c", "d", (char *)word};
    int positional = 77;
    uint64_t first = 5U;
    uint64_t last = 6U;

    TEST_ASSERT_FALSE_MESSAGE(scan_cli_take_cut_range(6, words, 5, &positional, &first, &last),
                              word);
    TEST_ASSERT_EQUAL_INT(77, positional);
    TEST_ASSERT_EQUAL_UINT64(5U, first);
    TEST_ASSERT_EQUAL_UINT64(6U, last);
}

/* A cut-range word with an empty, zero, reversed, signed, malformed, missing or overflowing bound
 * is refused, as are a first bound of zero and a last bound below the first. */
static void test_take_cut_range_refuses_a_bound_that_is_not_a_range(void)
{
    assert_cut_range_refused("cuts=");
    assert_cut_range_refused("cuts=2");
    assert_cut_range_refused("cuts=-9");
    assert_cut_range_refused("cuts=2-");
    assert_cut_range_refused("cuts=0-9");
    assert_cut_range_refused("cuts=9-2");
    assert_cut_range_refused("cuts=a-9");
    assert_cut_range_refused("cuts=2-9x");
    assert_cut_range_refused("cuts=2-+9");
    assert_cut_range_refused("cuts=18446744073709551616-18446744073709551616");
}

/* Runs the tests of the preload word and of the cut-range word. */
static void run_preload_token_tests(void)
{
    RUN_TEST(test_take_cut_range_without_the_word_keeps_every_argument);
    RUN_TEST(test_take_cut_range_reads_the_last_word_and_removes_it);
    RUN_TEST(test_take_cut_range_accepts_one_operation_and_the_largest_index);
    RUN_TEST(test_take_cut_range_never_reads_a_word_before_the_first_optional_position);
    RUN_TEST(test_take_cut_range_refuses_a_bound_that_is_not_a_range);
    RUN_TEST(test_take_preload_without_the_word_keeps_every_argument);
    RUN_TEST(test_take_preload_reads_the_last_word_and_removes_it);
    RUN_TEST(test_take_preload_ignores_a_preload_word_before_the_last_word);
    RUN_TEST(test_take_preload_never_reads_the_program_name);
    RUN_TEST(test_take_preload_accepts_the_largest_32_bit_key_count);
    RUN_TEST(test_take_preload_refuses_a_key_count_that_is_not_a_32_bit_number);
}

/* The exploration words are read after the seven positional arguments, in any order, each at most
 * once. The resident word needs the preload word, and the outputs of the words it sets are on. */
static void test_exploration_words_set_the_resident_and_units_outputs(void)
{
    char *words[] = {"tool",          "a",      "b", "c", "d", "e", "f", "g", "units",
                     "resident-keys", "preload"};
    struct scan_cli_exploration_words parsed = {0};

    TEST_ASSERT_TRUE(scan_cli_parse_exploration_words(8, 11, words, &parsed));
    TEST_ASSERT_TRUE(parsed.preload);
    TEST_ASSERT_TRUE(parsed.units);
    TEST_ASSERT_TRUE(parsed.resident);
}

/* The resident word alone is refused, and the outputs keep their values. */
static void test_exploration_refuses_the_resident_word_without_the_preload(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "resident-keys"};
    struct scan_cli_exploration_words parsed = {0};
    parsed.units = true;

    TEST_ASSERT_FALSE(scan_cli_parse_exploration_words(8, 9, words, &parsed));
    TEST_ASSERT_TRUE(parsed.units);
    TEST_ASSERT_FALSE(parsed.resident);
}

/* Exploration has no pre-programming profile, so the pre-programming word is refused. */
static void test_exploration_refuses_the_pre_programming_word(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "preload", "pre-programming-nor"};
    struct scan_cli_exploration_words parsed = {0};

    TEST_ASSERT_FALSE(scan_cli_parse_exploration_words(8, 10, words, &parsed));
    TEST_ASSERT_FALSE(parsed.preload);
}

/* The collection word with the preload sets the collection output, and the resident output is
 * written too, with false, since the tool took no resident word. */
static void test_exploration_collection_word_with_the_preload_sets_the_collection_output(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "preload", "collection"};
    struct scan_cli_exploration_words parsed = {0};

    TEST_ASSERT_TRUE(scan_cli_parse_exploration_words(8, 10, words, &parsed));
    TEST_ASSERT_TRUE(parsed.preload);
    TEST_ASSERT_TRUE(parsed.collection);
    TEST_ASSERT_FALSE(parsed.resident);
}

/* The collection word alone is refused, and the collection output keeps its value. */
static void test_exploration_refuses_the_collection_word_without_the_preload(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "collection"};
    struct scan_cli_exploration_words parsed = {0};

    TEST_ASSERT_FALSE(scan_cli_parse_exploration_words(8, 9, words, &parsed));
    TEST_ASSERT_FALSE(parsed.collection);
}

/* The collection word refuses resident keys, since the collection plan does not measure them. */
static void test_exploration_refuses_the_collection_word_with_resident_keys(void)
{
    char *words[] = {"tool",          "a",         "b", "c", "d", "e", "f", "g", "preload",
                     "resident-keys", "collection"};
    struct scan_cli_exploration_words parsed = {0};

    TEST_ASSERT_FALSE(scan_cli_parse_exploration_words(8, 11, words, &parsed));
    TEST_ASSERT_FALSE(parsed.collection);
}

/* The settle word sets its output alone, and the bounds stay at zero. */
static void test_exploration_settle_word_sets_the_settle_output(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "settle"};
    struct scan_cli_exploration_words parsed = {0};

    TEST_ASSERT_TRUE(scan_cli_parse_exploration_words(8, 9, words, &parsed));
    TEST_ASSERT_TRUE(parsed.settle);
    TEST_ASSERT_FALSE(parsed.hold_reads);
    TEST_ASSERT_EQUAL_UINT32(0U, parsed.mixed_bytes);
    TEST_ASSERT_EQUAL_UINT32(0U, parsed.erase_deviations);
}

/* The hold-reads word sets its output alone. */
static void test_exploration_hold_reads_word_sets_the_hold_output(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "hold-reads"};
    struct scan_cli_exploration_words parsed = {0};

    TEST_ASSERT_TRUE(scan_cli_parse_exploration_words(8, 9, words, &parsed));
    TEST_ASSERT_TRUE(parsed.hold_reads);
    TEST_ASSERT_FALSE(parsed.settle);
}

/* The mixed-bytes word takes the number after it as its bound. */
static void test_exploration_mixed_bytes_word_takes_the_number_after_it(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "mixed-bytes", "3"};
    struct scan_cli_exploration_words parsed = {0};

    TEST_ASSERT_TRUE(scan_cli_parse_exploration_words(8, 10, words, &parsed));
    TEST_ASSERT_EQUAL_UINT32(3U, parsed.mixed_bytes);
    TEST_ASSERT_EQUAL_UINT32(0U, parsed.erase_deviations);
}

/* The erase-deviations word takes the number after it as its bound. */
static void test_exploration_erase_deviations_word_takes_the_number_after_it(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "erase-deviations", "2"};
    struct scan_cli_exploration_words parsed = {0};

    TEST_ASSERT_TRUE(scan_cli_parse_exploration_words(8, 10, words, &parsed));
    TEST_ASSERT_EQUAL_UINT32(2U, parsed.erase_deviations);
    TEST_ASSERT_EQUAL_UINT32(0U, parsed.mixed_bytes);
}

/* A bound word refuses zero, a missing number, a number that is not a number, and a number above
 * the 32-bit range, and its output keeps its value. */
static void test_exploration_bound_words_refuse_zero_missing_and_non_numeric_values(void)
{
    char *zero_mixed[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "mixed-bytes", "0"};
    char *zero_erase[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "erase-deviations", "0"};
    char *missing[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "mixed-bytes"};
    char *text[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "erase-deviations", "two"};
    char *too_large[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "mixed-bytes", "4294967296"};
    struct scan_cli_exploration_words parsed = {0};

    TEST_ASSERT_FALSE(scan_cli_parse_exploration_words(8, 10, zero_mixed, &parsed));
    TEST_ASSERT_FALSE(scan_cli_parse_exploration_words(8, 10, zero_erase, &parsed));
    TEST_ASSERT_FALSE(scan_cli_parse_exploration_words(8, 9, missing, &parsed));
    TEST_ASSERT_FALSE(scan_cli_parse_exploration_words(8, 10, text, &parsed));
    TEST_ASSERT_FALSE(scan_cli_parse_exploration_words(8, 10, too_large, &parsed));
    TEST_ASSERT_EQUAL_UINT32(0U, parsed.mixed_bytes);
    TEST_ASSERT_EQUAL_UINT32(0U, parsed.erase_deviations);
}

/* The erase word selects the erase operations as the cuts of an exploration. */
static void test_exploration_erase_word_selects_the_erase_cuts(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "erase"};
    struct scan_cli_exploration_words parsed = {0};

    TEST_ASSERT_TRUE(scan_cli_parse_exploration_words(8, 9, words, &parsed));
    TEST_ASSERT_TRUE(parsed.erase_cut);
    TEST_ASSERT_EQUAL_UINT32(0U, parsed.erase_deviations);
}

/* With the erase word, erase-deviations takes zero, which allows the base only, and that bound is
 * the one the output holds. */
static void test_exploration_erase_word_allows_a_zero_erase_deviations_bound(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "erase", "erase-deviations", "0"};
    struct scan_cli_exploration_words parsed = {0};

    TEST_ASSERT_TRUE(scan_cli_parse_exploration_words(8, 11, words, &parsed));
    TEST_ASSERT_TRUE(parsed.erase_cut);
    TEST_ASSERT_EQUAL_UINT32(0U, parsed.erase_deviations);
}

/* The erase word is refused for a tool that runs a campaign, and a repeated erase word is refused.
 */
static void test_erase_word_is_refused_for_a_campaign_and_when_repeated(void)
{
    char *campaign[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "erase"};
    char *repeated[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "erase", "erase"};
    struct scan_cli_exploration_words parsed = {0};
    bool retry = false;
    bool preload = false;
    bool pre_programming = false;
    bool resident = false;
    TEST_ASSERT_FALSE(scan_cli_parse_resident_campaign_options(8, 9, campaign, &retry, &preload,
                                                               &pre_programming, &resident));
    TEST_ASSERT_FALSE(scan_cli_parse_exploration_words(8, 10, repeated, &parsed));
}

/* A repeated bound word and a repeated switch word are refused. */
static void test_exploration_refuses_a_repeated_switch_word(void)
{
    char *bound[] = {"tool", "a", "b",           "c", "d",           "e",
                     "f",    "g", "mixed-bytes", "1", "mixed-bytes", "2"};
    char *switched[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "settle", "settle"};
    struct scan_cli_exploration_words parsed = {0};

    TEST_ASSERT_FALSE(scan_cli_parse_exploration_words(8, 12, bound, &parsed));
    TEST_ASSERT_FALSE(scan_cli_parse_exploration_words(8, 10, switched, &parsed));
}

/* Without the switch words, every switch is off and both bounds are zero. */
static void test_exploration_switch_words_are_off_without_them(void)
{
    char *words[] = {"tool", "a", "b", "c", "d", "e", "f", "g"};
    struct scan_cli_exploration_words parsed = {0};
    parsed.settle = true;
    parsed.hold_reads = true;
    parsed.mixed_bytes = 7U;
    parsed.erase_deviations = 7U;

    TEST_ASSERT_TRUE(scan_cli_parse_exploration_words(8, 8, words, &parsed));
    TEST_ASSERT_FALSE(parsed.settle);
    TEST_ASSERT_FALSE(parsed.hold_reads);
    TEST_ASSERT_EQUAL_UINT32(0U, parsed.mixed_bytes);
    TEST_ASSERT_EQUAL_UINT32(0U, parsed.erase_deviations);
}

/* Parses the words of an exploration that combine the flags, the switches and both bounds. */
static void parse_combined_exploration_words(struct scan_cli_exploration_words *parsed)
{
    char *words[] = {"tool", "a",       "b",      "c",           "d",
                     "e",    "f",       "g",      "hold-reads",  "erase-deviations",
                     "5",    "preload", "settle", "mixed-bytes", "2",
                     "units"};

    TEST_ASSERT_TRUE(scan_cli_parse_exploration_words(8, 16, words, parsed));
}

/* The switch words and the flags combine in any order. */
static void test_exploration_words_combine_in_any_order(void)
{
    struct scan_cli_exploration_words parsed = {0};
    parse_combined_exploration_words(&parsed);
    TEST_ASSERT_TRUE(parsed.preload);
    TEST_ASSERT_TRUE(parsed.units);
    TEST_ASSERT_TRUE(parsed.settle);
    TEST_ASSERT_TRUE(parsed.hold_reads);
}

/* The bound words of the same combination are read with their numbers. */
static void test_exploration_bounds_combine_with_the_other_words(void)
{
    struct scan_cli_exploration_words parsed = {0};
    parse_combined_exploration_words(&parsed);
    TEST_ASSERT_EQUAL_UINT32(2U, parsed.mixed_bytes);
    TEST_ASSERT_EQUAL_UINT32(5U, parsed.erase_deviations);
}

/* The parsed words set the four switches and bounds of the explore limits, and leave the other
 * limits as they were. */
static void test_exploration_words_apply_their_switches_to_the_explore_limits(void)
{
    char *words[] = {"tool",
                     "a",
                     "b",
                     "c",
                     "d",
                     "e",
                     "f",
                     "g",
                     "settle",
                     "hold-reads",
                     "mixed-bytes",
                     "2",
                     "erase-deviations",
                     "3"};
    struct scan_cli_exploration_words parsed = {0};
    struct explore_limits limits = {5U, 7U, false, false, 0U, 0U, false};

    TEST_ASSERT_TRUE(scan_cli_parse_exploration_words(8, 14, words, &parsed));
    scan_cli_apply_exploration_limits(&parsed, &limits);
    TEST_ASSERT_EQUAL_UINT32(5U, limits.max_value_changes);
    TEST_ASSERT_EQUAL_UINT64(7U, limits.max_runs_per_case);
    TEST_ASSERT_FALSE(limits.prune_states);
    TEST_ASSERT_TRUE(limits.program_settles_unstable_bits);
    TEST_ASSERT_EQUAL_UINT32(2U, limits.max_mixed_bytes);
    TEST_ASSERT_EQUAL_UINT32(3U, limits.max_erase_deviations);
    TEST_ASSERT_TRUE(limits.hold_reads_until_released);
}

/* Sets a scan configuration from an explore line that was read: the geometry of 16 sectors, the
 * workload seed 9, the preload with the collection plan, and every switch of the line on. */
static void build_config_from_line(struct scan_config *config)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    struct explore_result_line fields = {0};
    fields.workload_seed = 9U;
    fields.preload_before_update = true;
    fields.preload_collection = true;
    fields.limits.program_settles_unstable_bits = true;
    fields.limits.max_mixed_bytes = 2U;
    fields.limits.max_erase_deviations = 3U;
    fields.limits.hold_reads_until_released = true;
    scan_cli_config_from_result_line(&geometry, &fields, config);
}

/* The scan configuration of a line takes the geometry given and the workload seed of the line. */
static void test_result_line_config_takes_the_geometry_and_seed(void)
{
    struct scan_config config = {0};
    build_config_from_line(&config);
    TEST_ASSERT_EQUAL_UINT32(16U, config.flash_geometry.sector_count);
    TEST_ASSERT_EQUAL_UINT64(9U, config.workload_seed);
}

/* The scan configuration takes the workload flags of the line, and leaves the flags the line does
 * not set off. */
static void test_result_line_config_takes_the_workload_flags(void)
{
    struct scan_config config = {0};
    build_config_from_line(&config);
    TEST_ASSERT_TRUE(config.preload_before_update);
    TEST_ASSERT_TRUE(config.preload_collection);
    TEST_ASSERT_FALSE(config.retry_interrupted_update);
    TEST_ASSERT_FALSE(config.resident_keys);
}

/* The scan configuration takes the four switches of the line. */
static void test_result_line_config_takes_the_switches(void)
{
    struct scan_config config = {0};
    build_config_from_line(&config);
    TEST_ASSERT_TRUE(config.program_settles_unstable_bits);
    TEST_ASSERT_EQUAL_UINT32(2U, config.max_mixed_bytes);
    TEST_ASSERT_EQUAL_UINT32(3U, config.max_erase_deviations);
    TEST_ASSERT_TRUE(config.hold_reads_until_released);
}

/* The campaign tools refuse the switch words, which belong to the exploration tools. */
static void test_campaign_tools_refuse_the_exploration_switch_words(void)
{
    char *settle[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "settle"};
    char *mixed[] = {"tool", "a", "b", "c", "d", "e", "f", "g", "mixed-bytes", "2"};
    bool retry = false;
    bool preload = false;
    bool units = false;
    bool pre_programming = false;

    TEST_ASSERT_FALSE(scan_cli_parse_options(8, 9, settle, &retry, &preload, &units));
    TEST_ASSERT_FALSE(
        scan_cli_parse_campaign_options(8, 10, mixed, &retry, &preload, &pre_programming));
}

/* Parses the words of an exploration with the preload, the collection plan, the settle switch and
 * the bounds, and applies them to the scan configuration. */
static void apply_exploration_words_to_config(struct scan_config *config)
{
    char *words[] = {"tool",   "a",          "b",           "c",       "d",
                     "e",      "f",          "g",           "preload", "collection",
                     "settle", "hold-reads", "mixed-bytes", "2",       "erase-deviations",
                     "3"};
    struct scan_cli_exploration_words parsed = {0};

    TEST_ASSERT_TRUE(scan_cli_parse_exploration_words(8, 16, words, &parsed));
    scan_cli_apply_exploration_words(&parsed, config);
}

/* The parsed flags and switches of the words set the scan configuration. */
static void test_exploration_words_apply_their_switches_to_the_scan_config(void)
{
    struct scan_config config = {0};
    apply_exploration_words_to_config(&config);
    TEST_ASSERT_TRUE(config.preload_before_update);
    TEST_ASSERT_TRUE(config.preload_collection);
    TEST_ASSERT_TRUE(config.program_settles_unstable_bits);
    TEST_ASSERT_TRUE(config.hold_reads_until_released);
}

/* The parsed bound words set the bounds of the scan configuration. */
static void test_exploration_bound_words_apply_their_bounds_to_the_scan_config(void)
{
    struct scan_config config = {0};
    apply_exploration_words_to_config(&config);
    TEST_ASSERT_EQUAL_UINT32(2U, config.max_mixed_bytes);
    TEST_ASSERT_EQUAL_UINT32(3U, config.max_erase_deviations);
}

/* Runs the tests of the replay words: the trace pair, and the units, collection and resident words.
 */
static void run_replay_word_tests(void)
{
    RUN_TEST(test_replay_campaign_words_read_the_trace_pair_with_units_and_collection);
    RUN_TEST(test_replay_resident_word_reads_with_the_preload_and_the_trace_pair);
    RUN_TEST(test_replay_units_word_sets_the_units_output_alone);
    RUN_TEST(test_replay_retry_word_sets_the_retry_output_alone);
    RUN_TEST(test_replay_pre_programming_word_sets_the_pre_programming_output_alone);
    RUN_TEST(test_replay_trace_word_without_a_path_is_refused_and_leaves_the_outputs);
    RUN_TEST(test_replay_repeated_trace_word_is_refused_and_leaves_the_outputs);
    RUN_TEST(test_replay_collection_word_with_the_preload_sets_the_collection_output);
    RUN_TEST(test_replay_collection_word_alone_is_refused);
    RUN_TEST(test_replay_collection_word_is_refused_with_resident_keys);
    RUN_TEST(test_replay_repeated_units_word_is_refused);
    RUN_TEST(test_replay_units_and_collection_words_set_the_config_flags);
}

/* Runs the tests of the campaign words and the traced campaign words. */
static void run_campaign_word_tests(void)
{
    RUN_TEST(test_campaign_word_sets_the_pre_programming_output);
    RUN_TEST(test_campaign_options_without_the_word_write_false);
    RUN_TEST(test_campaign_word_combines_with_retry_and_preload_in_any_order);
    RUN_TEST(test_pre_programming_word_is_refused_when_repeated_or_untaken);
    RUN_TEST(test_resident_word_with_the_preload_sets_the_resident_output);
    RUN_TEST(test_resident_word_alone_is_refused);
    RUN_TEST(test_resident_word_is_refused_by_a_tool_without_it);
    RUN_TEST(test_scan_campaign_units_word_sets_the_units_output);
    RUN_TEST(test_scan_campaign_collection_word_with_the_preload_sets_the_collection_output);
    RUN_TEST(test_scan_campaign_collection_word_alone_is_refused);
    RUN_TEST(test_scan_campaign_collection_word_is_refused_with_resident_keys);
    RUN_TEST(test_scan_campaign_repeated_units_word_is_refused);
    RUN_TEST(test_scan_campaign_erase_word_is_refused);
    RUN_TEST(test_scan_campaign_words_set_the_retry_preload_and_units_config_flags);
    RUN_TEST(test_scan_campaign_words_set_the_collection_flag_and_clear_the_absent_ones);
    RUN_TEST(test_repeated_resident_word_is_refused);
    RUN_TEST(test_exploration_words_set_the_resident_and_units_outputs);
    RUN_TEST(test_exploration_refuses_the_resident_word_without_the_preload);
    RUN_TEST(test_exploration_refuses_the_pre_programming_word);
    RUN_TEST(test_exploration_collection_word_with_the_preload_sets_the_collection_output);
    RUN_TEST(test_exploration_refuses_the_collection_word_without_the_preload);
    RUN_TEST(test_exploration_refuses_the_collection_word_with_resident_keys);
    RUN_TEST(test_exploration_settle_word_sets_the_settle_output);
    RUN_TEST(test_exploration_hold_reads_word_sets_the_hold_output);
    RUN_TEST(test_exploration_mixed_bytes_word_takes_the_number_after_it);
    RUN_TEST(test_exploration_erase_deviations_word_takes_the_number_after_it);
    RUN_TEST(test_exploration_bound_words_refuse_zero_missing_and_non_numeric_values);
    RUN_TEST(test_exploration_erase_word_selects_the_erase_cuts);
    RUN_TEST(test_exploration_erase_word_allows_a_zero_erase_deviations_bound);
    RUN_TEST(test_erase_word_is_refused_for_a_campaign_and_when_repeated);
    RUN_TEST(test_exploration_refuses_a_repeated_switch_word);
    RUN_TEST(test_exploration_switch_words_are_off_without_them);
    RUN_TEST(test_exploration_words_combine_in_any_order);
    RUN_TEST(test_exploration_bounds_combine_with_the_other_words);
    RUN_TEST(test_exploration_words_apply_their_switches_to_the_scan_config);
    RUN_TEST(test_exploration_bound_words_apply_their_bounds_to_the_scan_config);
    RUN_TEST(test_exploration_words_apply_their_switches_to_the_explore_limits);
    RUN_TEST(test_result_line_config_takes_the_geometry_and_seed);
    RUN_TEST(test_result_line_config_takes_the_workload_flags);
    RUN_TEST(test_result_line_config_takes_the_switches);
    RUN_TEST(test_campaign_tools_refuse_the_exploration_switch_words);
    RUN_TEST(test_traced_campaign_word_reads_the_trace_pair_and_the_word);
}

/* Runs the tests of the replay bytes word and of the tools that refuse it. */
static void run_byte_range_word_tests(void)
{
    RUN_TEST(test_replay_bytes_word_takes_the_address_and_the_length);
    RUN_TEST(test_replay_bytes_word_without_its_length_is_refused);
    RUN_TEST(test_replay_bytes_word_with_zero_length_is_refused);
    RUN_TEST(test_replay_repeated_bytes_word_is_refused);
    RUN_TEST(test_scan_campaign_refuses_the_bytes_word);
    RUN_TEST(test_replay_bytes_word_with_a_non_number_address_is_refused_and_leaves_the_outputs);
    RUN_TEST(test_replay_bytes_word_with_a_non_number_length_is_refused_and_leaves_the_outputs);
    RUN_TEST(test_replay_bytes_word_with_an_address_past_64_bits_is_refused_and_leaves_the_outputs);
    RUN_TEST(test_replay_bytes_word_with_a_length_past_64_bits_is_refused_and_leaves_the_outputs);
    RUN_TEST(test_replay_bytes_word_accepts_the_largest_64_bit_numbers);
    RUN_TEST(test_replay_bytes_word_accepts_a_length_of_one);
    RUN_TEST(test_replay_bytes_word_accepts_an_address_of_zero);
    RUN_TEST(test_replay_bytes_word_accepts_an_address_of_one);
    RUN_TEST(test_exploration_words_refuse_the_bytes_word_and_leave_the_outputs);
    RUN_TEST(test_traced_campaign_words_refuse_the_bytes_word);
}

/* Runs the tests of the geometry, board and device names. */
static void run_device_name_tests(void)
{
    RUN_TEST(test_find_geometry_returns_each_named_geometry);
    RUN_TEST(test_find_geometry_returns_the_stm32f407_board_geometries);
    RUN_TEST(test_find_geometry_returns_the_nrf52840_word_geometry);
    RUN_TEST(test_device_spec_of_a_geometry_name_has_the_generic_profile);
    RUN_TEST(test_device_spec_of_a_board_name_has_the_board_geometry_and_profile);
    RUN_TEST(test_device_spec_of_an_stm32f407_board_name_has_the_board_geometry_and_profile);
    RUN_TEST(test_device_spec_refuses_an_unknown_name_and_leaves_the_output);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_absent_option_words_leave_both_options_off);
    RUN_TEST(test_retry_option_word_turns_on_the_retry_alone);
    RUN_TEST(test_preload_option_word_turns_on_the_preload_alone);
    RUN_TEST(test_both_option_words_turn_on_both_options_in_either_order);
    RUN_TEST(test_units_option_word_turns_on_the_units_alone);
    RUN_TEST(test_three_option_words_turn_on_the_three_options_in_any_order);
    RUN_TEST(test_units_word_is_refused_by_a_tool_without_its_output);
    RUN_TEST(test_tool_without_the_units_output_reads_the_other_words);
    RUN_TEST(test_repeated_or_unknown_option_words_are_refused_and_leave_outputs);
    RUN_TEST(test_empty_option_word_is_refused_and_leaves_outputs);
    RUN_TEST(test_repeated_units_word_is_refused_and_leaves_outputs);
    RUN_TEST(test_parse_uint64_reads_decimal_octal_and_hexadecimal);
    RUN_TEST(test_parse_uint64_refuses_a_sign_and_leading_white_space);
    RUN_TEST(test_parse_uint64_refuses_empty_trailing_and_overflowing_text);
    RUN_TEST(test_find_target_returns_each_scan_target_by_its_name);
    run_device_name_tests();
    RUN_TEST(test_parse_uint32_accepts_values_up_to_the_largest_uint32);
    RUN_TEST(test_parse_uint32_refuses_values_above_the_range_and_leaves_the_output);
    RUN_TEST(test_parse_switch_reads_on_as_enabled);
    RUN_TEST(test_parse_switch_reads_off_as_disabled);
    RUN_TEST(test_parse_switch_refuses_other_spellings);
    RUN_TEST(test_choice_argument_reads_a_comma_separated_sequence);
    RUN_TEST(test_choice_argument_reads_the_empty_sequence_as_no_values);
    RUN_TEST(test_choice_argument_refuses_malformed_sequences);
    RUN_TEST(test_choice_argument_reads_a_file_named_after_the_at_sign);
    RUN_TEST(test_choice_argument_refuses_a_missing_file);
    RUN_TEST(test_parse_uint64_reads_zero_and_the_largest_hexadecimal_value);
    RUN_TEST(test_parse_uint64_refuses_a_digit_outside_the_octal_base);
    RUN_TEST(test_parse_uint32_accepts_zero);
    RUN_TEST(test_choice_argument_reads_one_value_and_the_largest_value);
    run_campaign_word_tests();
    run_byte_range_word_tests();
    run_replay_word_tests();
    RUN_TEST(test_choice_argument_refuses_a_sign_and_leading_white_space);
    RUN_TEST(test_choice_argument_refuses_an_at_sign_without_a_path);
    RUN_TEST(test_choice_argument_reads_an_empty_file_as_the_empty_sequence);
    RUN_TEST(test_choice_argument_refuses_a_file_with_malformed_content);
    RUN_TEST(test_parsers_read_generated_values_in_each_base);
    RUN_TEST(test_choice_argument_reads_generated_sequences);
    RUN_TEST(test_traced_options_without_words_leave_everything_off);
    RUN_TEST(test_trace_word_takes_the_next_word_as_the_trace_path);
    RUN_TEST(test_trace_pair_and_option_words_come_in_any_order);
    RUN_TEST(test_word_after_trace_is_its_path_even_when_it_is_an_option_word);
    RUN_TEST(test_traced_options_refuse_bad_words_and_leave_outputs);
    RUN_TEST(test_options_without_a_trace_output_refuse_the_trace_word);
    run_preload_token_tests();
    return UNITY_END();
}
