/* The maintenance run on the comparison geometry: the counts of executed and skipped operations on
 * a library with the transaction and snapshot members (flashkv), with a collection only (littlefs)
 * and with none (FlashDB); the refusals at the key limit of flashkv; the rule that each kind of
 * defect violates, found by wrapping the flashkv target so that one callback is wrong; and the
 * statuses.
 *
 * The expected counts, the refusals, the operation at which each defect is first detected and the
 * operations counted when a callback fails are recomputed by
 * tests/scripts/test_maintenance_run_expected_values.py (CTest `maintenance.run_expected_values`).
 * It generates the mixed stream from the definition in workload.h, walks it with a model of the
 * committed state, of the held snapshot and of the open transaction as maintenance.h defines the
 * run, and compares the result with the literals of this file. The kinds are in the order get,
 * put, delete, restart, collect, snapshot check, begin, commit, abort.
 *
 * Statuses that no test returns: NO_MEMORY, which comes only from host allocations that the tests
 * do not fail. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <flashdb_kv/scan_target.h>
#include <flashkv_kv/flashkv_kv.h>
#include <flashkv_kv/scan_target.h>
#include <littlefs_kv/scan_target.h>
#include <maintenance/maintenance.h>
#include <unity.h>

#define KIND_COUNT WL_OPERATION_KIND_COUNT

void setUp(void)
{
}
void tearDown(void)
{
}

static const struct fsim_geometry comparison_geometry = {.sector_size_bytes = 4096U,
                                                         .sector_count = 16U,
                                                         .read_unit_bytes = 1U,
                                                         .program_unit_bytes = 1U};
static const struct wl_mix standard_mix = {{6U, 6U, 3U, 2U, 2U, 3U, 4U, 3U, 1U}};
static const struct wl_mix gets_and_restarts_mix = {{1U, 0U, 0U, 1U, 0U, 0U, 0U, 0U, 0U}};

static struct maintenance_config make_config(uint64_t seed, uint32_t key_count,
                                             uint32_t operation_count, struct wl_mix mix)
{
    return (struct maintenance_config){.geometry = comparison_geometry,
                                       .workload_seed = seed,
                                       .key_count = key_count,
                                       .operation_count = operation_count,
                                       .mix = mix};
}

/* The short stream that most defect tests run: seed 0x7A11CE over 24 keys, 40 operations. */
static struct maintenance_config short_stream_config(void)
{
    return make_config(UINT64_C(0x7A11CE), 24U, 40U, standard_mix);
}

/* The long stream: seed 0x4D2A7C91 over 24 keys, 300 operations. */
static struct maintenance_config long_stream_config(void)
{
    return make_config(UINT64_C(0x4D2A7C91), 24U, 300U, standard_mix);
}

static void expect_counts(const uint64_t *expected, const uint64_t *actual)
{
    for (size_t kind = 0U; kind < KIND_COUNT; ++kind) {
        char message[24];
        (void)snprintf(message, sizeof(message), "kind %zu", kind);
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(expected[kind], actual[kind], message);
    }
}

static void expect_no_violation(const struct maintenance_summary *summary)
{
    TEST_ASSERT_NULL(summary->violation.rule);
    TEST_ASSERT_EQUAL_UINT64(0U, summary->violation.operation);
    TEST_ASSERT_NULL(summary->violation.details);
}

/* Seed 0x4D2A7C91 over 24 keys, 300 operations of the standard mix: 58 gets, 83 puts (44 outside
 * transactions and 39 inside), 37 deletes (17 and 20), 19 restarts, 20 collects, 19 snapshot
 * checks, 32 begins, 24 commits and 8 aborts. flashkv has transactions and snapshots and no
 * collection, so its 20 collects are skipped and every other operation runs. */
static void test_flashkv_executes_the_stream_and_skips_its_collections(void)
{
    static const uint64_t executed[KIND_COUNT] = {58U, 83U, 37U, 19U, 0U, 19U, 32U, 24U, 8U};
    static const uint64_t skipped[KIND_COUNT] = {0U, 0U, 0U, 0U, 20U, 0U, 0U, 0U, 0U};
    struct maintenance_summary summary;
    const struct maintenance_config config = long_stream_config();

    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run(flashkv_scan_target(), &config, &summary));
    expect_counts(executed, summary.executed_count);
    expect_counts(skipped, summary.skipped_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.refused_put_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.refused_commit_count);
    expect_no_violation(&summary);
}

/* littlefs has a collection and no snapshot or transaction: the 20 collects run, and the 19
 * snapshot checks, the 32 begins, the 24 commits, the 8 aborts and the 39 puts and 20 deletes
 * inside transactions are skipped. */
static void test_littlefs_executes_the_collections_and_skips_snapshots_and_transactions(void)
{
    static const uint64_t executed[KIND_COUNT] = {58U, 44U, 17U, 19U, 20U, 0U, 0U, 0U, 0U};
    static const uint64_t skipped[KIND_COUNT] = {0U, 39U, 20U, 0U, 0U, 19U, 32U, 24U, 8U};
    struct maintenance_summary summary;
    const struct maintenance_config config = long_stream_config();

    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run(littlefs_scan_target(), &config, &summary));
    expect_counts(executed, summary.executed_count);
    expect_counts(skipped, summary.skipped_count);
    expect_no_violation(&summary);
}

/* FlashDB has no maintenance member: its 20 collects are skipped too. */
static void test_flashdb_skips_every_maintenance_operation(void)
{
    static const uint64_t executed[KIND_COUNT] = {58U, 44U, 17U, 19U, 0U, 0U, 0U, 0U, 0U};
    static const uint64_t skipped[KIND_COUNT] = {0U, 39U, 20U, 0U, 20U, 19U, 32U, 24U, 8U};
    struct maintenance_summary summary;
    const struct maintenance_config config = long_stream_config();

    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run(flashdb_scan_target(), &config, &summary));
    expect_counts(executed, summary.executed_count);
    expect_counts(skipped, summary.skipped_count);
    expect_no_violation(&summary);
}

/* A store that holds 32 keys, the limit of the engine, refuses a put of a new key and a commit
 * that would take it beyond 32. Seed 0x4D2A7C91 over 60 keys, 200 operations of a mix with 1 get,
 * 8 puts and no delete, 3 begins, 3 commits and 1 abort: 17 puts and 8 commits are refused. A
 * refused operation still counts as executed, and each refused commit is followed by an abort that
 * is not counted among the 8 aborts. */
