/* Statuses that no test returns, with their reasons. WL_STATUS_NO_MEMORY is not reached: the
 * allocation failures of this host module are not simulated. WL_STATUS_CHOICE_ERROR is not
 * reached: the generator draws from its own random driver, which never exhausts.
 *
 * The expected streams were computed outside the repository by an independent implementation of
 * the stream definition in workload.h over SplitMix64, which also reproduces the literal streams
 * of test_workload.c. In a stream written as a string, G is a get, P a put, D a delete, R a
 * restart, C a collect, S a snapshot check, B a transaction begin, M a transaction commit and A a
 * transaction abort. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <unity.h>
#include <workload/workload.h>

#include "inexact_assertions.h"

#define STREAM_LIMIT 512U

void setUp(void)
{
}
void tearDown(void)
{
}

static enum wl_operation_kind kind_of_letter(char letter)
{
    static const char letters[WL_OPERATION_KIND_COUNT + 1U] = "GPDRCSBMA";
    const char *found = strchr(letters, letter);
    if (found == NULL || letter == '\0') {
        TEST_FAIL_MESSAGE("a stream letter names no operation kind");
    }
    return (enum wl_operation_kind)(found - letters);
}

/* Asserts that `operations` holds the stream whose kinds are `kinds` and whose key ids are `keys`,
 * with the generation of each entry equal to its position plus one. */
static void expect_stream(const struct wl_operation *operations, const char *kinds,
                          const uint32_t *keys)
{
    const size_t count = strlen(kinds);
    for (size_t index = 0U; index < count; ++index) {
        char message[48];
        (void)snprintf(message, sizeof(message), "operation %zu", index);
        TEST_ASSERT_EQUAL_INT_MESSAGE(kind_of_letter(kinds[index]), operations[index].kind,
                                      message);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(keys[index], operations[index].key_id, message);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE((uint32_t)(index + 1U), operations[index].generation,
                                         message);
    }
}

static const struct wl_mix all_kinds_mix = {{6U, 6U, 3U, 2U, 2U, 3U, 4U, 3U, 1U}};
static const struct wl_mix begin_heavy_mix = {{1U, 1U, 1U, 0U, 0U, 0U, 100U, 1U, 1U}};

/* The weights 6, 6, 3, 2, 2, 3, 4, 3, 1 give a top-level draw below 6 + 6 + 3 + 2 + 2 + 3 + 4 = 26
 * and an ending draw below 4. The stream holds every kind, four commits and one abort. */
static void test_mixed_stream_gives_the_literal_kinds_and_keys_of_a_seed(void)
{
    static const uint32_t keys[40] = {
        0U, 1U, 0U,  7U, 21U, 0U, 8U, 0U,  12U, 20U, 23U, 0U, 1U, 8U, 0U, 0U, 17U, 3U, 0U,  13U,
        0U, 0U, 20U, 4U, 6U,  0U, 3U, 15U, 11U, 0U,  0U,  9U, 0U, 4U, 4U, 2U, 7U,  0U, 10U, 0U};
    struct wl_operation operations[40];

    TEST_ASSERT_EQUAL(WL_STATUS_OK,
                      wl_generate_mixed(UINT64_C(0x7A11CE), 24U, &all_kinds_mix, operations, 40U));
    expect_stream(operations, "SPBPPMDBPPDMGGCSGGBPMRPGGBPDPABPMPGGDSGR", keys);
}

/* The weights 1, 1, 1 and no other weight draw the kind below 3 and then a key below 24, as
 * wl_generate does. The first eight operations are the literal sequence of seed 0x7A11CE of
 * test_workload.c; the first 200 operations of three seeds equal those of wl_generate. */
