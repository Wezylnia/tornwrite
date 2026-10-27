#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <unity.h>

#include "engine_fixture.h"
#include "inexact_assertions.h"
#include "input_generator.h"

/* Snapshots of the entries of a store. fkv_snapshot_take copies the entries, and later writes and
 * the close of the store leave the copy as it was. fkv_snapshot_get and the snapshot iterator read
 * the copy as fkv_get and the iterator read the store. Every status that the header documents for
 * the snapshot functions is returned here; the lock that fkv_snapshot_take holds is counted in
 * test_shared_store.c. */

static struct fsim_device *test_device;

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

static void put_text(struct fkv_store *store, const char *key, const char *value)
{
    TEST_ASSERT_EQUAL(
        FKV_OK, fkv_put(store, text_bytes(key), strlen(key), text_bytes(value), strlen(value)));
}

/* Formats the device and opens an empty store on it. */
static void create_store(struct fkv_store *store)
{
    test_device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, store);
}

static void expect_snapshot_text(const struct fkv_snapshot *snapshot, const char *key,
                                 const char *value)
{
    uint8_t read[FKV_MAX_VALUE_BYTES] = {0U};
    size_t length = 0U;

    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_get(snapshot, text_bytes(key), strlen(key), read,
                                               sizeof(read), &length));
    TEST_ASSERT_EQUAL_size_t(strlen(value), length);
    TEST_ASSERT_EQUAL_MEMORY(value, read, length);
}

static void expect_snapshot_absent(const struct fkv_snapshot *snapshot, const char *key)
{
    uint8_t read[1] = {0U};
    size_t length = 99U;

    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_snapshot_get(snapshot, text_bytes(key), strlen(key), read,
                                                      sizeof(read), &length));
    TEST_ASSERT_EQUAL_size_t(99U, length);
}

static void expect_next_text(struct fkv_iterator *iterator, const char *key, const char *value)
{
    uint8_t read_key[FKV_MAX_KEY_BYTES] = {0U};
    uint8_t read_value[FKV_MAX_VALUE_BYTES] = {0U};
    size_t key_length = 0U;
    size_t value_length = 0U;

    TEST_ASSERT_EQUAL(FKV_OK, fkv_iterator_next(iterator, read_key, sizeof(read_key), &key_length,
                                                read_value, sizeof(read_value), &value_length));
    TEST_ASSERT_EQUAL_size_t(strlen(key), key_length);
    TEST_ASSERT_EQUAL_MEMORY(key, read_key, key_length);
    TEST_ASSERT_EQUAL_size_t(strlen(value), value_length);
    TEST_ASSERT_EQUAL_MEMORY(value, read_value, value_length);
}

static void expect_iteration_end(struct fkv_iterator *iterator)
{
    uint8_t read_key[FKV_MAX_KEY_BYTES] = {0U};
    uint8_t read_value[FKV_MAX_VALUE_BYTES] = {0U};
    size_t key_length = 0U;
    size_t value_length = 0U;

    TEST_ASSERT_EQUAL(FKV_NOT_FOUND,
                      fkv_iterator_next(iterator, read_key, sizeof(read_key), &key_length,
                                        read_value, sizeof(read_value), &value_length));
    TEST_ASSERT_EQUAL_size_t(0U, key_length);
    TEST_ASSERT_EQUAL_size_t(0U, value_length);
}

/* The take copies "a" = "1" and "b" = "2". The store then changes "a", deletes "b" and adds "c",
 * and the snapshot still holds the two values of the take and no "c". */
