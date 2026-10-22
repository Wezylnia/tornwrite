#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <scan/target.h>
#include <unity.h>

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
    static const char *const names[] = {"littlefs", "flashdb", "spiffs", "flashkv", "zephyr_nvs"};

    for (size_t index = 0U; index < sizeof(names) / sizeof(names[0]); ++index) {
        const struct scan_target *target = scan_cli_find_target(names[index]);
        TEST_ASSERT_NOT_NULL_MESSAGE(target, names[index]);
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
    TEST_ASSERT_EQUAL_UINT(4096U, large->sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT(16U, large->sector_count);
    TEST_ASSERT_EQUAL_UINT(1U, large->read_unit_bytes);
    TEST_ASSERT_EQUAL_UINT(1U, large->program_unit_bytes);
    TEST_ASSERT_NULL(scan_cli_find_geometry("8x256"));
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

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_parse_uint64_reads_decimal_octal_and_hexadecimal);
    RUN_TEST(test_parse_uint64_refuses_a_sign_and_leading_white_space);
    RUN_TEST(test_parse_uint64_refuses_empty_trailing_and_overflowing_text);
    RUN_TEST(test_find_target_returns_each_scan_target_by_its_name);
    RUN_TEST(test_find_geometry_returns_each_named_geometry);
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
    return UNITY_END();
}
