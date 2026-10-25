#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <unity.h>

#include "engine_fixture.h"
#include "failing_port.h"

/* One failing flash call. Each operation is failed at every flash call it makes, once. A failing
 * erase or program marks its sector failed and the write is redone in the next sector, so the
 * operation succeeds; a failing read during an open returns FLASH_ERROR and leaves the store
 * closed, with the acknowledged state on flash. A flash on which every call fails is in
 * test_failing_sectors.c. */

static const uint8_t key_k[1] = {0x6BU};
static const uint8_t key_j[1] = {0x6AU};
static const uint8_t value_old[3] = {0x6FU, 0x6CU, 0x64U};
static const uint8_t value_new[3] = {0x6EU, 0x65U, 0x77U};

/* The reads of the open of the unsealed store, which the open test derives. */
#define OPEN_READ_CALLS 691U

void setUp(void)
{
}

void tearDown(void)
{
}

/* Formats a device, stores the old value of the key and closes the store, so that the device holds
 * a sealed store. Opens the store again through `state`, which then counts from zero and fails no
 * call. */
static struct fsim_device *create_sealed_store(struct failing_port_state *state,
                                               struct fkv_store *store)
{
    struct fsim_device *device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, store);
    struct fkv_flash_port normal = {0};

    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, key_k, sizeof(key_k), value_old, sizeof(value_old)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(store));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &normal));
    const struct fkv_flash_port port = failing_port_wrap(state, &normal);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(store, &port));
    return device;
}

/* Formats a device and stores the old value of the key without closing the store, so that the
 * session is not sealed. */
static struct fsim_device *create_unsealed_store(struct fkv_store *store)
{
    struct fsim_device *device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, store);

    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, key_k, sizeof(key_k), value_old, sizeof(value_old)));
    return device;
}

/* Opens the store that `device` holds through the plain port, and checks that the key holds
 * `value`. */
static void reopen_and_expect_value(struct fsim_device *device, const uint8_t *value)
{
    struct fkv_store store;
    uint8_t actual[sizeof(value_old)] = {0U};
    size_t length = 0U;

    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(device, &store));
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_get(&store, key_k, sizeof(key_k), actual, sizeof(actual), &length));
    TEST_ASSERT_EQUAL(sizeof(actual), length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, actual, sizeof(actual));
}

/* Opens the store that `device` holds through the plain port, and checks that both puts of the
 * transaction are applied: keys k and j hold the new value. */
static void reopen_and_expect_both_puts(struct fsim_device *device)
{
    struct fkv_store store;

    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(device, &store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_new, sizeof(value_new));
    fixture_expect_value(&store, key_j, sizeof(key_j), value_new, sizeof(value_new));
}

/* A put that fails at its flash call fail_call redoes the six calls of a first write in the next
 * sector after the failed one: the snapshot and the put when the call failed before the snapshot's
 * commit, a compaction and the put when it failed after. It returns OK after fail_call + 6 calls,
 * and the store holds the new value. */
static void test_put_failing_at_any_flash_call_is_redone_in_the_next_sector(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fsim_device *device = create_sealed_store(&state, &store);

    state.calls = 0U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value_new, sizeof(value_new)));
    const size_t put_calls = state.calls;
    fsim_device_destroy(device);
    /* The put is the first write of the session, so a snapshot comes first (write protocol 3 and 4
     * of docs/disk-format.md): the erase of the new sector, then five programs, the sector header,
     * the snapshot's PUT of the key, its COMMIT, the PUT of the new value and its COMMIT. */
    TEST_ASSERT_EQUAL_UINT(8U, put_calls);

    /* The first call is the empty-state anchor of the snapshot. When it fails, the put returns
     * FLASH_ERROR, the store stays open and key k keeps its old value. */
    device = create_sealed_store(&state, &store);
    state.calls = 0U;
    state.fail_call_number = 1U;
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR,
                      fkv_put(&store, key_k, sizeof(key_k), value_new, sizeof(value_new)));
    reopen_and_expect_value(device, value_old);
    fsim_device_destroy(device);

    // The port wrapper counts the calls through a function pointer, which cppcheck does not follow.
    // cppcheck-suppress unsignedLessThanZero
    for (size_t fail_call = 2U; fail_call <= put_calls; ++fail_call) {
        device = create_sealed_store(&state, &store);
        state.calls = 0U;
        state.fail_call_number = fail_call;
        TEST_ASSERT_EQUAL(FKV_OK,
                          fkv_put(&store, key_k, sizeof(key_k), value_new, sizeof(value_new)));
        TEST_ASSERT_EQUAL_UINT(fail_call == 6U ? put_calls : fail_call + put_calls - 1U,
                               state.calls);
        fixture_expect_value(&store, key_k, sizeof(key_k), value_new, sizeof(value_new));
        reopen_and_expect_value(device, value_new);
        fsim_device_destroy(device);
    }
}