static void test_snapshot_keeps_the_values_of_the_take_after_later_writes(void)
{
    struct fkv_store store;
    struct fkv_snapshot snapshot;

    create_store(&store);
    put_text(&store, "a", "1");
    put_text(&store, "b", "2");
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_take(&store, &snapshot));
    put_text(&store, "a", "3");
    TEST_ASSERT_EQUAL(FKV_OK, fkv_delete(&store, text_bytes("b"), 1U));
    put_text(&store, "c", "4");
    expect_snapshot_text(&snapshot, "a", "1");
    expect_snapshot_text(&snapshot, "b", "2");
    expect_snapshot_absent(&snapshot, "c");
    fixture_expect_value(&store, text_bytes("a"), 1U, text_bytes("3"), 1U);
    fixture_expect_absent(&store, text_bytes("b"), 1U);
    fixture_expect_value(&store, text_bytes("c"), 1U, text_bytes("4"), 1U);
}

static void test_snapshot_stays_readable_after_the_store_closes(void)
{
    struct fkv_store store;
    struct fkv_snapshot snapshot;
    struct fkv_iterator iterator;

    create_store(&store);
    put_text(&store, "a", "1");
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_take(&store, &snapshot));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    expect_snapshot_text(&snapshot, "a", "1");
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_iterator_begin_prefix(&snapshot, NULL, 0U, &iterator));
    expect_next_text(&iterator, "a", "1");
    expect_iteration_end(&iterator);
}

static void test_snapshot_of_an_empty_store_holds_no_key(void)
{
    struct fkv_store store;
    struct fkv_snapshot snapshot;
    struct fkv_iterator iterator;

    create_store(&store);
    memset(&snapshot, 0xA5, sizeof(snapshot));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_take(&store, &snapshot));
    expect_snapshot_absent(&snapshot, "a");
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_iterator_begin_prefix(&snapshot, NULL, 0U, &iterator));
    expect_iteration_end(&iterator);
}

/* Fills the store with FKV_MAX_KEYS keys: key i is the one byte i and its value the one byte
 * 0x80 + i. */
static void fill_store(struct fkv_store *store)
{
    for (size_t index = 0U; index < FKV_MAX_KEYS; ++index) {
        const uint8_t key = (uint8_t)index;
        const uint8_t value = (uint8_t)(0x80U + index);

        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, &key, 1U, &value, 1U));
    }
}

static void test_snapshot_of_a_full_store_holds_every_key(void)
{
    struct fkv_store store;
    struct fkv_snapshot snapshot;
    uint8_t value[1] = {0U};
    size_t length = 0U;

    create_store(&store);
    fill_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_take(&store, &snapshot));
    for (size_t index = 0U; index < FKV_MAX_KEYS; ++index) {
        const uint8_t key = (uint8_t)index;

        TEST_ASSERT_EQUAL(FKV_OK,
                          fkv_snapshot_get(&snapshot, &key, 1U, value, sizeof(value), &length));
        TEST_ASSERT_EQUAL_size_t(1U, length);
        TEST_ASSERT_EQUAL_HEX8((uint8_t)(0x80U + index), value[0]);
    }
}

/* The iteration over the snapshot of a full store returns its FKV_MAX_KEYS keys in byte order,
 * then the end. */
static void test_snapshot_iterator_returns_every_key_of_a_full_store_in_order(void)
{
    struct fkv_store store;
    struct fkv_snapshot snapshot;
    struct fkv_iterator iterator;
    uint8_t read_key[FKV_MAX_KEY_BYTES] = {0U};
    uint8_t read_value[FKV_MAX_VALUE_BYTES] = {0U};
    size_t key_length = 0U;
    size_t value_length = 0U;

    create_store(&store);
    fill_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_take(&store, &snapshot));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_iterator_begin_prefix(&snapshot, NULL, 0U, &iterator));
    for (size_t index = 0U; index < FKV_MAX_KEYS; ++index) {
        TEST_ASSERT_EQUAL(FKV_OK,
                          fkv_iterator_next(&iterator, read_key, sizeof(read_key), &key_length,
                                            read_value, sizeof(read_value), &value_length));
        TEST_ASSERT_EQUAL_size_t(1U, key_length);
        TEST_ASSERT_EQUAL_HEX8((uint8_t)index, read_key[0]);
        TEST_ASSERT_EQUAL_size_t(1U, value_length);
        TEST_ASSERT_EQUAL_HEX8((uint8_t)(0x80U + index), read_value[0]);
    }
    expect_iteration_end(&iterator);
}