static void test_flashkv_refuses_puts_and_commits_beyond_its_key_limit(void)
{
    static const struct wl_mix filling_mix = {{1U, 8U, 0U, 0U, 0U, 0U, 3U, 3U, 1U}};
    static const uint64_t executed[KIND_COUNT] = {10U, 130U, 0U, 0U, 0U, 0U, 30U, 22U, 8U};
    struct maintenance_summary summary;
    const struct maintenance_config config =
        make_config(UINT64_C(0x4D2A7C91), 60U, 200U, filling_mix);

    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run(flashkv_scan_target(), &config, &summary));
    expect_counts(executed, summary.executed_count);
    TEST_ASSERT_EQUAL_UINT64(17U, summary.refused_put_count);
    TEST_ASSERT_EQUAL_UINT64(8U, summary.refused_commit_count);
    expect_no_violation(&summary);
}

/* A preload puts the keys 0 to 39 before the workload. flashkv holds 32 keys, so the preload's last
 * 8 puts are refused; the one workload get that follows adds no refusal and no violation. */
static void test_a_preload_puts_its_keys_before_the_workload(void)
{
    static const struct wl_mix gets_only = {{1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}};
    struct maintenance_summary summary;
    struct maintenance_config config = make_config(UINT64_C(0x4D2A7C91), 48U, 1U, gets_only);

    config.preload_key_count = 40U;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run(flashkv_scan_target(), &config, &summary));
    TEST_ASSERT_EQUAL_UINT64(8U, summary.refused_put_count);
    expect_no_violation(&summary);
}

/* A preload of more keys than the key count is refused before the store is touched. */
static void test_a_preload_beyond_the_key_count_is_refused(void)
{
    static const struct wl_mix gets_only = {{1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}};
    struct maintenance_summary summary;
    struct maintenance_config config = make_config(UINT64_C(0x4D2A7C91), 48U, 1U, gets_only);

    config.preload_key_count = 49U;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run(flashkv_scan_target(), &config, &summary));
}

/* A preload of one key puts that key alone, and the store accepts it without a refusal. */
static void test_a_preload_of_one_key_is_accepted_without_a_refusal(void)
{
    static const struct wl_mix gets_only = {{1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}};
    struct maintenance_summary summary;
    struct maintenance_config config = make_config(UINT64_C(0x4D2A7C91), 48U, 1U, gets_only);

    config.preload_key_count = 1U;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run(flashkv_scan_target(), &config, &summary));
    TEST_ASSERT_EQUAL_UINT64(0U, summary.refused_put_count);
    expect_no_violation(&summary);
}

/* A preload of every key is accepted, and the puts beyond the 32 keys that flashkv holds are
 * refused: keys 32 to 47, 16 in all. */
static void test_a_preload_of_every_key_refuses_the_puts_beyond_the_limit(void)
{
    static const struct wl_mix gets_only = {{1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}};
    struct maintenance_summary summary;
    struct maintenance_config config = make_config(UINT64_C(0x4D2A7C91), 48U, 1U, gets_only);

    config.preload_key_count = 48U;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run(flashkv_scan_target(), &config, &summary));
    TEST_ASSERT_EQUAL_UINT64(16U, summary.refused_put_count);
    expect_no_violation(&summary);
}

/* The same configuration gives the same summary, and that summary holds the counts of the short
 * stream on flashkv: 9 gets (operations 13, 14, 17, 18, 24, 25, 35, 36 and 39), 11 puts (2, 4, 5,
 * 9, 10, 20, 23, 27, 29, 32 and 34), 4 deletes (7, 11, 28 and 37), 2 restarts (22 and 40), 3
 * snapshot checks (1, 16 and 38), 5 begins (3, 8, 19, 26 and 31), 4 commits (6, 12, 21 and 33) and
 * 1 abort (30). The collect of operation 15 is skipped, because flashkv has no collection. */
static void test_the_same_configuration_gives_the_same_summary(void)
{
    static const uint64_t executed[KIND_COUNT] = {9U, 11U, 4U, 2U, 0U, 3U, 5U, 4U, 1U};
    static const uint64_t skipped[KIND_COUNT] = {0U, 0U, 0U, 0U, 1U, 0U, 0U, 0U, 0U};
    struct maintenance_summary first;
    struct maintenance_summary second;
    const struct maintenance_config config = short_stream_config();

    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run(flashkv_scan_target(), &config, &first));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run(flashkv_scan_target(), &config, &second));
    expect_counts(executed, first.executed_count);
    expect_counts(skipped, first.skipped_count);
    TEST_ASSERT_EQUAL_UINT64(0U, first.refused_put_count);
    TEST_ASSERT_EQUAL_UINT64(0U, first.refused_commit_count);
    expect_no_violation(&first);
    TEST_ASSERT_EQUAL_MEMORY(&first, &second, sizeof(first));
}

enum defect {
    DEFECT_NONE = 0,
    DEFECT_COLLECT_CHANGES_CONTENT,
    DEFECT_SNAPSHOT_READS_LIVE,
    DEFECT_SNAPSHOT_READS_LIVE_AND_LATER_TAKE_FAILS,
    DEFECT_SNAPSHOT_TAKE_DOES_NOTHING,
    DEFECT_ABORT_COMMITS,
    DEFECT_COMMIT_DOES_NOTHING,
    DEFECT_PUT_DROPPED,
    DEFECT_DELETE_OK_FOR_ABSENT,
    DEFECT_DELETE_DENIES_PRESENT,
    DEFECT_GET_DENIES_PRESENT,
    DEFECT_GET_OK_FOR_ABSENT,
    DEFECT_TRANSACTION_PUT_NO_SPACE,
    DEFECT_TRANSACTION_REMOVE_OK_FOR_ABSENT,
    DEFECT_TRANSACTION_REMOVE_DENIES_PRESENT,
    DEFECT_DELETE_DOES_NOTHING,
    DEFECT_GET_DENIES_ONE_CALL,
    DEFECT_GET_REMOVES_KEY_AT_ONE_CALL,
    DEFECT_SNAPSHOT_GET_FLIPS_BYTE,
    DEFECT_SNAPSHOT_GET_SHORT_LENGTH,
    DEFECT_SNAPSHOT_GET_DENIES_ONE_KEY,
    DEFECT_MOUNT_LOSES_A_KEY,
    DEFECT_GET_FAILS,
    DEFECT_PUT_FAILS,
    DEFECT_DELETE_FAILS,
    DEFECT_DELETE_NO_SPACE,
    DEFECT_COLLECT_FAILS,
    DEFECT_COLLECT_NO_SPACE,
    DEFECT_SNAPSHOT_TAKE_FAILS,
    DEFECT_SNAPSHOT_GET_FAILS,
    DEFECT_BEGIN_FAILS,
    DEFECT_TRANSACTION_PUT_FAILS,
    DEFECT_TRANSACTION_REMOVE_FAILS,
    DEFECT_COMMIT_FAILS,
    DEFECT_ABORT_FAILS,
    DEFECT_FORMAT_FAILS,
    DEFECT_MOUNT_FAILS
};

