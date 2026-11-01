#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <unity.h>

#include "engine_fixture.h"
#include "failing_port.h"
#include "interleaving.h"

/* Readers interleaved with the writer at every point where a reader task can run: before each flash
 * call of a write and after each release of the lock (interleaving.h). Each write runs once with
 * each kind of reader, on a fresh device: by gets, by an iteration and by a snapshot. The kinds of
 * the points and what the reader saw at each are compared as whole strings, the same for every
 * reader: the state before the write until the release that applies it, and the state after it from
 * that release on. No flash call is made while the lock is held.
 *
 * Each store is formatted, given its initial keys and closed, then opened with fkv_open_shared on
 * 16 sectors, so that the open's snapshot sector holds the initial keys and a write that fits
 * appends its records there: a put or a delete makes two flash calls, its record and its COMMIT. */

/* A write and the states around it. initial is the content of the store at its open; prepare,
 * when not NULL, runs after the open and before the write; the reader runs during write. When
 * fails_from_the_write is set, every flash call fails from the first call of the write. */
struct interleaved_write {
    const struct interleaving_state *initial;
    void (*prepare)(struct fkv_store *store);
    void (*write)(struct fkv_store *store);
    bool fails_from_the_write;
    const struct interleaving_state *before;
    const struct interleaving_state *after;
};

static struct fsim_device *test_device;
static struct interleaving test_interleaving;
static struct failing_port_state test_failing;

static const char *const reader_names[INTERLEAVING_READER_COUNT] = {"get", "iteration", "snapshot"};

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

static const uint8_t *text_bytes(const char *text)
{
    return (const uint8_t *)text;
}

/* Builds a state in which keys[i] holds values[i]; the keys are in the engine's order. */
static void text_state(struct interleaving_state *state, const char *const *keys,
                       const char *const *values, size_t count)
{
    state->count = 0U;
    for (size_t index = 0U; index < count; ++index) {
        interleaving_state_add(state, text_bytes(keys[index]), strlen(keys[index]),
                               text_bytes(values[index]), strlen(values[index]));
    }
}

/* Creates the device, formats it through the utility, puts the entries of initial, closes the
 * store and opens it with the utility's lock. The utility is not armed. */
static void open_shared_store(const struct interleaved_write *write, struct fkv_store *store)
{
    struct fkv_flash_port device = {0};

    test_device = fixture_create_device();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &device));
    const struct fkv_flash_port failing = failing_port_wrap(&test_failing, &device);
    const struct fkv_flash_port port = interleaving_wrap(&test_interleaving, &failing);
    const struct fkv_lock_port lock = interleaving_lock_port(&test_interleaving);

    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(store, &port));
    for (size_t index = 0U; index < write->initial->count; ++index) {
        const struct interleaving_entry *entry = &write->initial->entries[index];

        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, entry->key, entry->key_length, entry->value,
                                          entry->value_length));
    }
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open_shared(store, &port, &lock));
}

/* Runs the write once with each kind of reader and expects the same kinds of points and
 * observations from each. */
static void expect_each_reader(const struct interleaved_write *write, const char *kinds,
                               const char *observations)
{
    for (size_t reader = 0U; reader < INTERLEAVING_READER_COUNT; ++reader) {
        struct fkv_store store;

        open_shared_store(write, &store);
        if (write->prepare != NULL) {
            write->prepare(&store);
        }
        if (write->fails_from_the_write) {
            test_failing.fail_from_call_number = test_failing.calls + 1U;
        }
        interleaving_arm(&test_interleaving, &store, (enum interleaving_reader)reader,
                         write->before, write->after);
        write->write(&store);
        interleaving_disarm(&test_interleaving);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(kinds, test_interleaving.kinds, reader_names[reader]);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(observations, test_interleaving.observations,
                                         reader_names[reader]);
        TEST_ASSERT_EQUAL_size_t_MESSAGE(strlen(kinds), test_interleaving.point_count,
                                         reader_names[reader]);
        TEST_ASSERT_EQUAL_size_t_MESSAGE(0U, test_interleaving.flash_calls_under_lock,
                                         reader_names[reader]);
        TEST_ASSERT_EQUAL_size_t_MESSAGE(0U, test_interleaving.acquires_while_held,
                                         reader_names[reader]);
        fsim_device_destroy(test_device);
        test_device = NULL;
    }
}

static const char *const keys_a[1] = {"a"};
static const char *const values_a[1] = {"1"};
static const char *const keys_ab[2] = {"a", "b"};
static const char *const values_ab[2] = {"1", "2"};

static void put_b(struct fkv_store *store)
{
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, text_bytes("b"), 1U, text_bytes("2"), 1U));
}

/* The put's record and COMMIT see "a" alone; the release after the entry changes sees "b" too. */
static void test_put_of_a_new_key_is_seen_from_the_release_that_applies_it(void)
{
    struct interleaving_state before;
    struct interleaving_state after;
    const struct interleaved_write write = {&before, NULL, put_b, false, &before, &after};

    text_state(&before, keys_a, values_a, 1U);
    text_state(&after, keys_ab, values_ab, 2U);
    expect_each_reader(&write, "FFR", "BBA");
}