/* A key of 1 byte holds an empty value, read with no value buffer, and a key of FKV_MAX_KEY_BYTES
 * holds a value of FKV_MAX_VALUE_BYTES. */
static void test_snapshot_get_reads_the_shortest_and_longest_keys_and_values(void)
{
    uint8_t long_key[FKV_MAX_KEY_BYTES];
    uint8_t long_value[FKV_MAX_VALUE_BYTES];
    uint8_t read[FKV_MAX_VALUE_BYTES] = {0U};
    struct fkv_store store;
    struct fkv_snapshot snapshot;
    size_t length = 99U;

    memset(long_key, 0x6B, sizeof(long_key));
    memset(long_value, 0x76, sizeof(long_value));
    create_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, text_bytes("e"), 1U, NULL, 0U));
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_put(&store, long_key, sizeof(long_key), long_value, sizeof(long_value)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_take(&store, &snapshot));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_get(&snapshot, text_bytes("e"), 1U, NULL, 0U, &length));
    TEST_ASSERT_EQUAL_size_t(0U, length);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_get(&snapshot, long_key, sizeof(long_key), read,
                                               sizeof(read), &length));
    TEST_ASSERT_EQUAL_size_t(64U, length);
    TEST_ASSERT_EQUAL_MEMORY(long_value, read, sizeof(long_value));
}

/* "abc" does not fit in 2 bytes: the get sets the length to 3 and copies nothing. It fits in 3. */
static void test_snapshot_get_with_a_capacity_below_the_value_length_returns_buffer_too_small(void)
{
    static const uint8_t untouched[3] = {0xEEU, 0xEEU, 0xEEU};
    uint8_t read[3] = {0xEEU, 0xEEU, 0xEEU};
    struct fkv_store store;
    struct fkv_snapshot snapshot;
    size_t length = 0U;

    create_store(&store);
    put_text(&store, "k", "abc");
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_take(&store, &snapshot));
    TEST_ASSERT_EQUAL(FKV_BUFFER_TOO_SMALL,
                      fkv_snapshot_get(&snapshot, text_bytes("k"), 1U, read, 2U, &length));
    TEST_ASSERT_EQUAL_size_t(3U, length);
    TEST_ASSERT_EQUAL_MEMORY(untouched, read, sizeof(read));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_get(&snapshot, text_bytes("k"), 1U, read, 3U, &length));
    TEST_ASSERT_EQUAL_size_t(3U, length);
    TEST_ASSERT_EQUAL_MEMORY("abc", read, 3U);
}

/* Each refused get leaves the length at 99. */
static void test_snapshot_get_refuses_invalid_arguments_and_leaves_the_length(void)
{
    static const uint8_t long_key[FKV_MAX_KEY_BYTES + 1U] = {0x6BU};
    uint8_t read[1] = {0U};
    struct fkv_store store;
    struct fkv_snapshot snapshot;
    size_t length = 99U;

    create_store(&store);
    put_text(&store, "k", "1");
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_take(&store, &snapshot));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT,
                      fkv_snapshot_get(NULL, text_bytes("k"), 1U, read, 1U, &length));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT,
                      fkv_snapshot_get(&snapshot, NULL, 1U, read, 1U, &length));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT,
                      fkv_snapshot_get(&snapshot, text_bytes("k"), 0U, read, 1U, &length));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT,
                      fkv_snapshot_get(&snapshot, long_key, 17U, read, 1U, &length));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT,
                      fkv_snapshot_get(&snapshot, text_bytes("k"), 1U, read, 1U, NULL));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT,
                      fkv_snapshot_get(&snapshot, text_bytes("k"), 1U, NULL, 1U, &length));
    TEST_ASSERT_EQUAL_size_t(99U, length);
}

