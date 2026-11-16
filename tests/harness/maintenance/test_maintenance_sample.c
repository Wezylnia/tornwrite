/* The sampled cuts of the maintenance workload on flashkv: every cut of a small stream recovers a
 * complete state, the outcome of a cut in each kind of operation (a commit, an abort, a transaction
 * put, a refused commit, a collect, a put that removes before it writes), the recovery checks (the
 * mount, the second mount and the write probe), the record of a sample, the replay of a sample
 * from its choices, and the statuses. A defect is a wrapper around the flashkv target that makes
 * one operation wrong.
 *
 * The small stream is seed 39 over 3 keys, 14 operations of a mix with no restart and no collect:
 * get key 1, snapshot check, put key 0, delete key 2, begin, put key 1, put key 2, delete key 1,
 * commit, snapshot check, begin, put key 2, put key 1, abort. flashkv makes 11 flash operations
 * for it, numbered from 1 after formatting: the put of step 3 is operations 1 to 7 (the erase of
 * sector 0, six programs and a read, which initialise the log and write the record), the commit of
 * step 9 is operations 8 to 11 (three records and the commit marker), and no other step touches the
 * flash. A defect that moves work from the library's own transaction to ordinary puts changes the
 * numbering as its test says. A clean cut at operation c lets operations 1 to c - 1 complete.
 *
 * Statuses that no test returns: NO_MEMORY, an allocation failure in a host module;
 * COUNTER_OVERFLOW, a workload with more than 2^32 flash operations; and DEVICE_ERROR, a run whose
 * cut does not interrupt the workload. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <flashkv_kv/flashkv_kv.h>
#include <flashkv_kv/scan_target.h>
#include <maintenance/sample.h>
#include <unity.h>

#include "inexact_assertions.h"

#define PASS_DETAILS "recovered store passes the state check, mount determinism and the probe"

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
static const struct wl_mix small_mix = {{2U, 3U, 1U, 0U, 0U, 2U, 3U, 3U, 1U}};
static const struct wl_mix collect_mix = {{1U, 3U, 1U, 0U, 2U, 0U, 0U, 0U, 0U}};
static const struct wl_mix put_mix = {{1U, 4U, 1U, 0U, 0U, 0U, 0U, 0U, 0U}};
static const struct wl_mix delete_mix = {{0U, 3U, 2U, 0U, 0U, 0U, 0U, 0U, 0U}};
static const struct wl_mix filling_mix = {{1U, 5U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}};
static const struct wl_mix puts_mix = {{0U, 5U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}};
static const struct wl_mix standard_mix = {{6U, 6U, 3U, 2U, 2U, 3U, 4U, 3U, 1U}};

static struct maintenance_config make_config(uint64_t seed, uint32_t key_count,
                                             uint32_t operation_count, struct wl_mix mix)
{
    return (struct maintenance_config){.geometry = comparison_geometry,
                                       .workload_seed = seed,
                                       .key_count = key_count,
                                       .operation_count = operation_count,
                                       .mix = mix};
}

static struct maintenance_config small_config(void)
{
    return make_config(39U, 3U, 14U, small_mix);
}

enum defect {
    DEFECT_NONE = 0,
    DEFECT_COMMIT_APPLIES_ONE_BY_ONE,
    DEFECT_COLLECT_REWRITES_A_KEY,
    DEFECT_ABORT_APPLIES_THE_TRANSACTION,
    DEFECT_TRANSACTION_PUT_IS_VISIBLE,
    DEFECT_REFUSED_COMMIT_APPLIES_THE_TRANSACTION,
    DEFECT_PUT_REMOVES_BEFORE_WRITING,
    DEFECT_PUT_DROPPED,
    DEFECT_MOUNT_FAILS,
    DEFECT_SECOND_MOUNT_LOSES_A_KEY,
    DEFECT_PROBE_KEY_NOT_WRITABLE,
    DEFECT_STORE_FULL_AT_TWO_KEYS,
    DEFECT_REFUSED_PUT_WRITES_ITS_VALUE,
    DEFECT_SECOND_MOUNT_FAILS,
    DEFECT_MOUNT_ADDS_THE_PROBE_KEY,
    DEFECT_GET_FAILS_AFTER_MOUNT,
    DEFECT_PROBE_KEY_REFUSED_BY_A_LIMITED_STORE,
    DEFECT_PROBE_REFUSED_FROM_LIVE_COUNT,
    DEFECT_READS_TOUCH_FLASH,
    DEFECT_MOUNT_LOSES_EVERY_KEY,
    DEFECT_STORE_HAS_NO_REMOVE_AFTER_MOUNT
};

static enum defect test_defect;
static unsigned mount_count;
/* The reads that the store has served since the first mount after the cut, and the number of the
 * first read that DEFECT_GET_FAILS_AFTER_MOUNT fails. */
static unsigned reads_after_mount;
/* The device of the last library instance, and what DEFECT_READS_TOUCH_FLASH and the observation of
 * sector 0 read from it. */
static struct fsim_device *wrapped_device;
static bool observe_sector_zero;
static uint8_t sector_zero_first_byte;
/* The mount that DEFECT_MOUNT_LOSES_EVERY_KEY empties. */
static unsigned lossy_mount;
static unsigned failing_read = 1U;
/* The status that DEFECT_PROBE_KEY_REFUSED_BY_A_LIMITED_STORE answers for the probe key. */
static enum kv_status probe_status;
/* The number of live workload keys at which DEFECT_PROBE_REFUSED_FROM_LIVE_COUNT refuses the probe
 * key with NO_SPACE. That defect refuses no workload put. */
static size_t probe_refusal_live_count;

struct staged_operation {
    bool is_put;
    uint8_t key[WL_KEY_BYTES];
    uint8_t value[WL_VALUE_BYTES];
};

static struct staged_operation staged[WL_TRANSACTION_MAX_OPERATIONS];
static size_t staged_count;

static struct kv_store real_store(void *adapter)
{
    return flashkv_scan_target()->as_store(adapter);
}

/* The defects whose commit or abort works from the operations that the wrapper staged. */
static bool stages_operations(void)
{
    return test_defect == DEFECT_COMMIT_APPLIES_ONE_BY_ONE ||
           test_defect == DEFECT_ABORT_APPLIES_THE_TRANSACTION ||
           test_defect == DEFECT_REFUSED_COMMIT_APPLIES_THE_TRANSACTION;
}

/* The defects that keep the library's own transaction out of it. */
static bool replaces_the_transaction(void)
{
    return test_defect == DEFECT_COMMIT_APPLIES_ONE_BY_ONE ||
           test_defect == DEFECT_REFUSED_COMMIT_APPLIES_THE_TRANSACTION ||
           test_defect == DEFECT_TRANSACTION_PUT_IS_VISIBLE;
}

static void stage(bool is_put, const uint8_t *key, size_t key_length, const uint8_t *value,
                  size_t value_length)
{
    if (staged_count == WL_TRANSACTION_MAX_OPERATIONS) {
        TEST_FAIL_MESSAGE("a transaction stages more operations than the stream makes");
    }
    staged[staged_count].is_put = is_put;
    memcpy(staged[staged_count].key, key, key_length);
    if (is_put) {
        memcpy(staged[staged_count].value, value, value_length);
    }
    ++staged_count;
}

/* Applies the staged operations as ordinary puts and deletes, and returns the status of the first
 * that fails, as a cut that interrupts the device makes one fail. */
static enum kv_status apply_staged(void *context)
{
    const struct kv_store store = real_store(context);
    enum kv_status status = KV_STATUS_OK;

    for (size_t index = 0U; status == KV_STATUS_OK && index < staged_count; ++index) {
        status = staged[index].is_put ? store.put(context, staged[index].key, WL_KEY_BYTES,
                                                  staged[index].value, WL_VALUE_BYTES)
                                      : store.remove(context, staged[index].key, WL_KEY_BYTES);
    }
    staged_count = 0U;
    return status;
}

/* The number of workload keys, of the 4 that the full-store stream uses, that the store holds. */
static size_t live_keys(void *context)
{
    const struct kv_store real = real_store(context);
    size_t live = 0U;

    for (uint32_t key_id = 0U; key_id < 4U; ++key_id) {
        uint8_t key[WL_KEY_BYTES];
        uint8_t value[WL_VALUE_BYTES];
        size_t length = 0U;

        TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_key(key_id, key));
        live += real.get(context, key, sizeof(key), value, sizeof(value), &length) == KV_STATUS_OK
                    ? 1U
                    : 0U;
    }
    return live;
}

static bool holds_key(void *context, const uint8_t *key, size_t key_length)
{
    uint8_t value[WL_VALUE_BYTES];
    size_t length = 0U;

    return real_store(context).get(context, key, key_length, value, sizeof(value), &length) ==
           KV_STATUS_OK;
}

/* The defects of a store that holds at most two of the workload's keys. */
static bool limits_the_store(void)
{
    return test_defect == DEFECT_STORE_FULL_AT_TWO_KEYS ||
           test_defect == DEFECT_REFUSED_PUT_WRITES_ITS_VALUE ||
           test_defect == DEFECT_PROBE_KEY_REFUSED_BY_A_LIMITED_STORE;
}

/* Reports whether the put of `key` is the probe key, refused by
 * DEFECT_PROBE_REFUSED_FROM_LIVE_COUNT because the store holds at least `probe_refusal_live_count`
 * workload keys. */
static bool refuses_probe_from_live_count(void *context, const uint8_t *key, size_t key_length)
{
    uint8_t probe_key[WL_KEY_BYTES];

    if (test_defect != DEFECT_PROBE_REFUSED_FROM_LIVE_COUNT) {
        return false;
    }
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_key(4U, probe_key));
    return key_length == sizeof(probe_key) && memcmp(key, probe_key, sizeof(probe_key)) == 0 &&
           live_keys(context) >= probe_refusal_live_count;
}

/* From how many live keys the wrapped store refuses the deletion of a key it holds with NO_SPACE,
 * changing nothing, or 0 when it refuses none, and how many deletions it refused. */
static size_t refuse_removes_from_live;
static uint64_t refused_removes;

static enum kv_status wrapped_remove(void *context, const uint8_t *key, size_t key_length)
{
    const struct kv_store real = real_store(context);
    uint8_t value[WL_VALUE_BYTES];
    size_t length = 0U;

    if (refuse_removes_from_live > 0U && live_keys(context) >= refuse_removes_from_live &&
        real.get(context, key, key_length, value, sizeof(value), &length) == KV_STATUS_OK) {
        ++refused_removes;
        return KV_STATUS_NO_SPACE;
    }
    return real.remove(context, key, key_length);
}