/* The defect in force; for the two defects that strike one call of get, the number of that call,
 * counted from 1 over the gets that the wrapped store receives in a run; and for the defect that
 * denies one key through the snapshot, the workload key id. */
static enum defect test_defect;
static unsigned test_defect_call;
/* How many deletions of a present key the wrapped store refused with NO_SPACE in the run. */
static uint64_t refused_delete_count;
static unsigned get_call_count;
static unsigned take_call_count;
static uint32_t test_defect_key;

static struct kv_store real_store(void *adapter)
{
    return flashkv_scan_target()->as_store(adapter);
}

static enum kv_status wrapped_put(void *context, const uint8_t *key, size_t key_length,
                                  const uint8_t *value, size_t value_length)
{
    if (test_defect == DEFECT_PUT_FAILS) {
        return KV_STATUS_IO_ERROR;
    }
    if (test_defect == DEFECT_PUT_DROPPED) {
        return KV_STATUS_OK;
    }
    return real_store(context).put(context, key, key_length, value, value_length);
}

/* A get of a key that is absent answers OK with a zero value when the defect says so. The call
 * that a one-call defect strikes denies the key it finds, or removes it after reading it. */
static enum kv_status wrapped_get(void *context, const uint8_t *key, size_t key_length,
                                  uint8_t *value, size_t value_capacity, size_t *value_length)
{
    const struct kv_store real = real_store(context);
    if (test_defect == DEFECT_GET_FAILS) {
        return KV_STATUS_IO_ERROR;
    }
    ++get_call_count;
    const bool struck = get_call_count == test_defect_call;
    const enum kv_status status =
        real.get(context, key, key_length, value, value_capacity, value_length);
    if (test_defect == DEFECT_GET_OK_FOR_ABSENT && status == KV_STATUS_NOT_FOUND) {
        memset(value, 0, value_capacity);
        *value_length = value_capacity;
        return KV_STATUS_OK;
    }
    if (struck && test_defect == DEFECT_GET_REMOVES_KEY_AT_ONE_CALL && status == KV_STATUS_OK) {
        TEST_ASSERT_EQUAL(KV_STATUS_OK, real.remove(context, key, key_length));
    }
    const bool denied = (test_defect == DEFECT_GET_DENIES_PRESENT ||
                         (struck && test_defect == DEFECT_GET_DENIES_ONE_CALL)) &&
                        status == KV_STATUS_OK;
    return denied ? KV_STATUS_NOT_FOUND : status;
}

/* A delete that denies a present key leaves it in place and says it is absent; a delete that does
 * nothing leaves it in place and says it removed it. */
static enum kv_status wrapped_remove(void *context, const uint8_t *key, size_t key_length)
{
    const struct kv_store real = real_store(context);
    uint8_t value[WL_VALUE_BYTES];
    size_t length = 0U;

    if (test_defect == DEFECT_DELETE_FAILS) {
        return KV_STATUS_IO_ERROR;
    }
    const bool present =
        real.get(context, key, key_length, value, sizeof(value), &length) == KV_STATUS_OK;
    if (present && test_defect == DEFECT_DELETE_DENIES_PRESENT) {
        return KV_STATUS_NOT_FOUND;
    }
    if (present && test_defect == DEFECT_DELETE_DOES_NOTHING) {
        return KV_STATUS_OK;
    }
    if (present && test_defect == DEFECT_DELETE_NO_SPACE) {
        ++refused_delete_count;
        return KV_STATUS_NO_SPACE;
    }
    const enum kv_status status = real.remove(context, key, key_length);
    return test_defect == DEFECT_DELETE_OK_FOR_ABSENT && status == KV_STATUS_NOT_FOUND
               ? KV_STATUS_OK
               : status;
}

/* A collection that changes the content writes key 0 with a value that no workload put writes. */
static enum kv_status wrapped_collect(void *context)
{
    static const uint8_t key[WL_KEY_BYTES] = {0U, 0U, 0U, 0U};
    static const uint8_t value[WL_VALUE_BYTES] = {0xEEU, 0xEEU, 0xEEU, 0xEEU, 0xEEU, 0xEEU,
                                                  0xEEU, 0xEEU, 0xEEU, 0xEEU, 0xEEU, 0xEEU,
                                                  0xEEU, 0xEEU, 0xEEU, 0xEEU};
    if (test_defect == DEFECT_COLLECT_FAILS) {
        return KV_STATUS_IO_ERROR;
    }
    if (test_defect == DEFECT_COLLECT_NO_SPACE) {
        return KV_STATUS_NO_SPACE;
    }
    if (test_defect == DEFECT_COLLECT_CHANGES_CONTENT) {
        return real_store(context).put(context, key, sizeof(key), value, sizeof(value));
    }
    return KV_STATUS_OK;
}

/* The defect that reads the live store and then fails every take after the first one. */
static enum kv_status wrapped_snapshot_take(void *context)
{
    ++take_call_count;
    if (test_defect == DEFECT_SNAPSHOT_TAKE_FAILS ||
        (test_defect == DEFECT_SNAPSHOT_READS_LIVE_AND_LATER_TAKE_FAILS && take_call_count > 1U)) {
        return KV_STATUS_IO_ERROR;
    }
    if (test_defect == DEFECT_SNAPSHOT_TAKE_DOES_NOTHING) {
        return KV_STATUS_OK;
    }
    return real_store(context).maintenance->snapshot_take(context);
}

static enum kv_status wrapped_snapshot_get(void *context, const uint8_t *key, size_t key_length,
                                           uint8_t *value, size_t value_capacity,
                                           size_t *value_length)
{
    const struct kv_store real = real_store(context);
    if (test_defect == DEFECT_SNAPSHOT_GET_FAILS) {
        return KV_STATUS_IO_ERROR;
    }
    if (test_defect == DEFECT_SNAPSHOT_READS_LIVE ||
        test_defect == DEFECT_SNAPSHOT_READS_LIVE_AND_LATER_TAKE_FAILS) {
        return real.get(context, key, key_length, value, value_capacity, value_length);
    }
    const enum kv_status status = real.maintenance->snapshot_get(context, key, key_length, value,
                                                                 value_capacity, value_length);
    if (test_defect == DEFECT_SNAPSHOT_GET_DENIES_ONE_KEY) {
        uint8_t denied[WL_KEY_BYTES];
        TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_key(test_defect_key, denied));
        if (memcmp(key, denied, sizeof(denied)) == 0) {
            return KV_STATUS_NOT_FOUND;
        }
    }
    if (status == KV_STATUS_OK && test_defect == DEFECT_SNAPSHOT_GET_FLIPS_BYTE) {
        value[0] ^= 0xFFU;
    }
    if (status == KV_STATUS_OK && test_defect == DEFECT_SNAPSHOT_GET_SHORT_LENGTH) {
        --*value_length;
    }
    return status;
}

