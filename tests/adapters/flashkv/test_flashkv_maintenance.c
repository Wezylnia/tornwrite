/* The maintenance table of the flashkv adapter: transactions with cancellation, and snapshots. The
 * engine has no explicit collection (its compaction runs inside a write), so the table's collect
 * member is NULL.
 *
 * Statuses that no test returns: NO_MEMORY, which no maintenance callback returns. A transaction
 * that the engine refuses with a flash error closes the store; the test below that cuts a commit
 * reaches that status. Keys are one byte and values three bytes. A transaction of n operations
 * programs its n records and then its commit record, one flash operation each, as the engine's
 * power-cut tests count them, so its commit is n + 1 flash operations. */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_kv.h>
#include <flashsim/flashsim.h>
#include <unity.h>

#define VALUE_BYTES                  3U
#define KEY_BASE                     0x41U
#define COMMIT_RECORD_OPERATIONS     1U
#define OPERATIONS_RECORD_OPERATIONS 1U

static struct fsim_device *test_device;
static struct flashkv_kv *test_adapter;
static struct choice_driver *test_choices;

static const uint8_t key_a[1] = {0x61U};
static const uint8_t key_b[1] = {0x62U};
static const uint8_t key_c[1] = {0x63U};
static const uint8_t value_one[VALUE_BYTES] = {0x01U, 0x02U, 0x03U};
static const uint8_t value_two[VALUE_BYTES] = {0x04U, 0x05U, 0x06U};
static const uint8_t value_three[VALUE_BYTES] = {0x07U, 0x08U, 0x09U};

void setUp(void)
{
}

void tearDown(void)
{
    flashkv_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
    choice_driver_destroy(test_choices);
    test_choices = NULL;
}

/* The common comparison geometry: 16 sectors of 4096 bytes, programmed one byte at a time. */
static struct kv_store create_formatted_store(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_kv_format(test_adapter));
    return flashkv_kv_as_store(test_adapter);
}

static const struct kv_maintenance *maintenance_of(const struct kv_store *store)
{
    TEST_ASSERT_NOT_NULL(store->maintenance);
    return store->maintenance;
}

static uint64_t operation_count(void)
{
    struct fsim_stats stats = {0U, 0U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    return stats.operation_count;
}

static void put_value(const struct kv_store *store, const uint8_t *key, const uint8_t *value)
{
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store->put(store->context, key, 1U, value, VALUE_BYTES));
}

static void expect_live_value(const struct kv_store *store, const uint8_t *key,
                              const uint8_t *expected)
{
    uint8_t output[VALUE_BYTES] = {0U};
    size_t length = 0U;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store->get(store->context, key, 1U, output, sizeof(output), &length));
    TEST_ASSERT_EQUAL_UINT(VALUE_BYTES, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, output, VALUE_BYTES);
}

static void expect_live_absent(const struct kv_store *store, const uint8_t *key)
{
    uint8_t output[VALUE_BYTES] = {0U};
    size_t length = 0U;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          store->get(store->context, key, 1U, output, sizeof(output), &length));
}

static void expect_snapshot_value(const struct kv_store *store, const uint8_t *key,
                                  const uint8_t *expected)
{
    uint8_t output[VALUE_BYTES] = {0U};
    size_t length = 0U;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          maintenance_of(store)->snapshot_get(store->context, key, 1U, output,
                                                              sizeof(output), &length));
    TEST_ASSERT_EQUAL_UINT(VALUE_BYTES, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, output, VALUE_BYTES);
}

static void expect_snapshot_absent(const struct kv_store *store, const uint8_t *key)
{
    uint8_t output[VALUE_BYTES] = {0U};
    size_t length = 0U;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          maintenance_of(store)->snapshot_get(store->context, key, 1U, output,
                                                              sizeof(output), &length));
}

static void expect_offered(bool offered, const char *name)
{
    TEST_ASSERT_TRUE_MESSAGE(offered, name);
}

static void test_the_store_offers_transactions_and_snapshots_and_no_collection(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);

    expect_offered(maintenance->collect == NULL, "collect is absent");
    expect_offered(maintenance->transaction_begin != NULL, "transaction_begin");
    expect_offered(maintenance->transaction_put != NULL, "transaction_put");
    expect_offered(maintenance->transaction_remove != NULL, "transaction_remove");
    expect_offered(maintenance->transaction_commit != NULL, "transaction_commit");
    expect_offered(maintenance->transaction_abort != NULL, "transaction_abort");
    expect_offered(maintenance->snapshot_take != NULL, "snapshot_take");
    expect_offered(maintenance->snapshot_get != NULL, "snapshot_get");
}

/* Key a holds value one. A transaction that puts b, removes a and puts c queues without a flash
 * operation, and its commit is one operations record of its three operations and the commit record:
 * 2 flash operations. */
