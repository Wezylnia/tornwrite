#include <stddef.h>
#include <stdint.h>

#include <unity.h>

#include "crc32c.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static uint32_t crc_of(const uint8_t *bytes, size_t length_bytes)
{
    return fkv_crc32c_finish(fkv_crc32c_update(FKV_CRC32C_INITIAL, bytes, length_bytes));
}

/* The check values that docs/disk-format.md lists: the standard nine-digit string, 32 zero bytes,
 * 32 bytes of 0xFF, and the empty input. */
static void test_crc32c_matches_the_standard_check_value(void)
{
    static const uint8_t digits[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};

    TEST_ASSERT_EQUAL_HEX32(UINT32_C(0xE3069283), crc_of(digits, sizeof(digits)));
}

static void test_crc32c_of_thirty_two_zero_bytes_matches_the_check_value(void)
{
    static const uint8_t zeros[32] = {0U};

    TEST_ASSERT_EQUAL_HEX32(UINT32_C(0x8A9136AA), crc_of(zeros, sizeof(zeros)));
}

static void test_crc32c_of_thirty_two_ff_bytes_matches_the_check_value(void)
{
    uint8_t ones[32];
    for (size_t index = 0U; index < sizeof(ones); ++index) {
        ones[index] = 0xFFU;
    }

    TEST_ASSERT_EQUAL_HEX32(UINT32_C(0x62A8AB43), crc_of(ones, sizeof(ones)));
}

static void test_crc32c_of_empty_input_is_zero(void)
{
    TEST_ASSERT_EQUAL_HEX32(UINT32_C(0x00000000), crc_of(NULL, 0U));
}

/* Feeding the same bytes in pieces gives the same CRC as feeding them at once. */
static void test_crc32c_update_in_pieces_equals_one_update(void)
{
    static const uint8_t digits[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    uint32_t running = FKV_CRC32C_INITIAL;

    running = fkv_crc32c_update(running, digits, 4U);
    running = fkv_crc32c_update(running, digits + 4U, 5U);
    TEST_ASSERT_EQUAL_HEX32(crc_of(digits, sizeof(digits)), fkv_crc32c_finish(running));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_crc32c_matches_the_standard_check_value);
    RUN_TEST(test_crc32c_of_thirty_two_zero_bytes_matches_the_check_value);
    RUN_TEST(test_crc32c_of_thirty_two_ff_bytes_matches_the_check_value);
    RUN_TEST(test_crc32c_of_empty_input_is_zero);
    RUN_TEST(test_crc32c_update_in_pieces_equals_one_update);
    return UNITY_END();
}
