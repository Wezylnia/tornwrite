#include <stdbool.h>
#include <stdint.h>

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

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_parse_uint64_reads_decimal_octal_and_hexadecimal);
    RUN_TEST(test_parse_uint64_refuses_a_sign_and_leading_white_space);
    RUN_TEST(test_parse_uint64_refuses_empty_trailing_and_overflowing_text);
    RUN_TEST(test_find_target_returns_each_scan_target_by_its_name);
    RUN_TEST(test_find_geometry_returns_each_named_geometry);
    return UNITY_END();
}