static void test_committed_transaction_applies_its_operations_after_one_commit(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);

    put_value(&store, key_a, value_one);
    const uint64_t before = operation_count();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_begin(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_put(store.context, key_b, 1U,
                                                                     value_two, VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_remove(store.context, key_a, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_put(store.context, key_c, 1U,
                                                                     value_three, VALUE_BYTES));
    TEST_ASSERT_EQUAL_UINT64(before, operation_count());
    expect_live_value(&store, key_a, value_one);
    expect_live_absent(&store, key_b);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_commit(store.context));
    TEST_ASSERT_EQUAL_UINT64(before + OPERATIONS_RECORD_OPERATIONS + COMMIT_RECORD_OPERATIONS,
                             operation_count());
    expect_live_absent(&store, key_a);
    expect_live_value(&store, key_b, value_two);
    expect_live_value(&store, key_c, value_three);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    expect_live_absent(&store, key_a);
    expect_live_value(&store, key_b, value_two);
    expect_live_value(&store, key_c, value_three);
}

/* An abort discards the queued operations: no flash operation from the begin to the abort, and the
 * store holds its content before the transaction, in this session and after a reopen. */
static void test_aborted_transaction_leaves_the_store_and_the_flash_unchanged(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);

    put_value(&store, key_a, value_one);
    const uint64_t before = operation_count();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_begin(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_put(store.context, key_b, 1U,
                                                                     value_two, VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_remove(store.context, key_a, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_abort(store.context));
    TEST_ASSERT_EQUAL_UINT64(before, operation_count());
    expect_live_value(&store, key_a, value_one);
    expect_live_absent(&store, key_b);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    expect_live_value(&store, key_a, value_one);
    expect_live_absent(&store, key_b);
}

/* After an abort the transaction is closed: the next begin succeeds, and its commit applies only
 * its own operations. */
static void test_a_transaction_after_an_abort_applies_only_its_own_operations(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_begin(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_put(store.context, key_a, 1U,
                                                                     value_one, VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_abort(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_begin(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_put(store.context, key_b, 1U,
                                                                     value_two, VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_commit(store.context));
    expect_live_absent(&store, key_a);
    expect_live_value(&store, key_b, value_two);
}

/* An empty transaction commits without a flash operation. */
static void test_an_empty_transaction_commits_without_a_flash_operation(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);
    const uint64_t before = operation_count();

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_begin(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_commit(store.context));
    TEST_ASSERT_EQUAL_UINT64(before, operation_count());
}

/* A delete sees the operations queued before it: key b, put in the transaction, is present for the
 * delete, which removes it; key c is absent, so the delete of it returns NOT_FOUND and the
 * transaction stays open and commits the rest. */
static void test_a_transaction_delete_sees_the_operations_queued_before_it(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_begin(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_put(store.context, key_b, 1U,
                                                                     value_two, VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_remove(store.context, key_b, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          maintenance->transaction_remove(store.context, key_c, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_put(store.context, key_a, 1U,
                                                                     value_one, VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_commit(store.context));
    expect_live_value(&store, key_a, value_one);
    expect_live_absent(&store, key_b);
    expect_live_absent(&store, key_c);
}

/* A call in the wrong transaction state is refused with INVALID_ARGUMENT and changes nothing. */
static void test_calls_in_the_wrong_transaction_state_are_refused(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);

    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        maintenance->transaction_put(store.context, key_a, 1U, value_one, VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          maintenance->transaction_remove(store.context, key_a, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          maintenance->transaction_commit(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          maintenance->transaction_abort(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_begin(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          maintenance->transaction_begin(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_put(store.context, key_a, 1U,
                                                                     value_one, VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_commit(store.context));
    expect_live_value(&store, key_a, value_one);
}

/* The arguments that put and remove refuse are refused inside a transaction, which queues nothing:
 * its commit writes nothing. */
static void test_transaction_arguments_are_checked_as_put_and_remove_check_them(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_begin(store.context));
    const uint64_t before = operation_count();
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        maintenance->transaction_put(store.context, NULL, 1U, value_one, VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        maintenance->transaction_put(store.context, key_a, 1U, NULL, VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          maintenance->transaction_put(store.context, key_a, 1U, value_one, 0U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          maintenance->transaction_remove(store.context, NULL, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_commit(store.context));
    TEST_ASSERT_EQUAL_UINT64(before, operation_count());
    expect_live_absent(&store, key_a);
}

/* A transaction holds FKV_MAX_TRANSACTION_OPERATIONS operations: the last one fits, the next is
 * refused with NO_SPACE and the queued ones are kept, so the commit applies exactly those. */
static void test_a_transaction_holds_the_engine_limit_of_operations_and_refuses_one_more(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);
    uint8_t key[1] = {0U};

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_begin(store.context));
    for (uint8_t index = 0U; index < FKV_MAX_TRANSACTION_OPERATIONS; ++index) {
        key[0] = (uint8_t)(KEY_BASE + index);
        TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_put(store.context, key, 1U,
                                                                         value_one, VALUE_BYTES));
    }
    key[0] = (uint8_t)(KEY_BASE + FKV_MAX_TRANSACTION_OPERATIONS);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NO_SPACE, maintenance->transaction_put(store.context, key, 1U,
                                                                           value_one, VALUE_BYTES));
    key[0] = KEY_BASE;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NO_SPACE,
                          maintenance->transaction_remove(store.context, key, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_commit(store.context));
    for (uint8_t index = 0U; index < FKV_MAX_TRANSACTION_OPERATIONS; ++index) {
        key[0] = (uint8_t)(KEY_BASE + index);
        expect_live_value(&store, key, value_one);
    }
    key[0] = (uint8_t)(KEY_BASE + FKV_MAX_TRANSACTION_OPERATIONS);
    expect_live_absent(&store, key);
}

/* A store at its key limit refuses a commit that adds a key: NO_SPACE, no flash operation, the
 * transaction stays open, and the abort leaves the store as it was. */
static void test_a_commit_beyond_the_key_limit_returns_no_space_and_stays_open(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);
    uint8_t key[1] = {0U};

    for (uint8_t index = 0U; index < FKV_MAX_KEYS; ++index) {
        key[0] = (uint8_t)(KEY_BASE + index);
        put_value(&store, key, value_one);
    }
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_begin(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_put(store.context, key_a, 1U,
                                                                     value_two, VALUE_BYTES));
    const uint64_t before = operation_count();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NO_SPACE, maintenance->transaction_commit(store.context));
    TEST_ASSERT_EQUAL_UINT64(before, operation_count());
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          maintenance->transaction_begin(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_abort(store.context));
    expect_live_absent(&store, key_a);
    key[0] = (uint8_t)(KEY_BASE + FKV_MAX_KEYS - 1U);
    expect_live_value(&store, key, value_one);
}

/* A power cut before the first flash operation of the commit: the commit returns IO_ERROR, and the
 * reopened store holds none of the transaction's operations. */
static void test_a_commit_cut_before_its_first_operation_returns_io_error_and_applies_nothing(void)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);

    put_value(&store, key_a, value_one);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_begin(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_put(store.context, key_b, 1U,
                                                                     value_two, VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->transaction_remove(store.context, key_a, 1U));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &test_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, operation_count() + 1U, test_choices));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, maintenance->transaction_commit(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    expect_live_value(&store, key_a, value_one);
    expect_live_absent(&store, key_b);
}

/* A snapshot holds the content at its take: later puts, deletes and new keys do not reach it, and
 * the take costs no flash operation. */
static void test_a_snapshot_holds_the_content_at_its_take_and_costs_no_flash_operation(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);

    put_value(&store, key_a, value_one);
    put_value(&store, key_b, value_two);
    const uint64_t before = operation_count();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->snapshot_take(store.context));
    TEST_ASSERT_EQUAL_UINT64(before, operation_count());
    put_value(&store, key_a, value_three);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.remove(store.context, key_b, 1U));
    put_value(&store, key_c, value_one);
    expect_snapshot_value(&store, key_a, value_one);
    expect_snapshot_value(&store, key_b, value_two);
    expect_snapshot_absent(&store, key_c);
    expect_live_value(&store, key_a, value_three);
    expect_live_absent(&store, key_b);
    expect_live_value(&store, key_c, value_one);
}

/* A second take replaces the first snapshot. */
static void test_a_second_snapshot_replaces_the_first(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);

    put_value(&store, key_a, value_one);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->snapshot_take(store.context));
    put_value(&store, key_a, value_two);
    put_value(&store, key_b, value_three);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->snapshot_take(store.context));
    put_value(&store, key_a, value_three);
    expect_snapshot_value(&store, key_a, value_two);
    expect_snapshot_value(&store, key_b, value_three);
}

/* A store at its key limit has a snapshot of every key. */
static void test_a_snapshot_of_a_store_at_its_key_limit_holds_every_key(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);
    uint8_t key[1] = {0U};

    for (uint8_t index = 0U; index < FKV_MAX_KEYS; ++index) {
        key[0] = (uint8_t)(KEY_BASE + index);
        put_value(&store, key, value_one);
    }
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->snapshot_take(store.context));
    for (uint8_t index = 0U; index < FKV_MAX_KEYS; ++index) {
        key[0] = (uint8_t)(KEY_BASE + index);
        put_value(&store, key, value_two);
    }
    for (uint8_t index = 0U; index < FKV_MAX_KEYS; ++index) {
        key[0] = (uint8_t)(KEY_BASE + index);
        expect_snapshot_value(&store, key, value_one);
    }
}