static enum kv_status wrapped_put(void *context, const uint8_t *key, size_t key_length,
                                  const uint8_t *value, size_t value_length)
{
    const struct kv_store real = real_store(context);

    if (test_defect == DEFECT_PUT_DROPPED) {
        return KV_STATUS_OK;
    }
    if (test_defect == DEFECT_PUT_REMOVES_BEFORE_WRITING) {
        const enum kv_status removed = real.remove(context, key, key_length);
        if (removed != KV_STATUS_OK && removed != KV_STATUS_NOT_FOUND) {
            return removed;
        }
    }
    if (test_defect == DEFECT_PROBE_KEY_NOT_WRITABLE) {
        uint8_t probe_key[WL_KEY_BYTES];

        TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_key(3U, probe_key));
        if (memcmp(key, probe_key, sizeof(probe_key)) == 0) {
            return KV_STATUS_IO_ERROR;
        }
    }
    if (test_defect == DEFECT_PROBE_KEY_REFUSED_BY_A_LIMITED_STORE) {
        uint8_t probe_key[WL_KEY_BYTES];

        TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_key(4U, probe_key));
        if (memcmp(key, probe_key, sizeof(probe_key)) == 0) {
            return probe_status;
        }
    }
    if (refuses_probe_from_live_count(context, key, key_length)) {
        return KV_STATUS_NO_SPACE;
    }
    if (limits_the_store() && !holds_key(context, key, key_length) && live_keys(context) >= 2U) {
        if (test_defect == DEFECT_REFUSED_PUT_WRITES_ITS_VALUE) {
            const enum kv_status written = real.put(context, key, key_length, value, value_length);
            return written == KV_STATUS_OK ? KV_STATUS_NO_SPACE : written;
        }
        return KV_STATUS_NO_SPACE;
    }
    return real.put(context, key, key_length, value, value_length);
}

/* A read that fails once the library has mounted after the cut. */
static enum kv_status wrapped_get(void *context, const uint8_t *key, size_t key_length,
                                  uint8_t *value, size_t value_capacity, size_t *value_length)
{
    if (test_defect == DEFECT_READS_TOUCH_FLASH) {
        uint8_t flash_byte = 0U;

        if (fsim_read(wrapped_device, 0U, &flash_byte, 1U) != FSIM_STATUS_OK) {
            return KV_STATUS_IO_ERROR;
        }
    }
    if (test_defect == DEFECT_GET_FAILS_AFTER_MOUNT && mount_count >= 1U) {
        ++reads_after_mount;
        if (reads_after_mount >= failing_read) {
            return KV_STATUS_IO_ERROR;
        }
    }
    return real_store(context).get(context, key, key_length, value, value_capacity, value_length);
}

/* A collection that rewrites key 0 removes it and writes the same value again. */
static enum kv_status wrapped_collect(void *context)
{
    uint8_t key[WL_KEY_BYTES];
    uint8_t value[WL_VALUE_BYTES];
    size_t length = 0U;
    const struct kv_store real = real_store(context);

    if (test_defect != DEFECT_COLLECT_REWRITES_A_KEY) {
        return KV_STATUS_OK;
    }
    TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_key(0U, key));
    if (real.get(context, key, sizeof(key), value, sizeof(value), &length) != KV_STATUS_OK) {
        return KV_STATUS_OK;
    }
    const enum kv_status removed = real.remove(context, key, sizeof(key));
    return removed == KV_STATUS_OK ? real.put(context, key, sizeof(key), value, length) : removed;
}

static enum kv_status wrapped_begin(void *context)
{
    staged_count = 0U;
    return replaces_the_transaction() ? KV_STATUS_OK
                                      : real_store(context).maintenance->transaction_begin(context);
}

static enum kv_status wrapped_transaction_put(void *context, const uint8_t *key, size_t key_length,
                                              const uint8_t *value, size_t value_length)
{
    if (test_defect == DEFECT_TRANSACTION_PUT_IS_VISIBLE) {
        return real_store(context).put(context, key, key_length, value, value_length);
    }
    if (stages_operations()) {
        stage(true, key, key_length, value, value_length);
        if (test_defect != DEFECT_ABORT_APPLIES_THE_TRANSACTION) {
            return KV_STATUS_OK;
        }
    }
    return real_store(context).maintenance->transaction_put(context, key, key_length, value,
                                                            value_length);
}

static enum kv_status wrapped_transaction_remove(void *context, const uint8_t *key,
                                                 size_t key_length)
{
    if (test_defect == DEFECT_TRANSACTION_PUT_IS_VISIBLE) {
        return real_store(context).remove(context, key, key_length);
    }
    if (stages_operations()) {
        stage(false, key, key_length, NULL, 0U);
        if (test_defect != DEFECT_ABORT_APPLIES_THE_TRANSACTION) {
            return KV_STATUS_OK;
        }
    }
    return real_store(context).maintenance->transaction_remove(context, key, key_length);
}

static enum kv_status wrapped_commit(void *context)
{
    if (test_defect == DEFECT_COMMIT_APPLIES_ONE_BY_ONE) {
        return apply_staged(context);
    }
    if (test_defect == DEFECT_REFUSED_COMMIT_APPLIES_THE_TRANSACTION) {
        const enum kv_status status = apply_staged(context);
        return status == KV_STATUS_OK ? KV_STATUS_NO_SPACE : status;
    }
    if (test_defect == DEFECT_TRANSACTION_PUT_IS_VISIBLE) {
        return KV_STATUS_OK;
    }
    return real_store(context).maintenance->transaction_commit(context);
}

static enum kv_status wrapped_abort(void *context)
{
    if (replaces_the_transaction()) {
        staged_count = 0U;
        return KV_STATUS_OK;
    }
    const enum kv_status status = real_store(context).maintenance->transaction_abort(context);
    if (test_defect == DEFECT_ABORT_APPLIES_THE_TRANSACTION && status == KV_STATUS_OK) {
        return apply_staged(context);
    }
    return status;
}

static enum kv_status wrapped_snapshot_take(void *context)
{
    return real_store(context).maintenance->snapshot_take(context);
}

static enum kv_status wrapped_snapshot_get(void *context, const uint8_t *key, size_t key_length,
                                           uint8_t *value, size_t value_capacity,
                                           size_t *value_length)
{
    uint8_t flash_byte = 0U;

    if (fsim_read(wrapped_device, 0U, &flash_byte, 1U) != FSIM_STATUS_OK) {
        return KV_STATUS_IO_ERROR;
    }
    return real_store(context).maintenance->snapshot_get(context, key, key_length, value,
                                                         value_capacity, value_length);
}

/* The table of the defect whose reads touch flash: it holds snapshots, whose reads touch flash too.
 */
static const struct kv_maintenance reading_maintenance = {
    .collect = wrapped_collect,
    .transaction_begin = wrapped_begin,
    .transaction_put = wrapped_transaction_put,
    .transaction_remove = wrapped_transaction_remove,
    .transaction_commit = wrapped_commit,
    .transaction_abort = wrapped_abort,
    .snapshot_take = wrapped_snapshot_take,
    .snapshot_get = wrapped_snapshot_get,
};

static const struct kv_maintenance wrapped_maintenance = {
    .collect = wrapped_collect,
    .transaction_begin = wrapped_begin,
    .transaction_put = wrapped_transaction_put,
    .transaction_remove = wrapped_transaction_remove,
    .transaction_commit = wrapped_commit,
    .transaction_abort = wrapped_abort,
    .snapshot_take = NULL,
    .snapshot_get = NULL,
};

static bool wrapped_supports_geometry(const struct fsim_geometry *geometry)
{
    return flashkv_scan_target()->supports_geometry(geometry);
}

static enum scan_status wrapped_create(struct fsim_device *device, void **adapter_out)
{
    wrapped_device = device;
    return flashkv_scan_target()->create(device, adapter_out);
}

static void wrapped_destroy(void *adapter)
{
    flashkv_scan_target()->destroy(adapter);
}

static enum scan_status wrapped_format_and_mount(void *adapter)
{
    return flashkv_scan_target()->format_and_mount(adapter);
}

/* The mounts are counted from 1: the first is the restart after the cut and the second the cold
 * mount of the determinism check. A mount that loses a key removes key 0 at the second, a mount
 * that adds the probe key writes key 3 at the first, and one that fails fails at the second. */
static enum scan_status wrapped_mount(void *adapter)
{
    ++mount_count;
    if (observe_sector_zero && mount_count == 1U &&
        fsim_read(wrapped_device, 0U, &sector_zero_first_byte, 1U) != FSIM_STATUS_OK) {
        TEST_FAIL_MESSAGE("sector 0 cannot be read at the first mount");
    }
    if (test_defect == DEFECT_MOUNT_FAILS ||
        (test_defect == DEFECT_SECOND_MOUNT_FAILS && mount_count == 2U)) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const enum scan_status status = flashkv_scan_target()->mount(adapter);
    if (test_defect == DEFECT_SECOND_MOUNT_LOSES_A_KEY && mount_count == 2U) {
        uint8_t key[WL_KEY_BYTES];

        TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_key(0U, key));
        TEST_ASSERT_EQUAL(KV_STATUS_OK, real_store(adapter).remove(adapter, key, sizeof(key)));
    }
    if (test_defect == DEFECT_MOUNT_LOSES_EVERY_KEY && mount_count == lossy_mount) {
        for (uint32_t key_id = 0U; key_id < 3U; ++key_id) {
            uint8_t key[WL_KEY_BYTES];
            const enum kv_status removed =
                wl_encode_key(key_id, key) == WL_STATUS_OK
                    ? real_store(adapter).remove(adapter, key, sizeof(key))
                    : KV_STATUS_IO_ERROR;

            if (removed != KV_STATUS_OK && removed != KV_STATUS_NOT_FOUND) {
                char message[48];

                (void)snprintf(message, sizeof(message), "remove key %u status %d", key_id,
                               (int)removed);
                TEST_FAIL_MESSAGE(message);
            }
        }
    }
    if (test_defect == DEFECT_MOUNT_ADDS_THE_PROBE_KEY && mount_count == 1U) {
        uint8_t key[WL_KEY_BYTES];
        uint8_t value[WL_VALUE_BYTES];

        TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_key(3U, key));
        TEST_ASSERT_EQUAL(WL_STATUS_OK, wl_encode_value(3U, 1U, value));
        TEST_ASSERT_EQUAL(KV_STATUS_OK,
                          real_store(adapter).put(adapter, key, sizeof(key), value, sizeof(value)));
    }
    return status;
}

static struct kv_store wrapped_as_store(void *adapter)
{
    struct kv_store store = real_store(adapter);
    store.put = wrapped_put;
    store.get = wrapped_get;
    store.remove = test_defect == DEFECT_STORE_HAS_NO_REMOVE_AFTER_MOUNT && mount_count >= 1U
                       ? NULL
                       : wrapped_remove;
    store.maintenance =
        test_defect == DEFECT_READS_TOUCH_FLASH ? &reading_maintenance : &wrapped_maintenance;
    return store;
}

static const struct scan_target wrapped_target = {.name = "flashkv-wrapped",
                                                  .supports_geometry = wrapped_supports_geometry,
                                                  .create = wrapped_create,
                                                  .destroy = wrapped_destroy,
                                                  .format_and_mount = wrapped_format_and_mount,
                                                  .mount = wrapped_mount,
                                                  .as_store = wrapped_as_store};

