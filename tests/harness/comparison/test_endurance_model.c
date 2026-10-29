/* The model of one key of the endurance measure: the state that the library's answers allow, and
 * the comparison of a read with it. The values are those of wl_encode_value, so every expected
 * answer is built from the key id and the generation that the test names.
 *
 * Statuses that no test returns: none; the model has no failing call. */

#include <stdint.h>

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

/* A key of an empty store is certainly absent: a read that finds it absent is explained and a read
 * that finds a value is not. */
static void test_a_new_key_is_certainly_absent(void)
{
    struct endurance_key key;

    endurance_key_init(&key);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_absent(&key));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 1U));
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

/* A second failed update before a read leaves any state: every read is explained, and a read that
 * finds the key absent fixes it as absent while a read that finds a value leaves it open. */
static void test_a_second_failed_update_before_a_read_allows_any_state(void)
{
    struct endurance_key key;

    endurance_key_init(&key);
    endurance_key_put(&key, KV_STATUS_OK, 5U);
    endurance_key_put(&key, KV_STATUS_IO_ERROR, 6U);
    endurance_key_remove(&key, KV_STATUS_IO_ERROR);
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, 99U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_value(&key, 7U));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_CONSISTENT, observe_absent(&key));
    TEST_ASSERT_EQUAL_INT(ENDURANCE_OBSERVED_LOST, observe_value(&key, 7U));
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
    RUN_TEST(test_a_put_answered_with_an_error_leaves_the_old_value_or_the_new_one);
    RUN_TEST(test_a_read_of_one_state_fixes_the_key_at_that_state);
    RUN_TEST(test_a_failed_delete_leaves_the_key_present_or_absent);
    RUN_TEST(test_a_second_failed_update_before_a_read_allows_any_state);
    RUN_TEST(test_an_update_answered_ok_after_a_failed_one_fixes_the_key);
    return UNITY_END();
}
