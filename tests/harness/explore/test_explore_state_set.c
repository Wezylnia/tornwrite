/* Statuses that no test returns: NO_MEMORY from explore_state_set_create and from
 * explore_state_set_insert. An allocation failure in a host module causes them, and no input
 * reaches one. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <scan/scan.h>
#include <unity.h>

#include "input_generator.h"
#include "state_set.h"

/* Seeds, cases per seed, the range of the drawn keys (small, so that draws repeat), and the longest
 * value of a generated checkpoint state. */
#define GENERATED_SEED_COUNT       3U
#define GENERATED_CASES_PER_SEED   300U
#define GENERATED_KEY_RANGE        97U
#define GENERATED_MAX_VALUE_LENGTH 8U

/* FNV-1a over bytes, with the offset basis and prime of the published 64-bit definition. */
#define MODEL_FNV_OFFSET_BASIS UINT64_C(0xCBF29CE484222325)
#define MODEL_FNV_PRIME        UINT64_C(0x100000001B3)
#define MODEL_BITS_PER_BYTE    8U
#define MODEL_WORD_BYTES       8U

void setUp(void)
{
}

void tearDown(void)
{
}

/* The keys inserted so far, for the linear search that the set's binary search is checked against.
 */
struct key_model {
    uint64_t keys[GENERATED_CASES_PER_SEED];
    size_t count;
};

/* The classes of a generated checkpoint state. */
enum state_class {
    STATE_ABSENT,
    STATE_PRESENT_EMPTY,
    STATE_PRESENT_VALUE,
    STATE_CLASS_COUNT,
};

/* A generated checkpoint state: a flash digest, the digest of the first instance's values, a
 * presence flag and a value of up to eight bytes. */
struct generated_state {
    uint64_t digest;
    uint64_t values_digest;
    bool present;
    size_t value_length;
    uint8_t value[GENERATED_MAX_VALUE_LENGTH];
};

/* Fails the test with the seed and the case index of a generated case that breaks its rule. */
static void fail_generated_case(uint64_t seed, size_t case_index)
{
    char message[64];
    (void)snprintf(message, sizeof(message), "seed %llu, case %zu", (unsigned long long)seed,
                   case_index);
    TEST_FAIL_MESSAGE(message);
}

static void test_insert_reports_a_new_key_once(void)
{
    struct explore_state_set *set = NULL;
    bool inserted = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_create(&set));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_insert(set, 5U, &inserted));
    TEST_ASSERT_TRUE(inserted);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_insert(set, 5U, &inserted));
    TEST_ASSERT_FALSE(inserted);
    TEST_ASSERT_EQUAL_UINT(1U, explore_state_set_count(set));
    explore_state_set_destroy(set);
}

/* Inserts many keys so that the set grows, then checks that each key is still present. */
static void test_set_grows_and_keeps_every_key(void)
{
    const size_t key_count = 1000U;
    struct explore_state_set *set = NULL;
    bool inserted = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_create(&set));
    for (size_t index = 0U; index < key_count; ++index) {
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_insert(
                                                  set, ((uint64_t)index * 7919U) + 1U, &inserted));
        TEST_ASSERT_TRUE(inserted);
    }
    TEST_ASSERT_EQUAL_UINT(key_count, explore_state_set_count(set));
    for (size_t index = 0U; index < key_count; ++index) {
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_insert(
                                                  set, ((uint64_t)index * 7919U) + 1U, &inserted));
        TEST_ASSERT_FALSE(inserted);
    }
    TEST_ASSERT_EQUAL_UINT(key_count, explore_state_set_count(set));
    explore_state_set_destroy(set);
}

/* Inserts 64 keys, then a 65th, which makes the set grow. Every key stays found after the growth.
 */
static void test_set_grows_past_its_initial_capacity_and_keeps_every_key(void)
{
    const size_t initial_capacity = 64U;
    struct explore_state_set *set = NULL;
    bool inserted = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_create(&set));
    for (size_t index = 0U; index < initial_capacity; ++index) {
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                              explore_state_set_insert(set, (uint64_t)index + 1U, &inserted));
        TEST_ASSERT_TRUE(inserted);
    }
    TEST_ASSERT_EQUAL_UINT(initial_capacity, explore_state_set_count(set));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_insert(
                                              set, (uint64_t)(initial_capacity + 1U), &inserted));
    TEST_ASSERT_TRUE(inserted);
    TEST_ASSERT_EQUAL_UINT(initial_capacity + 1U, explore_state_set_count(set));
    for (size_t index = 0U; index <= initial_capacity; ++index) {
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                              explore_state_set_insert(set, (uint64_t)index + 1U, &inserted));
        TEST_ASSERT_FALSE(inserted);
    }
    explore_state_set_destroy(set);
}