/* Runs the sample whose choices are `values`, and zeros after them, on `target`. */
static void run_values(const struct scan_target *target, const struct maintenance_config *config,
                       const uint32_t *values, size_t value_count,
                       struct maintenance_sample_outcome *outcome)
{
    struct choice_driver *choices = NULL;

    mount_count = 0U;
    reads_after_mount = 0U;
    staged_count = 0U;
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_prefix(values, value_count, &choices));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run_sample(target, config, choices, outcome));
    choice_driver_destroy(choices);
}

/* Runs the sample whose first choice is the cut `cut` and whose second is `model`, on `target`. */
static void run_cut(const struct scan_target *target, const struct maintenance_config *config,
                    uint32_t cut, uint32_t model, struct maintenance_sample_outcome *outcome)
{
    const uint32_t values[] = {cut - 1U, model};

    run_values(target, config, values, 2U, outcome);
}

/* Runs the sample whose cut is `cut`, a clean cut (choice 0) whose operation completes before power
 * is lost (choice 1). */
static void run_completed_cut(const struct scan_target *target,
                              const struct maintenance_config *config, uint32_t cut,
                              struct maintenance_sample_outcome *outcome)
{
    const uint32_t values[] = {cut - 1U, 0U, 1U};

    run_values(target, config, values, 3U, outcome);
}

/* The outcome that a cut is expected to have. */
struct expected_outcome {
    uint32_t cut;
    enum maintenance_fault_model fault_model;
    uint64_t interrupted_operation;
    enum wl_operation_kind interrupted_kind;
    const char *rule;
    const char *details;
};

static void expect_outcome(const struct maintenance_sample_outcome *outcome,
                           const struct expected_outcome *expected)
{
    TEST_ASSERT_EQUAL_UINT64(expected->cut, outcome->cut_operation_index);
    TEST_ASSERT_EQUAL_INT(expected->fault_model, outcome->fault_model);
    TEST_ASSERT_EQUAL_UINT64(expected->interrupted_operation, outcome->interrupted_operation);
    TEST_ASSERT_EQUAL_INT(expected->interrupted_kind, outcome->interrupted_kind);
    if (expected->rule == NULL) {
        TEST_ASSERT_NULL(outcome->rule);
    } else {
        TEST_ASSERT_NOT_NULL(outcome->rule);
        TEST_ASSERT_EQUAL_STRING(expected->rule, outcome->rule);
    }
    TEST_ASSERT_NOT_NULL(outcome->details);
    TEST_ASSERT_EQUAL_STRING(expected->details, outcome->details);
}

/* Runs a clean cut at `cut` on the wrapped target with `defect` and expects `expected`. */
static void expect_defect_cut(enum defect defect, const struct maintenance_config *config,
                              const struct expected_outcome *expected)
{
    struct maintenance_sample_outcome outcome;

    test_defect = defect;
    run_cut(&wrapped_target, config, expected->cut, 0U, &outcome);
    test_defect = DEFECT_NONE;
    expect_outcome(&outcome, expected);
    maintenance_sample_outcome_destroy(&outcome);
}

/* Runs the sample of `config` on the wrapped library, declared with a key limit of
 * `declared_limit`, whose defect refuses the probe key with NO_SPACE once `refusal_live_count`
 * workload keys are live. The defect refuses no workload put, so the declared limit is the only
 * threshold of the excuse. */
static void expect_declared_limit_cut(uint32_t declared_limit, enum defect defect,
                                      size_t refusal_live_count,
                                      const struct maintenance_config *config,
                                      const struct expected_outcome *expected)
{
    struct scan_target declared = wrapped_target;
    struct maintenance_sample_outcome outcome;

    declared.key_limit = declared_limit;
    test_defect = defect;
    probe_refusal_live_count = refusal_live_count;
    run_cut(&declared, config, expected->cut, 0U, &outcome);
    test_defect = DEFECT_NONE;
    probe_refusal_live_count = 0U;
    expect_outcome(&outcome, expected);
    maintenance_sample_outcome_destroy(&outcome);
}

/* Runs the sample whose choices are `values` on flashkv and checks what it names: the cut, the
 * fault model, the interrupted operation and its kind, and that the recovered state is complete.
 * Operations 1 to 7 are the put of step 3 and operations 8 to 11 the commit of step 9. */
static void expect_cut_recovers_a_complete_state(const struct maintenance_config *config,
                                                 const uint32_t *values, size_t value_count,
                                                 enum maintenance_fault_model fault,
                                                 const char *variant)
{
    static const uint64_t interrupted_operation[11] = {3U, 3U, 3U, 3U, 3U, 3U, 3U, 9U, 9U, 9U, 9U};
    const uint32_t cut = values[0] + 1U;
    struct maintenance_sample_outcome outcome;
    char message[48];

    (void)snprintf(message, sizeof(message), "cut %u %s", cut, variant);
    run_values(flashkv_scan_target(), config, values, value_count, &outcome);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(cut, outcome.cut_operation_index, message);
    TEST_ASSERT_EQUAL_INT_MESSAGE(fault, outcome.fault_model, message);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(interrupted_operation[cut - 1U], outcome.interrupted_operation,
                                     message);
    TEST_ASSERT_EQUAL_INT_MESSAGE(cut <= 7U ? WL_OPERATION_PUT : WL_OPERATION_TRANSACTION_COMMIT,
                                  outcome.interrupted_kind, message);
    ASSERT_INVARIANT(outcome.rule == NULL, message);
    maintenance_sample_outcome_destroy(&outcome);
}

/* The state of flash after a cut is complete whichever of the 9 operations the cut stops, and
 * whether it is clean, before the operation or after it, or tears the operation: operation 1 is an
 * erase, so its tear is a torn erase, operation 5 is a read, which has no tear and whose second
 * choice is its phase, and the others are programs. A cut after an operation lets it complete, so
 * the put of step 3 is whole after operation 7 and the commit of step 9 after operation 9. */
static void test_every_cut_of_the_small_stream_recovers_a_complete_state(void)
{
    const struct maintenance_config config = small_config();

    for (uint32_t cut = 1U; cut <= 9U; ++cut) {
        const bool is_read = cut == 5U;
        const uint32_t before[] = {cut - 1U, 0U};
        const uint32_t after[] = {cut - 1U, is_read ? 1U : 0U, 1U};
        const uint32_t torn[] = {cut - 1U, 1U};

        expect_cut_recovers_a_complete_state(&config, before, 2U, MAINTENANCE_FAULT_CLEAN_CUT,
                                             "before");
        expect_cut_recovers_a_complete_state(&config, after, is_read ? 2U : 3U,
                                             MAINTENANCE_FAULT_CLEAN_CUT, "after");
        if (!is_read) {
            expect_cut_recovers_a_complete_state(
                &config, torn, 2U,
                cut == 1U ? MAINTENANCE_FAULT_TORN_ERASE : MAINTENANCE_FAULT_TORN_PROGRAM, "torn");
        }
    }
}

/* In the stream of seed 1 over 2 keys, 5 operations of puts and deletes, step 1 deletes an absent
 * key, which takes no flash operation, steps 2 and 3 put the two keys (operations 1 to 7, and 8 and
 * 9), and steps 4 and 5 delete them (operations 10 and 11, and 12 and 13). A cut after the last
 * operation of a delete lets it complete, and the recovered store lacks the key. */
static void test_a_cut_that_lets_a_delete_complete_recovers_the_state_after_it(void)
{
    const struct maintenance_config config = make_config(1U, 2U, 5U, delete_mix);
    const struct expected_outcome expected = {
        11U, MAINTENANCE_FAULT_CLEAN_CUT, 4U, WL_OPERATION_DELETE, NULL, PASS_DETAILS};
    struct maintenance_sample_outcome outcome;

    run_completed_cut(flashkv_scan_target(), &config, expected.cut, &outcome);
    expect_outcome(&outcome, &expected);
    maintenance_sample_outcome_destroy(&outcome);
}

/* Every cut of that stream, clean before the operation, clean after it, and tearing it, recovers a
 * complete state; the cuts of operations 10 to 13 interrupt a delete. */
static void test_every_cut_of_a_stream_of_puts_and_deletes_recovers_a_complete_state(void)
{
    const struct maintenance_config config = make_config(1U, 2U, 5U, delete_mix);
    uint64_t delete_cuts = 0U;

    for (uint32_t cut = 1U; cut <= 13U; ++cut) {
        const uint32_t variants[3][3] = {
            {cut - 1U, 0U, 0U}, {cut - 1U, 0U, 1U}, {cut - 1U, 1U, 0U}};

        for (size_t variant = 0U; variant < 3U; ++variant) {
            struct maintenance_sample_outcome outcome;
            char message[48];

            (void)snprintf(message, sizeof(message), "cut %u variant %zu", cut, variant);
            run_values(flashkv_scan_target(), &config, variants[variant], 3U, &outcome);
            ASSERT_INVARIANT(outcome.rule == NULL, message);
            delete_cuts += outcome.interrupted_kind == WL_OPERATION_DELETE ? 1U : 0U;
            maintenance_sample_outcome_destroy(&outcome);
        }
    }
    ASSERT_CLASS_REACHED(delete_cuts);
}

/* In the stream of seed 5 over 3 keys, 1500 puts, the erases of the log are flash operations 1,
 * 162, 320 and so on, 158 operations apart. The first sector's cycle is 161 operations: its erase,
 * its header, its commit, its anchor, the read-back of the anchor and 78 puts of 2 operations each.
 * Each later cycle is its erase, its header and 78 puts. Operation 2216 is the 15th erase, which
 * erases sector 0 again and holds programmed records. A cut that tears that erase with every bit
 * choice 0 leaves the sector erased: its first byte, read at the first mount after the cut, is
 * 0xFF. A torn erase of another sector would leave the records of sector 0 in place. */
static void test_a_torn_erase_tears_the_sector_that_the_flash_operation_erases(void)
{
    const struct maintenance_config config = make_config(5U, 3U, 1500U, puts_mix);
    const uint32_t torn[] = {2215U, 1U};
    struct maintenance_sample_outcome outcome;

    observe_sector_zero = true;
    run_values(&wrapped_target, &config, torn, 2U, &outcome);
    observe_sector_zero = false;
    TEST_ASSERT_EQUAL_UINT64(2216U, outcome.cut_operation_index);
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_FAULT_TORN_ERASE, outcome.fault_model);
    TEST_ASSERT_NULL(outcome.rule);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, sector_zero_first_byte);
    maintenance_sample_outcome_destroy(&outcome);
}

/* A cut that the restart of step 8 of the restart test's stream interrupts, at operation 400, is
 * followed by the first mount after the cut, which is the third mount of the run: the restart of
 * the workload without a cut is the first, and the interrupted restart is the second. A library
 * whose third mount loses every key fails the committed state, which holds key 0, written by step
 * 7. */
