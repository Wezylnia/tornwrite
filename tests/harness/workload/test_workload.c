/* Statuses that no test returns, with their reasons. WL_STATUS_NO_MEMORY is not reached: the
 * allocation failures of this host module are not simulated. WL_STATUS_CHOICE_ERROR is not
 * reached: wl_generate draws from its own random driver, which never exhausts, so no input
 * reaches its failure. */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <unity.h>
#include <workload/workload.h>

#include "inexact_assertions.h"
#include "input_generator.h"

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

static void test_generate_refuses_more_operations_than_a_32_bit_generation_can_number(void)
{
    struct wl_operation sentinel = {WL_OPERATION_GET, 7U, 9U};
    if (SIZE_MAX <= UINT32_MAX) {
        TEST_FAIL_MESSAGE("the host must have a size_t wider than 32 bits");
    }
    TEST_ASSERT_EQUAL(WL_STATUS_COUNTER_OVERFLOW,
                      wl_generate(UINT64_C(1), 4U, &sentinel, (size_t)UINT32_MAX + 1U));
    TEST_ASSERT_EQUAL(WL_OPERATION_GET, sentinel.kind);
    TEST_ASSERT_EQUAL_UINT32(7U, sentinel.key_id);
    TEST_ASSERT_EQUAL_UINT32(9U, sentinel.generation);
}

static void test_generate_numbers_each_operation_by_its_position_and_bounds_its_keys(void)
{
    struct wl_operation single[1];
    struct wl_operation operations[5];
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_generate(UINT64_C(0x20261018), 1U, single, 1U));
    TEST_ASSERT_EQUAL_UINT32(1U, single[0].generation);
    TEST_ASSERT_EQUAL_UINT32(0U, single[0].key_id);
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_generate(UINT64_C(0x20261018), UINT32_MAX, operations, 5U));
    /* Each operation draws its kind below 3, then its key id below the key count, from the random
     * driver of the seed: SplitMix64 from the seed, the low 32 bits of each value, and rejection of
     * the values below (2^32 - bound) mod bound, as docs/record-schema.md states. For seed
     * 0x20261018 and UINT32_MAX keys, that algorithm, computed outside the code under test, gives
     * these kinds and key ids, in order. */
    static const enum wl_operation_kind expected_kinds[5] = {
        WL_OPERATION_PUT, WL_OPERATION_PUT, WL_OPERATION_PUT, WL_OPERATION_GET, WL_OPERATION_GET};
    static const uint32_t expected_key_ids[5] = {4210098296U, 2383399171U, 2787744670U, 1764441673U,
                                                 1096881946U};
    for (size_t index = 0U; index < 5U; ++index) {
        TEST_ASSERT_EQUAL_UINT32((uint32_t)(index + 1U), operations[index].generation);
        TEST_ASSERT_EQUAL_INT(expected_kinds[index], operations[index].kind);
        TEST_ASSERT_EQUAL_UINT32(expected_key_ids[index], operations[index].key_id);
    }
    TEST_ASSERT_EQUAL(WL_STATUS_INVALID_ARGUMENT,
                      wl_generate(UINT64_C(0x20261018), 3U, operations, 0U));
}

static void test_key_encoding_at_its_byte_boundaries(void)
{
    uint8_t key[WL_KEY_BYTES] = {0U};
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_key(0x00000000U, key));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(((const uint8_t[]){0x00U, 0x00U, 0x00U, 0x00U}), key,
                                  WL_KEY_BYTES);
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_key(0x000000FFU, key));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(((const uint8_t[]){0xFFU, 0x00U, 0x00U, 0x00U}), key,
                                  WL_KEY_BYTES);
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_key(0x00000100U, key));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(((const uint8_t[]){0x00U, 0x01U, 0x00U, 0x00U}), key,
                                  WL_KEY_BYTES);
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_key(0xFFFFFFFFU, key));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(((const uint8_t[]){0xFFU, 0xFFU, 0xFFU, 0xFFU}), key,
                                  WL_KEY_BYTES);
}

