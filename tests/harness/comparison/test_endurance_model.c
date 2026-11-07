/* The model of one key of the endurance measure: the state that the library's answers allow, and
 * the comparison of a read with it. The values are those of wl_encode_value, so every expected
 * answer is built from the key id and the generation that the test names.
 *
 * Statuses that no test returns: none; the model has no failing call. */

#include <stdint.h>
#include <string.h>

#include <unity.h>
#include <workload/workload.h>

#include "endurance_model.h"

#define KEY_ID 7U

void setUp(void)
{
}
void tearDown(void)
{
}

static enum endurance_observation observe_value(struct endurance_key *key, uint32_t generation)
{
    uint8_t value[WL_VALUE_BYTES];

    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_value(KEY_ID, generation, value));
    return endurance_key_observe(key, KEY_ID, KV_STATUS_OK, value, sizeof(value));
}

static enum endurance_observation observe_absent(struct endurance_key *key)
{
    return endurance_key_observe(key, KEY_ID, KV_STATUS_NOT_FOUND, NULL, 0U);
}

/* The read of a value that wl_encode_value gives to a key other than KEY_ID. */
static enum endurance_observation observe_value_of_another_key(struct endurance_key *key,
                                                               uint32_t generation)
{
    uint8_t value[WL_VALUE_BYTES];

    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_value(KEY_ID + 1U, generation, value));
    return endurance_key_observe(key, KEY_ID, KV_STATUS_OK, value, sizeof(value));
}

/* The read of 16 bytes that are not a value of the workload. */
static enum endurance_observation observe_garbage(struct endurance_key *key)
{
    uint8_t value[WL_VALUE_BYTES];

    memset(value, 0xAA, sizeof(value));
    return endurance_key_observe(key, KEY_ID, KV_STATUS_OK, value, sizeof(value));
}

/* A key that was put with generation 5, and then put with generation 6 and generation 8, each
 * answered with an error: two failed updates before a read. */
static void make_key_after_two_failed_puts(struct endurance_key *key)
{
    endurance_key_init(key);
    endurance_key_put(key, KV_STATUS_OK, 5U);
    endurance_key_put(key, KV_STATUS_IO_ERROR, 6U);
    endurance_key_put(key, KV_STATUS_IO_ERROR, 8U);
}

/* A key of an empty store is certainly absent: a read that finds it absent is explained and a read
 * that finds a value is not. */
static void test_a_new_key_is_certainly_absent(void)
{
    struct endurance_key key;

    endurance_key_init(&key);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_absent(&key));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 1U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 0U));
}

/* A put answered OK fixes the key at its value: that value is explained, another generation, an
 * absent key and a value of the wrong length are not. The value of the wrong length starts with
 * the bytes of the right one, so only its length tells them apart. */
static void test_a_put_answered_ok_fixes_the_key_at_its_value(void)
{
    struct endurance_key key;
    uint8_t long_value[WL_VALUE_BYTES + 1U] = {0U};

    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_OK, 5U);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, 5U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 4U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_absent(&key));
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_value(KEY_ID, 5U, long_value));
    TEST_ASSERT_EQUAL_INT(
        ENDURANCE_OBSERVED_LOST,
        endurance_key_observe(&key, KEY_ID, KV_STATUS_OK, long_value, sizeof(long_value)));
}

/* A later put answered OK replaces the value, and a delete answered OK makes the key absent: a read
 * that finds the deleted key present is a lost acknowledgement. */
static void test_a_delete_answered_ok_makes_the_key_absent(void)
{
    struct endurance_key key;

    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_OK, 5U);
    endurance_key_put(&key, KV_STATUS_OK, 9U);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, 9U));
    endurance_key_remove(&key, KV_STATUS_OK);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_absent(&key));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 9U));
}

/* A put that the library refused for lack of space changes nothing: the refused value is not
 * explained, and the old one is. */