static void test_a_recovered_store_that_lost_a_committed_key_is_a_missing_write(void)
{
    const struct maintenance_config config = make_config(61U, 3U, 12U, standard_mix);
    const struct expected_outcome expected = {
        400U,
        MAINTENANCE_FAULT_CLEAN_CUT,
        8U,
        WL_OPERATION_RESTART,
        "confirmed_write_missing",
        "recovered state differs from the state before the interrupted operation"};

    lossy_mount = 3U;
    expect_defect_cut(DEFECT_MOUNT_LOSES_EVERY_KEY, &config, &expected);
}

/* In the stream of the small configuration the get of step 1 and each read of a snapshot touch
 * flash in this library, and the oracle's reads too. The measured run counts the operations of the
 * workload alone: the 7 of the put of step 3, the 2 of the commit of step 9 (an operations record
 * and its commit), and the one read of the get, 10 in all. A sample numbers them the same way, so
 * its last cut is the last operation of the commit of step 9. */
static void test_a_sample_numbers_the_flash_operations_of_the_workload_alone(void)
{
    const struct maintenance_config config = small_config();
    const struct expected_outcome expected = {
        10U, MAINTENANCE_FAULT_CLEAN_CUT, 9U, WL_OPERATION_TRANSACTION_COMMIT, NULL, PASS_DETAILS};
    struct maintenance_sampling_summary summary;
    FILE *stream = tmpfile();

    TEST_ASSERT_NOT_NULL(stream);
    test_defect = DEFECT_READS_TOUCH_FLASH;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run_sampling(&wrapped_target, &config, 1U, stream, &summary));
    test_defect = DEFECT_NONE;
    TEST_ASSERT_EQUAL_UINT64(10U, summary.flash_operation_count);
    expect_defect_cut(DEFECT_READS_TOUCH_FLASH, &config, &expected);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* In the stream of the restart test the restart of step 8 begins at operation 8 and reads the log,
 * and the commit of step 5 is operations 1 to 7. A cut inside the restart (cut 400) and a cut at
 * the last operation of the commit leave the committed state. */
static void test_a_cut_in_a_restart_or_before_the_commit_marker_leaves_the_committed_state(void)
{
    const struct maintenance_config config = make_config(61U, 3U, 12U, standard_mix);
    const struct expected_outcome restart = {
        400U, MAINTENANCE_FAULT_CLEAN_CUT, 8U, WL_OPERATION_RESTART, NULL, PASS_DETAILS};
    const struct expected_outcome commit = {
        7U, MAINTENANCE_FAULT_CLEAN_CUT, 5U, WL_OPERATION_TRANSACTION_COMMIT, NULL, PASS_DETAILS};
    struct maintenance_sample_outcome outcome;

    run_cut(flashkv_scan_target(), &config, restart.cut, 0U, &outcome);
    expect_outcome(&outcome, &restart);
    maintenance_sample_outcome_destroy(&outcome);
    run_cut(flashkv_scan_target(), &config, commit.cut, 0U, &outcome);
    expect_outcome(&outcome, &commit);
    maintenance_sample_outcome_destroy(&outcome);
}

/* The commit applies its three operations as ordinary puts and deletes, so the commit is
 * operations 8 to 13: the put of key 1 is 8 and 9, the put of key 2 is 10 and 11, and the delete of
 * key 1 is 12 and 13. A cut before the first leaves the state before the transaction; a cut after
 * the first put leaves key 1 alone, which is neither the state before nor the state after. */
static void test_a_commit_that_applies_one_operation_at_a_time_is_partial_after_the_first(void)
{
    const struct maintenance_config config = small_config();
    const struct expected_outcome before = {
        8U, MAINTENANCE_FAULT_CLEAN_CUT, 9U, WL_OPERATION_TRANSACTION_COMMIT, NULL, PASS_DETAILS};
    const struct expected_outcome after_one_put = {
        10U,
        MAINTENANCE_FAULT_CLEAN_CUT,
        9U,
        WL_OPERATION_TRANSACTION_COMMIT,
        "transaction_partial",
        "recovered state is neither the state before nor the state after the interrupted commit"};
    const struct expected_outcome after_two_puts = {
        12U,
        MAINTENANCE_FAULT_CLEAN_CUT,
        9U,
        WL_OPERATION_TRANSACTION_COMMIT,
        "transaction_partial",
        "recovered state is neither the state before nor the state after the interrupted commit"};

    expect_defect_cut(DEFECT_COMMIT_APPLIES_ONE_BY_ONE, &config, &before);
    expect_defect_cut(DEFECT_COMMIT_APPLIES_ONE_BY_ONE, &config, &after_one_put);
    expect_defect_cut(DEFECT_COMMIT_APPLIES_ONE_BY_ONE, &config, &after_two_puts);
}

/* The commit applies the transaction and answers NO_SPACE, so the library refuses a commit that it
 * carried out: the commit is operations 8 to 13 as above, and the committed state before it holds
 * neither key 1 nor key 2. */
static void test_a_refused_commit_that_applied_its_operations_violates_the_abort_rule(void)
{
    const struct maintenance_config config = small_config();
    const struct expected_outcome before = {
        8U, MAINTENANCE_FAULT_CLEAN_CUT, 9U, WL_OPERATION_TRANSACTION_COMMIT, NULL, PASS_DETAILS};
    const struct expected_outcome after_one_put = {
        10U,
        MAINTENANCE_FAULT_CLEAN_CUT,
        9U,
        WL_OPERATION_TRANSACTION_COMMIT,
        "aborted_transaction_visible",
        "the recovered state holds a change of a transaction that never committed"};

    expect_defect_cut(DEFECT_REFUSED_COMMIT_APPLIES_THE_TRANSACTION, &config, &before);
    expect_defect_cut(DEFECT_REFUSED_COMMIT_APPLIES_THE_TRANSACTION, &config, &after_one_put);
}

/* The abort of step 14 applies its two puts after it aborts: they are operations 10 to 13, the put
 * of key 2 is 10 and 11 and the put of key 1 is 12 and 13, after the commit of operations 8 and 9.
 * A cut before the first leaves the committed state; a cut after the first put leaves a value that
 * the aborted transaction wrote. */
static void test_an_abort_that_applies_its_operations_violates_its_rule(void)
{
    const struct maintenance_config config = small_config();
    const struct expected_outcome before = {
        10U, MAINTENANCE_FAULT_CLEAN_CUT, 14U, WL_OPERATION_TRANSACTION_ABORT, NULL, PASS_DETAILS};
    const struct expected_outcome after_one_put = {
        12U,
        MAINTENANCE_FAULT_CLEAN_CUT,
        14U,
        WL_OPERATION_TRANSACTION_ABORT,
        "aborted_transaction_visible",
        "the recovered state holds a change of a transaction that never committed"};

    expect_defect_cut(DEFECT_ABORT_APPLIES_THE_TRANSACTION, &config, &before);
    expect_defect_cut(DEFECT_ABORT_APPLIES_THE_TRANSACTION, &config, &after_one_put);
}

/* Each put or delete inside a transaction writes at once: step 6 is operations 8 and 9, step 7 is
 * 10 and 11. A cut inside step 6 leaves the committed state, and a cut inside step 7 finds the put
 * of step 6, which never committed. */
static void test_a_transaction_put_that_is_visible_violates_the_abort_rule(void)
{
    const struct maintenance_config config = small_config();
    const struct expected_outcome first_put = {
        8U, MAINTENANCE_FAULT_CLEAN_CUT, 6U, WL_OPERATION_PUT, NULL, PASS_DETAILS};
    const struct expected_outcome second_put = {
        10U,
        MAINTENANCE_FAULT_CLEAN_CUT,
        7U,
        WL_OPERATION_PUT,
        "aborted_transaction_visible",
        "the recovered state holds a change of a transaction that never committed"};

    expect_defect_cut(DEFECT_TRANSACTION_PUT_IS_VISIBLE, &config, &first_put);
    expect_defect_cut(DEFECT_TRANSACTION_PUT_IS_VISIBLE, &config, &second_put);
}

/* In the stream of seed 3 over 3 keys, 6 operations of a mix with collects, the put of key 0 is
 * operations 1 to 7, the put of key 2 is 8 and 9, the collect of step 5 is operations 10 to 13 and
 * the put of key 0 of step 6 is 14 and 15. The collect removes key 0 (10 and 11) and writes it
 * again (12 and 13). A cut before it leaves the committed state; a cut after the removal leaves a
 * store that lacks key 0. */
static void test_a_collection_that_rewrites_a_key_is_partial_between_the_removal_and_the_write(void)
{
    const struct maintenance_config config = make_config(3U, 3U, 6U, collect_mix);
    const struct expected_outcome before = {
        10U, MAINTENANCE_FAULT_CLEAN_CUT, 5U, WL_OPERATION_COLLECT, NULL, PASS_DETAILS};
    const struct expected_outcome after_removal = {
        12U,
        MAINTENANCE_FAULT_CLEAN_CUT,
        5U,
        WL_OPERATION_COLLECT,
        "collect_changed_content",
        "the content after the interrupted collect differs from before"};

    expect_defect_cut(DEFECT_COLLECT_REWRITES_A_KEY, &config, &before);
    expect_defect_cut(DEFECT_COLLECT_REWRITES_A_KEY, &config, &after_removal);
}

/* In the stream of seed 18 over 2 keys, 5 operations, the put of key 0 of step 2 is operations 1 to
 * 7 and the put of key 0 of step 4 is operations 8 to 11: the defect removes the key (8 and 9) and
 * then writes it (10 and 11). A cut before it leaves the old value; a cut after the removal leaves
 * no value, which is neither the old nor the new one. */
static void test_a_put_that_removes_before_it_writes_is_partial_between_the_two(void)
{
    const struct maintenance_config config = make_config(18U, 2U, 5U, put_mix);
    const struct expected_outcome before = {
        8U, MAINTENANCE_FAULT_CLEAN_CUT, 4U, WL_OPERATION_PUT, NULL, PASS_DETAILS};
    const struct expected_outcome after_removal = {10U,
                                                   MAINTENANCE_FAULT_CLEAN_CUT,
                                                   4U,
                                                   WL_OPERATION_PUT,
                                                   "cut_partial_value",
                                                   "recovered state is neither the state before "
                                                   "nor the state after the interrupted operation"};

    expect_defect_cut(DEFECT_PUT_REMOVES_BEFORE_WRITING, &config, &before);
    expect_defect_cut(DEFECT_PUT_REMOVES_BEFORE_WRITING, &config, &after_removal);
}

/* A library that does not mount after the cut is reported at any cut. */
static void test_a_library_that_does_not_mount_after_the_cut_is_reported(void)
{
    const struct maintenance_config config = small_config();
    const struct expected_outcome expected = {3U,
                                              MAINTENANCE_FAULT_CLEAN_CUT,
                                              3U,
                                              WL_OPERATION_PUT,
                                              "recovery_mount_failed",
                                              "library did not mount after interruption"};

    expect_defect_cut(DEFECT_MOUNT_FAILS, &config, &expected);
}