/* Each refused take leaves the snapshot filled with 0xA5: a NULL store or snapshot, a store that
 * was never opened, and a closed store. */
static void
test_snapshot_take_refuses_null_arguments_and_a_closed_store_and_leaves_the_snapshot(void)
{
    struct fkv_store store;
    struct fkv_store never_opened;
    struct fkv_snapshot snapshot;
    struct fkv_snapshot untouched;

    memset(&never_opened, 0, sizeof(never_opened));
    memset(&snapshot, 0xA5, sizeof(snapshot));
    memset(&untouched, 0xA5, sizeof(untouched));
    create_store(&store);
    put_text(&store, "k", "1");
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_snapshot_take(NULL, &snapshot));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_snapshot_take(&store, NULL));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_snapshot_take(&never_opened, &snapshot));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_snapshot_take(&store, &snapshot));
    TEST_ASSERT_EQUAL_MEMORY(&untouched, &snapshot, sizeof(snapshot));
}

/* The take holds "a", "ab", "b", "ba" and "c". The store then adds "bb" and deletes "ab". The
 * prefix "b" of the snapshot returns "b" and "ba", and the range from "ab" to "c" returns "ab", "b"
 * and "ba". */
static void test_snapshot_iterator_walks_a_prefix_and_a_range_of_the_take(void)
{
    static const char *const keys[5] = {"a", "ab", "b", "ba", "c"};
    struct fkv_store store;
    struct fkv_snapshot snapshot;
    struct fkv_iterator iterator;

    create_store(&store);
    for (size_t index = 0U; index < 5U; ++index) {
        put_text(&store, keys[index], keys[index]);
    }
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_take(&store, &snapshot));
    put_text(&store, "bb", "bb");
    TEST_ASSERT_EQUAL(FKV_OK, fkv_delete(&store, text_bytes("ab"), 2U));
    TEST_ASSERT_EQUAL(
        FKV_OK, fkv_snapshot_iterator_begin_prefix(&snapshot, text_bytes("b"), 1U, &iterator));
    expect_next_text(&iterator, "b", "b");
    expect_next_text(&iterator, "ba", "ba");
    expect_iteration_end(&iterator);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_iterator_begin_range(&snapshot, text_bytes("ab"), 2U,
                                                                text_bytes("c"), 1U, &iterator));
    expect_next_text(&iterator, "ab", "ab");
    expect_next_text(&iterator, "b", "b");
    expect_next_text(&iterator, "ba", "ba");
    expect_iteration_end(&iterator);
}

/* A step whose key buffer is one byte short returns BUFFER_TOO_SMALL with both lengths and stays on
 * "ab", which the next step returns. */
static void test_snapshot_iterator_does_not_advance_when_a_buffer_is_too_small(void)
{
    uint8_t read_key[1] = {0U};
    uint8_t read_value[FKV_MAX_VALUE_BYTES] = {0U};
    struct fkv_store store;
    struct fkv_snapshot snapshot;
    struct fkv_iterator iterator;
    size_t key_length = 0U;
    size_t value_length = 0U;

    create_store(&store);
    put_text(&store, "ab", "xyz");
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_take(&store, &snapshot));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_iterator_begin_prefix(&snapshot, NULL, 0U, &iterator));
    TEST_ASSERT_EQUAL(FKV_BUFFER_TOO_SMALL,
                      fkv_iterator_next(&iterator, read_key, sizeof(read_key), &key_length,
                                        read_value, sizeof(read_value), &value_length));
    TEST_ASSERT_EQUAL_size_t(2U, key_length);
    TEST_ASSERT_EQUAL_size_t(3U, value_length);
    expect_next_text(&iterator, "ab", "xyz");
    expect_iteration_end(&iterator);
}

