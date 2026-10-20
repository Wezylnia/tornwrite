#include <stdint.h>
#include <string.h>

#include <spiffs_kv/crc32c.h>
#include <unity.h>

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

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_check_values_match_the_crc32c_definition);
    RUN_TEST(test_piecewise_update_matches_one_pass);
    return UNITY_END();
}
