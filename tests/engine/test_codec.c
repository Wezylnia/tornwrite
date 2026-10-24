#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <unity.h>

#include "codec.h"
#include "inexact_assertions.h"
#include "input_generator.h"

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

/* The values on each side of a byte boundary keep their bytes apart: 255 and 256, 65,535 and
 * 65,536, 2^24 - 1 and 2^24. */
static void test_values_at_byte_boundaries_store_their_literal_bytes(void)
{
    static const uint8_t u16_255[2] = {0xFFU, 0x00U};
    static const uint8_t u16_256[2] = {0x00U, 0x01U};
    static const uint8_t u32_65535[4] = {0xFFU, 0xFFU, 0x00U, 0x00U};
    static const uint8_t u32_65536[4] = {0x00U, 0x00U, 0x01U, 0x00U};
    static const uint8_t u32_below_2_24[4] = {0xFFU, 0xFFU, 0xFFU, 0x00U};
    static const uint8_t u32_2_24[4] = {0x00U, 0x00U, 0x00U, 0x01U};
    uint8_t bytes[4] = {0U};

    fkv_store_u16(bytes, 255U);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(u16_255, bytes, 2U);
    fkv_store_u16(bytes, 256U);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(u16_256, bytes, 2U);
    fkv_store_u32(bytes, 65535U);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(u32_65535, bytes, 4U);
    fkv_store_u32(bytes, 65536U);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(u32_65536, bytes, 4U);
    fkv_store_u32(bytes, 16777215U);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(u32_below_2_24, bytes, 4U);
    fkv_store_u32(bytes, 16777216U);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(u32_2_24, bytes, 4U);
}

/* Copying or filling zero bytes changes nothing; copying or filling n bytes changes exactly the
 * first n. */
static void test_copy_and_fill_change_exactly_their_length(void)
{
    static const uint8_t source[3] = {0x01U, 0x02U, 0x03U};
    static const uint8_t untouched[4] = {0xA5U, 0xA5U, 0xA5U, 0xA5U};
    static const uint8_t one_copied[4] = {0x01U, 0xA5U, 0xA5U, 0xA5U};
    static const uint8_t three_copied[4] = {0x01U, 0x02U, 0x03U, 0xA5U};
    static const uint8_t three_filled[4] = {0x5AU, 0x5AU, 0x5AU, 0xA5U};
    uint8_t destination[4];

    memset(destination, 0xA5, sizeof(destination));
    fkv_copy_bytes(destination, source, 0U);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(untouched, destination, sizeof(destination));
    fkv_fill_bytes(destination, 0x5AU, 0U);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(untouched, destination, sizeof(destination));
    fkv_copy_bytes(destination, source, 1U);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(one_copied, destination, sizeof(destination));
    fkv_copy_bytes(destination, source, 3U);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(three_copied, destination, sizeof(destination));
    fkv_fill_bytes(destination, 0x5AU, 3U);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(three_filled, destination, sizeof(destination));
}

/* Each seed gives 256 values of each width. A stored value must hold the bytes of the shift model,
 * least significant first, and must load back to itself. The values must reach a 16-bit value
 * above 255 and a 32-bit value above 2^24 - 1, whose high bytes a byte-order defect moves, and a
 * value with its top bit set. A failure names the seed and the case. */
static void test_store_and_load_match_the_shift_model_on_generated_values(void)
{
    static const uint64_t seeds[] = {UINT64_C(0x2), UINT64_C(0xC0DEC), UINT64_C(0xB17E5)};
    size_t u16_high_byte_values = 0U;
    size_t u32_high_byte_values = 0U;
    size_t top_bit_values = 0U;

    for (size_t seed_index = 0U; seed_index < sizeof(seeds) / sizeof(seeds[0]); ++seed_index) {
        struct input_generator generator = {seeds[seed_index]};

        for (unsigned int case_index = 0U; case_index < 256U; ++case_index) {
            char message[64];
            const uint16_t value16 = (uint16_t)input_generator_next(&generator);
            const uint32_t value32 = (uint32_t)input_generator_next(&generator);
            const uint8_t model16[2] = {(uint8_t)(value16 & 0xFFU), (uint8_t)(value16 >> 8U)};
            const uint8_t model32[4] = {
                (uint8_t)(value32 & 0xFFU), (uint8_t)((value32 >> 8U) & 0xFFU),
                (uint8_t)((value32 >> 16U) & 0xFFU), (uint8_t)(value32 >> 24U)};
            uint8_t bytes[4] = {0U};

            u16_high_byte_values += value16 > 255U ? 1U : 0U;
            u32_high_byte_values += value32 > 16777215U ? 1U : 0U;
            top_bit_values += (value32 & 0x80000000U) != 0U ? 1U : 0U;
            /* The message holds a seed and a case index, which fit its 64 bytes, so the length that
             * snprintf returns is not checked. */
            (void)snprintf(message, sizeof(message), "seed %llu, case %u",
                           (unsigned long long)seeds[seed_index], case_index);
            fkv_store_u16(bytes, value16);
            TEST_ASSERT_EQUAL_HEX8_ARRAY_MESSAGE(model16, bytes, 2U, message);
            TEST_ASSERT_EQUAL_HEX16_MESSAGE(value16, fkv_load_u16(bytes), message);
            fkv_store_u32(bytes, value32);
            TEST_ASSERT_EQUAL_HEX8_ARRAY_MESSAGE(model32, bytes, 4U, message);
            TEST_ASSERT_EQUAL_HEX32_MESSAGE(value32, fkv_load_u32(bytes), message);
        }
    }
    ASSERT_CLASS_REACHED(u16_high_byte_values);
    ASSERT_CLASS_REACHED(u32_high_byte_values);
    ASSERT_CLASS_REACHED(top_bit_values);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_u16_is_stored_least_significant_byte_first);
    RUN_TEST(test_u32_is_stored_least_significant_byte_first);
    RUN_TEST(test_extreme_values_round_trip);
    RUN_TEST(test_values_at_byte_boundaries_store_their_literal_bytes);
    RUN_TEST(test_copy_and_fill_change_exactly_their_length);
    RUN_TEST(test_store_and_load_match_the_shift_model_on_generated_values);
    return UNITY_END();
}