/* A cut at operation 8, before the commit, leaves key 0, which the put of step 3 wrote; the second
 * mount, which loses key 0, differs from the first. */
static void test_a_second_mount_that_differs_from_the_first_is_a_divergence(void)
{
    const struct maintenance_config config = small_config();
    const struct expected_outcome expected = {8U,
                                              MAINTENANCE_FAULT_CLEAN_CUT,
                                              9U,
                                              WL_OPERATION_TRANSACTION_COMMIT,
                                              "mount_divergence",
                                              "second cold mount differs from the first"};

    expect_defect_cut(DEFECT_SECOND_MOUNT_LOSES_A_KEY, &config, &expected);
}

/* The probe key is key 3, the key count; a store that cannot write it fails the probe. */
static void test_a_store_that_cannot_write_the_probe_key_is_not_writable(void)
{
    const struct maintenance_config config = small_config();
    const struct expected_outcome expected = {
        8U,
        MAINTENANCE_FAULT_CLEAN_CUT,
        9U,
        WL_OPERATION_TRANSACTION_COMMIT,
        "recovery_not_writable",
        "store could not write, read back and remove the probe key"};

    expect_defect_cut(DEFECT_PROBE_KEY_NOT_WRITABLE, &config, &expected);
}

/* In the stream of the full-store test the probe key is key 4, and a store limited to two keys
 * refuses the put of key 2 in step 4, so a store may refuse the probe key with NO_SPACE only when
 * it holds two keys. The puts of steps 1, 2 and 3 are operations 1 to 7, 8 and 9, and 10 and 11.
 * A cut at operation 8 leaves the one key of step 1, and its NO_SPACE is a violation; a cut at
 * operation 11 leaves two keys, and a store that answers an I/O error there violates the rule too,
 * whatever its fullness. */
static void test_a_probe_refusal_excuses_only_a_full_store_that_answers_no_space(void)
{
    const struct maintenance_config config = make_config(3U, 4U, 7U, filling_mix);
    const struct expected_outcome one_key = {
        8U,
        MAINTENANCE_FAULT_CLEAN_CUT,
        2U,
        WL_OPERATION_PUT,
        "recovery_not_writable",
        "store could not write, read back and remove the probe key"};
    const struct expected_outcome two_keys = {
        11U,
        MAINTENANCE_FAULT_CLEAN_CUT,
        3U,
        WL_OPERATION_PUT,
        "recovery_not_writable",
        "store could not write, read back and remove the probe key"};

    probe_status = KV_STATUS_NO_SPACE;
    expect_defect_cut(DEFECT_PROBE_KEY_REFUSED_BY_A_LIMITED_STORE, &config, &one_key);
    probe_status = KV_STATUS_IO_ERROR;
    expect_defect_cut(DEFECT_PROBE_KEY_REFUSED_BY_A_LIMITED_STORE, &config, &two_keys);
}

/* A library that refused no key has no full store to excuse a refusal of the probe key: in the
 * stream of seed 4 over 4 keys, 2 operations of puts, the puts of key 0 and key 2 are operations 1
 * to 7 and 8 and 9, the store never holds two keys when it refuses nothing, and a cut at operation
 * 8 leaves one key whose store answers the probe with NO_SPACE. */
static void test_a_probe_refusal_is_a_violation_when_the_library_never_refused_a_key(void)
{
    const struct maintenance_config config = make_config(4U, 4U, 2U, puts_mix);
    const struct expected_outcome expected = {
        8U,
        MAINTENANCE_FAULT_CLEAN_CUT,
        2U,
        WL_OPERATION_PUT,
        "recovery_not_writable",
        "store could not write, read back and remove the probe key"};

    probe_status = KV_STATUS_NO_SPACE;
    expect_defect_cut(DEFECT_PROBE_KEY_REFUSED_BY_A_LIMITED_STORE, &config, &expected);
}

/* The filling stream of seed 3 over 4 keys, on a store whose declared limit is 2 keys, refuses the
 * probe key with NO_SPACE while 2 keys are live, and no workload put is refused. The cut at
 * operation 11 leaves those 2 keys and interrupts the put of step 3, so the declared limit alone
 * excuses the refusal. */
static void test_a_probe_refused_at_the_declared_key_limit_is_excused_without_a_refused_put(void)
{
    const struct maintenance_config config = make_config(3U, 4U, 7U, filling_mix);
    const struct expected_outcome expected = {
        11U, MAINTENANCE_FAULT_CLEAN_CUT, 3U, WL_OPERATION_PUT, NULL, PASS_DETAILS};

    expect_declared_limit_cut(2U, DEFECT_PROBE_REFUSED_FROM_LIVE_COUNT, 2U, &config, &expected);
}

/* The same store refuses the probe key while 1 key is live, below its declared limit of 2 keys: a
 * refusal that the limit does not explain is a violation. The cut at operation 8 leaves the one key
 * of step 1 and interrupts the put of step 2. */
static void test_a_probe_refused_below_the_declared_key_limit_is_a_violation(void)
{
    const struct maintenance_config config = make_config(3U, 4U, 7U, filling_mix);
    const struct expected_outcome expected = {
        8U,
        MAINTENANCE_FAULT_CLEAN_CUT,
        2U,
        WL_OPERATION_PUT,
        "recovery_not_writable",
        "store could not write, read back and remove the probe key"};

    expect_declared_limit_cut(2U, DEFECT_PROBE_REFUSED_FROM_LIVE_COUNT, 1U, &config, &expected);
}

/* Runs a clean cut at `expected->cut` of `config` on a store that refuses a deletion of a key it
 * holds once `refused_from_live` workload keys are live, and whose probe key is refused with
 * NO_SPACE once `refusal_live_count` workload keys are live. Expects `refusals` deletions refused
 * by the uncut measure and by the run up to the cut, and the outcome `expected`. */
static void expect_refused_delete_cut(size_t refused_from_live, size_t refusal_live_count,
                                      const struct maintenance_config *config,
                                      const struct expected_outcome *expected, uint64_t refusals)
{
    struct maintenance_sample_outcome outcome;

    test_defect = DEFECT_PROBE_REFUSED_FROM_LIVE_COUNT;
    probe_refusal_live_count = refusal_live_count;
    refuse_removes_from_live = refused_from_live;
    refused_removes = 0U;
    run_cut(&wrapped_target, config, expected->cut, 0U, &outcome);
    refuse_removes_from_live = 0U;
    probe_refusal_live_count = 0U;
    test_defect = DEFECT_NONE;
    TEST_ASSERT_EQUAL_UINT64(refusals, refused_removes);
    expect_outcome(&outcome, expected);
    maintenance_sample_outcome_destroy(&outcome);
}

/* In the stream of seed 3 over 4 keys, 8 operations of puts and deletes, a store that refuses a
 * deletion of a held key while 2 keys are live refuses 3 deletions in the uncut measure. Operation
 * 3 is one of them: it takes no flash operation, so the cuts at operations 10 and 11 both interrupt
 * operation 4, a put, with the 2 keys of operation 3 live. The probe is refused at 1 live key or
 * more, so the recovered store is full at the threshold of 2 that the refused deletion sets, and
 * its refusal is excused. The run to either cut refuses 4 deletions: the 3 of the measure and
 * operation 3. */
static void test_a_refused_delete_at_the_threshold_excuses_the_probe_of_its_full_store(void)
{
    const struct maintenance_config config = make_config(3U, 4U, 8U, delete_mix);
    const struct expected_outcome cut_10 = {
        10U, MAINTENANCE_FAULT_CLEAN_CUT, 4U, WL_OPERATION_PUT, NULL, PASS_DETAILS};
    const struct expected_outcome cut_11 = {
        11U, MAINTENANCE_FAULT_CLEAN_CUT, 4U, WL_OPERATION_PUT, NULL, PASS_DETAILS};

    expect_refused_delete_cut(2U, 1U, &config, &cut_10, 4U);
    expect_refused_delete_cut(2U, 1U, &config, &cut_11, 4U);
}

/* The same stream and store one key below the threshold: the cuts at operations 8 and 9 interrupt
 * operation 2, a put, with 1 key live. That key count is below the threshold of 2, so the refused
 * probe is a violation. No deletion is refused before operation 2, so each run refuses the 3
 * deletions of the uncut measure only. */
static void test_a_probe_one_key_below_a_refused_deletes_threshold_is_a_violation(void)
{
    const struct maintenance_config config = make_config(3U, 4U, 8U, delete_mix);
    const struct expected_outcome cut_8 = {
        8U,
        MAINTENANCE_FAULT_CLEAN_CUT,
        2U,
        WL_OPERATION_PUT,
        "recovery_not_writable",
        "store could not write, read back and remove the probe key"};
    const struct expected_outcome cut_9 = {
        9U,
        MAINTENANCE_FAULT_CLEAN_CUT,
        2U,
        WL_OPERATION_PUT,
        "recovery_not_writable",
        "store could not write, read back and remove the probe key"};

    expect_refused_delete_cut(2U, 1U, &config, &cut_8, 3U);
    expect_refused_delete_cut(2U, 1U, &config, &cut_9, 3U);
}

/* A second mount that fails after the first one succeeded is a divergence. */
static void test_a_second_mount_that_fails_is_a_divergence(void)
{
    const struct maintenance_config config = small_config();
    const struct expected_outcome expected = {
        8U,
        MAINTENANCE_FAULT_CLEAN_CUT,
        9U,
        WL_OPERATION_TRANSACTION_COMMIT,
        "mount_divergence",
        "second cold mount failed after the first one succeeded"};

    expect_defect_cut(DEFECT_SECOND_MOUNT_FAILS, &config, &expected);
}

/* The restart writes key 3, the probe key, which the workload never writes: the probe finds a
 * value that nobody wrote. */
static void test_a_probe_key_that_holds_a_value_after_recovery_is_a_ghost_value(void)
{
    const struct maintenance_config config = small_config();
    const struct expected_outcome expected = {8U,
                                              MAINTENANCE_FAULT_CLEAN_CUT,
                                              9U,
                                              WL_OPERATION_TRANSACTION_COMMIT,
                                              "ghost_value",
                                              "never-written probe key has a value after recovery"};

    expect_defect_cut(DEFECT_MOUNT_ADDS_THE_PROBE_KEY, &config, &expected);
}

/* A store whose reads fail after the restart cannot be compared with the oracle: the failed read is
 * the rule store_error_during_check. */
static void test_a_store_whose_reads_fail_after_the_cut_is_a_store_error_during_the_check(void)
{
    const struct maintenance_config config = small_config();
    const struct expected_outcome expected = {8U,
                                              MAINTENANCE_FAULT_CLEAN_CUT,
                                              9U,
                                              WL_OPERATION_TRANSACTION_COMMIT,
                                              "store_error_during_check",
                                              "oracle could not compare the recovered state"};

    expect_defect_cut(DEFECT_GET_FAILS_AFTER_MOUNT, &config, &expected);
}

