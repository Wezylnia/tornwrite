#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <unity.h>

#include "engine_fixture.h"
#include "failing_port.h"

/* This file tests FKV_FLASH_ERROR and FKV_NOT_OPEN, which a failing flash call produces: each
 * operation is failed at every flash call it makes, and the store must close and recover to an
 * acknowledged state. The other statuses are tested in the other engine test files. */

static const uint8_t key_k[1] = {0x6BU};
static const uint8_t key_j[1] = {0x6AU};
static const uint8_t value_old[3] = {0x6FU, 0x6CU, 0x64U};
static const uint8_t value_new[3] = {0x6EU, 0x65U, 0x77U};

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

/* Opens the store that `device` holds through the plain port, and checks that neither put of the
 * transaction is applied: key k holds the old value and key j is absent. */
static void reopen_and_expect_neither_put(struct fsim_device *device)
{
    struct fkv_store store;
    uint8_t k_value[sizeof(value_old)] = {0U};
    uint8_t j_value[sizeof(value_new)] = {0U};
    size_t length = 0U;

    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(device, &store));
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_get(&store, key_k, sizeof(key_k), k_value, sizeof(k_value), &length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value_old, k_value, sizeof(k_value));
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND,
                      fkv_get(&store, key_j, sizeof(key_j), j_value, sizeof(j_value), &length));
}

/* A put that fails at any flash call returns FLASH_ERROR and closes the store, and the store then
 * holds the old value. */
static void test_put_failing_at_any_flash_call_keeps_the_old_value(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    uint8_t out[sizeof(value_old)] = {0U};
    size_t length = 0U;
    struct fsim_device *device = create_sealed_store(&state, &store);

    state.calls = 0U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value_new, sizeof(value_new)));
    const size_t put_calls = state.calls;
    fsim_device_destroy(device);
    /* The put is the first write of the session, so a snapshot comes first (write protocol 3 and 4
     * of docs/disk-format.md): the erase of the new sector, then five programs, the sector header,
     * the snapshot's PUT of the key, its COMMIT, the PUT of the new value and its COMMIT. */
    TEST_ASSERT_EQUAL_UINT(6U, put_calls);

    // The port wrapper counts the calls through a function pointer, which cppcheck does not follow.
    // cppcheck-suppress unsignedLessThanZero
    for (size_t fail_call = 1U; fail_call <= put_calls; ++fail_call) {
        device = create_sealed_store(&state, &store);
        state.calls = 0U;
        state.fail_call_number = fail_call;
        TEST_ASSERT_EQUAL(FKV_FLASH_ERROR,
                          fkv_put(&store, key_k, sizeof(key_k), value_new, sizeof(value_new)));
        TEST_ASSERT_EQUAL(FKV_NOT_OPEN,
                          fkv_get(&store, key_k, sizeof(key_k), out, sizeof(out), &length));
        reopen_and_expect_value(device, value_old);
        fsim_device_destroy(device);
    }
}

/* A transaction of two puts that fails at any flash call applies neither put. */
static void test_commit_failing_at_any_flash_call_applies_neither_put(void)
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
    TEST_ASSERT_EQUAL_UINT(7U, commit_calls);

    // The port wrapper counts the calls through a function pointer, which cppcheck does not follow.
    // cppcheck-suppress unsignedLessThanZero
    for (size_t fail_call = 1U; fail_call <= commit_calls; ++fail_call) {
        device = create_sealed_store(&state, &store);
        TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
        TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, key_k, sizeof(key_k), value_new,
                                                      sizeof(value_new)));
        TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, key_j, sizeof(key_j), value_new,
                                                      sizeof(value_new)));
        state.calls = 0U;
        state.fail_call_number = fail_call;
        TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_transaction_commit(&store));
        TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_transaction_abort(&store));
        reopen_and_expect_neither_put(device);
        fsim_device_destroy(device);
    }
}