/* A transaction of two puts that fails at its flash call fail_call redoes its seven calls in the
 * next sector and applies both puts. */
static void test_commit_failing_at_any_flash_call_is_redone_and_applies_both_puts(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fsim_device *device = create_sealed_store(&state, &store);

    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(
        FKV_OK, fkv_transaction_put(&store, key_k, sizeof(key_k), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL(
        FKV_OK, fkv_transaction_put(&store, key_j, sizeof(key_j), value_new, sizeof(value_new)));
    state.calls = 0U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    const size_t commit_calls = state.calls;
    fsim_device_destroy(device);
    /* The erase, the sector header, the snapshot's PUT and COMMIT, the two PUTs and their COMMIT.
     */
    TEST_ASSERT_EQUAL_UINT(9U, commit_calls);

    // The port wrapper counts the calls through a function pointer, which cppcheck does not follow.
    // cppcheck-suppress unsignedLessThanZero
    for (size_t fail_call = 2U; fail_call <= commit_calls; ++fail_call) {
        device = create_sealed_store(&state, &store);
        TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
        TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, key_k, sizeof(key_k), value_new,
                                                      sizeof(value_new)));
        TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, key_j, sizeof(key_j), value_new,
                                                      sizeof(value_new)));
        state.calls = 0U;
        state.fail_call_number = fail_call;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
        TEST_ASSERT_EQUAL_UINT(fail_call == 6U ? commit_calls : fail_call + commit_calls - 1U,
                               state.calls);
        TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_transaction_abort(&store));
        reopen_and_expect_both_puts(device);
        fsim_device_destroy(device);
    }
}

/* A delete that fails at its flash call fail_call redoes its six calls in the next sector, and the
 * key is absent. */
static void test_delete_failing_at_any_flash_call_is_redone_and_removes_the_key(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fsim_device *device = create_sealed_store(&state, &store);

    state.calls = 0U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_delete(&store, key_k, sizeof(key_k)));
    const size_t delete_calls = state.calls;
    fsim_device_destroy(device);
    /* The erase, the sector header, the snapshot's PUT and COMMIT, the DELETE and its COMMIT. */
    TEST_ASSERT_EQUAL_UINT(8U, delete_calls);

    // The port wrapper counts the calls through a function pointer, which cppcheck does not follow.
    // cppcheck-suppress unsignedLessThanZero
    for (size_t fail_call = 2U; fail_call <= delete_calls; ++fail_call) {
        struct fkv_store reopened;
        device = create_sealed_store(&state, &store);
        state.calls = 0U;
        state.fail_call_number = fail_call;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_delete(&store, key_k, sizeof(key_k)));
        TEST_ASSERT_EQUAL_UINT(fail_call == 6U ? delete_calls : fail_call + delete_calls - 1U,
                               state.calls);
        fixture_expect_absent(&store, key_k, sizeof(key_k));
        TEST_ASSERT_EQUAL(FKV_OK, fixture_open(device, &reopened));
        fixture_expect_absent(&reopened, key_k, sizeof(key_k));
        fsim_device_destroy(device);
    }
}

/* Returns the flash calls of an open of the unsealed store: its recovery reads and its snapshot
 * writes. */
static size_t count_calls_of_open_of_unsealed_store(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store opened;
    struct fkv_flash_port normal = {0};
    struct fsim_device *device = create_unsealed_store(&store);

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &normal));
    struct fkv_flash_port port = failing_port_wrap(&state, &normal);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&opened, &port));
    fsim_device_destroy(device);
    return state.calls;
}

/* An open that fails at one of its OPEN_READ_CALLS recovery reads returns FLASH_ERROR and stays
 * closed, and the acknowledged value survives on the flash. The open makes 697 calls in all: the
 * 691 reads and the 6 writes of its snapshot. Recovery reads the 682 slots of the two anchor
 * sectors, then the 2 headers of the walk, then 7 times in sector 0: the COMMIT of the empty
 * snapshot that began the session, the PUT and its COMMIT, each as its 12-byte record header and
 * then its 4 other bytes, and the 12-byte empty slot that ends the log. That is 682 + 2 + 7 = 691
 * calls. */