/* A store that has no remove function after the restart cannot run the write probe: the oracle
 * refuses the call, a check that did not run, and the record names oracle_check_not_run. The state
 * check, the copy of the first mount and the comparison of the two mounts read only. */
static void test_a_write_probe_that_cannot_run_is_a_check_that_was_not_run(void)
{
    const struct maintenance_config config = small_config();
    const struct expected_outcome expected = {8U,
                                              MAINTENANCE_FAULT_CLEAN_CUT,
                                              9U,
                                              WL_OPERATION_TRANSACTION_COMMIT,
                                              "oracle_check_not_run",
                                              "oracle could not run the write probe"};

    expect_defect_cut(DEFECT_STORE_HAS_NO_REMOVE_AFTER_MOUNT, &config, &expected);
}

/* The store serves 3 reads in each check of the cut at operation 8 of the small stream, one for
 * each of its 3 keys: reads 1 to 3 are the state check, 4 to 6 the copy of the first mount's
 * values, 7 to 9 the comparison of the two mounts, and read 10 is the first read of the write
 * probe. A read that fails from read 1, 4, 7 or 10 on fails the check that serves it. */
static void test_a_read_that_fails_in_a_later_check_is_a_store_error_during_that_check(void)
{
    const struct maintenance_config config = small_config();
    struct expected_outcome expected = {8U,
                                        MAINTENANCE_FAULT_CLEAN_CUT,
                                        9U,
                                        WL_OPERATION_TRANSACTION_COMMIT,
                                        "store_error_during_check",
                                        "oracle could not copy the value of the first mount"};

    failing_read = 4U;
    expect_defect_cut(DEFECT_GET_FAILS_AFTER_MOUNT, &config, &expected);
    failing_read = 7U;
    expected.details = "oracle could not compare the two mounts";
    expect_defect_cut(DEFECT_GET_FAILS_AFTER_MOUNT, &config, &expected);
    failing_read = 10U;
    expected.details = "oracle could not run the write probe";
    expect_defect_cut(DEFECT_GET_FAILS_AFTER_MOUNT, &config, &expected);
    failing_read = 1U;
}

/* In the stream of seed 3 over 4 keys, 7 operations of a mix of gets and puts, a store limited to
 * two keys refuses the put of key 2 in step 4, with two keys live. A cut at operation 11, the last
 * of the put of step 3, leaves a store with those two keys, and its refusal of the probe key is
 * that of a full store, not a violation. */
static void test_a_full_store_may_refuse_the_probe_key(void)
{
    const struct maintenance_config config = make_config(3U, 4U, 7U, filling_mix);
    const struct expected_outcome expected = {
        11U, MAINTENANCE_FAULT_CLEAN_CUT, 3U, WL_OPERATION_PUT, NULL, PASS_DETAILS};

    expect_defect_cut(DEFECT_STORE_FULL_AT_TWO_KEYS, &config, &expected);
}

/* A put that the library refuses after it wrote its value: the library answers NO_SPACE, the model
 * leaves the key out, and a power loss that lets the write complete leaves a key that nobody
 * committed. In the stream of seed 4 over 4 keys, 4 operations of puts, the puts are key 0
 * (operations 1 to 7), key 2 (8 and 9), key 1, which a store limited to two keys refuses after it
 * wrote it (10 and 11), and key 2 again (12 and 13). */
static void test_a_refused_put_that_wrote_its_value_leaves_a_ghost_value(void)
{
    const struct maintenance_config config = make_config(4U, 4U, 4U, puts_mix);
    const struct expected_outcome expected = {
        11U,
        MAINTENANCE_FAULT_CLEAN_CUT,
        3U,
        WL_OPERATION_PUT,
        "ghost_value",
        "recovered state differs from the state before the interrupted operation"};
    struct maintenance_sample_outcome outcome;

    test_defect = DEFECT_REFUSED_PUT_WRITES_ITS_VALUE;
    run_completed_cut(&wrapped_target, &config, expected.cut, &outcome);
    test_defect = DEFECT_NONE;
    expect_outcome(&outcome, &expected);
    maintenance_sample_outcome_destroy(&outcome);
}

#define SMALL_RECORD_PREFIX                                                                        \
    "{\"schema_version\":1,\"record_type\":\"maintenance_result\",\"library\":\"flashkv\","        \
    "\"sector_size_bytes\":4096,\"sector_count\":16,\"read_unit_bytes\":1,"                        \
    "\"program_unit_bytes\":1,"                                                                    \
    "\"workload_seed\":39,\"key_count\":3,\"operation_count\":14,"                                 \
    "\"weights\":{\"get\":2,\"put\":3,\"delete\":1,\"restart\":0,\"collect\":0,"                   \
    "\"snapshot_check\":2,\"transaction_begin\":3,\"transaction_commit\":3,"                       \
    "\"transaction_abort\":1},"                                                                    \
    "\"executed_count\":{\"get\":1,\"put\":5,\"delete\":2,\"restart\":0,\"collect\":0,"            \
    "\"snapshot_check\":2,\"transaction_begin\":2,\"transaction_commit\":1,"                       \
    "\"transaction_abort\":1},"                                                                    \
    "\"skipped_count\":{\"get\":0,\"put\":0,\"delete\":0,\"restart\":0,\"collect\":0,"             \
    "\"snapshot_check\":0,\"transaction_begin\":0,\"transaction_commit\":0,"                       \
    "\"transaction_abort\":0},"                                                                    \
    "\"refused_put_count\":0,\"refused_commit_count\":0,"

#define SMALL_RECORD_SUFFIX                                                                        \
    ",\"violation_rule\":null,\"violation_operation\":null,\"details\":\"" PASS_DETAILS "\"}\n"

/* The campaign of four samples on the small stream, whose flash operations after formatting number
 * 9. Sample i draws from the driver seeded with 39 plus i times 2^32, which gives the choices 7, 0
 * and 0 for sample 0 (cut 8, the operations record of the commit of step 9, a clean cut that does
 * not start the operation), 8, 1 and a tear for sample 1, 6, 1 and a tear for sample 2, and 5, 1
 * and a tear for sample 3. All four records are compared whole; each carries the counts of the
 * uninterrupted run. The tears follow the rule of the torn program in docs/fault-model.md:
 * - Sample 1, cut 9, tears the commit marker of the commit of step 9, operation 9, a program of 16
 *   bytes. After the cut and the tear its choices are 8, the program units that complete, then 0, 1
 *   and 2, the old, programmed and unstable states of the three eligible transitions of the
 *   interrupted unit, then 1, the fresh draw of the one read of the unstable bit.
 * - Sample 2, cut 7, tears the commit marker of the put of step 3, interrupted operation 3. After
 * the cut and the tear its choices are 1, the unit that completes (byte 0 of the COMMIT, the type
 * 0x03), then 0, 0, 2, 1, 1, 0, 0 and 2 for the eight transitions of the interrupted unit (byte 1,
 * the key length 0x00, which clears eight bits), then 0 and 0, the draws of the reads of its two
 * unstable bits.
 * - Sample 3, cut 6, tears the operations record of the put of step 3, operation 6, at address 32.
 *   The record is 36 bytes: a 12-byte header and a payload of 24. After the cut and the tear its
 *   choices are 2, the two units that complete (byte 0, the type 0x05, and byte 1, the key length
 *   0), then 2, 2, 2, 0, 0 and 1, the states of the six eligible transitions of the interrupted
 * unit (byte 2, the low byte of the payload length 24 = 0x18 = 0b00011000, which clears six bits of
 *   0xFF: three unstable, two old and one programmed), then 1, 0 and 1, the draws of the one read
 * of its three unstable bits. */
