#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <flashkv/lock_port.h>
#include <unity.h>

#include "engine_fixture.h"
#include "failing_port.h"

/* A store opened with a lock for readers in other tasks. The recording lock counts its acquires and
 * releases and every acquire made while it is held. The watched port forwards each flash call to
 * the device, counts the calls made while the lock is held, and can run a reader before each call,
 * as a reader task would run while the writer waits for the flash. The writer holds the lock only
 * to change the entry table and the open flag, so a reader inside a flash call takes the lock
 * without waiting and sees the state before the write.
 *
 * Statuses of fkv_open_shared: INVALID_ARGUMENT and FLASH_ERROR are returned here. NO_SPACE and
 * CAPACITY come from the recovery and snapshot of the open, which fkv_open_shared runs as fkv_open
 * does; test_open_snapshot and test_number_range reach them through fkv_open. */

struct recording_lock {
    bool held;
    size_t acquire_count;
    size_t release_count;
    size_t acquire_while_held_count;
};

struct watched_port {
    struct fkv_flash_port inner;
    const struct recording_lock *lock;
    size_t calls;
    size_t calls_under_lock;
    void (*reader)(void *context);
    void *reader_context;
};

/* A reader that gets its keys and checks each value; a NULL expected value expects the key to be
 * absent. A key of NULL is not read. It counts its runs. */
struct value_reader {
    const struct fkv_store *store;
    const char *keys[2];
    const char *expected[2];
    size_t runs;
};

static struct fsim_device *test_device;
static struct recording_lock test_lock;
static struct watched_port test_port;

static void lock_acquire(void *context)
{
    struct recording_lock *lock = context;

    if (lock->held) {
        lock->acquire_while_held_count += 1U;
    }
    lock->held = true;
    lock->acquire_count += 1U;
}

static void lock_release(void *context)
{
    struct recording_lock *lock = context;

    lock->held = false;
    lock->release_count += 1U;
}

static const struct fkv_lock_port recording_lock_port = {
    .context = &test_lock, .acquire = lock_acquire, .release = lock_release};

/* Counts the call and runs the reader before it. */
static void watch_call(struct watched_port *port)
{
    port->calls += 1U;
    if (port->lock->held) {
        port->calls_under_lock += 1U;
    }
    if (port->reader != NULL) {
        port->reader(port->reader_context);
    }
}

static enum fkv_port_status watched_read(void *context, size_t address_bytes, uint8_t *buffer,
                                         size_t length_bytes)
{
    struct watched_port *port = context;

    watch_call(port);
    return port->inner.read(port->inner.context, address_bytes, buffer, length_bytes);
}

static enum fkv_port_status watched_program(void *context, size_t address_bytes,
                                            const uint8_t *buffer, size_t length_bytes)
{
    struct watched_port *port = context;

    watch_call(port);
    return port->inner.program(port->inner.context, address_bytes, buffer, length_bytes);
}

static enum fkv_port_status watched_erase(void *context, size_t sector_index)
{
    struct watched_port *port = context;

    watch_call(port);
    return port->inner.erase(port->inner.context, sector_index);
}

static struct fkv_flash_port watched_port_of(struct watched_port *port)
{
    struct fkv_flash_port wrapped = port->inner;

    wrapped.context = port;
    wrapped.read = watched_read;
    wrapped.program = watched_program;
    wrapped.erase = watched_erase;
    return wrapped;
}

void setUp(void)
{
    memset(&test_lock, 0, sizeof(test_lock));
    memset(&test_port, 0, sizeof(test_port));
    test_device = fixture_create_device();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &test_port.inner));
    test_port.lock = &test_lock;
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

static void put_text(struct fkv_store *store, const char *key, const char *value)
{
    TEST_ASSERT_EQUAL(
        FKV_OK, fkv_put(store, text_bytes(key), strlen(key), text_bytes(value), strlen(value)));
}

static void expect_text(const struct fkv_store *store, const char *key, const char *value)
{
    fixture_expect_value(store, text_bytes(key), strlen(key), text_bytes(value), strlen(value));
}

static void clear_lock_counts(void)
{
    test_lock.acquire_count = 0U;
    test_lock.release_count = 0U;
    test_lock.acquire_while_held_count = 0U;
}

static void expect_lock_counts(size_t acquires)
{
    TEST_ASSERT_EQUAL_size_t(acquires, test_lock.acquire_count);
    TEST_ASSERT_EQUAL_size_t(acquires, test_lock.release_count);
    TEST_ASSERT_EQUAL_size_t(0U, test_lock.acquire_while_held_count);
    TEST_ASSERT_FALSE(test_lock.held);
}