static void test_new_set_holds_no_keys(void)
{
    struct explore_state_set *set = NULL;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_create(&set));
    TEST_ASSERT_EQUAL_UINT(0U, explore_state_set_count(set));
    explore_state_set_destroy(set);
}

static void test_create_rejects_a_null_output(void)
{
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, explore_state_set_create(NULL));
}

static void test_insert_rejects_null_arguments(void)
{
    struct explore_state_set *set = NULL;
    bool inserted = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_create(&set));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_state_set_insert(NULL, 1U, &inserted));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, explore_state_set_insert(set, 1U, NULL));
    TEST_ASSERT_EQUAL_UINT(0U, explore_state_set_count(set));
    explore_state_set_destroy(set);
}

/* The smallest and the largest 64-bit keys are stored as keys of their own. */
static void test_smallest_and_largest_keys_are_stored(void)
{
    const uint64_t keys[2] = {0U, UINT64_MAX};
    struct explore_state_set *set = NULL;
    bool inserted = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_create(&set));
    for (size_t index = 0U; index < 2U; ++index) {
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                              explore_state_set_insert(set, keys[index], &inserted));
        TEST_ASSERT_TRUE(inserted);
    }
    TEST_ASSERT_EQUAL_UINT(2U, explore_state_set_count(set));
    for (size_t index = 0U; index < 2U; ++index) {
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                              explore_state_set_insert(set, keys[index], &inserted));
        TEST_ASSERT_FALSE(inserted);
    }
    TEST_ASSERT_EQUAL_UINT(2U, explore_state_set_count(set));
    explore_state_set_destroy(set);
}

/* Keys inserted from the largest to the smallest are all found afterwards. */
static void test_keys_inserted_in_descending_order_are_all_found(void)
{
    const uint64_t keys[3] = {3U, 2U, 1U};
    struct explore_state_set *set = NULL;
    bool inserted = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_create(&set));
    for (size_t index = 0U; index < 3U; ++index) {
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                              explore_state_set_insert(set, keys[index], &inserted));
        TEST_ASSERT_TRUE(inserted);
    }
    TEST_ASSERT_EQUAL_UINT(3U, explore_state_set_count(set));
    for (size_t index = 0U; index < 3U; ++index) {
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                              explore_state_set_insert(set, keys[index], &inserted));
        TEST_ASSERT_FALSE(inserted);
    }
    explore_state_set_destroy(set);
}

static void test_destroy_accepts_null(void)
{
    explore_state_set_destroy(NULL);
}

/* The literal keys of the tests below are the FNV-1a 64 of a state's bytes: the eight bytes of the
 * flash digest, least significant first, the eight bytes of the digest of the first instance's
 * values, the presence byte, the eight bytes of the hashed value length (0 for an absent value),
 * and the value bytes. They were computed from that byte layout outside the code under test. */

/* Each key differs from the key of the first state in one part of the state: the flash digest, a
 * value byte, the value length, or the presence. The digest of the first instance's values is 0 in
 * these states. */
static void test_state_key_depends_on_each_part_of_the_state(void)
{
    const uint8_t first_value[2] = {0x01U, 0x02U};
    const uint8_t second_value[2] = {0x01U, 0x03U};

    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x76AB466FCEBC9404),
                            explore_state_key(7U, 0U, true, first_value, 2U));
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x20D2BD4C547CA9C5),
                            explore_state_key(8U, 0U, true, first_value, 2U));
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x76AB476FCEBC95B7),
                            explore_state_key(7U, 0U, true, second_value, 2U));
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x3A7E0CB450C8931B),
                            explore_state_key(7U, 0U, true, first_value, 1U));
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x89F8AACCD543B906),
                            explore_state_key(7U, 0U, false, first_value, 2U));
}