/* Before a take the adapter holds an empty snapshot. */
static void test_a_snapshot_that_was_never_taken_holds_no_key(void)
{
    const struct kv_store store = create_formatted_store();

    put_value(&store, key_a, value_one);
    expect_snapshot_absent(&store, key_a);
}

/* A reopen, a mount and a format discard the held snapshot, which is volatile state. */
static void test_reopen_mount_and_format_discard_the_snapshot(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);

    put_value(&store, key_a, value_one);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->snapshot_take(store.context));
    expect_snapshot_value(&store, key_a, value_one);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    expect_snapshot_absent(&store, key_a);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->snapshot_take(store.context));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_kv_mount(test_adapter));
    expect_snapshot_absent(&store, key_a);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->snapshot_take(store.context));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_kv_format(test_adapter));
    expect_snapshot_absent(&store, key_a);
}

/* A snapshot read that does not fit leaves the outputs unchanged; the arguments that get refuses
 * are refused. */
static void test_snapshot_get_reports_small_buffers_and_refuses_bad_arguments(void)
{
    const struct kv_store store = create_formatted_store();
    const struct kv_maintenance *maintenance = maintenance_of(&store);
    uint8_t output[2] = {0xAAU, 0xBBU};
    size_t length = 7U;

    put_value(&store, key_a, value_one);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, maintenance->snapshot_take(store.context));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_BUFFER_TOO_SMALL,
        maintenance->snapshot_get(store.context, key_a, 1U, output, sizeof(output), &length));
    TEST_ASSERT_EQUAL_UINT(7U, length);
    TEST_ASSERT_EQUAL_HEX8(0xAAU, output[0]);
    TEST_ASSERT_EQUAL_HEX8(0xBBU, output[1]);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        maintenance->snapshot_get(store.context, NULL, 1U, output, sizeof(output), &length));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        maintenance->snapshot_get(store.context, key_a, 1U, output, sizeof(output), NULL));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          maintenance->snapshot_get(store.context, key_a, 1U, NULL, 1U, &length));
    TEST_ASSERT_EQUAL_UINT(7U, length);
}

