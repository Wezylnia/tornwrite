#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <unity.h>

#include "engine_fixture.h"
#include "failing_port.h"

/* One failing flash call. Each operation is failed at every flash call it makes, once. A failing
 * erase or program marks its sector failed and the write is redone in the next sector, so the
 * operation succeeds; a failing read during an open, and a failing anchor of the open's snapshot,
 * return FLASH_ERROR and leave the store closed, with the acknowledged state on flash. A flash on
 * which every call fails is in test_failing_sectors.c.
 *
 * The device has 16 sectors, so the span is min(2 * 4 + 2, 14 - 1) = 10. The sealed store holds key
 * k with "abc" in sector 0, under the anchor of sequence 1, and its open writes a snapshot of key k
 * into sector 1 with sequence 1 + 10 + 1 = 12 and anchors it. A write after the open appends its
 * records to sector 1. A failed record marks sector 1 failed, and the write is redone after a
 * compaction into sector 2 with sequence 13, within the span of the open's anchor: the erase, the
 * header, the snapshot's operations record of key k and its COMMIT, the snapshot's anchor and its
 * read-back, six calls, then the records of the write again. */

static const uint8_t key_k[1] = {0x6BU};
static const uint8_t key_j[1] = {0x6AU};
static const uint8_t value_abc[3] = {0x61U, 0x62U, 0x63U};
static const uint8_t value_def[3] = {0x64U, 0x65U, 0x66U};

/* The reads of the open of the unsealed store, which the open test derives. */
#define OPEN_READ_CALLS 691U
/* The calls of the snapshot that an open or a redo writes, before any record of the write: the
 * erase, the header, the snapshot's operations record and COMMIT, its anchor and the anchor's
 * read-back. */
#define SNAPSHOT_CALLS 6U

void setUp(void)
{
}

void tearDown(void)
{
}

/* Formats a device, puts "abc" under key k and closes the store, so that the device holds a sealed
 * store. Opens the store again through `state`, which then counts from zero and fails no call. */
static struct fsim_device *create_sealed_store(struct failing_port_state *state,
                                               struct fkv_store *store)
{
    struct fsim_device *device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, store);
    struct fkv_flash_port normal = {0};

    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, key_k, sizeof(key_k), value_abc, sizeof(value_abc)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(store));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &normal));
    const struct fkv_flash_port port = failing_port_wrap(state, &normal);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(store, &port));
    return device;
}

/* Formats a device and puts "abc" under key k without closing the store, so that the session is not
 * sealed. */
static struct fsim_device *create_unsealed_store(struct fkv_store *store)
{
    struct fsim_device *device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, store);

    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, key_k, sizeof(key_k), value_abc, sizeof(value_abc)));
    return device;
}

/* Opens the store that `device` holds through the plain port, and checks that the key holds
 * `value`. */
static void reopen_and_expect_value(struct fsim_device *device, const uint8_t *value)
{
    struct fkv_store store;
    uint8_t actual[sizeof(value_abc)] = {0U};
    size_t length = 0U;

    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(device, &store));
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_get(&store, key_k, sizeof(key_k), actual, sizeof(actual), &length));
    TEST_ASSERT_EQUAL(sizeof(actual), length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, actual, sizeof(actual));
}

/* Opens the store that `device` holds through the plain port, and checks that both puts of the
 * transaction are applied: keys k and j hold "def". */
static void reopen_and_expect_both_puts(struct fsim_device *device)
{
    struct fkv_store store;

    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(device, &store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_def, sizeof(value_def));
    fixture_expect_value(&store, key_j, sizeof(key_j), value_def, sizeof(value_def));
}

/* Fails the put of "def" at its flash call fail_call and checks the redo: the failed call, the six
 * calls of the redo's snapshot and the put's operations record and its COMMIT, fail_call + 8
 * calls in all. The store holds "def", and so does a reopen. */