static void test_the_campaign_writes_one_record_for_each_sample(void)
{
    const struct maintenance_config config = small_config();
    struct maintenance_sampling_summary summary;
    FILE *stream = tmpfile();
    char lines[5][2048] = {{0}};

    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL(
        MAINTENANCE_STATUS_OK,
        maintenance_run_sampling(flashkv_scan_target(), &config, 4U, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(4U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(9U, summary.flash_operation_count);
    TEST_ASSERT_NULL(summary.run.violation.rule);
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    for (size_t index = 0U; index < 4U; ++index) {
        TEST_ASSERT_NOT_NULL(fgets(lines[index], sizeof(lines[index]), stream));
    }
    TEST_ASSERT_NULL(fgets(lines[4], sizeof(lines[4]), stream));
    TEST_ASSERT_EQUAL_STRING(
        SMALL_RECORD_PREFIX
        "\"fault_model\":\"clean_cut\",\"cut_operation_index\":8,"
        "\"interrupted_operation\":9,\"choice_sequence\":[7,0,0]" SMALL_RECORD_SUFFIX,
        lines[0]);
    TEST_ASSERT_EQUAL_STRING(
        SMALL_RECORD_PREFIX
        "\"fault_model\":\"torn_program\",\"cut_operation_index\":9,"
        "\"interrupted_operation\":9,\"choice_sequence\":[8,1,8,0,1,2,1]" SMALL_RECORD_SUFFIX,
        lines[1]);
    TEST_ASSERT_EQUAL_STRING(SMALL_RECORD_PREFIX
                             "\"fault_model\":\"torn_program\",\"cut_operation_index\":7,"
                             "\"interrupted_operation\":3,\"choice_sequence\":[6,1,1,0,0,2,1,1,0,0,"
                             "2,0,0]" SMALL_RECORD_SUFFIX,
                             lines[2]);
    TEST_ASSERT_EQUAL_STRING(SMALL_RECORD_PREFIX
                             "\"fault_model\":\"torn_program\",\"cut_operation_index\":6,"
                             "\"interrupted_operation\":3,\"choice_sequence\":[5,1,2,2,2,2,0,0,1,1,"
                             "0,1]" SMALL_RECORD_SUFFIX,
                             lines[3]);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static uint64_t count_occurrences(const char *text, const char *needle)
{
    uint64_t count = 0U;

    for (const char *at = strstr(text, needle); at != NULL;
         at = strstr(at + strlen(needle), needle)) {
        ++count;
    }
    return count;
}

/* The summary counts the records that name a violated rule. The commit of the small stream applies
 * its operations one at a time, so a sample that cuts it between two of them names one: with the
 * defect the commit is flash operations 8 to 13 (the put of key 1 is 8 and 9, the put of key 2 is
 * 10 and 11, the delete of key 1 is 12 and 13), and the recovered state is partial when the cut
 * leaves operations 9 to 12 complete or tears one of operations 10 to 13. Of the 24 samples, 10
 * do that: the clean cuts before operation 10 (sample 22) and before operation 11 (samples 5, 12
 * and 15), the clean cuts after operation 9 (sample 19) and after operation 12 (samples 7 and 11),
 * and the tears of operations 11, 12 and 13 (samples 3, 8 and 20). The other 14 cut before the
 * first put of the commit has completed, or stay clear of the commit. */
static void test_the_summary_counts_the_records_that_name_a_rule(void)
{
    static char text[1U << 20];
    const struct maintenance_config config = small_config();
    struct maintenance_sampling_summary summary;
    FILE *stream = tmpfile();

    TEST_ASSERT_NOT_NULL(stream);
    test_defect = DEFECT_COMMIT_APPLIES_ONE_BY_ONE;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run_sampling(&wrapped_target, &config, 24U, stream, &summary));
    test_defect = DEFECT_NONE;
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    const size_t read_count = fread(text, 1U, sizeof(text) - 1U, stream);

    if (read_count == 0U || feof(stream) == 0) {
        TEST_FAIL_MESSAGE("the records do not fit the buffer");
    }
    const uint64_t lines = count_occurrences(text, "\n");
    const uint64_t named = lines - count_occurrences(text, "\"violation_rule\":null");

    TEST_ASSERT_EQUAL_UINT64(24U, lines);
    TEST_ASSERT_EQUAL_UINT64(24U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(10U, named);
    TEST_ASSERT_EQUAL_UINT64(10U, summary.violation_count);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* Sample 1 draws from the driver seeded with 39 plus 2^32: cut 9, the commit marker of the commit
 * of step 9 (operation 9, a program of 16 bytes), then a tear (choice 1), whose choices after the
 * cut and the tear are 8 program units that complete, the states 0, 1 and 2 of three eligible
 * transitions, and 1 for the read of the one unstable bit: 7 choices in all. The choices that it
 * records, replayed, give the same outcome. */
static void test_a_sample_replays_from_its_recorded_choices(void)
{
    static const uint32_t recorded_choices[] = {8U, 1U, 8U, 0U, 1U, 2U, 1U};
    const struct maintenance_config config = small_config();
    struct maintenance_sample_outcome first;
    struct maintenance_sample_outcome second;
    struct choice_driver *random = NULL;
    struct choice_driver *replay = NULL;

    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_random(39U + (UINT64_C(1) << 32), &random));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run_sample(flashkv_scan_target(), &config, random, &first));
    TEST_ASSERT_EQUAL_UINT64(9U, first.cut_operation_index);
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_FAULT_TORN_PROGRAM, first.fault_model);
    TEST_ASSERT_EQUAL_UINT64(9U, first.interrupted_operation);
    TEST_ASSERT_NULL(first.rule);
    TEST_ASSERT_NOT_NULL(first.choices);
    TEST_ASSERT_EQUAL_size_t(7U, first.choice_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(recorded_choices, first.choices, 7U);
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK,
                      choice_create_replay(first.choices, first.choice_count, &replay));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run_sample(flashkv_scan_target(), &config, replay, &second));
    TEST_ASSERT_EQUAL_UINT64(first.cut_operation_index, second.cut_operation_index);
    TEST_ASSERT_EQUAL_INT(first.fault_model, second.fault_model);
    TEST_ASSERT_EQUAL_UINT64(first.interrupted_operation, second.interrupted_operation);
    TEST_ASSERT_EQUAL_size_t(first.choice_count, second.choice_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(first.choices, second.choices, first.choice_count);
    TEST_ASSERT_NULL(second.rule);
    choice_driver_destroy(replay);
    choice_driver_destroy(random);
    maintenance_sample_outcome_destroy(&second);
    maintenance_sample_outcome_destroy(&first);
}

/* A put that the library drops makes the uninterrupted run violate a rule at operation 3, the put
 * of key 0 that follows a get and a snapshot check, and the campaign stops before any sample. It
 * writes the one record of the uninterrupted run, with the counts of the 3 operations that ran (the
 * get and the put executed, and the snapshot check skipped because the wrapped library has no
 * maintenance table), the rule, the operation whose check failed and the details of the put check;
 * no flash operation was counted. */
static void test_a_violation_of_the_uninterrupted_run_stops_the_campaign(void)
{
    const struct maintenance_config config = small_config();
    struct maintenance_sampling_summary summary;
    char line[2048] = {0};
    FILE *stream = tmpfile();

    TEST_ASSERT_NOT_NULL(stream);
    test_defect = DEFECT_PUT_DROPPED;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run_sampling(&wrapped_target, &config, 3U, stream, &summary));
    test_defect = DEFECT_NONE;
    TEST_ASSERT_EQUAL_STRING("confirmed_write_missing", summary.run.violation.rule);
    TEST_ASSERT_EQUAL_UINT64(3U, summary.run.violation.operation);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.flash_operation_count);
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_NOT_NULL(fgets(line, sizeof(line), stream));
    TEST_ASSERT_EQUAL_STRING(
        "{\"schema_version\":1,\"record_type\":\"maintenance_result\",\"library\":\"flashkv-"
        "wrapped\","
        "\"sector_size_bytes\":4096,\"sector_count\":16,\"read_unit_bytes\":1,"
        "\"program_unit_bytes\":1,"
        "\"workload_seed\":39,\"key_count\":3,\"operation_count\":14,"
        "\"weights\":{\"get\":2,\"put\":3,\"delete\":1,\"restart\":0,\"collect\":0,"
        "\"snapshot_check\":2,\"transaction_begin\":3,\"transaction_commit\":3,"
        "\"transaction_abort\":1},"
        "\"executed_count\":{\"get\":1,\"put\":1,\"delete\":0,\"restart\":0,\"collect\":0,"
        "\"snapshot_check\":0,\"transaction_begin\":0,\"transaction_commit\":0,"
        "\"transaction_abort\":0},"
        "\"skipped_count\":{\"get\":0,\"put\":0,\"delete\":0,\"restart\":0,\"collect\":0,"
        "\"snapshot_check\":1,\"transaction_begin\":0,\"transaction_commit\":0,"
        "\"transaction_abort\":0},"
        "\"refused_put_count\":0,\"refused_commit_count\":0,"
        "\"fault_model\":\"none\",\"cut_operation_index\":null,"
        "\"interrupted_operation\":null,\"choice_sequence\":[],"
        "\"violation_rule\":\"confirmed_write_missing\",\"violation_operation\":3,"
        "\"details\":\"the state after a put differs from the model\"}\n",
        line);
    TEST_ASSERT_NULL(fgets(line, sizeof(line), stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A library that refuses a put after it wrote the value makes a later read of that key contradict
 * the model in the workload without checks, so the sample is refused before any cut is drawn. In
 * the stream of the full-store test the get of step 5 reads the key of the refused put of step 4.
 */
static void test_a_workload_whose_reads_contradict_the_model_is_refused(void)
{
    const struct maintenance_config config = make_config(3U, 4U, 7U, filling_mix);
    struct maintenance_sample_outcome outcome;
    struct choice_driver *choices = NULL;
    static const uint32_t cut[] = {0U};

    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_prefix(cut, 1U, &choices));
    test_defect = DEFECT_REFUSED_PUT_WRITES_ITS_VALUE;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_DEVICE_ERROR,
                      maintenance_run_sample(&wrapped_target, &config, choices, &outcome));
    test_defect = DEFECT_NONE;
    choice_driver_destroy(choices);
}

/* Every refusal of the campaign: NULL arguments, a zero operation count, a zero sample count and a
 * geometry that flashkv does not support. Nothing is written. */
static void test_invalid_campaign_arguments_are_refused(void)
{
    const struct maintenance_config config = small_config();
    struct maintenance_config invalid = config;
    struct maintenance_sampling_summary summary;
    FILE *stream = tmpfile();

    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run_sampling(NULL, &config, 1U, stream, &summary));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run_sampling(flashkv_scan_target(), NULL, 1U, stream, &summary));
    TEST_ASSERT_EQUAL(
        MAINTENANCE_STATUS_INVALID_ARGUMENT,
        maintenance_run_sampling(flashkv_scan_target(), &config, 0U, stream, &summary));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run_sampling(flashkv_scan_target(), &config, 1U, NULL, &summary));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run_sampling(flashkv_scan_target(), &config, 1U, stream, NULL));
    invalid.operation_count = 0U;
    TEST_ASSERT_EQUAL(
        MAINTENANCE_STATUS_INVALID_ARGUMENT,
        maintenance_run_sampling(flashkv_scan_target(), &invalid, 1U, stream, &summary));
    invalid = config;
    invalid.geometry.read_unit_bytes = 16U;
    TEST_ASSERT_EQUAL(
        MAINTENANCE_STATUS_INVALID_ARGUMENT,
        maintenance_run_sampling(flashkv_scan_target(), &invalid, 1U, stream, &summary));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0L, ftell(stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* Every refusal of one sample: choices that name no cut (none, one past the last, and a cut and a
 * fault choice with no choice left for the phase of the clean cut), NULL arguments, a zero
 * operation count and a geometry that flashkv does not support. */
static void test_choices_that_name_no_cut_and_missing_sample_arguments_are_refused(void)
{
    const struct maintenance_config config = small_config();
    struct maintenance_config invalid = config;
    struct maintenance_sample_outcome outcome;
    struct choice_driver *empty = NULL;
    struct choice_driver *out_of_range = NULL;
    struct choice_driver *no_phase = NULL;
    static const uint32_t past_the_last_cut[] = {11U};
    static const uint32_t cut_without_phase[] = {0U, 0U};

    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(NULL, 0U, &empty));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run_sample(flashkv_scan_target(), &config, empty, &outcome));
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(past_the_last_cut, 1U, &out_of_range));
    TEST_ASSERT_EQUAL(
        MAINTENANCE_STATUS_INVALID_ARGUMENT,
        maintenance_run_sample(flashkv_scan_target(), &config, out_of_range, &outcome));
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(cut_without_phase, 2U, &no_phase));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run_sample(flashkv_scan_target(), &config, no_phase, &outcome));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run_sample(flashkv_scan_target(), &config, NULL, &outcome));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run_sample(flashkv_scan_target(), &config, empty, NULL));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run_sample(NULL, &config, empty, &outcome));
    invalid.operation_count = 0U;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run_sample(flashkv_scan_target(), &invalid, empty, &outcome));
    invalid.operation_count = config.operation_count;
    invalid.geometry.read_unit_bytes = 16U;
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_run_sample(flashkv_scan_target(), &invalid, empty, &outcome));
    choice_driver_destroy(no_phase);
    choice_driver_destroy(out_of_range);
    choice_driver_destroy(empty);
}

/* Replays `choices` on the small stream with the flashkv target and asserts that exactly one
 * record is written, equal to `expected`. */