/* Formats the device, puts "k" = "1", closes, and opens the store with the recording lock. The
 * counts of the lock start at zero after the open. */
static void open_shared_store(struct fkv_store *store)
{
    const struct fkv_flash_port port = watched_port_of(&test_port);

    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(store, &port));
    put_text(store, "k", "1");
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open_shared(store, &port, &recording_lock_port));
    clear_lock_counts();
    test_port.calls = 0U;
    test_port.calls_under_lock = 0U;
}

static void read_values(void *context)
{
    struct value_reader *reader = context;

    reader->runs += 1U;
    for (size_t index = 0U; index < 2U && reader->keys[index] != NULL; ++index) {
        if (reader->expected[index] == NULL) {
            fixture_expect_absent(reader->store, text_bytes(reader->keys[index]),
                                  strlen(reader->keys[index]));
        } else {
            expect_text(reader->store, reader->keys[index], reader->expected[index]);
        }
    }
}

static void test_open_shared_with_a_null_lock_is_refused_and_leaves_the_open_store_unchanged(void)
{
    struct fkv_store store = {0};
    const struct fkv_flash_port port = watched_port_of(&test_port);

    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    put_text(&store, "k", "1");
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open_shared(&store, &port, NULL));
    expect_text(&store, "k", "1");
    expect_lock_counts(0U);
}

static void test_open_shared_with_a_lock_without_acquire_is_refused(void)
{
    struct fkv_store store = {0};
    const struct fkv_flash_port port = watched_port_of(&test_port);
    const struct fkv_lock_port lock = {.context = &test_lock, .release = lock_release};
    uint8_t value[FKV_MAX_VALUE_BYTES];
    size_t length = 0U;

    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open_shared(&store, &port, &lock));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN,
                      fkv_get(&store, text_bytes("k"), 1U, value, sizeof(value), &length));
    expect_lock_counts(0U);
}

static void test_open_shared_with_a_lock_without_release_is_refused(void)
{
    struct fkv_store store = {0};
    const struct fkv_flash_port port = watched_port_of(&test_port);
    const struct fkv_lock_port lock = {.context = &test_lock, .acquire = lock_acquire};
    uint8_t value[FKV_MAX_VALUE_BYTES];
    size_t length = 0U;

    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open_shared(&store, &port, &lock));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN,
                      fkv_get(&store, text_bytes("k"), 1U, value, sizeof(value), &length));
    expect_lock_counts(0U);
}

static void test_open_shared_with_a_null_store_or_port_is_refused(void)
{
    struct fkv_store store = {0};
    const struct fkv_flash_port port = watched_port_of(&test_port);

    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open_shared(NULL, &port, &recording_lock_port));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open_shared(&store, NULL, &recording_lock_port));
    expect_lock_counts(0U);
}

/* The open marks the store closed before it recovers and open after its snapshot: two holds, and
 * no flash call while the lock is held. */
static void test_open_shared_recovers_the_value_and_holds_the_lock_twice(void)
{
    struct fkv_store store = {0};
    const struct fkv_flash_port port = watched_port_of(&test_port);

    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    put_text(&store, "k", "1");
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    test_port.calls_under_lock = 0U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open_shared(&store, &port, &recording_lock_port));
    expect_lock_counts(2U);
    TEST_ASSERT_EQUAL_size_t(0U, test_port.calls_under_lock);
    clear_lock_counts();
    expect_text(&store, "k", "1");
    expect_lock_counts(1U);
}

/* Every read of the open fails: the open returns FLASH_ERROR and leaves the store closed. */
static void test_open_shared_whose_reads_fail_returns_flash_error_and_stays_closed(void)
{
    struct fkv_store store = {0};
    struct failing_port_state failing = {0};
    const struct fkv_flash_port port = watched_port_of(&test_port);
    uint8_t value[FKV_MAX_VALUE_BYTES];
    size_t length = 0U;

    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    const struct fkv_flash_port failing_port = failing_port_wrap(&failing, &port);
    failing.fail_from_call_number = 1U;
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR,
                      fkv_open_shared(&store, &failing_port, &recording_lock_port));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN,
                      fkv_get(&store, text_bytes("k"), 1U, value, sizeof(value), &length));
    /* One hold to mark the store closed before the recovery, and one for the get. */
    expect_lock_counts(2U);
}

static void test_get_of_a_shared_store_holds_the_lock_once(void)
{
    struct fkv_store store = {0};

    open_shared_store(&store);
    expect_text(&store, "k", "1");
    expect_lock_counts(1U);
}

