#include <stdint.h>

#include <unity.h>

#include "codec.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* Numbers are stored least significant byte first, whatever the host byte order. */
static void test_u16_is_stored_least_significant_byte_first(void)
{
    uint8_t bytes[2] = {0U, 0U};

    fkv_store_u16(bytes, UINT16_C(0xABCD));
    TEST_ASSERT_EQUAL_HEX8(0xCDU, bytes[0]);
    TEST_ASSERT_EQUAL_HEX8(0xABU, bytes[1]);
    TEST_ASSERT_EQUAL_HEX16(UINT16_C(0xABCD), fkv_load_u16(bytes));
}

static void test_u32_is_stored_least_significant_byte_first(void)
{
    uint8_t bytes[4] = {0U, 0U, 0U, 0U};

    fkv_store_u32(bytes, UINT32_C(0x12345678));
    TEST_ASSERT_EQUAL_HEX8(0x78U, bytes[0]);
    TEST_ASSERT_EQUAL_HEX8(0x56U, bytes[1]);
    TEST_ASSERT_EQUAL_HEX8(0x34U, bytes[2]);
    TEST_ASSERT_EQUAL_HEX8(0x12U, bytes[3]);
    TEST_ASSERT_EQUAL_HEX32(UINT32_C(0x12345678), fkv_load_u32(bytes));
}

/* The extreme values round trip, which covers the top bit of each width. */
static void test_extreme_values_round_trip(void)
{
    uint8_t bytes[4];

    fkv_store_u16(bytes, UINT16_MAX);
    TEST_ASSERT_EQUAL_HEX16(UINT16_MAX, fkv_load_u16(bytes));
    fkv_store_u32(bytes, UINT32_MAX);
    TEST_ASSERT_EQUAL_HEX32(UINT32_MAX, fkv_load_u32(bytes));
    fkv_store_u32(bytes, 0U);
    TEST_ASSERT_EQUAL_HEX32(0U, fkv_load_u32(bytes));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_u16_is_stored_least_significant_byte_first);
    RUN_TEST(test_u32_is_stored_least_significant_byte_first);
    RUN_TEST(test_extreme_values_round_trip);
    return UNITY_END();
}