static void put_a(struct fkv_store *store)
{
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, text_bytes("a"), 1U, text_bytes("1"), 1U));
}

static void test_put_into_an_empty_store_is_seen_from_the_release_that_applies_it(void)
{
    struct interleaving_state before = {0U};
    struct interleaving_state after;
    const struct interleaved_write write = {&before, NULL, put_a, false, &before, &after};

    text_state(&after, keys_a, values_a, 1U);
    expect_each_reader(&write, "FFR", "BBA");
}

static void put_ff_under_key_zero(struct fkv_store *store)
{
    static const uint8_t key = 0x00U;
    static const uint8_t value = 0xFFU;

    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, &key, 1U, &value, 1U));
}

/* The store holds FKV_MAX_KEYS keys, key i the one byte i with the one-byte value i, and the put
 * changes the value of key 0 to 0xFF. */
static void test_put_into_a_full_store_is_seen_from_the_release_that_applies_it(void)
{
    struct interleaving_state before = {0U};
    struct interleaving_state after = {0U};
    const struct interleaved_write write = {&before, NULL,    put_ff_under_key_zero,
                                            false,   &before, &after};

    for (size_t index = 0U; index < FKV_MAX_KEYS; ++index) {
        const uint8_t key = (uint8_t)index;
        const uint8_t after_value = index == 0U ? 0xFFU : (uint8_t)index;

        interleaving_state_add(&before, &key, 1U, &key, 1U);
        interleaving_state_add(&after, &key, 1U, &after_value, 1U);
    }
    expect_each_reader(&write, "FFR", "BBA");
}

static void delete_a(struct fkv_store *store)
{
    TEST_ASSERT_EQUAL(FKV_OK, fkv_delete(store, text_bytes("a"), 1U));
}

static void test_delete_is_seen_from_the_release_that_applies_it(void)
{
    static const char *const keys_b[1] = {"b"};
    static const char *const values_b[1] = {"2"};
    struct interleaving_state before;
    struct interleaving_state after;
    const struct interleaved_write write = {&before, NULL, delete_a, false, &before, &after};

    text_state(&before, keys_ab, values_ab, 2U);
    text_state(&after, keys_b, values_b, 1U);
    expect_each_reader(&write, "FFR", "BBA");
}

static const char *const transaction_keys[7] = {"b", "c", "d", "e", "f", "g", "h"};
static const char *const transaction_values[7] = {"2", "3", "4", "5", "6", "7", "8"};

/* A transaction of FKV_MAX_TRANSACTION_OPERATIONS operations: puts of "b" to "h" and the delete
 * of "a". Queuing them makes no flash call and takes no lock. */
static void commit_largest_transaction(struct fkv_store *store)
{
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(store));
    for (size_t index = 0U; index < 7U; ++index) {
        TEST_ASSERT_EQUAL(FKV_OK,
                          fkv_transaction_put(store, text_bytes(transaction_keys[index]), 1U,
                                              text_bytes(transaction_values[index]), 1U));
    }
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_delete(store, text_bytes("a"), 1U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(store));
}

/* The commit writes one operations record of its eight operations and its COMMIT, two flash calls
 * that see "a" alone, and applies all eight operations under one hold, whose release sees "b" to
 * "h". */
static void test_commit_of_the_largest_transaction_is_seen_whole_from_one_release(void)
{
    struct interleaving_state before;
    struct interleaving_state after;
    const struct interleaved_write write = {&before, NULL,    commit_largest_transaction,
                                            false,   &before, &after};

    text_state(&before, keys_a, values_a, 1U);
    text_state(&after, transaction_keys, transaction_values, 7U);
    expect_each_reader(&write, "FFR", "BBA");
}

/* Puts key "k" count times with a 64-byte value of fill. */
static void put_fill(struct fkv_store *store, size_t count, uint8_t fill)
{
    uint8_t value[FKV_MAX_VALUE_BYTES];

    memset(value, fill, sizeof(value));
    for (size_t index = 0U; index < count; ++index) {
        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, text_bytes("k"), 1U, value, sizeof(value)));
    }
}

/* A put of "k" with a 64-byte value takes 97 bytes. The open's snapshot of "k" = "abc" takes 52
 * bytes of sector 1, and 41 puts fill it to byte 52 + 41 * 97 = 4029; each next sector of the chain
 * takes 42 puts after its header, to byte 16 + 42 * 97 = 4090. After 167 puts the chain has 4
 * sectors, its limit on 16 sectors. */
static void fill_chain_to_its_limit(struct fkv_store *store)
{
    put_fill(store, 41U, 0x41U);
    put_fill(store, 42U, 0x42U);
    put_fill(store, 42U, 0x43U);
    put_fill(store, 42U, 0x44U);
}

static void put_fill_45(struct fkv_store *store)
{
    put_fill(store, 1U, 0x45U);
}

/* The 168th put compacts the chain into sector 5 before its own records: the erase and header of
 * sector 5, the snapshot's operations record and COMMIT, the snapshot's anchor and its read-back,
 * then the put's operations record and COMMIT. All eight flash calls see the value of 0x44; the
 * release sees 0x45. */