static void test_mixed_stream_with_equal_basic_weights_is_the_basic_stream(void)
{
    static const struct wl_mix basic_mix = {{1U, 1U, 1U, 0U, 0U, 0U, 0U, 0U, 0U}};
    static const uint32_t first_keys[8] = {3U, 13U, 13U, 23U, 12U, 8U, 23U, 12U};
    static const uint64_t seeds[3] = {UINT64_C(0x7A11CE), UINT64_C(0x4D2A7C91),
                                      UINT64_C(0x9E13B5F0)};
    struct wl_operation mixed[200];
    struct wl_operation basic[200];

    TEST_ASSERT_EQUAL(WL_STATUS_OK,
                      wl_generate_mixed(UINT64_C(0x7A11CE), 24U, &basic_mix, mixed, 8U));
    expect_stream(mixed, "DPPPGGDP", first_keys);
    for (size_t seed_index = 0U; seed_index < 3U; ++seed_index) {
        TEST_ASSERT_EQUAL(WL_STATUS_OK,
                          wl_generate_mixed(seeds[seed_index], 24U, &basic_mix, mixed, 200U));
        TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_generate(seeds[seed_index], 24U, basic, 200U));
        for (size_t index = 0U; index < 200U; ++index) {
            char message[48];
            (void)snprintf(message, sizeof(message), "seed %zu, operation %zu", seed_index, index);
            TEST_ASSERT_EQUAL_INT_MESSAGE(basic[index].kind, mixed[index].kind, message);
            TEST_ASSERT_EQUAL_UINT32_MESSAGE(basic[index].key_id, mixed[index].key_id, message);
            TEST_ASSERT_EQUAL_UINT32_MESSAGE(basic[index].generation, mixed[index].generation,
                                             message);
        }
    }
}

/* With the weight of the begin at 100 of 103, nearly every top-level draw starts a transaction,
 * but a draw with fewer than 3 entries left excludes it. Counts 1 and 2 hold plain operations;
 * count 3 holds a transaction of one operation that ends at the last entry; count 4 a transaction
 * of two; count 5 a transaction of one and two plain operations; count 6 two transactions. */
static void test_transaction_is_started_only_where_three_entries_remain(void)
{
    static const char *const kinds[6] = {"D", "DP", "BDA", "BDDA", "BDAPD", "BDABDM"};
    static const uint32_t keys[6][6] = {{3U},
                                        {3U, 13U},
                                        {0U, 13U, 0U},
                                        {0U, 13U, 13U, 0U},
                                        {0U, 13U, 0U, 7U, 21U},
                                        {0U, 13U, 0U, 0U, 21U, 0U}};
    struct wl_operation operations[6];

    for (size_t count = 1U; count <= 6U; ++count) {
        TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_generate_mixed(UINT64_C(0x7A11CE), 24U, &begin_heavy_mix,
                                                          operations, count));
        expect_stream(operations, kinds[count - 1U], keys[count - 1U]);
    }
}

/* The weights of the ending kinds and of the put and delete kinds decide the transaction ends
 * and its inner kinds with certainty when one of each pair is 0. Commit 1 and abort 0 end every
 * transaction with a commit, and put 1 and delete 0 make every inner operation a put; commit 0
 * and abort 1, put 0 and delete 1 give aborts and deletes. */
static void test_ending_and_inner_weights_choose_the_kinds_of_a_transaction(void)
{
    static const struct wl_mix commit_and_put_mix = {{1U, 1U, 0U, 0U, 0U, 0U, 1000000U, 1U, 0U}};
    static const struct wl_mix abort_and_delete_mix = {{1U, 0U, 1U, 0U, 0U, 0U, 1000000U, 0U, 1U}};
    static const uint32_t keys[12] = {0U, 13U, 0U, 0U, 21U, 12U, 0U, 0U, 12U, 20U, 23U, 0U};
    struct wl_operation operations[12];

    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_generate_mixed(UINT64_C(0x7A11CE), 24U, &commit_and_put_mix,
                                                      operations, 12U));
    expect_stream(operations, "BPMBPPMBPPPM", keys);
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_generate_mixed(UINT64_C(0x7A11CE), 24U,
                                                      &abort_and_delete_mix, operations, 12U));
    expect_stream(operations, "BDABDDABDDDA", keys);
}