static void expect_begin_refused(enum fkv_status status, const struct fkv_iterator *iterator,
                                 const char *name)
{
    struct fkv_iterator untouched;

    memset(&untouched, 0xA5, sizeof(untouched));
    TEST_ASSERT_EQUAL_MESSAGE(FKV_INVALID_ARGUMENT, status, name);
    TEST_ASSERT_EQUAL_MEMORY_MESSAGE(&untouched, iterator, sizeof(untouched), name);
}

static void test_snapshot_iterator_begin_refuses_invalid_arguments_and_leaves_the_iterator(void)
{
    static const uint8_t long_bound[FKV_MAX_KEY_BYTES + 1U] = {0x61U};
    struct fkv_store store;
    struct fkv_snapshot snapshot;
    struct fkv_iterator iterator;

    create_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_take(&store, &snapshot));
    memset(&iterator, 0xA5, sizeof(iterator));
    expect_begin_refused(fkv_snapshot_iterator_begin_prefix(NULL, NULL, 0U, &iterator), &iterator,
                         "prefix, no snapshot");
    expect_begin_refused(fkv_snapshot_iterator_begin_prefix(&snapshot, long_bound, 17U, &iterator),
                         &iterator, "prefix of 17 bytes");
    expect_begin_refused(fkv_snapshot_iterator_begin_prefix(&snapshot, NULL, 1U, &iterator),
                         &iterator, "NULL prefix of 1 byte");
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT,
                      fkv_snapshot_iterator_begin_prefix(&snapshot, NULL, 0U, NULL));
    expect_begin_refused(fkv_snapshot_iterator_begin_range(NULL, NULL, 0U, NULL, 0U, &iterator),
                         &iterator, "range, no snapshot");
    expect_begin_refused(
        fkv_snapshot_iterator_begin_range(&snapshot, long_bound, 17U, NULL, 0U, &iterator),
        &iterator, "start of 17 bytes");
    expect_begin_refused(
        fkv_snapshot_iterator_begin_range(&snapshot, NULL, 0U, long_bound, 17U, &iterator),
        &iterator, "end of 17 bytes");
    expect_begin_refused(
        fkv_snapshot_iterator_begin_range(&snapshot, NULL, 1U, NULL, 0U, &iterator), &iterator,
        "NULL start of 1 byte");
    expect_begin_refused(
        fkv_snapshot_iterator_begin_range(&snapshot, NULL, 0U, NULL, 1U, &iterator), &iterator,
        "NULL end of 1 byte");
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT,
                      fkv_snapshot_iterator_begin_range(&snapshot, NULL, 0U, NULL, 0U, NULL));
}

/* The snapshot of a full store holds FKV_MAX_KEYS entries, and its get finds key 0x00 with value
 * 0x80. With an entry count of FKV_MAX_KEYS + 1, which no take writes, the get and both begin
 * functions refuse the snapshot and leave the length and the iterator as they were. */
static void test_snapshot_with_an_entry_count_above_the_key_capacity_is_refused(void)
{
    static const uint8_t key = 0x00U;
    struct fkv_store store;
    struct fkv_snapshot snapshot;
    struct fkv_iterator iterator;
    uint8_t value[1] = {0U};
    size_t length = 99U;

    create_store(&store);
    fill_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_take(&store, &snapshot));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_snapshot_get(&snapshot, &key, 1U, value, sizeof(value), &length));
    TEST_ASSERT_EQUAL_size_t(1U, length);
    TEST_ASSERT_EQUAL_HEX8(0x80U, value[0]);
    snapshot.table.entry_count = FKV_MAX_KEYS + 1U;
    length = 99U;
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT,
                      fkv_snapshot_get(&snapshot, &key, 1U, value, sizeof(value), &length));
    TEST_ASSERT_EQUAL_size_t(99U, length);
    memset(&iterator, 0xA5, sizeof(iterator));
    expect_begin_refused(fkv_snapshot_iterator_begin_prefix(&snapshot, NULL, 0U, &iterator),
                         &iterator, "prefix of an oversized snapshot");
    expect_begin_refused(
        fkv_snapshot_iterator_begin_range(&snapshot, NULL, 0U, NULL, 0U, &iterator), &iterator,
        "range of an oversized snapshot");
}

