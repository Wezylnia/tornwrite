#include <stdint.h>

#include <oracle/oracle.h>
#include <refmodel/refmodel.h>
#include <unity.h>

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

int main(void)
{
    UNITY_BEGIN();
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
    return UNITY_END();
}