/* Two states that differ only in the digest of the first instance's values have different keys. */
static void test_state_key_depends_on_the_digest_of_the_first_instance_values(void)
{
    const uint8_t value[2] = {0x01U, 0x02U};

    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x8565A16F12FBFE87),
                            explore_state_key(7U, 1U, true, value, 2U));
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x6EA1186699DEAED6),
                            explore_state_key(7U, 2U, true, value, 2U));
}

/* An absent value hashes no value bytes and a length of 0, so two absent values with different
 * bytes give the same key. */
static void test_absent_value_contributes_no_value_bytes(void)
{
    const uint8_t first_value[2] = {0x01U, 0x02U};
    const uint8_t second_value[2] = {0x09U, 0x0AU};

    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0xED3470D84128C452),
                            explore_state_key(3U, 0U, false, first_value, 0U));
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0xED3470D84128C452),
                            explore_state_key(3U, 0U, false, second_value, 0U));
}

/* A present value of no bytes has a presence flag that an absent value lacks. */
static void test_present_empty_value_differs_from_absent_value(void)
{
    const uint8_t value[1] = {0x01U};

    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x809EC635D5C3BA65),
                            explore_state_key(3U, 0U, true, value, 0U));
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0xED3470D84128C452),
                            explore_state_key(3U, 0U, false, value, 0U));
}

/* Returns whether `key` is among the keys of `model`, by a linear search. */
static bool model_contains(const struct key_model *model, uint64_t key)
{
    for (size_t index = 0U; index < model->count; ++index) {
        if (model->keys[index] == key) {
            return true;
        }
    }
    return false;
}

/* Inserts the key of one generated case and returns whether the set reported it as new. Fails when
 * the insert fails or when the set's answer differs from the linear search. */
static bool insert_generated_key(struct explore_state_set *set, const struct key_model *model,
                                 uint64_t seed, size_t case_index, uint64_t key)
{
    bool inserted = false;
    if (explore_state_set_insert(set, key, &inserted) != SCAN_STATUS_OK) {
        fail_generated_case(seed, case_index);
    }
    if (inserted == model_contains(model, key)) {
        fail_generated_case(seed, case_index);
    }
    return inserted;
}

/* Inserts keys drawn from a small range from three fixed seeds, so that many draws repeat a key.
 * Each insert is checked against a linear search of the keys inserted before it. */
static void test_insert_matches_a_linear_model_for_generated_keys(void)
{
    const uint64_t seeds[GENERATED_SEED_COUNT] = {UINT64_C(0x20261018), UINT64_C(0),
                                                  UINT64_C(0xFFFFFFFFFFFFFFFF)};
    bool saw_new_key = false;
    bool saw_repeated_key = false;
    for (size_t seed_index = 0U; seed_index < GENERATED_SEED_COUNT; ++seed_index) {
        struct input_generator generator = {seeds[seed_index]};
        struct explore_state_set *set = NULL;
        struct key_model model = {{0U}, 0U};
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_create(&set));
        for (size_t case_index = 0U; case_index < GENERATED_CASES_PER_SEED; ++case_index) {
            const uint64_t key = input_generator_below(&generator, GENERATED_KEY_RANGE);
            if (insert_generated_key(set, &model, seeds[seed_index], case_index, key)) {
                model.keys[model.count] = key;
                ++model.count;
                saw_new_key = true;
            } else {
                saw_repeated_key = true;
            }
        }
        TEST_ASSERT_EQUAL_UINT(model.count, explore_state_set_count(set));
        explore_state_set_destroy(set);
    }
    TEST_ASSERT_TRUE(saw_new_key);
    TEST_ASSERT_TRUE(saw_repeated_key);
}

/* FNV-1a over one byte. */
static uint64_t model_hash_byte(uint64_t hash, uint8_t byte)
{
    return (hash ^ byte) * MODEL_FNV_PRIME;
}

/* Feeds the eight bytes of `word` into the hash, least significant first. */
static uint64_t model_hash_word(uint64_t hash, uint64_t word)
{
    for (size_t index = 0U; index < MODEL_WORD_BYTES; ++index) {
        hash = model_hash_byte(hash, (uint8_t)(word >> (index * MODEL_BITS_PER_BYTE)));
    }
    return hash;
}

/* The key of a checkpoint state: the digest, the digest of the first instance's values, the
 * presence flag, the value length and the value bytes. An absent value has no value bytes. */
