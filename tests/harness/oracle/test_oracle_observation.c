/* The cut check and the group check judge one observation: each tracked key is read once, in the
 * order of the keys of the before model followed by the keys that only the after model tracks, and
 * that single set of reads is compared with the before state and with the after state.
 *
 * A scripted store returns, for the n-th read of a key, the n-th response that the test gives it,
 * and logs the key of every read, so a test fixes both what the check reads and what it concludes.
 * ORACLE_STATUS_NO_MEMORY is not reached: the allocation failures of this host module are not
 * simulated. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <oracle/oracle.h>
#include <refmodel/refmodel.h>
#include <unity.h>

#define SCRIPT_RESPONSES_MAX 2U
#define SCRIPT_KEYS_MAX      3U
#define SCRIPT_LOG_MAX       16U

static const uint8_t key_first[] = {0x11U};
static const uint8_t key_second[] = {0x22U};
static const uint8_t value_first_old[] = {0x10U, 0x20U, 0x30U, 0x40U};
static const uint8_t value_first_new[] = {0x10U, 0x20U, 0x31U, 0x41U};
static const uint8_t value_second_old[] = {0x01U, 0x02U};
static const uint8_t value_second_new[] = {0x03U, 0x04U};

struct scripted_response {
    enum kv_status status;
    const uint8_t *value;
    size_t value_length;
};

struct scripted_key {
    uint8_t key_byte;
    struct scripted_response responses[SCRIPT_RESPONSES_MAX];
    size_t reads;
};

struct scripted_store {
    struct scripted_key keys[SCRIPT_KEYS_MAX];
    size_t key_count;
    uint8_t log[SCRIPT_LOG_MAX];
    size_t log_count;
};

static enum kv_status scripted_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                   uint8_t *value, size_t value_capacity_bytes,
                                   size_t *value_length_out)
{
    struct scripted_store *store = context;
    if (key_length_bytes != 1U || store->log_count >= SCRIPT_LOG_MAX) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    store->log[store->log_count++] = key[0];
    for (size_t index = 0U; index < store->key_count; ++index) {
        struct scripted_key *scripted = &store->keys[index];
        if (scripted->key_byte != key[0]) {
            continue;
        }
        const struct scripted_response *response =
            &scripted
                 ->responses[scripted->reads < SCRIPT_RESPONSES_MAX ? scripted->reads
                                                                    : SCRIPT_RESPONSES_MAX - 1U];
        ++scripted->reads;
        if (response->status == KV_STATUS_OK) {
            if (response->value_length > value_capacity_bytes) {
                return KV_STATUS_BUFFER_TOO_SMALL;
            }
            memcpy(value, response->value, response->value_length);
            *value_length_out = response->value_length;
        }
        return response->status;
    }
    return KV_STATUS_NOT_FOUND;
}

static struct kv_store scripted_as_store(struct scripted_store *scripted)
{
    const struct kv_store store = {.context = scripted, .get = scripted_get};
    return store;
}

static void add_key(struct scripted_store *scripted, uint8_t key_byte,
                    struct scripted_response first, struct scripted_response second)
{
    struct scripted_key *entry = &scripted->keys[scripted->key_count++];
    entry->key_byte = key_byte;
    entry->responses[0] = first;
    entry->responses[1] = second;
}

static struct scripted_response found(const uint8_t *value, size_t value_length)
{
    const struct scripted_response response = {KV_STATUS_OK, value, value_length};
    return response;
}

static struct scripted_response absent(void)
{
    const struct scripted_response response = {KV_STATUS_NOT_FOUND, NULL, 0U};
    return response;
}

static struct scripted_response failing(void)
{
    const struct scripted_response response = {KV_STATUS_IO_ERROR, NULL, 0U};
    return response;
}

static struct ref_model *create_model(void)
{
    struct ref_model *model = NULL;
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(4U, 8U, 16U, &model));
    return model;
}

static void put_into(struct ref_model *model, const uint8_t *key, const uint8_t *value,
                     size_t value_length)
{
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(model, key, 1U, value, value_length));
}

/* The before model holds key 0x11 and the after model holds it deleted, as the delete of key 0x11
 * leaves it. */