static enum kv_status wrapped_begin(void *context)
{
    return test_defect == DEFECT_BEGIN_FAILS
               ? KV_STATUS_IO_ERROR
               : real_store(context).maintenance->transaction_begin(context);
}

/* A transaction put that is refused for lack of space queues nothing. */
static enum kv_status wrapped_transaction_put(void *context, const uint8_t *key, size_t key_length,
                                              const uint8_t *value, size_t value_length)
{
    if (test_defect == DEFECT_TRANSACTION_PUT_FAILS) {
        return KV_STATUS_IO_ERROR;
    }
    if (test_defect == DEFECT_TRANSACTION_PUT_NO_SPACE) {
        return KV_STATUS_NO_SPACE;
    }
    return real_store(context).maintenance->transaction_put(context, key, key_length, value,
                                                            value_length);
}

static enum kv_status wrapped_transaction_remove(void *context, const uint8_t *key,
                                                 size_t key_length)
{
    if (test_defect == DEFECT_TRANSACTION_REMOVE_FAILS) {
        return KV_STATUS_IO_ERROR;
    }
    const enum kv_status status =
        real_store(context).maintenance->transaction_remove(context, key, key_length);
    if (test_defect == DEFECT_TRANSACTION_REMOVE_OK_FOR_ABSENT && status == KV_STATUS_NOT_FOUND) {
        return KV_STATUS_OK;
    }
    return test_defect == DEFECT_TRANSACTION_REMOVE_DENIES_PRESENT && status == KV_STATUS_OK
               ? KV_STATUS_NOT_FOUND
               : status;
}

static enum kv_status wrapped_commit(void *context)
{
    const struct kv_maintenance *real = real_store(context).maintenance;
    if (test_defect == DEFECT_COMMIT_FAILS) {
        return KV_STATUS_IO_ERROR;
    }
    return test_defect == DEFECT_COMMIT_DOES_NOTHING ? real->transaction_abort(context)
                                                     : real->transaction_commit(context);
}

static enum kv_status wrapped_abort(void *context)
{
    const struct kv_maintenance *real = real_store(context).maintenance;
    if (test_defect == DEFECT_ABORT_FAILS) {
        return KV_STATUS_IO_ERROR;
    }
    return test_defect == DEFECT_ABORT_COMMITS ? real->transaction_commit(context)
                                               : real->transaction_abort(context);
}

static const struct kv_maintenance wrapped_maintenance = {
    .collect = wrapped_collect,
    .transaction_begin = wrapped_begin,
    .transaction_put = wrapped_transaction_put,
    .transaction_remove = wrapped_transaction_remove,
    .transaction_commit = wrapped_commit,
    .transaction_abort = wrapped_abort,
    .snapshot_take = wrapped_snapshot_take,
    .snapshot_get = wrapped_snapshot_get,
};

static bool wrapped_supports_geometry(const struct fsim_geometry *geometry)
{
    return flashkv_scan_target()->supports_geometry(geometry);
}

static enum scan_status wrapped_create(struct fsim_device *device, void **adapter_out)
{
    return flashkv_scan_target()->create(device, adapter_out);
}

static void wrapped_destroy(void *adapter)
{
    flashkv_scan_target()->destroy(adapter);
}

static enum scan_status wrapped_format_and_mount(void *adapter)
{
    return test_defect == DEFECT_FORMAT_FAILS ? SCAN_STATUS_DEVICE_ERROR
                                              : flashkv_scan_target()->format_and_mount(adapter);
}

/* A mount that loses a key removes key 1 once the library has mounted. */
static enum scan_status wrapped_mount(void *adapter)
{
    if (test_defect == DEFECT_MOUNT_FAILS) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const enum scan_status status = flashkv_scan_target()->mount(adapter);
    if (test_defect == DEFECT_MOUNT_LOSES_A_KEY) {
        uint8_t key[WL_KEY_BYTES];
        TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_key(1U, key));
        TEST_ASSERT_EQUAL(KV_STATUS_OK, real_store(adapter).remove(adapter, key, sizeof(key)));
    }
    return status;
}

static struct kv_store wrapped_as_store(void *adapter)
{
    struct kv_store store = real_store(adapter);
    store.put = wrapped_put;
    store.get = wrapped_get;
    store.remove = wrapped_remove;
    store.maintenance = &wrapped_maintenance;
    return store;
}

static const struct scan_target wrapped_target = {.name = "flashkv-wrapped",
                                                  .supports_geometry = wrapped_supports_geometry,
                                                  .create = wrapped_create,
                                                  .destroy = wrapped_destroy,
                                                  .format_and_mount = wrapped_format_and_mount,
                                                  .mount = wrapped_mount,
                                                  .as_store = wrapped_as_store};

/* The first violation that a run is expected to report: the rule, the workload operation and the
 * module's own explanation. */
struct expected_violation {
    const char *rule;
    uint64_t operation;
    const char *details;
};

/* Runs `config` on the wrapped flashkv target with `defect` and expects `expected` as the first
 * violation. */
static void expect_defect_violation(enum defect defect, const struct maintenance_config *config,
                                    const struct expected_violation *expected)
{
    struct maintenance_summary summary;

    get_call_count = 0U;
    take_call_count = 0U;
    test_defect = defect;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK, maintenance_run(&wrapped_target, config, &summary));
    test_defect = DEFECT_NONE;
    test_defect_call = 0U;
    TEST_ASSERT_NOT_NULL(summary.violation.rule);
    TEST_ASSERT_EQUAL_STRING(expected->rule, summary.violation.rule);
    TEST_ASSERT_EQUAL_UINT64(expected->operation, summary.violation.operation);
    TEST_ASSERT_EQUAL_STRING(expected->details, summary.violation.details);
}

/* Operation 15 of the short stream is the first collect; the defect writes a value into key 0. */
static void test_a_collection_that_changes_the_content_violates_its_rule(void)
{
    const struct maintenance_config config = short_stream_config();
    const struct expected_violation expected = {"collect_changed_content", 15U,
                                                "the content after a collect differs from before"};

    expect_defect_violation(DEFECT_COLLECT_CHANGES_CONTENT, &config, &expected);
}

/* Operation 16 is the second snapshot check, after puts and deletes since the first. */
static void test_a_snapshot_that_reads_the_live_store_violates_its_rule(void)
{
    const struct maintenance_config config = short_stream_config();
    const struct expected_violation expected = {
        "snapshot_mismatch", 16U, "a snapshot read differs from the model at the take"};

    expect_defect_violation(DEFECT_SNAPSHOT_READS_LIVE, &config, &expected);
}