static void test_value_encoding_at_its_boundaries(void)
{
    uint8_t value[WL_VALUE_BYTES] = {0U};
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_value(0U, 0U, value));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(
        ((const uint8_t[]){0x57U, 0x4CU, 0x56U, 0x31U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
                           0x00U, 0x00U, 0xFFU, 0xFFU, 0xFFU, 0xFFU}),
        value, WL_VALUE_BYTES);
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_value(0xFFFFFFFFU, 0xFFFFFFFFU, value));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(
        ((const uint8_t[]){0x57U, 0x4CU, 0x56U, 0x31U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
                           0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU}),
        value, WL_VALUE_BYTES);
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_value(1U, 2U, value));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(
        ((const uint8_t[]){0x57U, 0x4CU, 0x56U, 0x31U, 0x01U, 0x00U, 0x00U, 0x00U, 0x02U, 0x00U,
                           0x00U, 0x00U, 0xFCU, 0xFFU, 0xFFU, 0xFFU}),
        value, WL_VALUE_BYTES);
}

/* The model of a value: the magic, then the key id, the generation and the complement of their
 * XOR, each as four little-endian bytes. */
static void model_value(uint32_t key_id, uint32_t generation, uint8_t *value)
{
    const uint32_t words[3] = {key_id, generation, ~(key_id ^ generation)};
    value[0] = 0x57U;
    value[1] = 0x4CU;
    value[2] = 0x56U;
    value[3] = 0x31U;
    for (size_t word = 0U; word < 3U; ++word) {
        for (size_t byte = 0U; byte < 4U; ++byte) {
            value[4U + (4U * word) + byte] = (uint8_t)(words[word] >> (8U * byte));
        }
    }
}

#define WL_GENERATED_CASES     64U
#define WL_GENERATED_KEY_LIMIT 64U

static const uint64_t wl_seeds[] = {UINT64_C(0x20261018), UINT64_C(0),
                                    UINT64_C(0xFFFFFFFFFFFFFFFF)};

/* Stops the test, naming the seed and the case index of a generated check that failed. */
static void fail_wl_case(uint64_t seed, size_t index)
{
    char message[64];
    (void)snprintf(message, sizeof(message), "seed %llu, case %zu", (unsigned long long)seed,
                   index);
    TEST_FAIL_MESSAGE(message);
}

/* Checks one generated operation: its position gives its generation, its key is in range, and
 * its value encodes the same key and generation as the model. */
static void check_wl_operation(const struct wl_operation *operation, uint32_t key_count,
                               uint64_t seed, size_t index)
{
    uint8_t expected[WL_VALUE_BYTES] = {0U};
    uint8_t actual[WL_VALUE_BYTES] = {0U};
    if (operation->generation != (uint32_t)(index + 1U) || operation->key_id >= key_count) {
        fail_wl_case(seed, index);
    }
    model_value(operation->key_id, operation->generation, expected);
    TEST_ASSERT_EQUAL(WL_STATUS_OK,
                      wl_encode_value(operation->key_id, operation->generation, actual));
    for (size_t offset = 0U; offset < WL_VALUE_BYTES; ++offset) {
        if (actual[offset] != expected[offset]) {
            fail_wl_case(seed, index);
        }
    }
}

static void expect_generated_operations_follow_the_model_for_seed(uint64_t seed)
{
    struct input_generator generator = {seed};
    struct wl_operation operations[WL_GENERATED_CASES];
    size_t kind_counts[3] = {0U, 0U, 0U};
    const uint32_t key_count =
        (uint32_t)(1U + input_generator_below(&generator, WL_GENERATED_KEY_LIMIT));
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_generate(seed, key_count, operations, WL_GENERATED_CASES));
    for (size_t index = 0U; index < WL_GENERATED_CASES; ++index) {
        check_wl_operation(&operations[index], key_count, seed, index);
        kind_counts[operations[index].kind] += 1U;
    }
    ASSERT_CLASS_REACHED(kind_counts[WL_OPERATION_GET]);
    ASSERT_CLASS_REACHED(kind_counts[WL_OPERATION_PUT]);
    ASSERT_CLASS_REACHED(kind_counts[WL_OPERATION_DELETE]);
}

static void test_generated_operations_follow_the_model_for_three_seeds(void)
{
    for (size_t seed_index = 0U; seed_index < sizeof(wl_seeds) / sizeof(wl_seeds[0]);
         ++seed_index) {
        expect_generated_operations_follow_the_model_for_seed(wl_seeds[seed_index]);
    }
}

#define WL_PIN_KEY_COUNT       24U
#define WL_PIN_OPERATION_COUNT 2000U
#define WL_FNV_OFFSET_BASIS    UINT64_C(0xCBF29CE484222325)
#define WL_FNV_PRIME           UINT64_C(0x100000001B3)