static void build_delete_models(struct ref_model **before, struct ref_model **after)
{
    *before = create_model();
    put_into(*before, key_first, value_first_old, sizeof(value_first_old));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_clone(*before, after));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_delete(*after, key_first, 1U));
}

/* Key 0x11 reads absent on its first read and with its old value on its second. The check reads it
 * once, so it judges the absent read, which is the after state. */
static void test_cut_check_judges_the_first_read_of_a_key_that_reads_absent_and_then_old(void)
{
    struct ref_model *before = NULL;
    struct ref_model *after = NULL;
    struct scripted_store scripted = {0};
    const struct kv_store store = scripted_as_store(&scripted);
    struct oracle_result result = {ORACLE_RULE_GHOST_VALUE, KV_STATUS_IO_ERROR};

    build_delete_models(&before, &after);
    add_key(&scripted, key_first[0], absent(), found(value_first_old, sizeof(value_first_old)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_OK, oracle_check_cut_atomicity(&store, before, after, key_first,
                                                                   sizeof(key_first), &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, result.rule);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, result.store_status);
    TEST_ASSERT_EQUAL_UINT(1U, scripted.log_count);
    TEST_ASSERT_EQUAL_UINT8(0x11U, scripted.log[0]);
    ref_model_destroy(after);
    ref_model_destroy(before);
}

/* The same key reading the old value first and absent second is the before state. */
static void test_cut_check_judges_the_first_read_of_a_key_that_reads_old_and_then_absent(void)
{
    struct ref_model *before = NULL;
    struct ref_model *after = NULL;
    struct scripted_store scripted = {0};
    const struct kv_store store = scripted_as_store(&scripted);
    struct oracle_result result = {ORACLE_RULE_GHOST_VALUE, KV_STATUS_IO_ERROR};

    build_delete_models(&before, &after);
    add_key(&scripted, key_first[0], found(value_first_old, sizeof(value_first_old)), absent());
    TEST_ASSERT_EQUAL(ORACLE_STATUS_OK, oracle_check_cut_atomicity(&store, before, after, key_first,
                                                                   sizeof(key_first), &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, result.rule);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, result.store_status);
    TEST_ASSERT_EQUAL_UINT(1U, scripted.log_count);
    TEST_ASSERT_EQUAL_UINT8(0x11U, scripted.log[0]);
    ref_model_destroy(after);
    ref_model_destroy(before);
}

/* A value that is neither state is a violation, however the key reads on a second read. */
static void test_cut_check_reports_the_first_read_of_a_value_that_is_neither_state(void)
{
    struct ref_model *before = NULL;
    struct ref_model *after = NULL;
    struct scripted_store scripted = {0};
    const struct kv_store store = scripted_as_store(&scripted);
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};

    build_delete_models(&before, &after);
    add_key(&scripted, key_first[0], found(value_first_new, sizeof(value_first_new)),
            found(value_first_old, sizeof(value_first_old)));
    TEST_ASSERT_EQUAL(
        ORACLE_STATUS_VIOLATION,
        oracle_check_cut_atomicity(&store, before, after, key_first, sizeof(key_first), &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_CUT_PARTIAL_VALUE, result.rule);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, result.store_status);
    TEST_ASSERT_EQUAL_UINT(1U, scripted.log_count);
    ref_model_destroy(after);
    ref_model_destroy(before);
}

/* The before model tracks key 0x22 and the after model tracks 0x22 and 0x11: the check reads 0x22,
 * the key of the before model, and then 0x11, the key that only the after model tracks, once each.
 */