/* The violation of the held snapshot at operation 16 ends the check: the take of a new snapshot,
 * which this defect makes fail, does not run, and the run reports the violation without an I/O
 * error. */
static void test_a_violation_of_the_held_snapshot_ends_the_snapshot_check(void)
{
    const struct maintenance_config config = short_stream_config();
    const struct expected_violation expected = {
        "snapshot_mismatch", 16U, "a snapshot read differs from the model at the take"};

    expect_defect_violation(DEFECT_SNAPSHOT_READS_LIVE_AND_LATER_TAKE_FAILS, &config, &expected);
}

/* At the second snapshot check the model holds keys, which a snapshot that took nothing lacks. */
static void test_a_snapshot_take_that_copies_nothing_violates_its_rule(void)
{
    const struct maintenance_config config = short_stream_config();
    const struct expected_violation expected = {
        "snapshot_mismatch", 16U, "a snapshot read differs from the model at the take"};

    expect_defect_violation(DEFECT_SNAPSHOT_TAKE_DOES_NOTHING, &config, &expected);
}

/* Operation 30 is the only abort, of a transaction that put two keys and deleted one. */
static void test_an_abort_that_commits_violates_its_rule(void)
{
    const struct maintenance_config config = short_stream_config();
    const struct expected_violation expected = {"aborted_transaction_visible", 30U,
                                                "the store differs from the model after an abort"};

    expect_defect_violation(DEFECT_ABORT_COMMITS, &config, &expected);
}

/* Operation 6 is the first commit; its transaction puts keys 7 and 21, which the store lacks, so
 * the oracle reports a confirmed write that is missing. */
static void test_a_commit_that_applies_nothing_violates_the_oracle_rule(void)
{
    const struct maintenance_config config = short_stream_config();
    const struct expected_violation expected = {"confirmed_write_missing", 6U,
                                                "the state after a commit differs from the model"};

    expect_defect_violation(DEFECT_COMMIT_DOES_NOTHING, &config, &expected);
}

static void test_a_put_that_is_dropped_violates_the_oracle_rule(void)
{
    const struct maintenance_config config = short_stream_config();
    const struct expected_violation expected = {"confirmed_write_missing", 2U,
                                                "the state after a put differs from the model"};

    expect_defect_violation(DEFECT_PUT_DROPPED, &config, &expected);
}

/* The oracle reads through get, so a get that denies a present key is caught by the state check
 * after the first put, operation 2. */
static void test_a_get_that_denies_a_present_key_is_caught_by_the_state_check(void)
{
    const struct maintenance_config config = short_stream_config();
    const struct expected_violation expected = {"confirmed_write_missing", 2U,
                                                "the state after a put differs from the model"};

    expect_defect_violation(DEFECT_GET_DENIES_PRESENT, &config, &expected);
}

/* Operation 7 deletes key 8, which the model lacks; the library says OK. */
static void test_a_delete_of_an_absent_key_that_succeeds_is_a_ghost_value(void)
{
    const struct maintenance_config config = short_stream_config();
    const struct expected_violation expected = {"ghost_value", 7U,
                                                "a delete contradicts the model"};

    expect_defect_violation(DEFECT_DELETE_OK_FOR_ABSENT, &config, &expected);
}

/* Operation 37 is the first delete outside a transaction of a key that the model holds, key 7,
 * which the transaction that commits at operation 6 put; the defect says it is absent. */
static void test_a_delete_of_a_present_key_that_is_denied_is_a_missing_write(void)
{
    const struct maintenance_config config = short_stream_config();
    const struct expected_violation expected = {"confirmed_write_missing", 37U,
                                                "a delete contradicts the model"};

    expect_defect_violation(DEFECT_DELETE_DENIES_PRESENT, &config, &expected);
}

/* Seed 2 over 24 keys, 6 operations of a mix with only gets and restarts: the stream is get,
 * restart, get, restart, get, restart, and the first get reads a key that the empty model lacks.
 * The defect answers OK for it, before any state check has run. */
static void test_a_get_of_an_absent_key_that_succeeds_is_a_ghost_value(void)
{
    const struct maintenance_config config =
        make_config(UINT64_C(2), 24U, 6U, gets_and_restarts_mix);
    const struct expected_violation expected = {"ghost_value", 1U, "a get contradicts the model"};

    expect_defect_violation(DEFECT_GET_OK_FOR_ABSENT, &config, &expected);
}

/* Operation 11 of the short stream deletes key 23 inside a transaction that began at operation 8;
 * the staged model lacks the key and the defect says OK. */
static void test_a_transaction_delete_of_an_absent_key_that_succeeds_is_a_ghost_value(void)
{
    const struct maintenance_config config = short_stream_config();
    const struct expected_violation expected = {"ghost_value", 11U,
                                                "a transaction delete contradicts the model"};

    expect_defect_violation(DEFECT_TRANSACTION_REMOVE_OK_FOR_ABSENT, &config, &expected);
}

/* In the long stream, operation 35 deletes key 15 inside a transaction that began at operation 34;
 * key 15 was put at operation 18 and the staged model holds it, and the defect says it is absent.
 */
static void test_a_transaction_delete_of_a_present_key_that_is_denied_is_a_missing_write(void)
{
    const struct maintenance_config config = long_stream_config();
    const struct expected_violation expected = {"confirmed_write_missing", 35U,
                                                "a transaction delete contradicts the model"};

    expect_defect_violation(DEFECT_TRANSACTION_REMOVE_DENIES_PRESENT, &config, &expected);
}

/* Seed 61 over 3 keys, 12 operations of the standard mix: begin, put key 1, delete key 1, put key
 * 0, commit, snapshot check, put key 0, restart, delete key 2, delete key 0, collect, snapshot
 * check. The delete of operation 3 removes the key that operation 2 queued in the same
 * transaction: the library answers OK because it sees the queued put, and only the staged model
 * holds the key. flashkv has no collection, so the collect of operation 11 is skipped. */
static void test_a_transaction_delete_sees_the_puts_queued_before_it(void)
{
    static const uint64_t executed[KIND_COUNT] = {0U, 3U, 3U, 1U, 0U, 2U, 1U, 1U, 0U};
    static const uint64_t skipped[KIND_COUNT] = {0U, 0U, 0U, 0U, 1U, 0U, 0U, 0U, 0U};
    struct maintenance_summary summary;
    const struct maintenance_config config = make_config(UINT64_C(61), 3U, 12U, standard_mix);

    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run(flashkv_scan_target(), &config, &summary));
    expect_counts(executed, summary.executed_count);
    expect_counts(skipped, summary.skipped_count);
    expect_no_violation(&summary);
}