/* A mix whose only weight is a keyless kind draws that kind for every entry, with key id 0. */
static void test_restart_collect_and_snapshot_weights_draw_that_kind_alone(void)
{
    static const struct wl_mix restart_mix = {{0U, 0U, 0U, 1U, 0U, 0U, 0U, 0U, 0U}};
    static const struct wl_mix collect_mix = {{0U, 0U, 0U, 0U, 1U, 0U, 0U, 0U, 0U}};
    static const struct wl_mix snapshot_mix = {{0U, 0U, 0U, 0U, 0U, 1U, 0U, 0U, 0U}};
    static const uint32_t keys[4] = {0U, 0U, 0U, 0U};
    struct wl_operation operations[4];

    TEST_ASSERT_EQUAL(WL_STATUS_OK,
                      wl_generate_mixed(UINT64_C(0x7A11CE), 24U, &restart_mix, operations, 4U));
    expect_stream(operations, "RRRR", keys);
    TEST_ASSERT_EQUAL(WL_STATUS_OK,
                      wl_generate_mixed(UINT64_C(0x7A11CE), 24U, &collect_mix, operations, 4U));
    expect_stream(operations, "CCCC", keys);
    TEST_ASSERT_EQUAL(WL_STATUS_OK,
                      wl_generate_mixed(UINT64_C(0x7A11CE), 24U, &snapshot_mix, operations, 4U));
    expect_stream(operations, "SSSS", keys);
}

static void test_mixed_stream_over_one_key_uses_only_key_zero(void)
{
    static const uint32_t keys[12] = {0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    struct wl_operation operations[12];

    TEST_ASSERT_EQUAL(WL_STATUS_OK,
                      wl_generate_mixed(UINT64_C(0x7A11CE), 1U, &all_kinds_mix, operations, 12U));
    expect_stream(operations, "SPBPPMDBPPDM", keys);
}

static void test_mixed_stream_of_the_same_seed_is_the_same_stream(void)
{
    struct wl_operation first[64];
    struct wl_operation second[64];

    TEST_ASSERT_EQUAL(WL_STATUS_OK,
                      wl_generate_mixed(UINT64_C(0x1234), 24U, &all_kinds_mix, first, 64U));
    TEST_ASSERT_EQUAL(WL_STATUS_OK,
                      wl_generate_mixed(UINT64_C(0x1234), 24U, &all_kinds_mix, second, 64U));
    TEST_ASSERT_EQUAL_MEMORY(first, second, sizeof(first));
}

struct stream_classes {
    size_t kind_counts[WL_OPERATION_KIND_COUNT];
    size_t inner_length_counts[WL_TRANSACTION_MAX_OPERATIONS + 1U];
};

struct transaction_state {
    bool open;
    size_t inner_count;
};

/* Returns a description of the defect of one entry's generation or key id, or NULL. */
static const char *describe_field_defect(const struct wl_operation *operation, size_t index,
                                         uint32_t key_count)
{
    const bool keyed = operation->kind == WL_OPERATION_GET || operation->kind == WL_OPERATION_PUT ||
                       operation->kind == WL_OPERATION_DELETE;
    if (operation->generation != (uint32_t)(index + 1U)) {
        return "wrong generation";
    }
    if (keyed ? operation->key_id >= key_count : operation->key_id != 0U) {
        return "wrong key id";
    }
    return NULL;
}

static const char *end_transaction(struct transaction_state *state, struct stream_classes *classes)
{
    if (!state->open || state->inner_count == 0U) {
        return "ending without a begin or without an operation";
    }
    classes->inner_length_counts[state->inner_count] += 1U;
    state->open = false;
    return NULL;
}

static const char *add_transaction_operation(enum wl_operation_kind kind,
                                             struct transaction_state *state)
{
    if (kind != WL_OPERATION_PUT && kind != WL_OPERATION_DELETE) {
        return "a kind other than put or delete inside a transaction";
    }
    ++state->inner_count;
    return state->inner_count > WL_TRANSACTION_MAX_OPERATIONS
               ? "too many operations in a transaction"
               : NULL;
}

/* Moves the transaction state over one entry of kind `kind` and returns a description of the
 * defect that the entry makes, or NULL. */
static const char *advance_transaction(enum wl_operation_kind kind, struct transaction_state *state,
                                       struct stream_classes *classes)
{
    if (kind == WL_OPERATION_TRANSACTION_BEGIN) {
        if (state->open) {
            return "begin inside a transaction";
        }
        state->open = true;
        state->inner_count = 0U;
        return NULL;
    }
    if (kind == WL_OPERATION_TRANSACTION_COMMIT || kind == WL_OPERATION_TRANSACTION_ABORT) {
        return end_transaction(state, classes);
    }
    return state->open ? add_transaction_operation(kind, state) : NULL;
}

/* Walks a generated stream and returns a description of its first defect, or NULL. A defect is
 * a wrong generation, a key id out of range or nonzero on a keyless kind, a transaction that is
 * not begin, one to WL_TRANSACTION_MAX_OPERATIONS puts and deletes, and one ending, or a stream
 * that ends inside a transaction. */
static const char *describe_stream_defect(const struct wl_operation *operations, size_t count,
                                          uint32_t key_count, struct stream_classes *classes)
{
    struct transaction_state state = {false, 0U};
    for (size_t index = 0U; index < count; ++index) {
        const char *defect = describe_field_defect(&operations[index], index, key_count);
        if (defect == NULL) {
            classes->kind_counts[operations[index].kind] += 1U;
            defect = advance_transaction(operations[index].kind, &state, classes);
        }
        if (defect != NULL) {
            return defect;
        }
    }
    return state.open ? "stream ends inside a transaction" : NULL;
}

static void check_generated_stream(uint64_t seed, const struct wl_mix *mix, size_t mix_index,
                                   size_t count, struct stream_classes *classes)
{
    static struct wl_operation operations[STREAM_LIMIT];
    const uint32_t key_count = 24U;
    char message[160];

    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_generate_mixed(seed, key_count, mix, operations, count));
    const char *defect = describe_stream_defect(operations, count, key_count, classes);
    (void)snprintf(message, sizeof(message), "seed 0x%llX, mix %zu, count %zu: %s",
                   (unsigned long long)seed, mix_index, count, defect == NULL ? "" : defect);
    ASSERT_INVARIANT(defect == NULL, message);
}