static void test_cut_check_reads_the_before_keys_and_then_the_keys_only_after_tracks(void)
{
    struct ref_model *before = create_model();
    struct ref_model *after = NULL;
    struct scripted_store scripted = {0};
    const struct kv_store store = scripted_as_store(&scripted);
    struct oracle_result result = {ORACLE_RULE_GHOST_VALUE, KV_STATUS_IO_ERROR};

    put_into(before, key_second, value_second_old, sizeof(value_second_old));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_clone(before, &after));
    put_into(after, key_first, value_first_new, sizeof(value_first_new));
    add_key(&scripted, key_second[0], found(value_second_old, sizeof(value_second_old)),
            found(value_second_old, sizeof(value_second_old)));
    add_key(&scripted, key_first[0], absent(), absent());
    TEST_ASSERT_EQUAL(ORACLE_STATUS_OK, oracle_check_cut_atomicity(&store, before, after, key_first,
                                                                   sizeof(key_first), &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, result.rule);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, result.store_status);
    TEST_ASSERT_EQUAL_UINT(2U, scripted.log_count);
    TEST_ASSERT_EQUAL_UINT8(0x22U, scripted.log[0]);
    TEST_ASSERT_EQUAL_UINT8(0x11U, scripted.log[1]);
    ref_model_destroy(after);
    ref_model_destroy(before);
}

/* A read that fails is a store error whatever the other keys read, and the other key is still read
 * once. */
static void test_cut_check_reports_a_failing_read_and_reads_every_key_once(void)
{
    struct ref_model *before = create_model();
    struct ref_model *after = NULL;
    struct scripted_store scripted = {0};
    const struct kv_store store = scripted_as_store(&scripted);
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};

    put_into(before, key_first, value_first_old, sizeof(value_first_old));
    put_into(before, key_second, value_second_old, sizeof(value_second_old));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_clone(before, &after));
    put_into(after, key_first, value_first_new, sizeof(value_first_new));
    add_key(&scripted, key_first[0], failing(), failing());
    add_key(&scripted, key_second[0], found(value_second_old, sizeof(value_second_old)),
            found(value_second_old, sizeof(value_second_old)));
    TEST_ASSERT_EQUAL(
        ORACLE_STATUS_STORE_ERROR,
        oracle_check_cut_atomicity(&store, before, after, key_first, sizeof(key_first), &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, result.rule);
    TEST_ASSERT_EQUAL(KV_STATUS_IO_ERROR, result.store_status);
    TEST_ASSERT_EQUAL_UINT(2U, scripted.log_count);
    TEST_ASSERT_EQUAL_UINT8(0x11U, scripted.log[0]);
    TEST_ASSERT_EQUAL_UINT8(0x22U, scripted.log[1]);
    ref_model_destroy(after);
    ref_model_destroy(before);
}

/* The group deletes keys 0x11 and 0x22. Each reads absent on its first read and with its old value
 * on its second, so the one observation is the after state. */
static void test_group_check_judges_the_first_reads_of_keys_that_read_absent_and_then_old(void)
{
    struct ref_model *before = create_model();
    struct ref_model *after = NULL;
    struct scripted_store scripted = {0};
    const struct kv_store store = scripted_as_store(&scripted);
    struct oracle_result result = {ORACLE_RULE_GHOST_VALUE, KV_STATUS_IO_ERROR};

    put_into(before, key_first, value_first_old, sizeof(value_first_old));
    put_into(before, key_second, value_second_old, sizeof(value_second_old));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_clone(before, &after));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_delete(after, key_first, 1U));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_delete(after, key_second, 1U));
    add_key(&scripted, key_first[0], absent(), found(value_first_old, sizeof(value_first_old)));
    add_key(&scripted, key_second[0], absent(), found(value_second_old, sizeof(value_second_old)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_OK,
                      oracle_check_group_atomicity(&store, before, after, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, result.rule);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, result.store_status);
    TEST_ASSERT_EQUAL_UINT(2U, scripted.log_count);
    TEST_ASSERT_EQUAL_UINT8(0x11U, scripted.log[0]);
    TEST_ASSERT_EQUAL_UINT8(0x22U, scripted.log[1]);
    ref_model_destroy(after);
    ref_model_destroy(before);
}