static uint64_t model_state_key(uint64_t digest, uint64_t values_digest, bool present,
                                const uint8_t *value, size_t value_length)
{
    const size_t hashed_length = present ? value_length : 0U;
    uint64_t hash = model_hash_word(MODEL_FNV_OFFSET_BASIS, digest);
    hash = model_hash_word(hash, values_digest);
    hash = model_hash_byte(hash, (uint8_t)(present ? 1U : 0U));
    hash = model_hash_word(hash, (uint64_t)hashed_length);
    for (size_t index = 0U; index < hashed_length; ++index) {
        hash = model_hash_byte(hash, value[index]);
    }
    return hash;
}

/* Draws the digest, the digest of the first instance's values, the presence flag, the value length
 * and the value bytes of one state. */
static void draw_state(struct input_generator *generator, struct generated_state *state)
{
    state->digest = input_generator_next(generator);
    state->values_digest = input_generator_next(generator);
    state->present = input_generator_below(generator, 2U) == 1U;
    state->value_length = (size_t)input_generator_below(generator, GENERATED_MAX_VALUE_LENGTH + 1U);
    for (size_t index = 0U; index < GENERATED_MAX_VALUE_LENGTH; ++index) {
        state->value[index] = (uint8_t)input_generator_next(generator);
    }
}

static enum state_class classify_state(const struct generated_state *state)
{
    if (!state->present) {
        return STATE_ABSENT;
    }
    return state->value_length == 0U ? STATE_PRESENT_EMPTY : STATE_PRESENT_VALUE;
}

/* Checks that the key of a generated state equals the model's key. */
static void check_generated_state_key(const struct generated_state *state, uint64_t seed,
                                      size_t case_index)
{
    const uint64_t expected = model_state_key(state->digest, state->values_digest, state->present,
                                              state->value, state->value_length);
    if (explore_state_key(state->digest, state->values_digest, state->present, state->value,
                          state->value_length) != expected) {
        fail_generated_case(seed, case_index);
    }
}

/* Computes the keys of generated states from three fixed seeds and compares each with the FNV-1a
 * model. The draws reach an absent state, a present state with no value bytes, and a present state
 * with value bytes. */
static void test_state_key_matches_the_fnv1a_model_for_generated_states(void)
{
    const uint64_t seeds[GENERATED_SEED_COUNT] = {UINT64_C(0x20261018), UINT64_C(0),
                                                  UINT64_C(0xFFFFFFFFFFFFFFFF)};
    bool reached[STATE_CLASS_COUNT] = {false};
    for (size_t seed_index = 0U; seed_index < GENERATED_SEED_COUNT; ++seed_index) {
        struct input_generator generator = {seeds[seed_index]};
        for (size_t case_index = 0U; case_index < GENERATED_CASES_PER_SEED; ++case_index) {
            struct generated_state state = {0};
            draw_state(&generator, &state);
            check_generated_state_key(&state, seeds[seed_index], case_index);
            reached[classify_state(&state)] = true;
        }
    }
    TEST_ASSERT_TRUE(reached[STATE_ABSENT]);
    TEST_ASSERT_TRUE(reached[STATE_PRESENT_EMPTY]);
    TEST_ASSERT_TRUE(reached[STATE_PRESENT_VALUE]);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_insert_reports_a_new_key_once);
    RUN_TEST(test_set_grows_and_keeps_every_key);
    RUN_TEST(test_set_grows_past_its_initial_capacity_and_keeps_every_key);
    RUN_TEST(test_new_set_holds_no_keys);
    RUN_TEST(test_create_rejects_a_null_output);
    RUN_TEST(test_insert_rejects_null_arguments);
    RUN_TEST(test_smallest_and_largest_keys_are_stored);
    RUN_TEST(test_keys_inserted_in_descending_order_are_all_found);
    RUN_TEST(test_destroy_accepts_null);
    RUN_TEST(test_state_key_depends_on_each_part_of_the_state);
    RUN_TEST(test_state_key_depends_on_the_digest_of_the_first_instance_values);
    RUN_TEST(test_absent_value_contributes_no_value_bytes);
    RUN_TEST(test_present_empty_value_differs_from_absent_value);
    RUN_TEST(test_insert_matches_a_linear_model_for_generated_keys);
    RUN_TEST(test_state_key_matches_the_fnv1a_model_for_generated_states);
    return UNITY_END();
}