static void expect_replayed_record(const uint32_t *choices, size_t choice_count,
                                   const char *expected)
{
    const struct maintenance_config config = small_config();
    char line[2048] = {0};
    char extra[2048] = {0};
    FILE *stream = tmpfile();

    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL(
        MAINTENANCE_STATUS_OK,
        maintenance_replay_record(flashkv_scan_target(), &config, choices, choice_count, stream));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_NOT_NULL(fgets(line, sizeof(line), stream));
    TEST_ASSERT_NULL(fgets(extra, sizeof(extra), stream));
    TEST_ASSERT_EQUAL_STRING(expected, line);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* The replays below write records of the small stream from their choices. The choices 1, 0, 0 cut
 * at flash operation 2 after the format, a clean cut that starts no operation. The choices 6, 1, 8,
 * 0, 1, 2, 1 and 6, 1, 1, 0, 0, 2, 1, 1, 0, 0, 2, 0, 0 cut at operation 7, the COMMIT of the put of
 * step 3: after the format, the first put writes its erase, header, COMMIT of the empty snapshot,
 * anchor, read-back, 36-byte operations record and COMMIT as operations 1 to 7, so operation k
 * after the format is operation 32 + k of the device. The second list is sample 2 of
 * test_the_campaign_writes_one_record_for_each_sample. A replay writes each record byte for byte,
 * with the counts of the uninterrupted run. */
static void test_a_replay_writes_the_record_of_a_clean_cut_sample_whole(void)
{
    static const uint32_t choices[] = {1U, 0U, 0U};

    expect_replayed_record(
        choices, 3U,
        SMALL_RECORD_PREFIX
        "\"fault_model\":\"clean_cut\",\"cut_operation_index\":2,"
        "\"interrupted_operation\":3,\"choice_sequence\":[1,0,0]" SMALL_RECORD_SUFFIX);
}

static void test_a_replay_writes_the_record_of_a_torn_program_sample_whole(void)
{
    static const uint32_t choices[] = {6U, 1U, 8U, 0U, 1U, 2U, 1U};

    expect_replayed_record(
        choices, 7U,
        SMALL_RECORD_PREFIX
        "\"fault_model\":\"torn_program\",\"cut_operation_index\":7,"
        "\"interrupted_operation\":3,\"choice_sequence\":[6,1,8,0,1,2,1]" SMALL_RECORD_SUFFIX);
}

static void test_a_replay_writes_the_record_of_a_torn_commit_sample_whole(void)
{
    static const uint32_t choices[] = {6U, 1U, 1U, 0U, 0U, 2U, 1U, 1U, 0U, 0U, 2U, 0U, 0U};

    expect_replayed_record(choices, 13U,
                           SMALL_RECORD_PREFIX
                           "\"fault_model\":\"torn_program\",\"cut_operation_index\":7,"
                           "\"interrupted_operation\":3,\"choice_sequence\":[6,1,1,0,0,2,1,1,0,"
                           "0,2,0,0]" SMALL_RECORD_SUFFIX);
}

/* Asserts that a replay refused with INVALID_ARGUMENT and wrote no byte. */
static void expect_replay_refused(const struct scan_target *target,
                                  const struct maintenance_config *config, const uint32_t *choices,
                                  size_t choice_count, FILE *stream)
{
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                      maintenance_replay_record(target, config, choices, choice_count, stream));
    if (stream != NULL) {
        TEST_ASSERT_EQUAL_INT(0, fflush(stream));
        TEST_ASSERT_EQUAL_INT64(0, ftell(stream));
    }
}

/* Every refusal of a replay: NULL arguments, choices that are missing or exhausted, a cut draw of
 * 11 where the workload has the 11 flash operations 1 to 11 (the draw is from 0 to 10), and a
 * workload whose uninterrupted run violates a rule, which has no sample. Nothing is written. */
static void test_a_replay_refuses_what_has_no_sample_and_writes_nothing(void)
{
    static const uint32_t choices[] = {1U, 0U, 0U};
    static const uint32_t no_cut[] = {11U};
    const struct maintenance_config config = small_config();
    FILE *stream = tmpfile();

    TEST_ASSERT_NOT_NULL(stream);
    expect_replay_refused(NULL, &config, choices, 3U, stream);
    expect_replay_refused(flashkv_scan_target(), NULL, choices, 3U, stream);
    expect_replay_refused(flashkv_scan_target(), &config, choices, 3U, NULL);
    expect_replay_refused(flashkv_scan_target(), &config, NULL, 3U, stream);
    expect_replay_refused(flashkv_scan_target(), &config, no_cut, 1U, stream);
    expect_replay_refused(flashkv_scan_target(), &config, NULL, 0U, stream);
    test_defect = DEFECT_PUT_DROPPED;
    expect_replay_refused(&wrapped_target, &config, choices, 3U, stream);
    test_defect = DEFECT_NONE;
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A campaign over flashkv with a preload of 40 keys. The engine holds 32 keys, so the uncut run
 * refuses exactly the preload's last 8 puts, and a sample whose recovered store holds the 32 keys
 * refuses its probe with NO_SPACE. That refusal is excused by the full-store threshold, so no
 * sample reports a violation. */
static void test_a_preloaded_flashkv_campaign_excuses_the_probes_of_its_full_store(void)
{
    static const struct wl_mix gets_only = {{1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}};
    struct maintenance_config config = make_config(UINT64_C(0x4D2A7C91), 48U, 1U, gets_only);
    struct maintenance_sampling_summary summary;
    FILE *stream = tmpfile();

    TEST_ASSERT_NOT_NULL(stream);
    config.preload_key_count = 40U;
    TEST_ASSERT_EQUAL(
        MAINTENANCE_STATUS_OK,
        maintenance_run_sampling(flashkv_scan_target(), &config, 64U, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(8U, summary.run.refused_put_count);
    TEST_ASSERT_EQUAL_UINT64(64U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A preload of two puts numbers its operations before the workload. On flashkv, with a clean cut at
 * each flash operation of this configuration, operations 1 to 7 belong to the first preload put, 8
 * and 9 to the second and 10 and 11 to the workload put. Cut 9 therefore interrupts operation 2,
 * the last preload put, and cut 10 interrupts operation 3, the first workload operation. */
static void test_a_preloaded_sample_numbers_its_preload_puts_before_the_workload(void)
{
    struct maintenance_config config = make_config(39U, 2U, 1U, puts_mix);
    const struct expected_outcome last_preload_flash_operation = {
        9U, MAINTENANCE_FAULT_CLEAN_CUT, 2U, WL_OPERATION_PUT, NULL, PASS_DETAILS};
    const struct expected_outcome first_workload_flash_operation = {
        10U, MAINTENANCE_FAULT_CLEAN_CUT, 3U, WL_OPERATION_PUT, NULL, PASS_DETAILS};
    struct maintenance_sample_outcome outcome;

    config.preload_key_count = 2U;
    run_cut(flashkv_scan_target(), &config, last_preload_flash_operation.cut, 0U, &outcome);
    expect_outcome(&outcome, &last_preload_flash_operation);
    maintenance_sample_outcome_destroy(&outcome);
    run_cut(flashkv_scan_target(), &config, first_workload_flash_operation.cut, 0U, &outcome);
    expect_outcome(&outcome, &first_workload_flash_operation);
    maintenance_sample_outcome_destroy(&outcome);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_every_cut_of_the_small_stream_recovers_a_complete_state);
    RUN_TEST(test_a_torn_erase_tears_the_sector_that_the_flash_operation_erases);
    RUN_TEST(test_a_recovered_store_that_lost_a_committed_key_is_a_missing_write);
    RUN_TEST(test_a_sample_numbers_the_flash_operations_of_the_workload_alone);
    RUN_TEST(test_a_cut_that_lets_a_delete_complete_recovers_the_state_after_it);
    RUN_TEST(test_every_cut_of_a_stream_of_puts_and_deletes_recovers_a_complete_state);
    RUN_TEST(test_a_cut_in_a_restart_or_before_the_commit_marker_leaves_the_committed_state);
    RUN_TEST(test_a_commit_that_applies_one_operation_at_a_time_is_partial_after_the_first);
    RUN_TEST(test_a_refused_commit_that_applied_its_operations_violates_the_abort_rule);
    RUN_TEST(test_an_abort_that_applies_its_operations_violates_its_rule);
    RUN_TEST(test_a_transaction_put_that_is_visible_violates_the_abort_rule);
    RUN_TEST(test_a_collection_that_rewrites_a_key_is_partial_between_the_removal_and_the_write);
    RUN_TEST(test_a_put_that_removes_before_it_writes_is_partial_between_the_two);
    RUN_TEST(test_a_library_that_does_not_mount_after_the_cut_is_reported);
    RUN_TEST(test_a_second_mount_that_differs_from_the_first_is_a_divergence);
    RUN_TEST(test_a_store_that_cannot_write_the_probe_key_is_not_writable);
    RUN_TEST(test_a_probe_refusal_excuses_only_a_full_store_that_answers_no_space);
    RUN_TEST(test_a_probe_refusal_is_a_violation_when_the_library_never_refused_a_key);
    RUN_TEST(test_a_second_mount_that_fails_is_a_divergence);
    RUN_TEST(test_a_probe_key_that_holds_a_value_after_recovery_is_a_ghost_value);
    RUN_TEST(test_a_store_whose_reads_fail_after_the_cut_is_a_store_error_during_the_check);
    RUN_TEST(test_a_read_that_fails_in_a_later_check_is_a_store_error_during_that_check);
    RUN_TEST(test_a_write_probe_that_cannot_run_is_a_check_that_was_not_run);
    RUN_TEST(test_a_full_store_may_refuse_the_probe_key);
    RUN_TEST(test_a_probe_refused_at_the_declared_key_limit_is_excused_without_a_refused_put);
    RUN_TEST(test_a_probe_refused_below_the_declared_key_limit_is_a_violation);
    RUN_TEST(test_a_refused_delete_at_the_threshold_excuses_the_probe_of_its_full_store);
    RUN_TEST(test_a_probe_one_key_below_a_refused_deletes_threshold_is_a_violation);
    RUN_TEST(test_a_preloaded_flashkv_campaign_excuses_the_probes_of_its_full_store);
    RUN_TEST(test_a_refused_put_that_wrote_its_value_leaves_a_ghost_value);
    RUN_TEST(test_the_campaign_writes_one_record_for_each_sample);
    RUN_TEST(test_the_summary_counts_the_records_that_name_a_rule);
    RUN_TEST(test_a_sample_replays_from_its_recorded_choices);
    RUN_TEST(test_a_violation_of_the_uninterrupted_run_stops_the_campaign);
    RUN_TEST(test_a_workload_whose_reads_contradict_the_model_is_refused);
    RUN_TEST(test_invalid_campaign_arguments_are_refused);
    RUN_TEST(test_choices_that_name_no_cut_and_missing_sample_arguments_are_refused);
    RUN_TEST(test_a_replay_writes_the_record_of_a_clean_cut_sample_whole);
    RUN_TEST(test_a_replay_writes_the_record_of_a_torn_program_sample_whole);
    RUN_TEST(test_a_replay_writes_the_record_of_a_torn_commit_sample_whole);
    RUN_TEST(test_a_replay_refuses_what_has_no_sample_and_writes_nothing);
    RUN_TEST(test_a_preloaded_sample_numbers_its_preload_puts_before_the_workload);
    return UNITY_END();
}