static void test_open_failing_at_any_read_returns_flash_error_and_keeps_the_acknowledged_value(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    struct fkv_flash_port normal = {0};
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_UINT(OPEN_READ_CALLS + 6U, count_calls_of_open_of_unsealed_store());
    for (size_t fail_call = 1U; fail_call <= OPEN_READ_CALLS; ++fail_call) {
        device = create_unsealed_store(&store);
        TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &normal));
        struct fkv_flash_port port = failing_port_wrap(&state, &normal);
        state.fail_call_number = fail_call;
        TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_open(&reopened, &port));
        TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_close(&reopened));
        reopen_and_expect_value(device, value_old);
        fsim_device_destroy(device);
    }
}

/* A write of the open's snapshot that fails at the empty-state anchor, the first write, or at the
 * anchor of the snapshot, the last one, fails the open and closes the store. Any other write is
 * redone in the next sector: that redo makes 5 more calls, so the open ends at fail_call + 5. The
 * acknowledged value survives either way. */
static void test_open_failing_at_any_write_of_its_snapshot_keeps_the_acknowledged_value(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    struct fkv_flash_port normal = {0};
    struct fsim_device *device = NULL;
    const size_t first_write_call = OPEN_READ_CALLS + 1U;
    const size_t last_write_call = OPEN_READ_CALLS + 6U;

    for (size_t fail_call = first_write_call; fail_call <= last_write_call; ++fail_call) {
        const bool anchor_fails = fail_call == first_write_call || fail_call == last_write_call;

        device = create_unsealed_store(&store);
        TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &normal));
        struct fkv_flash_port port = failing_port_wrap(&state, &normal);
        state.fail_call_number = fail_call;
        if (anchor_fails) {
            TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_open(&reopened, &port));
            TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_close(&reopened));
        } else {
            TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&reopened, &port));
            TEST_ASSERT_EQUAL_UINT(fail_call + 5U, state.calls);
            fixture_expect_value(&reopened, key_k, sizeof(key_k), value_old, sizeof(value_old));
        }
        reopen_and_expect_value(device, value_old);
        fsim_device_destroy(device);
    }
}

/* A close whose seal fails compacts into the next sector and writes the seal there: the erase, the
 * header, the snapshot's PUT and COMMIT, and the SEAL, five calls after the failed one. The close
 * returns OK, and the acknowledged put survives it. */
static void test_close_failing_at_any_flash_call_is_redone_after_a_compaction(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fsim_device *device = create_sealed_store(&state, &store);

    state.calls = 0U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value_new, sizeof(value_new)));
    state.calls = 0U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    const size_t close_calls = state.calls;
    fsim_device_destroy(device);
    /* The SEAL record (write protocol 6). */
    TEST_ASSERT_EQUAL_UINT(1U, close_calls);

    // The port wrapper counts the calls through a function pointer, which cppcheck does not follow.
    // cppcheck-suppress unsignedLessThanZero
    for (size_t fail_call = 1U; fail_call <= close_calls; ++fail_call) {
        device = create_sealed_store(&state, &store);
        TEST_ASSERT_EQUAL(FKV_OK,
                          fkv_put(&store, key_k, sizeof(key_k), value_new, sizeof(value_new)));
        state.calls = 0U;
        state.fail_call_number = fail_call;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
        TEST_ASSERT_EQUAL_UINT(fail_call == 5U ? close_calls : fail_call + 6U, state.calls);
        TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_close(&store));
        reopen_and_expect_value(device, value_new);
        fsim_device_destroy(device);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_put_failing_at_any_flash_call_is_redone_in_the_next_sector);
    RUN_TEST(test_commit_failing_at_any_flash_call_is_redone_and_applies_both_puts);
    RUN_TEST(test_delete_failing_at_any_flash_call_is_redone_and_removes_the_key);
    RUN_TEST(test_open_failing_at_any_read_returns_flash_error_and_keeps_the_acknowledged_value);
    RUN_TEST(test_open_failing_at_any_write_of_its_snapshot_keeps_the_acknowledged_value);
    RUN_TEST(test_close_failing_at_any_flash_call_is_redone_after_a_compaction);
    return UNITY_END();
}