/* Stream shape, checked on every generated case of four seeds, two mixes and eleven counts. */
static void test_generated_streams_are_well_formed_with_bounded_keys(void)
{
    static const uint64_t seeds[4] = {UINT64_C(0x7A11CE), UINT64_C(0x4D2A7C91),
                                      UINT64_C(0x9E13B5F0), UINT64_C(1)};
    static const size_t counts[11] = {1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 64U, 501U};
    const struct wl_mix *const mixes[2] = {&all_kinds_mix, &begin_heavy_mix};
    struct stream_classes classes;

    memset(&classes, 0, sizeof(classes));
    for (size_t seed_index = 0U; seed_index < 4U; ++seed_index) {
        for (size_t mix_index = 0U; mix_index < 2U; ++mix_index) {
            for (size_t count_index = 0U; count_index < 11U; ++count_index) {
                check_generated_stream(seeds[seed_index], mixes[mix_index], mix_index,
                                       counts[count_index], &classes);
            }
        }
    }
    for (size_t kind = 0U; kind < WL_OPERATION_KIND_COUNT; ++kind) {
        ASSERT_CLASS_REACHED(classes.kind_counts[kind]);
    }
    for (size_t length = 1U; length <= WL_TRANSACTION_MAX_OPERATIONS; ++length) {
        ASSERT_CLASS_REACHED(classes.inner_length_counts[length]);
    }
}

