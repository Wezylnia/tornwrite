#include <stdint.h>

#include <unity.h>
#include <workload/workload.h>

void setUp(void)
{
}
void tearDown(void)
{
}

static void test_same_seed_generates_same_operations(void)
{
    struct wl_operation first[32];
    struct wl_operation second[32];

    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_generate(0x12345678U, 7U, first, 32U));
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_generate(0x12345678U, 7U, second, 32U));
    for (size_t index = 0U; index < 32U; ++index) {
        TEST_ASSERT_EQUAL_INT(first[index].kind, second[index].kind);
        TEST_ASSERT_EQUAL_UINT32(first[index].key_id, second[index].key_id);
        TEST_ASSERT_EQUAL_UINT32(first[index].generation, second[index].generation);
    }
}

/* The first eight operations for seed 0x7A11CE over 24 keys. Each operation draws its kind below 3
 * and then its key below 24 from the seeded random choice driver. The values were computed outside
 * the repository with an independent SplitMix64 that also reproduces the choice test's values. The
 * generation is the operation's position plus one. */
static void test_seed_gives_the_literal_operation_sequence(void)
{
    static const enum wl_operation_kind expected_kinds[8] = {
        WL_OPERATION_DELETE, WL_OPERATION_PUT, WL_OPERATION_PUT,    WL_OPERATION_PUT,
        WL_OPERATION_GET,    WL_OPERATION_GET, WL_OPERATION_DELETE, WL_OPERATION_PUT};
    static const uint32_t expected_keys[8] = {3U, 13U, 13U, 23U, 12U, 8U, 23U, 12U};
    struct wl_operation operations[8];

    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_generate(UINT64_C(0x7A11CE), 24U, operations, 8U));
    for (size_t index = 0U; index < 8U; ++index) {
        TEST_ASSERT_EQUAL_INT(expected_kinds[index], operations[index].kind);
        TEST_ASSERT_EQUAL_UINT32(expected_keys[index], operations[index].key_id);
        TEST_ASSERT_EQUAL_UINT32(index + 1U, operations[index].generation);
    }
}

static void test_key_and_value_encoding_is_little_endian(void)
{
    uint8_t key[WL_KEY_BYTES];
    uint8_t value[WL_VALUE_BYTES];
    static const uint8_t expected_key[4] = {0x78U, 0x56U, 0x34U, 0x12U};
    static const uint8_t expected_value[16] = {0x57U, 0x4CU, 0x56U, 0x31U, 0x78U, 0x56U,
                                               0x34U, 0x12U, 0x04U, 0x03U, 0x02U, 0x01U,
                                               0x83U, 0xAAU, 0xC9U, 0xECU};

    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_key(0x12345678U, key));
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_value(0x12345678U, 0x01020304U, value));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_key, key, sizeof(key));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_value, value, sizeof(value));
}

static void test_generate_rejects_invalid_output_and_zero_keys(void)
{
    struct wl_operation operation;

    TEST_ASSERT_EQUAL(WL_STATUS_INVALID_ARGUMENT, wl_generate(1U, 1U, &operation, 0U));
    TEST_ASSERT_EQUAL(WL_STATUS_INVALID_ARGUMENT, wl_generate(1U, 0U, &operation, 1U));
    TEST_ASSERT_EQUAL(WL_STATUS_INVALID_ARGUMENT, wl_generate(1U, 1U, NULL, 1U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_same_seed_generates_same_operations);
    RUN_TEST(test_seed_gives_the_literal_operation_sequence);
    RUN_TEST(test_key_and_value_encoding_is_little_endian);
    RUN_TEST(test_generate_rejects_invalid_output_and_zero_keys);
    return UNITY_END();
}