static void test_put_that_compacts_is_seen_from_the_release_after_its_last_flash_call(void)
{
    static const char *const keys_k[1] = {"k"};
    static const char *const values_abc[1] = {"abc"};
    uint8_t value[FKV_MAX_VALUE_BYTES];
    struct interleaving_state initial;
    struct interleaving_state before = {0U};
    struct interleaving_state after = {0U};
    const struct interleaved_write write = {
        &initial, fill_chain_to_its_limit, put_fill_45, false, &before, &after};

    text_state(&initial, keys_k, values_abc, 1U);
    memset(value, 0x44, sizeof(value));
    interleaving_state_add(&before, text_bytes("k"), 1U, value, sizeof(value));
    memset(value, 0x45, sizeof(value));
    interleaving_state_add(&after, text_bytes("k"), 1U, value, sizeof(value));
    expect_each_reader(&write, "FFFFFFFFR", "BBBBBBBBA");
}

static void close_store(struct fkv_store *store)
{
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(store));
}

/* The close writes its SEAL after the open's snapshot, one flash call that sees "a", then marks the
 * store closed under the lock, and the release sees a closed store. */
static void test_close_is_seen_from_the_release_that_marks_the_store_closed(void)
{
    struct interleaving_state state;
    const struct interleaved_write write = {&state, NULL, close_store, false, &state, &state};

    text_state(&state, keys_a, values_a, 1U);
    expect_each_reader(&write, "FR", "BC");
}

static void put_failing_b(struct fkv_store *store)
{
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_put(store, text_bytes("b"), 1U, text_bytes("2"), 1U));
}

/* Every flash call fails from the put on. Its PUT in sector 1 fails, and the redo's snapshot tries
 * the erase of each of the other thirteen data sectors once: fourteen flash calls that see "a"
 * alone. No sector is left, so the put marks the store closed under the lock, and the release sees
 * a closed store. */
static void test_put_whose_flash_fails_is_seen_closed_from_the_release_and_never_applied(void)
{
    struct interleaving_state state;
    const struct interleaved_write write = {&state, NULL, put_failing_b, true, &state, &state};

    text_state(&state, keys_a, values_a, 1U);
    expect_each_reader(&write, "FFFFFFFFFFFFFFR", "BBBBBBBBBBBBBBC");
}

static void put_a_then_b(struct fkv_store *store)
{
    put_a(store);
    put_b(store);
}

/* Two puts are two transactions, so the reader sees the state between them, which is neither the
 * state before nor the state after: from the release of the first put until the release of the
 * second. */
static void test_reader_between_two_transactions_sees_neither_state(void)
{
    struct interleaving_state before = {0U};
    struct interleaving_state after;
    const struct interleaved_write write = {&before, NULL, put_a_then_b, false, &before, &after};

    text_state(&after, keys_ab, values_ab, 2U);
    expect_each_reader(&write, "FFRFFR", "BBXXXA");
}

/* A flash call made while the lock is held, and an acquire of the held lock, are counted, and
 * neither is a reader point while the utility is not armed. */
static void test_utility_counts_a_flash_call_under_the_lock_and_an_acquire_of_a_held_lock(void)
{
    struct fkv_flash_port device = {0};
    uint8_t byte = 0U;

    test_device = fixture_create_device();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &device));
    const struct fkv_flash_port port = interleaving_wrap(&test_interleaving, &device);
    const struct fkv_lock_port lock = interleaving_lock_port(&test_interleaving);

    lock.acquire(lock.context);
    TEST_ASSERT_EQUAL(FKV_PORT_OK, port.read(port.context, 0U, &byte, 1U));
    lock.acquire(lock.context);
    lock.release(lock.context);
    TEST_ASSERT_EQUAL_size_t(1U, test_interleaving.flash_calls_under_lock);
    TEST_ASSERT_EQUAL_size_t(1U, test_interleaving.acquires_while_held);
    TEST_ASSERT_EQUAL_size_t(0U, test_interleaving.point_count);
    TEST_ASSERT_EQUAL_STRING("", test_interleaving.kinds);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_put_of_a_new_key_is_seen_from_the_release_that_applies_it);
    RUN_TEST(test_put_into_an_empty_store_is_seen_from_the_release_that_applies_it);
    RUN_TEST(test_put_into_a_full_store_is_seen_from_the_release_that_applies_it);
    RUN_TEST(test_delete_is_seen_from_the_release_that_applies_it);
    RUN_TEST(test_commit_of_the_largest_transaction_is_seen_whole_from_one_release);
    RUN_TEST(test_put_that_compacts_is_seen_from_the_release_after_its_last_flash_call);
    RUN_TEST(test_close_is_seen_from_the_release_that_marks_the_store_closed);
    RUN_TEST(test_put_whose_flash_fails_is_seen_closed_from_the_release_and_never_applied);
    RUN_TEST(test_reader_between_two_transactions_sees_neither_state);
    RUN_TEST(test_utility_counts_a_flash_call_under_the_lock_and_an_acquire_of_a_held_lock);
    return UNITY_END();
}