static void expect_untouched(const struct wl_operation *operations, size_t count)
{
    for (size_t index = 0U; index < count; ++index) {
        TEST_ASSERT_EQUAL_INT(WL_OPERATION_GET, operations[index].kind);
        TEST_ASSERT_EQUAL_UINT32(7U, operations[index].key_id);
        TEST_ASSERT_EQUAL_UINT32(9U, operations[index].generation);
    }
}

static void test_mixed_generator_rejects_null_pointers_zero_keys_and_zero_operations(void)
{
    struct wl_operation operations[2] = {{WL_OPERATION_GET, 7U, 9U}, {WL_OPERATION_GET, 7U, 9U}};

    TEST_ASSERT_EQUAL(WL_STATUS_INVALID_ARGUMENT, wl_generate_mixed(1U, 1U, NULL, operations, 2U));
    TEST_ASSERT_EQUAL(WL_STATUS_INVALID_ARGUMENT,
                      wl_generate_mixed(1U, 1U, &all_kinds_mix, NULL, 2U));
    TEST_ASSERT_EQUAL(WL_STATUS_INVALID_ARGUMENT,
                      wl_generate_mixed(1U, 0U, &all_kinds_mix, operations, 2U));
    TEST_ASSERT_EQUAL(WL_STATUS_INVALID_ARGUMENT,
                      wl_generate_mixed(1U, 1U, &all_kinds_mix, operations, 0U));
    expect_untouched(operations, 2U);
}

static void test_mixed_generator_rejects_a_mix_that_cannot_fill_a_stream(void)
{
    static const struct wl_mix zero_mix = {{0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}};
    static const struct wl_mix transaction_only_mix = {{0U, 0U, 0U, 0U, 0U, 0U, 5U, 1U, 1U}};
    static const struct wl_mix no_inner_mix = {{1U, 0U, 0U, 0U, 0U, 0U, 5U, 1U, 1U}};
    static const struct wl_mix no_ending_mix = {{1U, 1U, 1U, 0U, 0U, 0U, 5U, 0U, 0U}};
    struct wl_operation operations[2] = {{WL_OPERATION_GET, 7U, 9U}, {WL_OPERATION_GET, 7U, 9U}};

    TEST_ASSERT_EQUAL(WL_STATUS_INVALID_ARGUMENT,
                      wl_generate_mixed(1U, 4U, &zero_mix, operations, 2U));
    TEST_ASSERT_EQUAL(WL_STATUS_INVALID_ARGUMENT,
                      wl_generate_mixed(1U, 4U, &transaction_only_mix, operations, 2U));
    TEST_ASSERT_EQUAL(WL_STATUS_INVALID_ARGUMENT,
                      wl_generate_mixed(1U, 4U, &no_inner_mix, operations, 2U));
    TEST_ASSERT_EQUAL(WL_STATUS_INVALID_ARGUMENT,
                      wl_generate_mixed(1U, 4U, &no_ending_mix, operations, 2U));
    expect_untouched(operations, 2U);
}

/* The transaction weights matter only when the begin weight is above 0: a mix of one get weight
 * with no put, delete or ending weight is valid and draws gets. */
static void test_mixed_generator_ignores_transaction_weights_without_a_begin_weight(void)
{
    static const struct wl_mix get_only_mix = {{1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}};
    static const uint32_t keys[2] = {3U, 13U};
    struct wl_operation operations[2];

    TEST_ASSERT_EQUAL(WL_STATUS_OK,
                      wl_generate_mixed(UINT64_C(0x7A11CE), 24U, &get_only_mix, operations, 2U));
    expect_stream(operations, "GG", keys);
}

/* The top-level draw bound is the sum of the weights of the kinds from get to begin, and the
 * ending draw bound is the sum of the two ending weights; each is at most UINT32_MAX. */