/* A transaction put that the library refuses queues nothing, and the staged model leaves it out:
 * the short stream has 8 puts inside transactions, at operations 4, 5, 9, 10, 20, 27, 29 and 32,
 * each refused, and no violation. */
static void test_refused_transaction_puts_are_counted_and_leave_the_state_alone(void)
{
    struct maintenance_summary summary;
    const struct maintenance_config config = short_stream_config();

    test_defect = DEFECT_TRANSACTION_PUT_NO_SPACE;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK, maintenance_run(&wrapped_target, &config, &summary));
    test_defect = DEFECT_NONE;
    TEST_ASSERT_EQUAL_UINT64(8U, summary.refused_put_count);
    expect_no_violation(&summary);
}

/* Seed 1 over 8 keys, 30 operations of a mix with restarts and snapshot checks and no
 * transactions: the first snapshot check that finds a changed held snapshot is operation 12 when a
 * restart drops the held snapshot, and operation 9 when it does not. */
static void test_a_restart_drops_the_held_snapshot(void)
{
    static const struct wl_mix snapshot_restart_mix = {{2U, 4U, 2U, 3U, 0U, 3U, 0U, 0U, 0U}};
    const struct maintenance_config config =
        make_config(UINT64_C(1), 8U, 30U, snapshot_restart_mix);
    const struct expected_violation expected = {
        "snapshot_mismatch", 12U, "a snapshot read differs from the model at the take"};

    expect_defect_violation(DEFECT_SNAPSHOT_READS_LIVE, &config, &expected);
}

/* Operation 37 of the short stream deletes key 7, which the model holds; the defect says it
 * removed the key and leaves it in place, so the check after the delete finds a key that the model
 * lacks. */
static void test_a_delete_that_leaves_the_key_in_place_is_a_ghost_value(void)
{
    const struct maintenance_config config = short_stream_config();
    const struct expected_violation expected = {"ghost_value", 37U,
                                                "the state after a delete differs from the model"};

    expect_defect_violation(DEFECT_DELETE_DOES_NOTHING, &config, &expected);
}

/* Seed 1 over 4 keys, 4 operations of a mix with only gets and puts: put key 3, get key 3, put
 * key 0, put key 1. The check after the first put reads the 4 workload keys, calls 1 to 4 of get,
 * so the get of operation 2 is call 5, and the defect denies it. */
static void test_a_get_of_a_present_key_that_is_denied_is_a_missing_write(void)
{
    static const struct wl_mix gets_and_puts_mix = {{1U, 1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}};
    const struct maintenance_config config = make_config(UINT64_C(1), 4U, 4U, gets_and_puts_mix);
    const struct expected_violation expected = {"confirmed_write_missing", 2U,
                                                "a get contradicts the model"};

    test_defect_call = 5U;
    expect_defect_violation(DEFECT_GET_DENIES_ONE_CALL, &config, &expected);
}

/* Seed 5 over 4 keys, 5 operations of the same mix: get key 0, put key 1, put key 0, put key 3,
 * get key 3. The get of operation 1 is call 1, each of the three checks that follow reads the 4
 * keys (calls 2 to 13), and the get of operation 5 is call 14. The defect removes key 3 after
 * reading it, so that get and every earlier check pass and only the final state lacks the key. */
static void test_the_final_state_is_compared_with_the_model(void)
{
    static const struct wl_mix gets_and_puts_mix = {{1U, 1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}};
    const struct maintenance_config config = make_config(UINT64_C(5), 4U, 5U, gets_and_puts_mix);
    const struct expected_violation expected = {"confirmed_write_missing", 5U,
                                                "the final state differs from the model"};

    test_defect_call = 14U;
    expect_defect_violation(DEFECT_GET_REMOVES_KEY_AT_ONE_CALL, &config, &expected);
}

/* At operation 16 the new snapshot holds values, and each read returns the value with its first
 * byte flipped. */
static void test_a_snapshot_value_that_differs_violates_its_rule(void)
{
    const struct maintenance_config config = short_stream_config();
    const struct expected_violation expected = {
        "snapshot_mismatch", 16U, "a snapshot read differs from the model at the take"};

    expect_defect_violation(DEFECT_SNAPSHOT_GET_FLIPS_BYTE, &config, &expected);
}

/* At operation 16 each snapshot read reports one byte fewer than the value holds. */
static void test_a_snapshot_value_of_a_different_length_violates_its_rule(void)
{
    const struct maintenance_config config = short_stream_config();
    const struct expected_violation expected = {
        "snapshot_mismatch", 16U, "a snapshot read differs from the model at the take"};

    expect_defect_violation(DEFECT_SNAPSHOT_GET_SHORT_LENGTH, &config, &expected);
}

/* In the long stream the snapshot check of operation 32 is the first to find key 23, the last
 * workload key, in the model; the snapshot that denies that key differs there. */
static void test_a_snapshot_that_lacks_the_last_key_violates_its_rule(void)
{
    const struct maintenance_config config = long_stream_config();
    const struct expected_violation expected = {
        "snapshot_mismatch", 32U, "a snapshot read differs from the model at the take"};

    test_defect_key = 23U;
    expect_defect_violation(DEFECT_SNAPSHOT_GET_DENIES_ONE_KEY, &config, &expected);
}

/* In the long stream the snapshot check of operation 45 is the first to find key 0, the first
 * workload key, in the model. */
static void test_a_snapshot_that_lacks_the_first_key_violates_its_rule(void)
{
    const struct maintenance_config config = long_stream_config();
    const struct expected_violation expected = {
        "snapshot_mismatch", 45U, "a snapshot read differs from the model at the take"};

    test_defect_key = 0U;
    expect_defect_violation(DEFECT_SNAPSHOT_GET_DENIES_ONE_KEY, &config, &expected);
}

/* Operation 22 of the short stream is the first restart; key 1, put at operation 2 and never
 * deleted, is held when the restarted library loses it. */
static void test_a_restart_that_loses_a_key_violates_the_oracle_rule(void)
{
    const struct maintenance_config config = short_stream_config();
    const struct expected_violation expected = {"confirmed_write_missing", 22U,
                                                "the state after a restart differs from the model"};

    expect_defect_violation(DEFECT_MOUNT_LOSES_A_KEY, &config, &expected);
}

/* The put dropped at operation 2 of the short stream stops the run: only the snapshot check of
 * operation 1 and that put have run. */
static void test_the_run_stops_at_the_first_violation(void)
{
    static const uint64_t executed[KIND_COUNT] = {0U, 1U, 0U, 0U, 0U, 1U, 0U, 0U, 0U};
    static const uint64_t skipped[KIND_COUNT] = {0U};
    struct maintenance_summary summary;
    const struct maintenance_config config = short_stream_config();

    test_defect = DEFECT_PUT_DROPPED;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK, maintenance_run(&wrapped_target, &config, &summary));
    test_defect = DEFECT_NONE;
    expect_counts(executed, summary.executed_count);
    expect_counts(skipped, summary.skipped_count);
    TEST_ASSERT_EQUAL_UINT64(2U, summary.violation.operation);
}