/* Key 0x11 reads absent and key 0x22 reads its old value: one key of each state is neither
 * complete state, although a second read of each key would give the other state. */
static void test_group_check_reports_a_mixed_observation_of_the_two_states(void)
{
    struct ref_model *before = create_model();
    struct ref_model *after = NULL;
    struct scripted_store scripted = {0};
    const struct kv_store store = scripted_as_store(&scripted);
    struct oracle_result result = {ORACLE_RULE_GHOST_VALUE, KV_STATUS_IO_ERROR};

    put_into(before, key_first, value_first_old, sizeof(value_first_old));
    put_into(before, key_second, value_second_old, sizeof(value_second_old));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_clone(before, &after));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_delete(after, key_first, 1U));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_delete(after, key_second, 1U));
    add_key(&scripted, key_first[0], absent(), found(value_first_old, sizeof(value_first_old)));
    add_key(&scripted, key_second[0], found(value_second_old, sizeof(value_second_old)), absent());
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION,
                      oracle_check_group_atomicity(&store, before, after, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_TRANSACTION_PARTIAL, result.rule);
    /* Key 0x22 is the key that differs from the after state: it reads with status OK although the
     * after state has deleted it. */
    TEST_ASSERT_EQUAL(KV_STATUS_OK, result.store_status);
    TEST_ASSERT_EQUAL_UINT(2U, scripted.log_count);
    ref_model_destroy(after);
    ref_model_destroy(before);
}

/* A hand-corrupted state of either side: the store holds one complete state of two keys except for
 * one byte of key 0x22. */
static void build_two_key_models(struct ref_model **before, struct ref_model **after)
{
    *before = create_model();
    *after = create_model();
    put_into(*before, key_first, value_first_old, sizeof(value_first_old));
    put_into(*before, key_second, value_second_old, sizeof(value_second_old));
    put_into(*after, key_first, value_first_new, sizeof(value_first_new));
    put_into(*after, key_second, value_second_old, sizeof(value_second_old));
}

static void expect_cut_verdict_with_second_key(const uint8_t *first_value, size_t first_length,
                                               const uint8_t *second_value, size_t second_length,
                                               enum oracle_status expected_status,
                                               enum oracle_rule expected_rule)
{
    struct ref_model *before = NULL;
    struct ref_model *after = NULL;
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result = {ORACLE_RULE_GHOST_VALUE, KV_STATUS_IO_ERROR};

    build_two_key_models(&before, &after);
    put_into(observed, key_first, first_value, first_length);
    put_into(observed, key_second, second_value, second_length);
    TEST_ASSERT_EQUAL(expected_status, oracle_check_cut_atomicity(&store, before, after, key_first,
                                                                  sizeof(key_first), &result));
    TEST_ASSERT_EQUAL(expected_rule, result.rule);
    /* Every key reads with status OK, the key that differs with another value. */
    TEST_ASSERT_EQUAL(KV_STATUS_OK, result.store_status);
    ref_model_destroy(observed);
    ref_model_destroy(after);
    ref_model_destroy(before);
}

static void
test_cut_check_accepts_each_complete_state_and_rejects_each_state_with_a_flipped_byte(void)
{
    static const uint8_t second_flipped[] = {0x01U, 0x03U};

    expect_cut_verdict_with_second_key(value_first_old, sizeof(value_first_old), value_second_old,
                                       sizeof(value_second_old), ORACLE_STATUS_OK,
                                       ORACLE_RULE_NONE);
    expect_cut_verdict_with_second_key(value_first_new, sizeof(value_first_new), value_second_old,
                                       sizeof(value_second_old), ORACLE_STATUS_OK,
                                       ORACLE_RULE_NONE);
    expect_cut_verdict_with_second_key(value_first_old, sizeof(value_first_old), second_flipped,
                                       sizeof(second_flipped), ORACLE_STATUS_VIOLATION,
                                       ORACLE_RULE_CUT_PARTIAL_VALUE);
    expect_cut_verdict_with_second_key(value_first_new, sizeof(value_first_new), second_flipped,
                                       sizeof(second_flipped), ORACLE_STATUS_VIOLATION,
                                       ORACLE_RULE_CUT_PARTIAL_VALUE);
}