static void test_mixed_generator_accepts_the_largest_weight_sums_and_rejects_one_more(void)
{
    static const struct wl_mix top_largest_mix = {
        {1U, 1U, 0U, 0U, 0U, 0U, UINT32_MAX - 2U, 1U, 0U}};
    static const struct wl_mix top_over_mix = {{1U, 1U, 0U, 0U, 0U, 0U, UINT32_MAX - 1U, 1U, 0U}};
    static const struct wl_mix ending_largest_mix = {
        {1U, 1U, 0U, 0U, 0U, 0U, 1000000U, UINT32_MAX, 0U}};
    static const struct wl_mix ending_over_mix = {
        {1U, 1U, 0U, 0U, 0U, 0U, 1000000U, UINT32_MAX, 1U}};
    static const struct wl_mix plain_over_mix = {{UINT32_MAX, 0U, 1U, 0U, 0U, 0U, 0U, 0U, 0U}};
    static const uint32_t top_keys[5] = {0U, 13U, 0U, 7U, 21U};
    static const uint32_t ending_keys[6] = {0U, 13U, 0U, 0U, 21U, 0U};
    struct wl_operation operations[6];
    struct wl_operation untouched[2] = {{WL_OPERATION_GET, 7U, 9U}, {WL_OPERATION_GET, 7U, 9U}};

    TEST_ASSERT_EQUAL(WL_STATUS_OK,
                      wl_generate_mixed(UINT64_C(0x7A11CE), 24U, &top_largest_mix, operations, 5U));
    expect_stream(operations, "BPMPP", top_keys);
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_generate_mixed(UINT64_C(0x7A11CE), 24U, &ending_largest_mix,
                                                      operations, 6U));
    expect_stream(operations, "BPMBPM", ending_keys);
    TEST_ASSERT_EQUAL(WL_STATUS_INVALID_ARGUMENT,
                      wl_generate_mixed(1U, 24U, &top_over_mix, untouched, 2U));
    TEST_ASSERT_EQUAL(WL_STATUS_INVALID_ARGUMENT,
                      wl_generate_mixed(1U, 24U, &ending_over_mix, untouched, 2U));
    TEST_ASSERT_EQUAL(WL_STATUS_INVALID_ARGUMENT,
                      wl_generate_mixed(1U, 24U, &plain_over_mix, untouched, 2U));
    expect_untouched(untouched, 2U);
}

static void test_mixed_generator_refuses_more_operations_than_a_32_bit_generation_can_number(void)
{
    struct wl_operation sentinel = {WL_OPERATION_GET, 7U, 9U};
    if (SIZE_MAX <= UINT32_MAX) {
        TEST_FAIL_MESSAGE("the host must have a size_t wider than 32 bits");
    }
    TEST_ASSERT_EQUAL(
        WL_STATUS_COUNTER_OVERFLOW,
        wl_generate_mixed(UINT64_C(1), 4U, &all_kinds_mix, &sentinel, (size_t)UINT32_MAX + 1U));
    expect_untouched(&sentinel, 1U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_mixed_stream_gives_the_literal_kinds_and_keys_of_a_seed);
    RUN_TEST(test_mixed_stream_with_equal_basic_weights_is_the_basic_stream);
    RUN_TEST(test_transaction_is_started_only_where_three_entries_remain);
    RUN_TEST(test_ending_and_inner_weights_choose_the_kinds_of_a_transaction);
    RUN_TEST(test_restart_collect_and_snapshot_weights_draw_that_kind_alone);
    RUN_TEST(test_mixed_stream_over_one_key_uses_only_key_zero);
    RUN_TEST(test_mixed_stream_of_the_same_seed_is_the_same_stream);
    RUN_TEST(test_generated_streams_are_well_formed_with_bounded_keys);
    RUN_TEST(test_mixed_generator_rejects_null_pointers_zero_keys_and_zero_operations);
    RUN_TEST(test_mixed_generator_rejects_a_mix_that_cannot_fill_a_stream);
    RUN_TEST(test_mixed_generator_ignores_transaction_weights_without_a_begin_weight);
    RUN_TEST(test_mixed_generator_accepts_the_largest_weight_sums_and_rejects_one_more);
    RUN_TEST(test_mixed_generator_refuses_more_operations_than_a_32_bit_generation_can_number);
    return UNITY_END();
}