static const uint64_t seeds[] = {UINT64_C(0x5A17), UINT64_C(0xC0FFEE), UINT64_C(0x7A6E)};
#define SEED_COUNT      (sizeof(seeds) / sizeof(seeds[0]))
#define GENERATED_CASES 48U
/* The generated keys: "a" to "d", and the 36 two-byte keys from "aa" to "ff". */
#define GENERATED_KEY_COUNT     40U
#define GENERATED_SHORT_KEYS    4U
#define GENERATED_LETTERS       6U
#define GENERATED_KEY_MAX_BYTES 2U

/* A key of the model with its one-byte value. */
struct model_key {
    size_t length;
    uint8_t bytes[GENERATED_KEY_MAX_BYTES];
    uint8_t value;
};

/* The live keys of a store, sorted as the engine sorts them. */
struct model {
    size_t count;
    struct model_key keys[FKV_MAX_KEYS];
};

/* Writes the bytes of generated key index and returns its length. */
static size_t generated_key(size_t index, uint8_t *bytes)
{
    if (index < GENERATED_SHORT_KEYS) {
        bytes[0] = (uint8_t)(0x61U + index);
        return 1U;
    }
    bytes[0] = (uint8_t)(0x61U + ((index - GENERATED_SHORT_KEYS) / GENERATED_LETTERS));
    bytes[1] = (uint8_t)(0x61U + ((index - GENERATED_SHORT_KEYS) % GENERATED_LETTERS));
    return 2U;
}

/* The model's order: byte by byte, then the shorter key first. */
static int model_compare(const uint8_t *left, size_t left_length, const uint8_t *right,
                         size_t right_length)
{
    size_t common = left_length < right_length ? left_length : right_length;
    int bytes = memcmp(left, right, common);

    if (bytes != 0) {
        return bytes;
    }
    if (left_length == right_length) {
        return 0;
    }
    return left_length < right_length ? -1 : 1;
}

/* Returns the position of key in the model, or model->count when it is absent. */
static size_t model_find(const struct model *model, const uint8_t *key, size_t length)
{
    for (size_t position = 0U; position < model->count; ++position) {
        if (model_compare(model->keys[position].bytes, model->keys[position].length, key, length) ==
            0) {
            return position;
        }
    }
    return model->count;
}

/* Sets the value of a key, keeping the model sorted. */
static void model_put(struct model *model, const uint8_t *key, size_t length, uint8_t value)
{
    size_t position = 0U;

    while (position < model->count &&
           model_compare(model->keys[position].bytes, model->keys[position].length, key, length) <
               0) {
        ++position;
    }
    if (position == model->count || model_compare(model->keys[position].bytes,
                                                  model->keys[position].length, key, length) != 0) {
        memmove(&model->keys[position + 1U], &model->keys[position],
                (model->count - position) * sizeof(model->keys[0]));
        model->count += 1U;
        memcpy(model->keys[position].bytes, key, length);
        model->keys[position].length = length;
    }
    model->keys[position].value = value;
}

static void model_remove(struct model *model, size_t position)
{
    memmove(&model->keys[position], &model->keys[position + 1U],
            (model->count - position - 1U) * sizeof(model->keys[0]));
    model->count -= 1U;
}

/* Puts a generated key with the next value; seven writes in eight are puts. A put of a new key to a
 * full store is refused with CAPACITY, and the function then returns true. A delete removes a live
 * key drawn from the model; with no live key the write puts. */
static bool write_generated(struct input_generator *generator, struct fkv_store *store,
                            struct model *model, uint8_t *next_value, const char *message)
{
    uint8_t key[GENERATED_KEY_MAX_BYTES];
    size_t length =
        generated_key((size_t)input_generator_below(generator, GENERATED_KEY_COUNT), key);
    const bool deletes = input_generator_below(generator, 8U) == 0U && model->count > 0U;

