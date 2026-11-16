/* Statuses that no test returns, with their reasons. ORACLE_STATUS_NO_MEMORY is not reached: the
 * allocation failures of this host module are not simulated. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <oracle/oracle.h>
#include <refmodel/refmodel.h>
#include <unity.h>

#include "inexact_assertions.h"
#include "input_generator.h"

void setUp(void)
{
}
void tearDown(void)
{
}

static const uint8_t key[] = {0x11U};
static const uint8_t value_old[] = {0x10U, 0x20U, 0x30U, 0x40U};
static const uint8_t value_new[] = {0x10U, 0x20U, 0x31U, 0x41U};

static struct ref_model *create_model(void)
{
    struct ref_model *model = NULL;
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(4U, 8U, 16U, &model));
    return model;
}

static void test_confirmed_write_loss_is_reported(void)
{
    struct ref_model *expected = create_model();
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result;

    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(expected, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION,
                      oracle_check_committed_state(&store, expected, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_CONFIRMED_WRITE_MISSING, result.rule);
    ref_model_destroy(expected);
    ref_model_destroy(observed);
}

static void test_committed_state_reports_ghost_for_tracked_absent_key(void)
{
    struct ref_model *expected = create_model();
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result;
    static const uint8_t ghost_key[] = {0xFEU};

    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_track_key(expected, ghost_key, sizeof(ghost_key)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(observed, ghost_key, sizeof(ghost_key),
                                                   value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION,
                      oracle_check_committed_state(&store, expected, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_GHOST_VALUE, result.rule);
    ref_model_destroy(expected);
    ref_model_destroy(observed);
}

static void test_cut_update_accepts_only_old_or_new_complete_value(void)
{
    struct ref_model *before = create_model();
    struct ref_model *after = create_model();
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result;
    static const uint8_t torn[] = {0x10U, 0x20U, 0x31U, 0x40U};

    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(before, key, sizeof(key), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(after, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(observed, key, sizeof(key), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_OK,
                      oracle_check_cut_atomicity(&store, before, after, key, sizeof(key), &result));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(observed, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_OK,
                      oracle_check_cut_atomicity(&store, before, after, key, sizeof(key), &result));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(observed, key, sizeof(key), torn, sizeof(torn)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION,
                      oracle_check_cut_atomicity(&store, before, after, key, sizeof(key), &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_CUT_PARTIAL_VALUE, result.rule);
    ref_model_destroy(before);
    ref_model_destroy(after);
    ref_model_destroy(observed);
}

static void test_cut_oracle_rejects_models_that_change_another_key(void)
{
    struct ref_model *before = create_model();
    struct ref_model *after = create_model();
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result;
    static const uint8_t other_key[] = {0x22U};
    static const uint8_t other_value[] = {0x77U};

    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(before, key, sizeof(key), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(after, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(after, other_key, sizeof(other_key), other_value,
                                                   sizeof(other_value)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_INVALID_ARGUMENT,
                      oracle_check_cut_atomicity(&store, before, after, key, sizeof(key), &result));
    ref_model_destroy(before);
    ref_model_destroy(after);
    ref_model_destroy(observed);
}

static void test_never_written_key_must_remain_absent(void)
{
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result;
    static const uint8_t ghost[] = {0xFEU};

    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(observed, ghost, sizeof(ghost), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION,
                      oracle_check_never_written_absent(&store, ghost, sizeof(ghost), &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_GHOST_VALUE, result.rule);
    ref_model_destroy(observed);
}

static void test_deleted_key_must_remain_absent(void)
{
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result;

    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(observed, key, sizeof(key), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_delete(observed, key, sizeof(key)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_OK,
                      oracle_check_deleted_absent(&store, key, sizeof(key), &result));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(observed, key, sizeof(key), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION,
                      oracle_check_deleted_absent(&store, key, sizeof(key), &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_DELETED_KEY_RESURRECTED, result.rule);
    ref_model_destroy(observed);
}

static void test_recovered_store_accepts_a_new_write(void)
{
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result;
    static const uint8_t probe_key[] = {0xF0U};
    static const uint8_t probe_value[] = {0xA5U, 0x5AU};

    TEST_ASSERT_EQUAL(ORACLE_STATUS_OK, oracle_check_writable_after_recovery(
                                            &store, probe_key, sizeof(probe_key), probe_value,
                                            sizeof(probe_value), &result));
    ref_model_destroy(observed);
}

static void test_recovered_store_capacity_failure_is_reported(void)
{
    struct ref_model *observed = NULL;
    struct oracle_result result;
    static const uint8_t probe_key[] = {0xF0U};
    static const uint8_t probe_value[] = {0xA5U};

    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(1U, 8U, 16U, &observed));
    const struct kv_store full_store = ref_model_as_store(observed);
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(observed, key, sizeof(key), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION, oracle_check_writable_after_recovery(
                                                   &full_store, probe_key, sizeof(probe_key),
                                                   probe_value, sizeof(probe_value), &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_RECOVERY_NOT_WRITABLE, result.rule);
    ref_model_destroy(observed);
}

static void test_two_mounts_must_agree_on_logical_contents(void)
{
    struct ref_model *expected = create_model();
    struct ref_model *first = create_model();
    struct ref_model *second = create_model();
    const struct kv_store first_store = ref_model_as_store(first);
    const struct kv_store second_store = ref_model_as_store(second);
    struct oracle_result result;

    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(expected, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(first, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(second, key, sizeof(key), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION, oracle_check_mount_determinism(
                                                   &first_store, &second_store, expected, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_MOUNT_DIVERGENCE, result.rule);
    ref_model_destroy(expected);
    ref_model_destroy(first);
    ref_model_destroy(second);
}

static void test_oracle_checks_reject_missing_required_inputs(void)
{
    struct ref_model *model = create_model();
    struct oracle_result result;
    static const uint8_t probe_value[] = {0xA5U};
    const struct kv_store empty_store = {0};
    const struct kv_store valid_store = ref_model_as_store(model);
    TEST_ASSERT_EQUAL(ORACLE_STATUS_INVALID_ARGUMENT,
                      oracle_check_committed_state(&empty_store, model, &result));
    TEST_ASSERT_EQUAL(
        ORACLE_STATUS_INVALID_ARGUMENT,
        oracle_check_cut_atomicity(&empty_store, model, model, key, sizeof(key), &result));
    TEST_ASSERT_EQUAL(
        ORACLE_STATUS_INVALID_ARGUMENT,
        oracle_check_cut_atomicity(&valid_store, model, model, NULL, sizeof(key), &result));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_INVALID_ARGUMENT,
                      oracle_check_never_written_absent(&empty_store, key, sizeof(key), &result));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_INVALID_ARGUMENT,
                      oracle_check_deleted_absent(&empty_store, key, sizeof(key), &result));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_INVALID_ARGUMENT,
                      oracle_check_writable_after_recovery(&empty_store, key, sizeof(key),
                                                           probe_value, sizeof(probe_value),
                                                           &result));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_INVALID_ARGUMENT,
                      oracle_check_mount_determinism(&empty_store, &empty_store, model, &result));
    ref_model_destroy(model);
}

static void test_oracle_reports_store_errors_without_mislabelling_them(void)
{
    struct ref_model *expected = create_model();
    struct ref_model *absent_expected = create_model();
    struct ref_model *key_universe = create_model();
    const struct kv_store invalid_store = ref_model_as_store(NULL);
    struct oracle_result result;
    static const uint8_t probe_key[] = {0xF1U};
    static const uint8_t probe_value[] = {0xA5U};
    static const uint8_t absent_key[] = {0x12U};

    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(expected, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_track_key(absent_expected, absent_key, sizeof(absent_key)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_track_key(key_universe, key, sizeof(key)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_STORE_ERROR,
                      oracle_check_committed_state(&invalid_store, expected, &result));
    TEST_ASSERT_EQUAL(KV_STATUS_INVALID_ARGUMENT, result.store_status);
    TEST_ASSERT_EQUAL(ORACLE_STATUS_STORE_ERROR,
                      oracle_check_committed_state(&invalid_store, absent_expected, &result));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_STORE_ERROR,
                      oracle_check_never_written_absent(&invalid_store, key, sizeof(key), &result));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_STORE_ERROR, oracle_check_writable_after_recovery(
                                                     &invalid_store, probe_key, sizeof(probe_key),
                                                     probe_value, sizeof(probe_value), &result));
    TEST_ASSERT_EQUAL(
        ORACLE_STATUS_STORE_ERROR,
        oracle_check_mount_determinism(&invalid_store, &invalid_store, key_universe, &result));
    ref_model_destroy(key_universe);
    ref_model_destroy(absent_expected);
    ref_model_destroy(expected);
}

static void test_mount_oracle_accepts_matching_absent_keys(void)
{
    struct ref_model *key_universe = create_model();
    struct ref_model *first = create_model();
    struct ref_model *second = create_model();
    const struct kv_store first_store = ref_model_as_store(first);
    const struct kv_store second_store = ref_model_as_store(second);
    struct oracle_result result;

    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_track_key(key_universe, key, sizeof(key)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_OK, oracle_check_mount_determinism(&first_store, &second_store,
                                                                       key_universe, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, result.rule);
    ref_model_destroy(second);
    ref_model_destroy(first);
    ref_model_destroy(key_universe);
}

static void test_mount_oracle_accepts_matching_present_values(void)
{
    struct ref_model *key_universe = create_model();
    struct ref_model *first = create_model();
    struct ref_model *second = create_model();
    const struct kv_store first_store = ref_model_as_store(first);
    const struct kv_store second_store = ref_model_as_store(second);
    struct oracle_result result;

    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_track_key(key_universe, key, sizeof(key)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(first, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(second, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_OK, oracle_check_mount_determinism(&first_store, &second_store,
                                                                       key_universe, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, result.rule);
    ref_model_destroy(second);
    ref_model_destroy(first);
    ref_model_destroy(key_universe);
}

static void test_cut_oracle_accepts_models_with_different_capacities(void)
{
    static const uint8_t other_key[] = {0x23U};
    static const uint8_t other_value[] = {0x44U};
    struct ref_model *before = NULL;
    struct ref_model *after = NULL;
    struct oracle_result result;
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(2U, 4U, 4U, &before));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(2U, 2U, 8U, &after));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(before, key, sizeof(key), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(after, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(before, other_key, sizeof(other_key),
                                                   other_value, sizeof(other_value)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(after, other_key, sizeof(other_key), other_value,
                                                   sizeof(other_value)));
    const struct kv_store store = ref_model_as_store(before);
    TEST_ASSERT_EQUAL(ORACLE_STATUS_OK,
                      oracle_check_cut_atomicity(&store, before, after, key, sizeof(key), &result));
    ref_model_destroy(after);
    ref_model_destroy(before);
}

/* kvapi refuses an empty value, so an empty probe cannot show that a store is writable. */
static void test_recovery_writable_oracle_refuses_an_empty_probe_value(void)
{
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    static const uint8_t probe_key[] = {0xF2U};
    static const uint8_t probe_value[] = {0xA5U};
    TEST_ASSERT_EQUAL(ORACLE_STATUS_INVALID_ARGUMENT,
                      oracle_check_writable_after_recovery(&store, probe_key, sizeof(probe_key),
                                                           NULL, 0U, &result));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_INVALID_ARGUMENT,
                      oracle_check_writable_after_recovery(&store, probe_key, sizeof(probe_key),
                                                           probe_value, 0U, &result));
    ref_model_destroy(observed);
}