static void expect_put_redone_at_call(size_t fail_call)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fsim_device *device = create_sealed_store(&state, &store);

    state.calls = 0U;
    state.fail_call_number = fail_call;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value_def, sizeof(value_def)));
    TEST_ASSERT_EQUAL_UINT(fail_call + SNAPSHOT_CALLS + 2U, state.calls);
    fixture_expect_value(&store, key_k, sizeof(key_k), value_def, sizeof(value_def));
    reopen_and_expect_value(device, value_def);
    fsim_device_destroy(device);
}

/* A put after the open writes its operations record and its COMMIT into sector 1, two calls.
 * When either call fails, the put is redone after a compaction into sector 2, returns OK, and the
 * store holds "def". */
static void test_put_failing_at_any_flash_call_is_redone_in_the_next_sector(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fsim_device *device = create_sealed_store(&state, &store);

    state.calls = 0U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value_def, sizeof(value_def)));
    TEST_ASSERT_EQUAL_UINT(2U, state.calls);
    fsim_device_destroy(device);

    for (size_t fail_call = 1U; fail_call <= 2U; ++fail_call) {
        expect_put_redone_at_call(fail_call);
    }
}

/* Fails the commit of two puts at its flash call fail_call and checks the redo: the failed call,
 * the six calls of the redo's snapshot and the operations record of the two PUTs with its COMMIT,
 * fail_call + 8 calls in all. The commit applies both puts and leaves no transaction to abort. */
static void expect_commit_redone_at_call(size_t fail_call)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fsim_device *device = create_sealed_store(&state, &store);

    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(
        FKV_OK, fkv_transaction_put(&store, key_k, sizeof(key_k), value_def, sizeof(value_def)));
    TEST_ASSERT_EQUAL(
        FKV_OK, fkv_transaction_put(&store, key_j, sizeof(key_j), value_def, sizeof(value_def)));
    state.calls = 0U;
    state.fail_call_number = fail_call;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL_UINT(fail_call + SNAPSHOT_CALLS + 2U, state.calls);
    TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_transaction_abort(&store));
    reopen_and_expect_both_puts(device);
    fsim_device_destroy(device);
}

/* A transaction of two puts after the open writes one operations record with its two PUTs and its
 * COMMIT into sector 1, two calls. When either call fails, the commit is redone after a compaction
 * into sector 2 and applies both puts. */
static void test_commit_failing_at_any_flash_call_is_redone_and_applies_both_puts(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fsim_device *device = create_sealed_store(&state, &store);

    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(
        FKV_OK, fkv_transaction_put(&store, key_k, sizeof(key_k), value_def, sizeof(value_def)));
    TEST_ASSERT_EQUAL(
        FKV_OK, fkv_transaction_put(&store, key_j, sizeof(key_j), value_def, sizeof(value_def)));
    state.calls = 0U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL_UINT(2U, state.calls);
    fsim_device_destroy(device);

    for (size_t fail_call = 1U; fail_call <= 2U; ++fail_call) {
        expect_commit_redone_at_call(fail_call);
    }
}

/* Fails the delete of key k at its flash call fail_call and checks the redo: the failed call, the
 * six calls of the redo's snapshot and the operations record of the delete with its COMMIT,
 * fail_call + 8 calls in all. The key is absent after the delete and after a reopen. */
static void expect_delete_redone_at_call(size_t fail_call)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    struct fsim_device *device = create_sealed_store(&state, &store);

    state.calls = 0U;
    state.fail_call_number = fail_call;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_delete(&store, key_k, sizeof(key_k)));
    TEST_ASSERT_EQUAL_UINT(fail_call + SNAPSHOT_CALLS + 2U, state.calls);
    fixture_expect_absent(&store, key_k, sizeof(key_k));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(device, &reopened));
    fixture_expect_absent(&reopened, key_k, sizeof(key_k));
    fsim_device_destroy(device);
}

/* A delete after the open writes its operations record and its COMMIT into sector 1, two calls.
 * When either call fails, the delete is redone after a compaction into sector 2, and the key is
 * absent. */