    if (deletes) {
        size_t position = (size_t)input_generator_below(generator, model->count);

        TEST_ASSERT_EQUAL_MESSAGE(
            FKV_OK, fkv_delete(store, model->keys[position].bytes, model->keys[position].length),
            message);
        model_remove(model, position);
        return false;
    }
    if (model->count == FKV_MAX_KEYS && model_find(model, key, length) == model->count) {
        TEST_ASSERT_EQUAL_MESSAGE(FKV_CAPACITY, fkv_put(store, key, length, next_value, 1U),
                                  message);
        return true;
    }
    TEST_ASSERT_EQUAL_MESSAGE(FKV_OK, fkv_put(store, key, length, next_value, 1U), message);
    model_put(model, key, length, *next_value);
    *next_value = (uint8_t)(*next_value + 1U);
    return false;
}

/* Walks the whole snapshot and expects the keys and values of the model, in order, then the end;
 * then gets each generated key and expects its value, or NOT_FOUND when the model lacks it. */
static void expect_snapshot_matches(const struct fkv_snapshot *snapshot, const struct model *model,
                                    const char *message)
{
    struct fkv_iterator iterator;
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[FKV_MAX_VALUE_BYTES];
    size_t key_length = 0U;
    size_t value_length = 0U;

    TEST_ASSERT_EQUAL_MESSAGE(
        FKV_OK, fkv_snapshot_iterator_begin_prefix(snapshot, NULL, 0U, &iterator), message);
    for (size_t position = 0U; position < model->count; ++position) {
        TEST_ASSERT_EQUAL_MESSAGE(FKV_OK,
                                  fkv_iterator_next(&iterator, key, sizeof(key), &key_length, value,
                                                    sizeof(value), &value_length),
                                  message);
        TEST_ASSERT_EQUAL_size_t_MESSAGE(model->keys[position].length, key_length, message);
        TEST_ASSERT_EQUAL_MEMORY_MESSAGE(model->keys[position].bytes, key, key_length, message);
        TEST_ASSERT_EQUAL_size_t_MESSAGE(1U, value_length, message);
        TEST_ASSERT_EQUAL_HEX8_MESSAGE(model->keys[position].value, value[0], message);
    }
    TEST_ASSERT_EQUAL_MESSAGE(FKV_NOT_FOUND,
                              fkv_iterator_next(&iterator, key, sizeof(key), &key_length, value,
                                                sizeof(value), &value_length),
                              message);
    for (size_t index = 0U; index < GENERATED_KEY_COUNT; ++index) {
        size_t length = generated_key(index, key);
        size_t position = model_find(model, key, length);
        enum fkv_status status =
            fkv_snapshot_get(snapshot, key, length, value, sizeof(value), &value_length);

        TEST_ASSERT_EQUAL_MESSAGE(position == model->count ? FKV_NOT_FOUND : FKV_OK, status,
                                  message);
        if (position < model->count) {
            TEST_ASSERT_EQUAL_size_t_MESSAGE(1U, value_length, message);
            TEST_ASSERT_EQUAL_HEX8_MESSAGE(model->keys[position].value, value[0], message);
        }
    }
}

/* The classes that the generated cases reach. */
struct generated_classes {
    size_t changed_after_take;
    size_t deleted_after_take;
    size_t added_after_take;
    size_t capacity_refusals_after_take;
};

static void count_classes(const struct model *taken, const struct model *live,
                          struct generated_classes *classes)
{
    for (size_t position = 0U; position < taken->count; ++position) {
        size_t live_position =
            model_find(live, taken->keys[position].bytes, taken->keys[position].length);

        if (live_position == live->count) {
            classes->deleted_after_take += 1U;
        } else if (live->keys[live_position].value != taken->keys[position].value) {
            classes->changed_after_take += 1U;
        } else {
            /* The key keeps the value of the take. */
        }
    }
    for (size_t position = 0U; position < live->count; ++position) {
        if (model_find(taken, live->keys[position].bytes, live->keys[position].length) ==
            taken->count) {
            classes->added_after_take += 1U;
        }
    }
}