static uint64_t fnv1a_step(uint64_t hash, uint8_t byte)
{
    return (hash ^ byte) * WL_FNV_PRIME;
}

/* FNV-1a over each operation as its kind byte, its key id and its generation, each number as four
 * little-endian bytes. */
static uint64_t hash_wl_operations(const struct wl_operation *operations, size_t count)
{
    uint64_t hash = WL_FNV_OFFSET_BASIS;
    for (size_t index = 0U; index < count; ++index) {
        const uint32_t words[2] = {operations[index].key_id, operations[index].generation};
        hash = fnv1a_step(hash, (uint8_t)operations[index].kind);
        for (size_t word = 0U; word < 2U; ++word) {
            for (size_t byte = 0U; byte < 4U; ++byte) {
                hash = fnv1a_step(hash, (uint8_t)(words[word] >> (8U * byte)));
            }
        }
    }
    return hash;
}

/* The workloads of the cross-library comparison: 24 keys and 2000 operations for each of its
 * sixteen seeds. The hashes were computed outside the repository from an independent SplitMix64
 * implementation of the generator, so that a change of the draw order, a bound or the key draw
 * changes them. */
static void test_comparison_workloads_keep_their_bytes(void)
{
    static const uint64_t seeds[16] = {
        UINT64_C(0x4D2A7C91), UINT64_C(0x9E13B5F0), UINT64_C(0x2C6F08A4), UINT64_C(0xB71D3E66),
        UINT64_C(0x5A88D1C3), UINT64_C(0xE04F9B2D), UINT64_C(0x17C3A6E8), UINT64_C(0x6D92F40B),
        UINT64_C(0xA5E01C7F), UINT64_C(0x3B4C8D59), UINT64_C(0xF2171E06), UINT64_C(0x8078A2B4),
        UINT64_C(0x0E9D5C3A), UINT64_C(0xC4B6F1D8), UINT64_C(0x7150E92F), UINT64_C(0xD9A3046C)};
    static const uint64_t expected_hashes[16] = {
        UINT64_C(0x744952D67016AF4E), UINT64_C(0x8532127B0A722372), UINT64_C(0x46D70DFE07C4A41B),
        UINT64_C(0x54B55CE90161537E), UINT64_C(0xECF45C7B0777D754), UINT64_C(0x5D36291AF69321D6),
        UINT64_C(0xAB32A9A57C81B43A), UINT64_C(0x87311526E0B03CB1), UINT64_C(0x36C0346D2331FF97),
        UINT64_C(0x6EF8A7F751FDA1D9), UINT64_C(0x9AFE4AF3CB5AA1F5), UINT64_C(0xB7C3DDDB4BACD5BD),
        UINT64_C(0x4984220CCD3B9E56), UINT64_C(0x7A639ADFCB23A016), UINT64_C(0xBAFF2A69973D1264),
        UINT64_C(0xFEB7924714810FDB)};
    static struct wl_operation operations[WL_PIN_OPERATION_COUNT];

    for (size_t seed_index = 0U; seed_index < 16U; ++seed_index) {
        char message[32];
        (void)snprintf(message, sizeof(message), "seed index %zu", seed_index);
        TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_generate(seeds[seed_index], WL_PIN_KEY_COUNT, operations,
                                                    WL_PIN_OPERATION_COUNT));
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(expected_hashes[seed_index],
                                         hash_wl_operations(operations, WL_PIN_OPERATION_COUNT),
                                         message);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_comparison_workloads_keep_their_bytes);
    RUN_TEST(test_same_seed_generates_same_operations);
    RUN_TEST(test_seed_gives_the_literal_operation_sequence);
    RUN_TEST(test_key_and_value_encoding_is_little_endian);
    RUN_TEST(test_generate_rejects_invalid_output_and_zero_keys);
    RUN_TEST(test_generate_refuses_more_operations_than_a_32_bit_generation_can_number);
    RUN_TEST(test_generate_numbers_each_operation_by_its_position_and_bounds_its_keys);
    RUN_TEST(test_key_encoding_at_its_byte_boundaries);
    RUN_TEST(test_value_encoding_at_its_boundaries);
    RUN_TEST(test_generated_operations_follow_the_model_for_three_seeds);
    return UNITY_END();
}
