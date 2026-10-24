#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <unity.h>

#include "crc32c.h"
#include "inexact_assertions.h"
#include "input_generator.h"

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

/* The reflected CRC-32C of bytes, computed one bit at a time from the definition: polynomial
 * 0x82F63B78, initial value and final XOR 0xFFFFFFFF. */
static uint32_t crc32c_model(const uint8_t *bytes, size_t length_bytes)
{
    uint32_t crc = 0xFFFFFFFFU;

    for (size_t index = 0U; index < length_bytes; ++index) {
        crc ^= bytes[index];
        for (unsigned int bit = 0U; bit < 8U; ++bit) {
            crc = (crc & 1U) != 0U ? (crc >> 1U) ^ 0x82F63B78U : crc >> 1U;
        }
    }
    return crc ^ 0xFFFFFFFFU;
}

/* Each seed gives 64 inputs of 0 to 92 bytes, the longest record. The CRC of each input must equal
 * the bitwise model, and its CRC in two parts must equal its CRC in one. The inputs must reach an
 * empty input, a one-byte input, an input longer than the nine-byte check string and a byte with
 * the top bit set. A failure names the seed and the case. */
static void test_crc32c_matches_the_bitwise_model_on_generated_inputs(void)
{
    static const uint64_t seeds[] = {UINT64_C(0x3), UINT64_C(0xCA57A9), UINT64_C(0x5EC7042)};
    size_t empty_inputs = 0U;
    size_t single_byte_inputs = 0U;
    size_t long_inputs = 0U;
    size_t high_bit_bytes = 0U;

    for (size_t seed_index = 0U; seed_index < sizeof(seeds) / sizeof(seeds[0]); ++seed_index) {
        struct input_generator generator = {seeds[seed_index]};

        for (unsigned int case_index = 0U; case_index < 64U; ++case_index) {
            char message[64];
            uint8_t bytes[92] = {0U};
            const size_t length_bytes = (size_t)input_generator_below(&generator, 93U);
            const size_t split_bytes = (size_t)input_generator_below(&generator, length_bytes + 1U);
            uint32_t running = FKV_CRC32C_INITIAL;

            for (size_t index = 0U; index < length_bytes; ++index) {
                bytes[index] = (uint8_t)input_generator_next(&generator);
                high_bit_bytes += (bytes[index] & 0x80U) != 0U ? 1U : 0U;
            }
            empty_inputs += length_bytes == 0U ? 1U : 0U;
            single_byte_inputs += length_bytes == 1U ? 1U : 0U;
            long_inputs += length_bytes > 9U ? 1U : 0U;
            /* The message holds a seed and a case index, which fit its 64 bytes, so the length that
             * snprintf returns is not checked. */
            (void)snprintf(message, sizeof(message), "seed %llu, case %u",
                           (unsigned long long)seeds[seed_index], case_index);
            running = fkv_crc32c_update(running, bytes, split_bytes);
            running = fkv_crc32c_update(running, bytes + split_bytes, length_bytes - split_bytes);
            TEST_ASSERT_EQUAL_HEX32_MESSAGE(crc32c_model(bytes, length_bytes),
                                            crc_of(bytes, length_bytes), message);
            TEST_ASSERT_EQUAL_HEX32_MESSAGE(crc_of(bytes, length_bytes), fkv_crc32c_finish(running),
                                            message);
        }
    }
    ASSERT_CLASS_REACHED(empty_inputs);
    ASSERT_CLASS_REACHED(single_byte_inputs);
    ASSERT_CLASS_REACHED(long_inputs);
    ASSERT_CLASS_REACHED(high_bit_bytes);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_crc32c_matches_the_standard_check_value);
    RUN_TEST(test_crc32c_of_thirty_two_zero_bytes_matches_the_check_value);
    RUN_TEST(test_crc32c_of_thirty_two_ff_bytes_matches_the_check_value);
    RUN_TEST(test_crc32c_of_empty_input_is_zero);
    RUN_TEST(test_crc32c_update_in_pieces_equals_one_update);
    RUN_TEST(test_crc32c_matches_the_bitwise_model_on_generated_inputs);
    return UNITY_END();
}