static void test_get_of_a_closed_shared_store_returns_not_open_under_one_hold(void)
{
    struct fkv_store store = {0};
    uint8_t value[FKV_MAX_VALUE_BYTES];
    size_t length = 0U;

    open_shared_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    expect_lock_counts(1U);
    clear_lock_counts();
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN,
                      fkv_get(&store, text_bytes("k"), 1U, value, sizeof(value), &length));
    expect_lock_counts(1U);
}

/* A reader runs before every flash call of the put and sees the value before it. The put programs
 * its operations record and its COMMIT record, two calls. After the put, the new value is
 * read. */
static void test_reader_inside_the_flash_calls_of_a_put_sees_the_value_before_the_put(void)
{
    struct fkv_store store = {0};
    struct value_reader reader = {.keys = {"k", NULL}, .expected = {"1", NULL}};

    open_shared_store(&store);
    reader.store = &store;
    test_port.reader = read_values;
    test_port.reader_context = &reader;
    put_text(&store, "k", "2");
    test_port.reader = NULL;
    TEST_ASSERT_EQUAL_size_t(2U, test_port.calls);
    TEST_ASSERT_EQUAL_size_t(2U, reader.runs);
    TEST_ASSERT_EQUAL_size_t(0U, test_port.calls_under_lock);
    /* One hold for the put's table change, and one for each get of the reader. */
    expect_lock_counts(1U + reader.runs);
    expect_text(&store, "k", "2");
}

/* The commit of two puts changes the table under one hold: a reader inside its two flash calls,
 * the operations record and the COMMIT record, sees neither put, and the first get after it sees
 * both. */
static void test_commit_of_two_puts_changes_the_table_under_one_hold(void)
{
    struct fkv_store store = {0};
    struct value_reader reader = {.keys = {"k", "m"}, .expected = {"1", NULL}};

    open_shared_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_transaction_put(&store, text_bytes("k"), 1U, text_bytes("2"), 1U));
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_transaction_put(&store, text_bytes("m"), 1U, text_bytes("3"), 1U));
    reader.store = &store;
    test_port.reader = read_values;
    test_port.reader_context = &reader;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    test_port.reader = NULL;
    TEST_ASSERT_EQUAL_size_t(2U, test_port.calls);
    TEST_ASSERT_EQUAL_size_t(2U, reader.runs);
    TEST_ASSERT_EQUAL_size_t(0U, test_port.calls_under_lock);
    /* Two gets per reader run, and one hold for the commit's table change. */
    expect_lock_counts(1U + (2U * reader.runs));
    expect_text(&store, "k", "2");
    expect_text(&store, "m", "3");
}

static void test_delete_removes_the_key_under_one_hold(void)
{
    struct fkv_store store = {0};

    open_shared_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_delete(&store, text_bytes("k"), 1U));
    expect_lock_counts(1U);
    TEST_ASSERT_EQUAL_size_t(0U, test_port.calls_under_lock);
    fixture_expect_absent(&store, text_bytes("k"), 1U);
}

/* Every flash call fails from the put on: the put returns FLASH_ERROR and closes the store under
 * one hold, and no flash call runs while the lock is held. */
static void test_put_whose_flash_calls_all_fail_closes_the_store_under_one_hold(void)
{
    struct fkv_store store = {0};
    struct failing_port_state failing = {0};
    const struct fkv_flash_port port = watched_port_of(&test_port);
    const struct fkv_flash_port failing_port = failing_port_wrap(&failing, &port);
    uint8_t value[FKV_MAX_VALUE_BYTES];
    size_t length = 0U;

    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &failing_port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open_shared(&store, &failing_port, &recording_lock_port));
    clear_lock_counts();
    test_port.calls_under_lock = 0U;
    failing.fail_from_call_number = failing.calls + 1U;
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_put(&store, text_bytes("k"), 1U, text_bytes("2"), 1U));
    expect_lock_counts(1U);
    TEST_ASSERT_EQUAL_size_t(0U, test_port.calls_under_lock);
    clear_lock_counts();
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN,
                      fkv_get(&store, text_bytes("k"), 1U, value, sizeof(value), &length));
    expect_lock_counts(1U);
}