static void test_a_put_refused_for_lack_of_space_changes_nothing(void)
{
    struct endurance_key key;

    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_OK, 5U);
    endurance_key_put(&key, KV_STATUS_NO_SPACE, 6U);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 6U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, 5U));
}

/* A delete that the library refused for lack of space changes nothing: the key stays as the put
 * left it, so its value is explained and its absence is not. */
static void test_a_delete_refused_for_lack_of_space_changes_nothing(void)
{
    struct endurance_key key;

    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_OK, 5U);
    endurance_key_remove(&key, KV_STATUS_NO_SPACE);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_absent(&key));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, 5U));
}

/* A put answered with an I/O error leaves the old value or the new one, and no other. A read of
 * the old value fixes the key there, so the new value is lost afterwards. */
static void test_a_put_answered_with_an_error_leaves_the_old_value_or_the_new_one(void)
{
    struct endurance_key key;

    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_OK, 5U);
    endurance_key_put(&key, KV_STATUS_IO_ERROR, 6U);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 4U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_absent(&key));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, 5U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 6U));
    endurance_key_put(&key, KV_STATUS_IO_ERROR, 8U);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, 8U));
}

/* The new value of a failed put is explained as well, and a read that saw one state fixes the key
 * there: the other state is then a lost acknowledgement. */
static void test_a_read_of_one_state_fixes_the_key_at_that_state(void)
{
    struct endurance_key key;

    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_OK, 5U);
    endurance_key_put(&key, KV_STATUS_IO_ERROR, 6U);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, 6U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, 6U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 5U));
}

/* A delete answered with an error leaves the key present as before or absent. A failed put of a key
 * that was absent leaves it absent or present. */
static void test_a_failed_delete_leaves_the_key_present_or_absent(void)
{
    struct endurance_key key;

    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_OK, 5U);
    endurance_key_remove(&key, KV_STATUS_IO_ERROR);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 6U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_absent(&key));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_absent(&key));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 5U));

    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_IO_ERROR, 3U);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, 3U));
}

/* After two failed puts the key holds its value from before them, or the value of one of the puts
 * that failed, from the generation after the base up to the highest one that failed. The base is
 * generation 5, the failed puts are generations 6 and 8: 5, 6, 7 and 8 are explained, the
 * generation below the base and the generation above the highest are not. */
static void test_after_two_failed_puts_the_key_holds_its_base_or_a_failed_value(void)
{
    static const uint32_t explained[] = {5U, 6U, 7U, 8U};
    static const uint32_t lost[] = {0U, 4U, 9U, 99U};
    struct endurance_key key;

    for (size_t index = 0U; index < sizeof(explained) / sizeof(explained[0]); ++index) {
        make_key_after_two_failed_puts(&key);
        TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, explained[index]));
    }
    for (size_t index = 0U; index < sizeof(lost) / sizeof(lost[0]); ++index) {
        make_key_after_two_failed_puts(&key);
        TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, lost[index]));
    }
}

/* A key that was present before two failed puts cannot be absent: no delete was tried. A key that
 * was absent before them can be. */
static void test_not_found_after_two_failed_puts_is_lost_for_a_key_that_was_present(void)
{
    struct endurance_key key;

    make_key_after_two_failed_puts(&key);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_absent(&key));
    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_IO_ERROR, 6U);
    endurance_key_put(&key, KV_STATUS_IO_ERROR, 8U);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_absent(&key));
}

/* A failed delete among the failed updates allows the key to be absent, and a read that finds it
 * absent fixes it there. A failed put after the failed delete allows its value as well. */
static void test_a_failed_delete_among_failed_updates_allows_the_key_to_be_absent(void)
{
    struct endurance_key key;

    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_OK, 5U);
    endurance_key_put(&key, KV_STATUS_IO_ERROR, 6U);
    endurance_key_remove(&key, KV_STATUS_IO_ERROR);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_absent(&key));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 5U));

    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_OK, 5U);
    endurance_key_remove(&key, KV_STATUS_IO_ERROR);
    endurance_key_put(&key, KV_STATUS_IO_ERROR, 7U);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, 7U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_absent(&key));
}