/* A delete that fails at any flash call leaves the old value in place. */
static void test_delete_failing_at_any_flash_call_keeps_the_old_value(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fsim_device *device = create_sealed_store(&state, &store);

    state.calls = 0U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_delete(&store, key_k, sizeof(key_k)));
    const size_t delete_calls = state.calls;
    fsim_device_destroy(device);
    /* The erase, the sector header, the snapshot's PUT and COMMIT, the DELETE and its COMMIT. */
    TEST_ASSERT_EQUAL_UINT(6U, delete_calls);

    // The port wrapper counts the calls through a function pointer, which cppcheck does not follow.
    // cppcheck-suppress unsignedLessThanZero
    for (size_t fail_call = 1U; fail_call <= delete_calls; ++fail_call) {
        struct fkv_store reopened;
        struct fkv_flash_port normal = {0};
        uint8_t actual[sizeof(value_old)] = {0U};
        size_t length = 0U;
        device = create_sealed_store(&state, &store);
        state.calls = 0U;
        state.fail_call_number = fail_call;
        TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_delete(&store, key_k, sizeof(key_k)));
        TEST_ASSERT_EQUAL(FKV_NOT_OPEN,
                          fkv_get(&store, key_k, sizeof(key_k), actual, sizeof(actual), &length));
        TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &normal));
        TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&reopened, &normal));
        TEST_ASSERT_EQUAL(
            FKV_OK, fkv_get(&reopened, key_k, sizeof(key_k), actual, sizeof(actual), &length));
        TEST_ASSERT_EQUAL(sizeof(actual), length);
        TEST_ASSERT_EQUAL_HEX8_ARRAY(value_old, actual, sizeof(actual));
        fsim_device_destroy(device);
    }
}

/* An open that fails at any flash call returns FLASH_ERROR, and the acknowledged value survives
 * it. */
static void test_open_failing_at_any_flash_call_keeps_the_acknowledged_value(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store opened;
    struct fkv_flash_port normal = {0};
    struct fsim_device *device = create_unsealed_store(&store);

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &normal));
    struct fkv_flash_port port = failing_port_wrap(&state, &normal);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&opened, &port));
    const size_t open_calls = state.calls;
    fsim_device_destroy(device);
    /* Recovery reads the 16 sector headers, then 7 times in sector 0: the COMMIT of the empty
     * snapshot that began the session, the PUT and its COMMIT, each as its 12-byte record header
     * and then its 4 other bytes, and the 12-byte empty slot that ends the log. The session was not
     * sealed, so the open then writes a snapshot ("Durable decision on open" in
     * docs/disk-format.md): the erase, the sector header, the PUT and the COMMIT. 16 + 7 + 4 = 27.
     */
    TEST_ASSERT_EQUAL_UINT(27U, open_calls);

    for (size_t fail_call = 1U; fail_call <= open_calls; ++fail_call) {
        struct fkv_store reopened;
        device = create_unsealed_store(&store);
        TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &normal));
        port = failing_port_wrap(&state, &normal);
        state.fail_call_number = fail_call;
        TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_open(&reopened, &port));
        TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_close(&reopened));
        reopen_and_expect_value(device, value_old);
        fsim_device_destroy(device);
    }
}

/* A close that fails at any flash call returns FLASH_ERROR, and the acknowledged put survives
 * it. */
static void test_close_failing_at_any_flash_call_keeps_the_acknowledged_put(void)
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
        TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_close(&store));
        TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_close(&store));
        reopen_and_expect_value(device, value_new);
        fsim_device_destroy(device);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_put_failing_at_any_flash_call_keeps_the_old_value);
    RUN_TEST(test_commit_failing_at_any_flash_call_applies_neither_put);
    RUN_TEST(test_delete_failing_at_any_flash_call_keeps_the_old_value);
    RUN_TEST(test_open_failing_at_any_flash_call_keeps_the_acknowledged_value);
    RUN_TEST(test_close_failing_at_any_flash_call_keeps_the_acknowledged_put);
    return UNITY_END();
}