static void expect_group_verdict(const uint8_t *first_value, size_t first_length,
                                 const uint8_t *second_value, size_t second_length,
                                 enum oracle_status expected_status, enum oracle_rule expected_rule)
{
    struct ref_model *before = create_model();
    struct ref_model *after = create_model();
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result = {ORACLE_RULE_GHOST_VALUE, KV_STATUS_IO_ERROR};

    put_into(before, key_first, value_first_old, sizeof(value_first_old));
    put_into(before, key_second, value_second_old, sizeof(value_second_old));
    put_into(after, key_first, value_first_new, sizeof(value_first_new));
    put_into(after, key_second, value_second_new, sizeof(value_second_new));
    put_into(observed, key_first, first_value, first_length);
    put_into(observed, key_second, second_value, second_length);
    TEST_ASSERT_EQUAL(expected_status,
                      oracle_check_group_atomicity(&store, before, after, &result));
    TEST_ASSERT_EQUAL(expected_rule, result.rule);
    /* Every key reads with status OK, the key that differs with another value. */
    TEST_ASSERT_EQUAL(KV_STATUS_OK, result.store_status);
    ref_model_destroy(observed);
    ref_model_destroy(after);
    ref_model_destroy(before);
}

static void
test_group_check_accepts_each_complete_state_and_rejects_each_state_with_a_flipped_byte(void)
{
    static const uint8_t second_old_flipped[] = {0x01U, 0x03U};
    static const uint8_t second_new_flipped[] = {0x03U, 0x05U};

    expect_group_verdict(value_first_old, sizeof(value_first_old), value_second_old,
                         sizeof(value_second_old), ORACLE_STATUS_OK, ORACLE_RULE_NONE);
    expect_group_verdict(value_first_new, sizeof(value_first_new), value_second_new,
                         sizeof(value_second_new), ORACLE_STATUS_OK, ORACLE_RULE_NONE);
    expect_group_verdict(value_first_old, sizeof(value_first_old), second_old_flipped,
                         sizeof(second_old_flipped), ORACLE_STATUS_VIOLATION,
                         ORACLE_RULE_TRANSACTION_PARTIAL);
    expect_group_verdict(value_first_new, sizeof(value_first_new), second_new_flipped,
                         sizeof(second_new_flipped), ORACLE_STATUS_VIOLATION,
                         ORACLE_RULE_TRANSACTION_PARTIAL);
}

void setUp(void)
{
}
void tearDown(void)
{
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cut_check_judges_the_first_read_of_a_key_that_reads_absent_and_then_old);
    RUN_TEST(test_cut_check_judges_the_first_read_of_a_key_that_reads_old_and_then_absent);
    RUN_TEST(test_cut_check_reports_the_first_read_of_a_value_that_is_neither_state);
    RUN_TEST(test_cut_check_reads_the_before_keys_and_then_the_keys_only_after_tracks);
    RUN_TEST(test_cut_check_reports_a_failing_read_and_reads_every_key_once);
    RUN_TEST(test_group_check_judges_the_first_reads_of_keys_that_read_absent_and_then_old);
    RUN_TEST(test_group_check_reports_a_mixed_observation_of_the_two_states);
    RUN_TEST(test_cut_check_accepts_each_complete_state_and_rejects_each_state_with_a_flipped_byte);
    RUN_TEST(
        test_group_check_accepts_each_complete_state_and_rejects_each_state_with_a_flipped_byte);
    return UNITY_END();
}