/* The value of another key, 16 bytes that are not a value, a value with a bad check word and a
 * value of the wrong length are lost in every state: a key that is certain, one that is either of
 * two states and one that is any of several. */
static void test_a_value_that_is_not_the_keys_is_lost_in_every_state(void)
{
    struct endurance_key certain;
    struct endurance_key either;
    struct endurance_key any;
    uint8_t bad_check[WL_VALUE_BYTES];
    uint8_t short_value[WL_VALUE_BYTES - 1U] = {0U};

    endurance_key_init(&certain);
    endurance_key_put(&certain, KV_STATUS_OK, 5U);
    endurance_key_init(&either);
    endurance_key_put(&either, KV_STATUS_OK, 5U);
    endurance_key_put(&either, KV_STATUS_IO_ERROR, 6U);
    make_key_after_two_failed_puts(&any);
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_value(KEY_ID, 5U, bad_check));
    bad_check[WL_VALUE_BYTES - 1U] ^= 0x01U;
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value_of_another_key(&certain, 5U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value_of_another_key(&either, 5U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value_of_another_key(&any, 5U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_garbage(&certain));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_garbage(&either));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_garbage(&any));
    TEST_ASSERT_EQUAL_INT(
        ENDURANCE_OBSERVED_LOST,
        endurance_key_observe(&any, KEY_ID, KV_STATUS_OK, bad_check, sizeof(bad_check)));
    TEST_ASSERT_EQUAL_INT(
        ENDURANCE_OBSERVED_LOST,
        endurance_key_observe(&any, KEY_ID, KV_STATUS_OK, short_value, sizeof(short_value)));
}

/* After one failed put the key holds its base or the value of that put, and no generation between
 * them: the base is generation 5 and the failed put generation 8. */
static void test_after_one_failed_put_only_the_base_and_that_value_are_allowed(void)
{
    static const uint32_t explained[] = {5U, 8U};
    static const uint32_t lost[] = {0U, 4U, 6U, 7U, 9U};
    struct endurance_key key;

    for (size_t index = 0U; index < sizeof(explained) / sizeof(explained[0]); ++index) {
        endurance_key_init(&key);
        endurance_key_put(&key, KV_STATUS_OK, 5U);
        endurance_key_put(&key, KV_STATUS_IO_ERROR, 8U);
        TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, explained[index]));
    }
    for (size_t index = 0U; index < sizeof(lost) / sizeof(lost[0]); ++index) {
        endurance_key_init(&key);
        endurance_key_put(&key, KV_STATUS_OK, 5U);
        endurance_key_put(&key, KV_STATUS_IO_ERROR, 8U);
        TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, lost[index]));
    }
}

/* A key that was absent before two failed puts of generations 6 and 8 holds nothing, or a value of
 * generation 1 to 8: generation 0 and generation 9 are lost. */
static void test_after_two_failed_puts_of_an_absent_key_the_range_starts_at_generation_one(void)
{
    static const uint32_t explained[] = {1U, 8U};
    static const uint32_t lost[] = {0U, 9U};
    struct endurance_key key;

    for (size_t index = 0U; index < sizeof(explained) / sizeof(explained[0]); ++index) {
        endurance_key_init(&key);
        endurance_key_put(&key, KV_STATUS_IO_ERROR, 6U);
        endurance_key_put(&key, KV_STATUS_IO_ERROR, 8U);
        TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, explained[index]));
    }
    for (size_t index = 0U; index < sizeof(lost) / sizeof(lost[0]); ++index) {
        endurance_key_init(&key);
        endurance_key_put(&key, KV_STATUS_IO_ERROR, 6U);
        endurance_key_put(&key, KV_STATUS_IO_ERROR, 8U);
        TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, lost[index]));
    }
}