static void test_delete_failing_at_any_flash_call_is_redone_and_removes_the_key(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fsim_device *device = create_sealed_store(&state, &store);

    state.calls = 0U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_delete(&store, key_k, sizeof(key_k)));
    TEST_ASSERT_EQUAL_UINT(2U, state.calls);
    fsim_device_destroy(device);

    for (size_t fail_call = 1U; fail_call <= 2U; ++fail_call) {
        expect_delete_redone_at_call(fail_call);
    }
}

/* Returns the flash calls of an open of the unsealed store: its recovery reads and its snapshot
 * calls. */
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
 * 691 reads and the 6 calls of its snapshot. Recovery reads the 682 slots of the two anchor
 * sectors, then the 2 headers of the walk from the anchor of sequence 1, sectors 0 and 1, then 7
 * times in sector 0: the COMMIT of the empty snapshot that began the session, the operations record
 * of the put and its COMMIT, each read as its 12-byte record header and then its other bytes, and
 * the 12-byte empty slot that ends the log. That is 682 + 2 + 7 = 691 reads. */
static void test_open_failing_at_any_read_returns_flash_error_and_keeps_the_acknowledged_value(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    struct fkv_flash_port normal = {0};
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_UINT(OPEN_READ_CALLS + SNAPSHOT_CALLS,
                           count_calls_of_open_of_unsealed_store());
    for (size_t fail_call = 1U; fail_call <= OPEN_READ_CALLS; ++fail_call) {
        device = create_unsealed_store(&store);
        TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &normal));
        struct fkv_flash_port port = failing_port_wrap(&state, &normal);
        state.fail_call_number = fail_call;
        TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_open(&reopened, &port));
        TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_close(&reopened));
        reopen_and_expect_value(device, value_abc);
        fsim_device_destroy(device);
    }
}

/* The open's snapshot makes six calls after the reads: the erase of sector 1, the header, the
 * operations record and the COMMIT, then the anchor and its read-back. When one of the first four
 * fails, the open marks sector 1 failed and makes the six calls again in sector 2, so it ends at
 * fail_call + 6 and returns OK. When the anchor's program or its read-back fails, the open returns
 * FLASH_ERROR and the store stays closed. The acknowledged value survives either way. */
static void test_open_failing_at_any_write_of_its_snapshot_keeps_the_acknowledged_value(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    struct fkv_flash_port normal = {0};
    struct fsim_device *device = NULL;
    const size_t first_write_call = OPEN_READ_CALLS + 1U;
    const size_t anchor_program_call = OPEN_READ_CALLS + 5U;
    const size_t last_call = OPEN_READ_CALLS + SNAPSHOT_CALLS;

    for (size_t fail_call = first_write_call; fail_call <= last_call; ++fail_call) {
        device = create_unsealed_store(&store);
        TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &normal));
        struct fkv_flash_port port = failing_port_wrap(&state, &normal);
        state.fail_call_number = fail_call;
        if (fail_call >= anchor_program_call) {
            TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_open(&reopened, &port));
            TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_close(&reopened));
        } else {
            TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&reopened, &port));
            TEST_ASSERT_EQUAL_UINT(fail_call + SNAPSHOT_CALLS, state.calls);
            fixture_expect_value(&reopened, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
        }
        reopen_and_expect_value(device, value_abc);
        fsim_device_destroy(device);
    }
}

/* A close whose seal fails compacts into the next sector and writes the seal there: the erase, the
 * header, the snapshot's operations record and COMMIT, the snapshot's anchor and its read-back,
 * and the SEAL,
 * seven calls after the failed one. The close returns OK, and the acknowledged put survives it. */
static void test_close_failing_at_any_flash_call_is_redone_after_a_compaction(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fsim_device *device = create_sealed_store(&state, &store);

    state.calls = 0U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value_def, sizeof(value_def)));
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
                          fkv_put(&store, key_k, sizeof(key_k), value_def, sizeof(value_def)));
        state.calls = 0U;
        state.fail_call_number = fail_call;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
        TEST_ASSERT_EQUAL_UINT(fail_call + 7U, state.calls);
        TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_close(&store));
        reopen_and_expect_value(device, value_def);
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