/* For each seed, 48 cases each make 0 to 8 generated writes, take a snapshot and copy the model,
 * make 1 to 8 more writes, and compare the snapshot with the copy. Its reference is the model,
 * sorted by the test's own comparison. The classes: a key changed, deleted or added after the take,
 * and a new key refused after the take because the store is full. */
static void test_snapshot_matches_a_model_of_the_take_after_generated_writes(void)
{
    struct generated_classes classes = {0U, 0U, 0U, 0U};

    for (size_t seed_index = 0U; seed_index < SEED_COUNT; ++seed_index) {
        struct input_generator generator = {seeds[seed_index]};
        struct model live = {0};
        struct fkv_store store;
        uint8_t next_value = 0U;

        create_store(&store);
        for (unsigned int case_index = 0U; case_index < GENERATED_CASES; ++case_index) {
            struct fkv_snapshot snapshot;
            struct model taken;
            char message[64];
            size_t before = (size_t)input_generator_below(&generator, 9U);
            size_t after = 1U + (size_t)input_generator_below(&generator, 8U);

            (void)snprintf(message, sizeof(message), "seed %llu, case %u",
                           (unsigned long long)seeds[seed_index], case_index);
            for (size_t write = 0U; write < before; ++write) {
                (void)write_generated(&generator, &store, &live, &next_value, message);
            }
            TEST_ASSERT_EQUAL_MESSAGE(FKV_OK, fkv_snapshot_take(&store, &snapshot), message);
            taken = live;
            for (size_t write = 0U; write < after; ++write) {
                classes.capacity_refusals_after_take +=
                    write_generated(&generator, &store, &live, &next_value, message) ? 1U : 0U;
            }
            count_classes(&taken, &live, &classes);
            expect_snapshot_matches(&snapshot, &taken, message);
        }
        fsim_device_destroy(test_device);
        test_device = NULL;
    }
    ASSERT_CLASS_REACHED(classes.changed_after_take);
    ASSERT_CLASS_REACHED(classes.deleted_after_take);
    ASSERT_CLASS_REACHED(classes.added_after_take);
    ASSERT_CLASS_REACHED(classes.capacity_refusals_after_take);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_snapshot_keeps_the_values_of_the_take_after_later_writes);
    RUN_TEST(test_snapshot_stays_readable_after_the_store_closes);
    RUN_TEST(test_snapshot_of_an_empty_store_holds_no_key);
    RUN_TEST(test_snapshot_of_a_full_store_holds_every_key);
    RUN_TEST(test_snapshot_iterator_returns_every_key_of_a_full_store_in_order);
    RUN_TEST(test_snapshot_get_reads_the_shortest_and_longest_keys_and_values);
    RUN_TEST(test_snapshot_get_with_a_capacity_below_the_value_length_returns_buffer_too_small);
    RUN_TEST(test_snapshot_get_refuses_invalid_arguments_and_leaves_the_length);
    RUN_TEST(test_snapshot_take_refuses_null_arguments_and_a_closed_store_and_leaves_the_snapshot);
    RUN_TEST(test_snapshot_iterator_walks_a_prefix_and_a_range_of_the_take);
    RUN_TEST(test_snapshot_iterator_does_not_advance_when_a_buffer_is_too_small);
    RUN_TEST(test_snapshot_iterator_begin_refuses_invalid_arguments_and_leaves_the_iterator);
    RUN_TEST(test_snapshot_with_an_entry_count_above_the_key_capacity_is_refused);
    RUN_TEST(test_snapshot_matches_a_model_of_the_take_after_generated_writes);
    return UNITY_END();
}