/* A callback that answers a status that a fault-free run does not allow stops the run with
 * IO_ERROR and no violation. Each row of the short stream names the defect and the operations
 * counted when the failing call returned. A put, a transaction put, a begin, a collect, a delete
 * and a transaction delete are counted once their call has succeeded, a snapshot check at its
 * start, and a commit and an abort just before their call.
 * - A get is first read by the check after the put of operation 2, so the put and the snapshot
 *   check of operation 1 are counted.
 * - A put fails at operation 2 and a begin at operation 3, after the snapshot check of operation 1
 *   (and, for the begin, the put).
 * - A snapshot take and a snapshot read fail at operation 1.
 * - A transaction put fails at operation 4, after the begin of operation 3.
 * - A delete outside a transaction fails at operation 7, a transaction delete at operation 11, a
 *   collect at operation 15, the first commit at operation 6 and the abort at operation 30; the
 *   counts are those of the operations before, plus the commit or the abort itself. */
struct io_error_case {
    enum defect defect;
    uint64_t executed[KIND_COUNT];
};

static void test_an_unexpected_status_of_any_callback_is_an_io_error(void)
{
    static const struct io_error_case cases[] = {
        {DEFECT_GET_FAILS, {0U, 1U, 0U, 0U, 0U, 1U, 0U, 0U, 0U}},
        {DEFECT_PUT_FAILS, {0U, 0U, 0U, 0U, 0U, 1U, 0U, 0U, 0U}},
        {DEFECT_DELETE_FAILS, {0U, 3U, 0U, 0U, 0U, 1U, 1U, 1U, 0U}},
        {DEFECT_COLLECT_FAILS, {2U, 5U, 2U, 0U, 0U, 1U, 2U, 2U, 0U}},
        {DEFECT_SNAPSHOT_TAKE_FAILS, {0U, 0U, 0U, 0U, 0U, 1U, 0U, 0U, 0U}},
        {DEFECT_SNAPSHOT_GET_FAILS, {0U, 0U, 0U, 0U, 0U, 1U, 0U, 0U, 0U}},
        {DEFECT_BEGIN_FAILS, {0U, 1U, 0U, 0U, 0U, 1U, 0U, 0U, 0U}},
        {DEFECT_TRANSACTION_PUT_FAILS, {0U, 1U, 0U, 0U, 0U, 1U, 1U, 0U, 0U}},
        {DEFECT_TRANSACTION_REMOVE_FAILS, {0U, 5U, 1U, 0U, 0U, 1U, 2U, 1U, 0U}},
        {DEFECT_COMMIT_FAILS, {0U, 3U, 0U, 0U, 0U, 1U, 1U, 1U, 0U}},
        {DEFECT_ABORT_FAILS, {6U, 9U, 3U, 1U, 1U, 2U, 4U, 3U, 1U}}};
    const struct maintenance_config config = short_stream_config();

    for (size_t index = 0U; index < sizeof(cases) / sizeof(cases[0]); ++index) {
        struct maintenance_summary summary;
        char message[32];
        (void)snprintf(message, sizeof(message), "case %zu", index);
        test_defect = cases[index].defect;
        TEST_ASSERT_EQUAL_MESSAGE(MAINTENANCE_STATUS_IO_ERROR,
                                  maintenance_run(&wrapped_target, &config, &summary), message);
        test_defect = DEFECT_NONE;
        expect_counts(cases[index].executed, summary.executed_count);
        TEST_ASSERT_NULL_MESSAGE(summary.violation.rule, message);
    }
}

/* A collection that the library refuses with NO_SPACE, because its store is full, changes no key or
 * value. The run counts it as executed, as it counts a refused put, and goes on: the counts match a
 * run whose collection succeeds, and the run finds no violation. The short stream has one
 * collection, at operation 15. */
static void test_a_collection_refused_for_no_space_counts_as_executed_and_the_run_continues(void)
{
    struct maintenance_summary accepted;
    struct maintenance_summary refused;
    const struct maintenance_config config = short_stream_config();

    test_defect = DEFECT_NONE;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK, maintenance_run(&wrapped_target, &config, &accepted));
    test_defect = DEFECT_COLLECT_NO_SPACE;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK, maintenance_run(&wrapped_target, &config, &refused));
    test_defect = DEFECT_NONE;
    expect_counts(accepted.executed_count, refused.executed_count);
    expect_counts(accepted.skipped_count, refused.skipped_count);
    TEST_ASSERT_EQUAL_UINT64(accepted.refused_put_count, refused.refused_put_count);
    TEST_ASSERT_EQUAL_UINT64(1U, refused.executed_count[WL_OPERATION_COLLECT]);
    TEST_ASSERT_EQUAL_UINT64(0U, refused.skipped_count[WL_OPERATION_COLLECT]);
    expect_no_violation(&refused);
}

/* A deletion that the library refuses with NO_SPACE, because its store is full, changes no key or
 * value. The run counts it as executed, as it counts a refused put, and goes on: the counts match a
 * run whose deletions succeed, and the run finds no violation. */
static void test_a_deletion_refused_for_no_space_counts_as_executed_and_the_run_continues(void)
{
    struct maintenance_summary accepted;
    struct maintenance_summary refused;
    const struct maintenance_config config = short_stream_config();

    test_defect = DEFECT_NONE;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK, maintenance_run(&wrapped_target, &config, &accepted));
    refused_delete_count = 0U;
    test_defect = DEFECT_DELETE_NO_SPACE;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK, maintenance_run(&wrapped_target, &config, &refused));
    test_defect = DEFECT_NONE;
    expect_counts(accepted.executed_count, refused.executed_count);
    expect_counts(accepted.skipped_count, refused.skipped_count);
    TEST_ASSERT_EQUAL_UINT64(accepted.refused_put_count, refused.refused_put_count);
    /* The short stream has one top-level deletion of a key that is present when it runs: operation
     * 37 of its 40 operations, counted from 1. The other top-level deletions find their key absent,
     * and the deletions inside transactions do not reach the wrapper's remove. */
    TEST_ASSERT_EQUAL_UINT64(1U, refused_delete_count);
    /* The stream has four deletions, top-level or inside transactions, and each is executed, the
     * refused one among them. */
    TEST_ASSERT_EQUAL_UINT64(4U, refused.executed_count[WL_OPERATION_DELETE]);
    /* The check after the refused deletion ("the state after a refused delete differs from the
     * model") compares the store with the model, which still holds the key; a store that had
     * dropped it while refusing would violate that check here. */
    expect_no_violation(&refused);
}

