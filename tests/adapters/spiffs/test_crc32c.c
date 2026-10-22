#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <spiffs_kv/crc32c.h>
#include <unity.h>

#include "inexact_assertions.h"
#include "input_generator.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static uint32_t crc32c_of(const uint8_t *bytes, size_t length_bytes)
{
    return spiffs_kv_crc32c_finish(
        spiffs_kv_crc32c_update(SPIFFS_KV_CRC32C_INITIAL, bytes, length_bytes));
}

/* The four check values of CRC32C (Castagnoli, reflected, initial value and final XOR 0xFFFFFFFF):
 * the standard check string, 32 zero bytes, 32 bytes of 0xFF, and the empty input. */
static void test_check_values_match_the_crc32c_definition(void)
{
    static const uint8_t check_string[] = "123456789";
    uint8_t zeros[32] = {0U};
    uint8_t ones[32];
    memset(ones, 0xFF, sizeof(ones));

    TEST_ASSERT_EQUAL_HEX32(0xE3069283U, crc32c_of(check_string, sizeof(check_string) - 1U));
    TEST_ASSERT_EQUAL_HEX32(0x8A9136AAU, crc32c_of(zeros, sizeof(zeros)));
    TEST_ASSERT_EQUAL_HEX32(0x62A8AB43U, crc32c_of(ones, sizeof(ones)));
    TEST_ASSERT_EQUAL_HEX32(0x00000000U, crc32c_of(check_string, 0U));
}

/* Updating in pieces gives the same value as one pass, so the record is checked while it is read.
 */
static void test_piecewise_update_matches_one_pass(void)
{
    static const uint8_t check_string[] = "123456789";
    const size_t length_bytes = sizeof(check_string) - 1U;
    uint32_t running = SPIFFS_KV_CRC32C_INITIAL;
    running = spiffs_kv_crc32c_update(running, check_string, 4U);
    running = spiffs_kv_crc32c_update(running, check_string + 4U, length_bytes - 4U);

    TEST_ASSERT_EQUAL_HEX32(crc32c_of(check_string, length_bytes),
                            spiffs_kv_crc32c_finish(running));
}

/* The reflected CRC-32C of `bytes`, computed one bit at a time from the definition. */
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

/* Each seed gives 64 inputs of 0 to 64 bytes. The value of each input must equal the bitwise model,
 * and its value in two parts must equal its value in one. The inputs must reach an empty input, a
 * one-byte input, an input longer than the nine-byte check string and a byte with the top bit set.
 * A failure names the seed and the case. */
static void test_crc32c_matches_the_bitwise_model_on_generated_inputs(void)
{
    static const uint64_t seeds[] = {UINT64_C(0x1), UINT64_C(0x5EED), UINT64_C(0xC0FFEE)};
    size_t empty_inputs = 0U;
    size_t single_byte_inputs = 0U;
    size_t long_inputs = 0U;
    size_t high_bit_bytes = 0U;
    for (size_t seed_index = 0U; seed_index < sizeof(seeds) / sizeof(seeds[0]); ++seed_index) {
        struct input_generator generator = {seeds[seed_index]};
        for (unsigned int case_index = 0U; case_index < 64U; ++case_index) {
            char message[64];
            uint8_t bytes[64] = {0U};
            const size_t length_bytes = (size_t)input_generator_below(&generator, 65U);
            const size_t split_bytes = (size_t)input_generator_below(&generator, length_bytes + 1U);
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
            uint32_t running =
                spiffs_kv_crc32c_update(SPIFFS_KV_CRC32C_INITIAL, bytes, split_bytes);
            running =
                spiffs_kv_crc32c_update(running, bytes + split_bytes, length_bytes - split_bytes);
            TEST_ASSERT_EQUAL_HEX32_MESSAGE(crc32c_model(bytes, length_bytes),
                                            crc32c_of(bytes, length_bytes), message);
            TEST_ASSERT_EQUAL_HEX32_MESSAGE(crc32c_of(bytes, length_bytes),
                                            spiffs_kv_crc32c_finish(running), message);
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
    RUN_TEST(test_check_values_match_the_crc32c_definition);
    RUN_TEST(test_piecewise_update_matches_one_pass);
    RUN_TEST(test_crc32c_matches_the_bitwise_model_on_generated_inputs);
    return UNITY_END();
}