/* A delete answered OK makes generation 3 older than the key: after it, a failed put of generation
 * 6 and one of generation 8 leave the key absent or holding a value of generation 4 to 8. The
 * value of generation 3 cannot come back, and generation 9 was never put. */
static void test_a_value_before_a_delete_answered_ok_is_lost_after_two_failed_puts(void)
{
    static const uint32_t explained[] = {4U, 8U};
    static const uint32_t lost[] = {3U, 9U};
    struct endurance_key key;

    for (size_t index = 0U; index < sizeof(explained) / sizeof(explained[0]); ++index) {
        endurance_key_init(&key);
        endurance_key_put(&key, KV_STATUS_OK, 3U);
        endurance_key_remove(&key, KV_STATUS_OK);
        endurance_key_put(&key, KV_STATUS_IO_ERROR, 6U);
        endurance_key_put(&key, KV_STATUS_IO_ERROR, 8U);
        TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, explained[index]));
    }
    for (size_t index = 0U; index < sizeof(lost) / sizeof(lost[0]); ++index) {
        endurance_key_init(&key);
        endurance_key_put(&key, KV_STATUS_OK, 3U);
        endurance_key_remove(&key, KV_STATUS_OK);
        endurance_key_put(&key, KV_STATUS_IO_ERROR, 6U);
        endurance_key_put(&key, KV_STATUS_IO_ERROR, 8U);
        TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, lost[index]));
    }
}

/* A read that finds the key absent, after a failed delete and a failed put of generation 5, makes
 * generations 3 and 5 older than the key, although no update answered OK. Two failed puts of
 * generations 9 and 11 then leave it absent or holding a value of generation 6 to 11. */
static void test_values_before_a_read_that_found_the_key_absent_are_lost_after_two_failed_puts(void)
{
    static const uint32_t explained[] = {6U, 11U};
    static const uint32_t lost[] = {3U, 5U, 12U};
    struct endurance_key key;

    for (size_t index = 0U; index < sizeof(explained) / sizeof(explained[0]); ++index) {
        endurance_key_init(&key);
        endurance_key_put(&key, KV_STATUS_OK, 3U);
        endurance_key_remove(&key, KV_STATUS_IO_ERROR);
        endurance_key_put(&key, KV_STATUS_IO_ERROR, 5U);
        TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_absent(&key));
        endurance_key_put(&key, KV_STATUS_IO_ERROR, 9U);
        endurance_key_put(&key, KV_STATUS_IO_ERROR, 11U);
        TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, explained[index]));
    }
    for (size_t index = 0U; index < sizeof(lost) / sizeof(lost[0]); ++index) {
        endurance_key_init(&key);
        endurance_key_put(&key, KV_STATUS_OK, 3U);
        endurance_key_remove(&key, KV_STATUS_IO_ERROR);
        endurance_key_put(&key, KV_STATUS_IO_ERROR, 5U);
        TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_absent(&key));
        endurance_key_put(&key, KV_STATUS_IO_ERROR, 9U);
        endurance_key_put(&key, KV_STATUS_IO_ERROR, 11U);
        TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, lost[index]));
    }
}

/* An update answered OK forgets the failures before it. After a failed put of generation 6 and a
 * put of generation 7 answered OK, a failed put of generation 9 leaves the key at 7 or at 9, and
 * generation 8 is lost; a failed delete leaves it at 7 or absent, and generation 6 is lost; and
 * after a failed delete and a put answered OK, a failed put does not allow an absent key. */
static void test_an_update_answered_ok_forgets_the_failures_before_it(void)
{
    struct endurance_key key;

    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_IO_ERROR, 6U);
    endurance_key_put(&key, KV_STATUS_OK, 7U);
    endurance_key_put(&key, KV_STATUS_IO_ERROR, 9U);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 8U));

    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_IO_ERROR, 6U);
    endurance_key_put(&key, KV_STATUS_OK, 7U);
    endurance_key_remove(&key, KV_STATUS_IO_ERROR);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 6U));

    endurance_key_init(&key);
    endurance_key_remove(&key, KV_STATUS_IO_ERROR);
    endurance_key_put(&key, KV_STATUS_OK, 7U);
    endurance_key_put(&key, KV_STATUS_IO_ERROR, 9U);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_absent(&key));
}