/* Seed 2 over 24 keys, 6 operations of a mix with only gets and restarts: the first operation is a
 * get, before any state check has read the store, so the failing get is the run's own and
 * nothing has been counted. */
static void test_a_get_that_fails_stops_the_run_before_it_is_counted(void)
{
    static const uint64_t none[KIND_COUNT] = {0U};
    struct maintenance_summary summary;
    const struct maintenance_config config =
        make_config(UINT64_C(2), 24U, 6U, gets_and_restarts_mix);

    test_defect = DEFECT_GET_FAILS;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_IO_ERROR,
                      maintenance_run(&wrapped_target, &config, &summary));
    test_defect = DEFECT_NONE;
    expect_counts(none, summary.executed_count);
    TEST_ASSERT_NULL(summary.violation.rule);
}

/* A format that fails is DEVICE_ERROR with nothing counted. A mount that fails at the first
 * restart, operation 22 of the short stream, is DEVICE_ERROR after the 21 operations before it
 * and without the restart itself. */
static void test_a_failed_format_or_restart_mount_is_a_device_error(void)
{
    static const uint64_t none[KIND_COUNT] = {0U};
    static const uint64_t before_the_restart[KIND_COUNT] = {4U, 6U, 2U, 0U, 1U, 2U, 3U, 3U, 0U};
    struct maintenance_summary summary;
    const struct maintenance_config config = short_stream_config();

    test_defect = DEFECT_FORMAT_FAILS;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_DEVICE_ERROR,
                      maintenance_run(&wrapped_target, &config, &summary));
    expect_counts(none, summary.executed_count);
    test_defect = DEFECT_MOUNT_FAILS;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_DEVICE_ERROR,
                      maintenance_run(&wrapped_target, &config, &summary));
    test_defect = DEFECT_NONE;
    expect_counts(before_the_restart, summary.executed_count);
}

static void test_the_run_refuses_invalid_arguments_and_clears_the_summary(void)
{
    struct maintenance_summary summary;
    struct wl_mix zero_mix = {{0U}};
    struct maintenance_config config = short_stream_config();

    memset(&summary, 0xAB, sizeof(summary));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run(NULL, &config, &summary));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run(flashkv_scan_target(), NULL, &summary));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run(flashkv_scan_target(), &config, NULL));
    config.key_count = 0U;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run(flashkv_scan_target(), &config, &summary));
    config = make_config(UINT64_C(0x7A11CE), 24U, 0U, standard_mix);
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run(flashkv_scan_target(), &config, &summary));
    config = make_config(UINT64_C(0x7A11CE), 24U, 40U, zero_mix);
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run(flashkv_scan_target(), &config, &summary));
    config = short_stream_config();
    config.geometry.read_unit_bytes = 16U;
    memset(&summary, 0xAB, sizeof(summary));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run(flashkv_scan_target(), &config, &summary));
    TEST_ASSERT_EQUAL_UINT64(0U, summary.executed_count[0]);
    TEST_ASSERT_NULL(summary.violation.rule);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_flashkv_executes_the_stream_and_skips_its_collections);
    RUN_TEST(test_littlefs_executes_the_collections_and_skips_snapshots_and_transactions);
    RUN_TEST(test_flashdb_skips_every_maintenance_operation);
    RUN_TEST(test_flashkv_refuses_puts_and_commits_beyond_its_key_limit);
    RUN_TEST(test_a_preload_puts_its_keys_before_the_workload);
    RUN_TEST(test_a_preload_beyond_the_key_count_is_refused);
    RUN_TEST(test_a_preload_of_one_key_is_accepted_without_a_refusal);
    RUN_TEST(test_a_preload_of_every_key_refuses_the_puts_beyond_the_limit);
    RUN_TEST(test_the_same_configuration_gives_the_same_summary);
    RUN_TEST(test_a_collection_that_changes_the_content_violates_its_rule);
    RUN_TEST(test_a_snapshot_that_reads_the_live_store_violates_its_rule);
    RUN_TEST(test_a_violation_of_the_held_snapshot_ends_the_snapshot_check);
    RUN_TEST(test_a_snapshot_take_that_copies_nothing_violates_its_rule);
    RUN_TEST(test_an_abort_that_commits_violates_its_rule);
    RUN_TEST(test_a_commit_that_applies_nothing_violates_the_oracle_rule);
    RUN_TEST(test_a_put_that_is_dropped_violates_the_oracle_rule);
    RUN_TEST(test_a_get_that_denies_a_present_key_is_caught_by_the_state_check);
    RUN_TEST(test_a_delete_of_an_absent_key_that_succeeds_is_a_ghost_value);
    RUN_TEST(test_a_delete_of_a_present_key_that_is_denied_is_a_missing_write);
    RUN_TEST(test_a_get_of_an_absent_key_that_succeeds_is_a_ghost_value);
    RUN_TEST(test_a_transaction_delete_of_an_absent_key_that_succeeds_is_a_ghost_value);
    RUN_TEST(test_a_transaction_delete_of_a_present_key_that_is_denied_is_a_missing_write);
    RUN_TEST(test_a_transaction_delete_sees_the_puts_queued_before_it);
    RUN_TEST(test_refused_transaction_puts_are_counted_and_leave_the_state_alone);
    RUN_TEST(test_a_restart_drops_the_held_snapshot);
    RUN_TEST(test_a_delete_that_leaves_the_key_in_place_is_a_ghost_value);
    RUN_TEST(test_a_get_of_a_present_key_that_is_denied_is_a_missing_write);
    RUN_TEST(test_the_final_state_is_compared_with_the_model);
    RUN_TEST(test_a_snapshot_value_that_differs_violates_its_rule);
    RUN_TEST(test_a_snapshot_value_of_a_different_length_violates_its_rule);
    RUN_TEST(test_a_snapshot_that_lacks_the_last_key_violates_its_rule);
    RUN_TEST(test_a_snapshot_that_lacks_the_first_key_violates_its_rule);
    RUN_TEST(test_a_restart_that_loses_a_key_violates_the_oracle_rule);
    RUN_TEST(test_the_run_stops_at_the_first_violation);
    RUN_TEST(test_an_unexpected_status_of_any_callback_is_an_io_error);
    RUN_TEST(test_a_collection_refused_for_no_space_counts_as_executed_and_the_run_continues);
    RUN_TEST(test_a_deletion_refused_for_no_space_counts_as_executed_and_the_run_continues);
    RUN_TEST(test_a_get_that_fails_stops_the_run_before_it_is_counted);
    RUN_TEST(test_a_failed_format_or_restart_mount_is_a_device_error);
    RUN_TEST(test_the_run_refuses_invalid_arguments_and_clears_the_summary);
    return UNITY_END();
}