/* A value of 20 bytes, longer than the 16-byte values of create_model(), so a get with the capacity
 * of such a model returns BUFFER_TOO_SMALL. */
static const uint8_t value_long[20] = {0xC1U, 0xC2U, 0xC3U, 0xC4U, 0xC5U, 0xC6U, 0xC7U,
                                       0xC8U, 0xC9U, 0xCAU, 0xCBU, 0xCCU, 0xCDU, 0xCEU,
                                       0xCFU, 0xD0U, 0xD1U, 0xD2U, 0xD3U, 0xD4U};

/* A model with room for the 20-byte value. */
static struct ref_model *create_wide_model(void)
{
    struct ref_model *model = NULL;
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_create(4U, 8U, 32U, &model));
    return model;
}

static void test_committed_state_reports_a_stored_value_longer_than_the_expected_one(void)
{
    struct ref_model *expected = create_model();
    struct ref_model *observed = create_wide_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};

    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(expected, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(observed, key, sizeof(key), value_long, sizeof(value_long)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION,
                      oracle_check_committed_state(&store, expected, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_CONFIRMED_WRITE_MISSING, result.rule);
    TEST_ASSERT_EQUAL(KV_STATUS_BUFFER_TOO_SMALL, result.store_status);
    ref_model_destroy(expected);
    ref_model_destroy(observed);
}

static void test_cut_atomicity_reports_a_stored_value_longer_than_either_state(void)
{
    struct ref_model *before = create_model();
    struct ref_model *after = create_model();
    struct ref_model *observed = create_wide_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};

    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(before, key, sizeof(key), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(after, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(observed, key, sizeof(key), value_long, sizeof(value_long)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION,
                      oracle_check_cut_atomicity(&store, before, after, key, sizeof(key), &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_CUT_PARTIAL_VALUE, result.rule);
    ref_model_destroy(before);
    ref_model_destroy(after);
    ref_model_destroy(observed);
}

/* The store holds the after state, so the first comparison, with the before state, fails and the
 * second succeeds; the result must not keep the rule of the first. */
static void test_cut_atomicity_clears_the_rule_when_the_after_state_matches(void)
{
    struct ref_model *before = create_model();
    struct ref_model *after = create_model();
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result = {ORACLE_RULE_GHOST_VALUE, KV_STATUS_IO_ERROR};

    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(before, key, sizeof(key), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(after, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(observed, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_OK,
                      oracle_check_cut_atomicity(&store, before, after, key, sizeof(key), &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, result.rule);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, result.store_status);
    ref_model_destroy(before);
    ref_model_destroy(after);
    ref_model_destroy(observed);
}

/* Both states hold key 0x22, which the update does not touch. A store that lost it holds neither
 * complete state, whatever value the updated key has. */
static void test_cut_atomicity_reports_a_lost_unrelated_key(void)
{
    static const uint8_t other_key[] = {0x22U};
    static const uint8_t other_value[] = {0x77U};
    struct ref_model *before = create_model();
    struct ref_model *after = create_model();
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};

    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(before, key, sizeof(key), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(before, other_key, sizeof(other_key),
                                                   other_value, sizeof(other_value)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(after, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(after, other_key, sizeof(other_key), other_value,
                                                   sizeof(other_value)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(observed, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION,
                      oracle_check_cut_atomicity(&store, before, after, key, sizeof(key), &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_CUT_PARTIAL_VALUE, result.rule);
    ref_model_destroy(before);
    ref_model_destroy(after);
    ref_model_destroy(observed);
}

/* Both states track key 0xFE as absent. A store that holds a value under it holds neither complete
 * state. */
static void test_cut_atomicity_reports_a_ghost_unrelated_key(void)
{
    static const uint8_t ghost_key[] = {0xFEU};
    struct ref_model *before = create_model();
    struct ref_model *after = create_model();
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};

    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(before, key, sizeof(key), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_track_key(before, ghost_key, sizeof(ghost_key)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(after, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_track_key(after, ghost_key, sizeof(ghost_key)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(observed, key, sizeof(key), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(observed, ghost_key, sizeof(ghost_key),
                                                   value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION,
                      oracle_check_cut_atomicity(&store, before, after, key, sizeof(key), &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_CUT_PARTIAL_VALUE, result.rule);
    ref_model_destroy(before);
    ref_model_destroy(after);
    ref_model_destroy(observed);
}

/* One mount returns a value that fits the universe's largest value and the other one that does
 * not: the two mounts disagree. */
static void test_mount_determinism_reports_a_value_that_fits_against_one_that_does_not(void)
{
    struct ref_model *key_universe = create_model();
    struct ref_model *first = create_wide_model();
    struct ref_model *second = create_model();
    const struct kv_store first_store = ref_model_as_store(first);
    const struct kv_store second_store = ref_model_as_store(second);
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};

    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_track_key(key_universe, key, sizeof(key)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(first, key, sizeof(key), value_long, sizeof(value_long)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(second, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(
        ORACLE_STATUS_VIOLATION,
        oracle_check_mount_determinism(&first_store, &second_store, key_universe, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_MOUNT_DIVERGENCE, result.rule);
    ref_model_destroy(second);
    ref_model_destroy(first);
    ref_model_destroy(key_universe);
}

/* Two values that do not fit cannot be compared: the check reports a store error, not agreement. */
static void test_mount_determinism_cannot_compare_two_values_that_do_not_fit(void)
{
    struct ref_model *key_universe = create_model();
    struct ref_model *first = create_wide_model();
    struct ref_model *second = create_wide_model();
    const struct kv_store first_store = ref_model_as_store(first);
    const struct kv_store second_store = ref_model_as_store(second);
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};

    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_track_key(key_universe, key, sizeof(key)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(first, key, sizeof(key), value_long, sizeof(value_long)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(second, key, sizeof(key), value_long, sizeof(value_long)));
    TEST_ASSERT_EQUAL(
        ORACLE_STATUS_STORE_ERROR,
        oracle_check_mount_determinism(&first_store, &second_store, key_universe, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, result.rule);
    TEST_ASSERT_EQUAL(KV_STATUS_BUFFER_TOO_SMALL, result.store_status);
    ref_model_destroy(second);
    ref_model_destroy(first);
    ref_model_destroy(key_universe);
}

/* The probe key is one the workload never wrote, so a value under it after recovery is a ghost
 * value, and the probe writes nothing. The absence check reads without a buffer, so the store
 * reports the present value as BUFFER_TOO_SMALL. */
static void test_write_probe_reports_a_present_probe_key_as_a_ghost_value(void)
{
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_IO_ERROR};
    static const uint8_t probe_key[] = {0xF3U};
    static const uint8_t probe_value[] = {0xA5U};
    uint8_t stored[sizeof(value_old)] = {0U};
    size_t stored_length = 0U;

    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(observed, probe_key, sizeof(probe_key),
                                                   value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION, oracle_check_writable_after_recovery(
                                                   &store, probe_key, sizeof(probe_key),
                                                   probe_value, sizeof(probe_value), &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_GHOST_VALUE, result.rule);
    TEST_ASSERT_EQUAL(KV_STATUS_BUFFER_TOO_SMALL, result.store_status);
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_get(observed, probe_key, sizeof(probe_key), stored,
                                                   sizeof(stored), &stored_length));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value_old, stored, sizeof(value_old));
    ref_model_destroy(observed);
}

static void test_write_probe_reports_the_status_of_a_failed_first_read(void)
{
    const struct kv_store invalid_store = ref_model_as_store(NULL);
    struct oracle_result result = {ORACLE_RULE_GHOST_VALUE, KV_STATUS_OK};
    static const uint8_t probe_key[] = {0xF4U};
    static const uint8_t probe_value[] = {0xA5U};

    TEST_ASSERT_EQUAL(ORACLE_STATUS_STORE_ERROR, oracle_check_writable_after_recovery(
                                                     &invalid_store, probe_key, sizeof(probe_key),
                                                     probe_value, sizeof(probe_value), &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, result.rule);
    TEST_ASSERT_EQUAL(KV_STATUS_INVALID_ARGUMENT, result.store_status);
}

#define ORACLE_GENERATED_CASES 96U
#define ORACLE_MAX_KEYS        2U
#define ORACLE_MAX_KEY_BYTES   1U
#define ORACLE_MAX_VALUE_BYTES 3U

static const uint8_t oracle_key[] = {0x31U};
static const uint8_t oracle_other_key[] = {0x32U};
static const uint8_t oracle_other_value[] = {0x5AU};
static const uint64_t oracle_seeds[] = {UINT64_C(0x20261018), UINT64_C(0),
                                        UINT64_C(0xFFFFFFFFFFFFFFFF)};

/* One state of the updated key: its value, which may be empty. */
struct oracle_state {
    uint8_t value[ORACLE_MAX_VALUE_BYTES];
    size_t value_length;
};

/* Stops the test, naming the seed and the case index of a generated check that failed. */
static void fail_oracle_case(uint64_t seed, size_t index)
{
    char message[64];
    (void)snprintf(message, sizeof(message), "seed %llu, case %zu", (unsigned long long)seed,
                   index);
    TEST_FAIL_MESSAGE(message);
}

static bool same_value(const uint8_t *left, size_t left_length, const uint8_t *right,
                       size_t right_length)
{
    if (left_length != right_length) {
        return false;
    }
    for (size_t offset = 0U; offset < left_length; ++offset) {
        if (left[offset] != right[offset]) {
            return false;
        }
    }
    return true;
}

/* Draws a state of one to ORACLE_MAX_VALUE_BYTES bytes. */
static void draw_state(struct input_generator *generator, struct oracle_state *state)
{
    state->value_length = 1U + (size_t)input_generator_below(generator, ORACLE_MAX_VALUE_BYTES);
    for (size_t offset = 0U; offset < state->value_length; ++offset) {
        state->value[offset] = (uint8_t)input_generator_below(generator, 256U);
    }
}

/* Builds a model with the untouched key and the updated key holding `state`. */
static void build_model(struct ref_model *model, const struct oracle_state *state)
{
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(model, oracle_other_key, sizeof(oracle_other_key),
                                    oracle_other_value, sizeof(oracle_other_value)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(model, oracle_key, sizeof(oracle_key),
                                                   state->value, state->value_length));
}

static struct ref_model *create_oracle_model(void)
{
    struct ref_model *model = NULL;
    if (ref_model_create(ORACLE_MAX_KEYS, ORACLE_MAX_KEY_BYTES, ORACLE_MAX_VALUE_BYTES, &model) !=
        REF_STATUS_OK) {
        TEST_FAIL_MESSAGE("the oracle model cannot be created");
    }
    return model;
}

/* Draws the observed state of one case. Kind 0 is the old state, kind 1 the new state, and kind 2
 * a state of random bytes. Returns the kind. */
static size_t draw_observed(struct input_generator *generator, const struct oracle_state *before,
                            const struct oracle_state *after, struct oracle_state *observed)
{
    const size_t kind = (size_t)input_generator_below(generator, 3U);
    if (kind == 0U) {
        *observed = *before;
    } else if (kind == 1U) {
        *observed = *after;
    } else {
        draw_state(generator, observed);
    }
    return kind;
}

static void expect_cut_verdict(const struct oracle_state *before, const struct oracle_state *after,
                               const struct oracle_state *observed, uint64_t seed, size_t index)
{
    struct ref_model *before_model = create_oracle_model();
    struct ref_model *after_model = create_oracle_model();
    struct ref_model *observed_model = create_oracle_model();
    build_model(before_model, before);
    build_model(after_model, after);
    build_model(observed_model, observed);
    const struct kv_store store = ref_model_as_store(observed_model);
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    const enum oracle_status status = oracle_check_cut_atomicity(
        &store, before_model, after_model, oracle_key, sizeof(oracle_key), &result);
    const bool accepted =
        same_value(observed->value, observed->value_length, before->value, before->value_length) ||
        same_value(observed->value, observed->value_length, after->value, after->value_length);
    if (accepted) {
        if (status != ORACLE_STATUS_OK || result.rule != ORACLE_RULE_NONE) {
            fail_oracle_case(seed, index);
        }
    } else if (status != ORACLE_STATUS_VIOLATION || result.rule != ORACLE_RULE_CUT_PARTIAL_VALUE) {
        fail_oracle_case(seed, index);
    }
    ref_model_destroy(observed_model);
    ref_model_destroy(after_model);
    ref_model_destroy(before_model);
}

static void expect_cut_atomicity_accepts_only_the_old_or_new_state_for_seed(uint64_t seed)
{
    struct input_generator generator = {seed};
    size_t kind_counts[3] = {0U, 0U, 0U};
    for (size_t index = 0U; index < ORACLE_GENERATED_CASES; ++index) {
        struct oracle_state before = {{0U, 0U, 0U}, 0U};
        struct oracle_state after = {{0U, 0U, 0U}, 0U};
        struct oracle_state observed = {{0U, 0U, 0U}, 0U};
        draw_state(&generator, &before);
        draw_state(&generator, &after);
        const size_t kind = draw_observed(&generator, &before, &after, &observed);
        kind_counts[kind] += 1U;
        expect_cut_verdict(&before, &after, &observed, seed, index);
    }
    ASSERT_CLASS_REACHED(kind_counts[0]);
    ASSERT_CLASS_REACHED(kind_counts[1]);
    ASSERT_CLASS_REACHED(kind_counts[2]);
}

static void test_cut_atomicity_accepts_only_the_old_or_new_state_for_three_seeds(void)
{
    for (size_t seed_index = 0U; seed_index < sizeof(oracle_seeds) / sizeof(oracle_seeds[0]);
         ++seed_index) {
        expect_cut_atomicity_accepts_only_the_old_or_new_state_for_seed(oracle_seeds[seed_index]);
    }
}

static const uint8_t second_key[] = {0x22U};
static const uint8_t second_value_old[] = {0x01U, 0x02U};
static const uint8_t second_value_new[] = {0x03U, 0x04U};

/* Fills `before` with the two keys at their old values and `after` with both at their new ones,
 * the states on either side of a transaction that changes both. */
static void fill_group_models(struct ref_model *before, struct ref_model *after)
{
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(before, key, sizeof(key), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(before, second_key, sizeof(second_key),
                                                   second_value_old, sizeof(second_value_old)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(after, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(after, second_key, sizeof(second_key),
                                                   second_value_new, sizeof(second_value_new)));
}

static void set_group_store(struct ref_model *observed, const uint8_t *first_value,
                            size_t first_length, const uint8_t *second_value, size_t second_length)
{
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(observed, key, sizeof(key), first_value, first_length));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(observed, second_key, sizeof(second_key),
                                                   second_value, second_length));
}

/* The store holds both keys at their old values, then both at their new ones: each complete state
 * is accepted. */
static void test_group_atomicity_accepts_the_complete_before_or_after_state(void)
{
    struct ref_model *before = create_model();
    struct ref_model *after = create_model();
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result = {ORACLE_RULE_GHOST_VALUE, KV_STATUS_IO_ERROR};

    fill_group_models(before, after);
    set_group_store(observed, value_old, sizeof(value_old), second_value_old,
                    sizeof(second_value_old));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_OK,
                      oracle_check_group_atomicity(&store, before, after, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, result.rule);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, result.store_status);
    set_group_store(observed, value_new, sizeof(value_new), second_value_new,
                    sizeof(second_value_new));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_OK,
                      oracle_check_group_atomicity(&store, before, after, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, result.rule);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, result.store_status);
    ref_model_destroy(before);
    ref_model_destroy(after);
    ref_model_destroy(observed);
}

/* One key at its new value and the other at its old one is neither complete state, in either
 * order. */
static void test_group_atomicity_reports_a_part_of_the_group(void)
{
    struct ref_model *before = create_model();
    struct ref_model *after = create_model();
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result;

    fill_group_models(before, after);
    set_group_store(observed, value_new, sizeof(value_new), second_value_old,
                    sizeof(second_value_old));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION,
                      oracle_check_group_atomicity(&store, before, after, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_TRANSACTION_PARTIAL, result.rule);
    set_group_store(observed, value_old, sizeof(value_old), second_value_new,
                    sizeof(second_value_new));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION,
                      oracle_check_group_atomicity(&store, before, after, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_TRANSACTION_PARTIAL, result.rule);
    ref_model_destroy(before);
    ref_model_destroy(after);
    ref_model_destroy(observed);
}

/* A store that lost one key of the group, or that holds a key that neither state holds, matches
 * neither complete state. */
static void test_group_atomicity_reports_a_lost_key_and_a_ghost_key(void)
{
    struct ref_model *before = create_model();
    struct ref_model *after = create_model();
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result;
    static const uint8_t ghost_key[] = {0x33U};

    fill_group_models(before, after);
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_track_key(before, ghost_key, sizeof(ghost_key)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_track_key(after, ghost_key, sizeof(ghost_key)));
    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(observed, key, sizeof(key), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION,
                      oracle_check_group_atomicity(&store, before, after, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_TRANSACTION_PARTIAL, result.rule);
    set_group_store(observed, value_new, sizeof(value_new), second_value_new,
                    sizeof(second_value_new));
    TEST_ASSERT_EQUAL(REF_STATUS_OK, ref_model_put(observed, ghost_key, sizeof(ghost_key),
                                                   value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_VIOLATION,
                      oracle_check_group_atomicity(&store, before, after, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_TRANSACTION_PARTIAL, result.rule);
    ref_model_destroy(before);
    ref_model_destroy(after);
    ref_model_destroy(observed);
}

/* The store holds the after state, so the first comparison, with the before state, fails and the
 * second succeeds; the result must not keep the rule or the status of the first. */
static void test_group_atomicity_clears_the_rule_when_the_after_state_matches(void)
{
    struct ref_model *before = create_model();
    struct ref_model *after = create_model();
    struct ref_model *observed = create_model();
    const struct kv_store store = ref_model_as_store(observed);
    struct oracle_result result = {ORACLE_RULE_GHOST_VALUE, KV_STATUS_IO_ERROR};

    fill_group_models(before, after);
    set_group_store(observed, value_new, sizeof(value_new), second_value_new,
                    sizeof(second_value_new));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_OK,
                      oracle_check_group_atomicity(&store, before, after, &result));
    TEST_ASSERT_EQUAL(ORACLE_RULE_NONE, result.rule);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, result.store_status);
    ref_model_destroy(before);
    ref_model_destroy(after);
    ref_model_destroy(observed);
}

/* A missing store, model or result is refused; a store whose read fails is a store error that
 * carries its status. */
static void test_group_atomicity_refuses_missing_inputs_and_reports_store_errors(void)
{
    struct ref_model *model = create_model();
    const struct kv_store empty_store = {0};
    const struct kv_store valid_store = ref_model_as_store(model);
    const struct kv_store invalid_store = ref_model_as_store(NULL);
    struct oracle_result result;

    TEST_ASSERT_EQUAL(REF_STATUS_OK,
                      ref_model_put(model, key, sizeof(key), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_INVALID_ARGUMENT,
                      oracle_check_group_atomicity(&empty_store, model, model, &result));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_INVALID_ARGUMENT,
                      oracle_check_group_atomicity(&valid_store, NULL, model, &result));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_INVALID_ARGUMENT,
                      oracle_check_group_atomicity(&valid_store, model, NULL, &result));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_INVALID_ARGUMENT,
                      oracle_check_group_atomicity(&valid_store, model, model, NULL));
    TEST_ASSERT_EQUAL(ORACLE_STATUS_STORE_ERROR,
                      oracle_check_group_atomicity(&invalid_store, model, model, &result));
    TEST_ASSERT_EQUAL(KV_STATUS_INVALID_ARGUMENT, result.store_status);
    ref_model_destroy(model);
}

/* The names that the scan and maintenance records write for each rule. */
static void test_rule_names_are_the_lower_case_names_that_records_write(void)
{
    TEST_ASSERT_EQUAL_STRING("confirmed_write_missing",
                             oracle_rule_name(ORACLE_RULE_CONFIRMED_WRITE_MISSING));
    TEST_ASSERT_EQUAL_STRING("ghost_value", oracle_rule_name(ORACLE_RULE_GHOST_VALUE));
    TEST_ASSERT_EQUAL_STRING("cut_partial_value", oracle_rule_name(ORACLE_RULE_CUT_PARTIAL_VALUE));
    TEST_ASSERT_EQUAL_STRING("deleted_key_resurrected",
                             oracle_rule_name(ORACLE_RULE_DELETED_KEY_RESURRECTED));
    TEST_ASSERT_EQUAL_STRING("recovery_not_writable",
                             oracle_rule_name(ORACLE_RULE_RECOVERY_NOT_WRITABLE));
    TEST_ASSERT_EQUAL_STRING("mount_divergence", oracle_rule_name(ORACLE_RULE_MOUNT_DIVERGENCE));
    TEST_ASSERT_EQUAL_STRING("transaction_partial",
                             oracle_rule_name(ORACLE_RULE_TRANSACTION_PARTIAL));
}

/* No rule has no name, and a value that is no rule has none either. */
static void test_none_and_an_unknown_value_have_no_rule_name(void)
{
    TEST_ASSERT_NULL(oracle_rule_name(ORACLE_RULE_NONE));
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
    TEST_ASSERT_NULL(oracle_rule_name((enum oracle_rule)(ORACLE_RULE_TRANSACTION_PARTIAL + 1)));
}

/* A read of the store that fails is a result of the library, named as a rule of its own. */
static void test_a_store_error_names_the_rule_store_error_during_check(void)
{
    TEST_ASSERT_EQUAL_STRING("store_error_during_check",
                             oracle_failure_rule_name(ORACLE_STATUS_STORE_ERROR));
}

/* A check that cannot run, because of its arguments or its memory, is a failure of the oracle. */
static void test_the_failures_of_the_oracle_name_oracle_check_not_run(void)
{
    TEST_ASSERT_EQUAL_STRING("oracle_check_not_run",
                             oracle_failure_rule_name(ORACLE_STATUS_INVALID_ARGUMENT));
    TEST_ASSERT_EQUAL_STRING("oracle_check_not_run",
                             oracle_failure_rule_name(ORACLE_STATUS_NO_MEMORY));
}

/* A check that finished has no failure rule, and neither has a value that is no status. */
static void test_a_finished_check_and_an_unknown_status_have_no_failure_rule_name(void)
{
    TEST_ASSERT_NULL(oracle_failure_rule_name(ORACLE_STATUS_OK));
    TEST_ASSERT_NULL(oracle_failure_rule_name(ORACLE_STATUS_VIOLATION));
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
    TEST_ASSERT_NULL(oracle_failure_rule_name((enum oracle_status)(ORACLE_STATUS_VIOLATION + 1)));
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
    TEST_ASSERT_NULL(oracle_failure_rule_name((enum oracle_status)(ORACLE_STATUS_STORE_ERROR - 1)));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_store_error_names_the_rule_store_error_during_check);
    RUN_TEST(test_the_failures_of_the_oracle_name_oracle_check_not_run);
    RUN_TEST(test_a_finished_check_and_an_unknown_status_have_no_failure_rule_name);
    RUN_TEST(test_rule_names_are_the_lower_case_names_that_records_write);
    RUN_TEST(test_none_and_an_unknown_value_have_no_rule_name);
    RUN_TEST(test_confirmed_write_loss_is_reported);
    RUN_TEST(test_committed_state_reports_ghost_for_tracked_absent_key);
    RUN_TEST(test_cut_update_accepts_only_old_or_new_complete_value);
    RUN_TEST(test_cut_oracle_rejects_models_that_change_another_key);
    RUN_TEST(test_never_written_key_must_remain_absent);
    RUN_TEST(test_deleted_key_must_remain_absent);
    RUN_TEST(test_recovered_store_accepts_a_new_write);
    RUN_TEST(test_recovered_store_capacity_failure_is_reported);
    RUN_TEST(test_two_mounts_must_agree_on_logical_contents);
    RUN_TEST(test_oracle_checks_reject_missing_required_inputs);
    RUN_TEST(test_oracle_reports_store_errors_without_mislabelling_them);
    RUN_TEST(test_mount_oracle_accepts_matching_absent_keys);
    RUN_TEST(test_mount_oracle_accepts_matching_present_values);
    RUN_TEST(test_cut_oracle_accepts_models_with_different_capacities);
    RUN_TEST(test_recovery_writable_oracle_refuses_an_empty_probe_value);
    RUN_TEST(test_committed_state_reports_a_stored_value_longer_than_the_expected_one);
    RUN_TEST(test_cut_atomicity_reports_a_stored_value_longer_than_either_state);
    RUN_TEST(test_cut_atomicity_clears_the_rule_when_the_after_state_matches);
    RUN_TEST(test_cut_atomicity_reports_a_lost_unrelated_key);
    RUN_TEST(test_cut_atomicity_reports_a_ghost_unrelated_key);
    RUN_TEST(test_mount_determinism_reports_a_value_that_fits_against_one_that_does_not);
    RUN_TEST(test_mount_determinism_cannot_compare_two_values_that_do_not_fit);
    RUN_TEST(test_write_probe_reports_a_present_probe_key_as_a_ghost_value);
    RUN_TEST(test_write_probe_reports_the_status_of_a_failed_first_read);
    RUN_TEST(test_cut_atomicity_accepts_only_the_old_or_new_state_for_three_seeds);
    RUN_TEST(test_group_atomicity_accepts_the_complete_before_or_after_state);
    RUN_TEST(test_group_atomicity_reports_a_part_of_the_group);
    RUN_TEST(test_group_atomicity_reports_a_lost_key_and_a_ghost_key);
    RUN_TEST(test_group_atomicity_clears_the_rule_when_the_after_state_matches);
    RUN_TEST(test_group_atomicity_refuses_missing_inputs_and_reports_store_errors);
    return UNITY_END();
}