/* After a failed delete and no failed put, no value but the base is allowed: a value of generation
 * 0, which no put gives, is lost. */
static void test_after_a_failed_delete_a_value_of_generation_zero_is_lost(void)
{
    struct endurance_key key;

    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_OK, 5U);
    endurance_key_remove(&key, KV_STATUS_IO_ERROR);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 0U));
}

/* A read that is neither OK nor NOT_FOUND is not explained, even when it carries the base value. */
static void test_a_read_with_another_status_is_lost(void)
{
    struct endurance_key key;
    uint8_t value[WL_VALUE_BYTES];

    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_OK, 5U);
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_value(KEY_ID, 5U, value));
    TEST_ASSERT_EQUAL_INT(
        ENDURANCE_OBSERVED_LOST,
        endurance_key_observe(&key, KEY_ID, KV_STATUS_IO_ERROR, value, sizeof(value)));
}

/* A read that one allowed state explains narrows the key to it: after the read of generation 7,
 * of the generations that the two failed puts allow, only 7 is explained. */
static void test_a_value_read_narrows_a_key_with_several_failed_updates_to_that_value(void)
{
    struct endurance_key key;

    make_key_after_two_failed_puts(&key);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, 7U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, 7U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 8U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 5U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_absent(&key));
}

/* An update answered OK after a failed one fixes the key again. */
static void test_an_update_answered_ok_after_a_failed_one_fixes_the_key(void)
{
    struct endurance_key key;

    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_IO_ERROR, 3U);
    endurance_key_put(&key, KV_STATUS_IO_ERROR, 4U);
    endurance_key_put(&key, KV_STATUS_OK, 5U);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 4U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, 5U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_new_key_is_certainly_absent);
    RUN_TEST(test_a_put_answered_ok_fixes_the_key_at_its_value);
    RUN_TEST(test_a_delete_answered_ok_makes_the_key_absent);
    RUN_TEST(test_a_put_refused_for_lack_of_space_changes_nothing);
    RUN_TEST(test_a_delete_refused_for_lack_of_space_changes_nothing);
    RUN_TEST(test_a_put_answered_with_an_error_leaves_the_old_value_or_the_new_one);
    RUN_TEST(test_a_read_of_one_state_fixes_the_key_at_that_state);
    RUN_TEST(test_a_failed_delete_leaves_the_key_present_or_absent);
    RUN_TEST(test_after_two_failed_puts_the_key_holds_its_base_or_a_failed_value);
    RUN_TEST(test_not_found_after_two_failed_puts_is_lost_for_a_key_that_was_present);
    RUN_TEST(test_a_failed_delete_among_failed_updates_allows_the_key_to_be_absent);
    RUN_TEST(test_a_value_that_is_not_the_keys_is_lost_in_every_state);
    RUN_TEST(test_after_one_failed_put_only_the_base_and_that_value_are_allowed);
    RUN_TEST(test_after_two_failed_puts_of_an_absent_key_the_range_starts_at_generation_one);
    RUN_TEST(test_a_value_before_a_delete_answered_ok_is_lost_after_two_failed_puts);
    RUN_TEST(test_values_before_a_read_that_found_the_key_absent_are_lost_after_two_failed_puts);
    RUN_TEST(test_an_update_answered_ok_forgets_the_failures_before_it);
    RUN_TEST(test_after_a_failed_delete_a_value_of_generation_zero_is_lost);
    RUN_TEST(test_a_read_with_another_status_is_lost);
    RUN_TEST(test_a_value_read_narrows_a_key_with_several_failed_updates_to_that_value);
    RUN_TEST(test_an_update_answered_ok_after_a_failed_one_fixes_the_key);
    return UNITY_END();
}