static void test_maintenance_callbacks_refuse_a_null_adapter(void)
{
    uint8_t output[VALUE_BYTES] = {0U};
    size_t length = 0U;
    const struct kv_store store = flashkv_kv_as_store(NULL);
    const struct kv_maintenance *maintenance = maintenance_of(&store);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          maintenance->transaction_begin(store.context));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        maintenance->transaction_put(store.context, key_a, 1U, value_one, VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          maintenance->transaction_remove(store.context, key_a, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          maintenance->transaction_commit(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          maintenance->transaction_abort(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, maintenance->snapshot_take(store.context));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        maintenance->snapshot_get(store.context, key_a, 1U, output, sizeof(output), &length));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_store_offers_transactions_and_snapshots_and_no_collection);
    RUN_TEST(test_committed_transaction_applies_its_operations_after_one_commit);
    RUN_TEST(test_aborted_transaction_leaves_the_store_and_the_flash_unchanged);
    RUN_TEST(test_a_transaction_after_an_abort_applies_only_its_own_operations);
    RUN_TEST(test_an_empty_transaction_commits_without_a_flash_operation);
    RUN_TEST(test_a_transaction_delete_sees_the_operations_queued_before_it);
    RUN_TEST(test_calls_in_the_wrong_transaction_state_are_refused);
    RUN_TEST(test_transaction_arguments_are_checked_as_put_and_remove_check_them);
    RUN_TEST(test_a_transaction_holds_the_engine_limit_of_operations_and_refuses_one_more);
    RUN_TEST(test_a_commit_beyond_the_key_limit_returns_no_space_and_stays_open);
    RUN_TEST(test_a_commit_cut_before_its_first_operation_returns_io_error_and_applies_nothing);
    RUN_TEST(test_a_snapshot_holds_the_content_at_its_take_and_costs_no_flash_operation);
    RUN_TEST(test_a_second_snapshot_replaces_the_first);
    RUN_TEST(test_a_snapshot_of_a_store_at_its_key_limit_holds_every_key);
    RUN_TEST(test_a_snapshot_that_was_never_taken_holds_no_key);
    RUN_TEST(test_reopen_mount_and_format_discard_the_snapshot);
    RUN_TEST(test_snapshot_get_reports_small_buffers_and_refuses_bad_arguments);
    RUN_TEST(test_maintenance_callbacks_refuse_a_null_adapter);
    return UNITY_END();
}