static void test_iterator_begin_and_each_step_hold_the_lock_once(void)
{
    struct fkv_store store = {0};
    struct fkv_iterator iterator;
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[FKV_MAX_VALUE_BYTES];
    size_t key_length = 0U;
    size_t value_length = 0U;

    open_shared_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_iterator_begin_prefix(&store, NULL, 0U, &iterator));
    expect_lock_counts(1U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_iterator_next(&iterator, key, sizeof(key), &key_length, value,
                                                sizeof(value), &value_length));
    TEST_ASSERT_EQUAL_size_t(1U, key_length);
    TEST_ASSERT_EQUAL_UINT8('k', key[0]);
    expect_lock_counts(2U);
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_iterator_next(&iterator, key, sizeof(key), &key_length,
                                                       value, sizeof(value), &value_length));
    expect_lock_counts(3U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_iterator_begin_range(&store, NULL, 0U, NULL, 0U, &iterator));
    expect_lock_counts(4U);
}

/* fkv_open and fkv_format open a store without a lock, whatever lock the store had before. */
/* fkv_snapshot_take copies the entries under one hold of the lock, and a get from the snapshot
 * takes no lock. */
static void test_snapshot_take_holds_the_lock_once_and_its_get_takes_none(void)
{
    struct fkv_store store;
    struct fkv_snapshot snapshot;
    uint8_t value[1] = {0U};
    size_t value_length = 0U;

    open_shared_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_take(&store, &snapshot));
    expect_lock_counts(1U);
    clear_lock_counts();
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_get(&snapshot, text_bytes("k"), 1U, value, sizeof(value),
                                               &value_length));
    TEST_ASSERT_EQUAL_size_t(1U, value_length);
    TEST_ASSERT_EQUAL_HEX8(0x31U, value[0]);
    expect_lock_counts(0U);
}

/* An iteration over a snapshot of "k" = "1", its begin, the step that returns "k" and the step that
 * finds the end, takes no lock. */
static void test_snapshot_iteration_takes_no_lock(void)
{
    struct fkv_store store;
    struct fkv_snapshot snapshot;
    struct fkv_iterator iterator;
    uint8_t key[1] = {0U};
    uint8_t value[1] = {0U};
    size_t key_length = 0U;
    size_t value_length = 0U;

    open_shared_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_take(&store, &snapshot));
    clear_lock_counts();
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_iterator_begin_prefix(&snapshot, NULL, 0U, &iterator));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_iterator_next(&iterator, key, sizeof(key), &key_length, value,
                                                sizeof(value), &value_length));
    TEST_ASSERT_EQUAL_HEX8(0x6BU, key[0]);
    TEST_ASSERT_EQUAL_HEX8(0x31U, value[0]);
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_iterator_next(&iterator, key, sizeof(key), &key_length,
                                                       value, sizeof(value), &value_length));
    expect_lock_counts(0U);
}

static void test_open_and_format_without_a_lock_call_no_lock_function(void)
{
    struct fkv_store store = {0};
    const struct fkv_flash_port port = watched_port_of(&test_port);

    open_shared_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    clear_lock_counts();
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&store, &port));
    expect_text(&store, "k", "1");
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    expect_lock_counts(0U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open_shared(&store, &port, &recording_lock_port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    clear_lock_counts();
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    fixture_expect_absent(&store, text_bytes("k"), 1U);
    expect_lock_counts(0U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_open_shared_with_a_null_lock_is_refused_and_leaves_the_open_store_unchanged);
    RUN_TEST(test_open_shared_with_a_lock_without_acquire_is_refused);
    RUN_TEST(test_open_shared_with_a_lock_without_release_is_refused);
    RUN_TEST(test_open_shared_with_a_null_store_or_port_is_refused);
    RUN_TEST(test_open_shared_recovers_the_value_and_holds_the_lock_twice);
    RUN_TEST(test_open_shared_whose_reads_fail_returns_flash_error_and_stays_closed);
    RUN_TEST(test_get_of_a_shared_store_holds_the_lock_once);
    RUN_TEST(test_get_of_a_closed_shared_store_returns_not_open_under_one_hold);
    RUN_TEST(test_reader_inside_the_flash_calls_of_a_put_sees_the_value_before_the_put);
    RUN_TEST(test_commit_of_two_puts_changes_the_table_under_one_hold);
    RUN_TEST(test_delete_removes_the_key_under_one_hold);
    RUN_TEST(test_put_whose_flash_calls_all_fail_closes_the_store_under_one_hold);
    RUN_TEST(test_iterator_begin_and_each_step_hold_the_lock_once);
    RUN_TEST(test_snapshot_take_holds_the_lock_once_and_its_get_takes_none);
    RUN_TEST(test_snapshot_iteration_takes_no_lock);
    RUN_TEST(test_open_and_format_without_a_lock_call_no_lock_function);
    return UNITY_END();
}
