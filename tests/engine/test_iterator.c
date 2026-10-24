#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <unity.h>

#include "engine_fixture.h"
#include "inexact_assertions.h"
#include "input_generator.h"

/* The key iterator. The fixture store holds the keys "a", "ab", "abc", "b", "ba" and "c", put in
 * another order, with the one-byte values "1" to "6" in key order. Keys come in ascending byte
 * order, a shorter key before a longer one that it begins.
 *
 * The generated test compares every iteration with a model written here: the keys put, sorted by
 * that order and filtered by the bound. */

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

static void create_store(struct fkv_store *store)
{
    test_device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, store);
    put_text(store, "ba", "5");
    put_text(store, "c", "6");
    put_text(store, "a", "1");
    put_text(store, "abc", "3");
    put_text(store, "ab", "2");
    put_text(store, "b", "4");
}

/* Steps the iterator and expects key and value. */
static void expect_next(struct fkv_iterator *iterator, const char *key, const char *value)
{
    uint8_t key_bytes[FKV_MAX_KEY_BYTES];
    uint8_t value_bytes[FKV_MAX_VALUE_BYTES];
    size_t key_length = 0U;
    size_t value_length = 0U;

    TEST_ASSERT_EQUAL_MESSAGE(FKV_OK,
                              fkv_iterator_next(iterator, key_bytes, sizeof(key_bytes), &key_length,
                                                value_bytes, sizeof(value_bytes), &value_length),
                              key);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(strlen(key), key_length, key);
    TEST_ASSERT_EQUAL_MEMORY_MESSAGE(key, key_bytes, key_length, key);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(strlen(value), value_length, key);
    TEST_ASSERT_EQUAL_MEMORY_MESSAGE(value, value_bytes, value_length, key);
}

/* Expects NOT_FOUND, with both lengths left as they were. */
static void expect_end(struct fkv_iterator *iterator)
{
    uint8_t key_bytes[FKV_MAX_KEY_BYTES];
    uint8_t value_bytes[FKV_MAX_VALUE_BYTES];
    size_t key_length = 99U;
    size_t value_length = 99U;

    TEST_ASSERT_EQUAL(FKV_NOT_FOUND,
                      fkv_iterator_next(iterator, key_bytes, sizeof(key_bytes), &key_length,
                                        value_bytes, sizeof(value_bytes), &value_length));
    TEST_ASSERT_EQUAL_UINT(99U, key_length);
    TEST_ASSERT_EQUAL_UINT(99U, value_length);
}

static void begin_prefix(const struct fkv_store *store, const char *prefix,
                         struct fkv_iterator *iterator)
{
    TEST_ASSERT_EQUAL(
        FKV_OK, fkv_iterator_begin_prefix(store, text_bytes(prefix), strlen(prefix), iterator));
}

/* Starts a range; an empty text leaves that end open. */
static void begin_range(const struct fkv_store *store, const char *start, const char *end,
                        struct fkv_iterator *iterator)
{
    TEST_ASSERT_EQUAL(FKV_OK, fkv_iterator_begin_range(store, text_bytes(start), strlen(start),
                                                       text_bytes(end), strlen(end), iterator));
}

static void test_iterator_with_an_empty_prefix_visits_every_key_in_byte_order(void)
{
    struct fkv_store store;
    struct fkv_iterator iterator;

    create_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_iterator_begin_prefix(&store, NULL, 0U, &iterator));
    expect_next(&iterator, "a", "1");
    expect_next(&iterator, "ab", "2");
    expect_next(&iterator, "abc", "3");
    expect_next(&iterator, "b", "4");
    expect_next(&iterator, "ba", "5");
    expect_next(&iterator, "c", "6");
    expect_end(&iterator);
}

static void test_iterator_visits_the_keys_that_begin_with_the_prefix(void)
{
    struct fkv_store store;
    struct fkv_iterator iterator;

    create_store(&store);
    begin_prefix(&store, "a", &iterator);
    expect_next(&iterator, "a", "1");
    expect_next(&iterator, "ab", "2");
    expect_next(&iterator, "abc", "3");
    expect_end(&iterator);
    begin_prefix(&store, "ab", &iterator);
    expect_next(&iterator, "ab", "2");
    expect_next(&iterator, "abc", "3");
    expect_end(&iterator);
    begin_prefix(&store, "ba", &iterator);
    expect_next(&iterator, "ba", "5");
    expect_end(&iterator);
}

/* "abcd" is longer than every key it would begin, "0" sorts before every key and "d" after. */
static void test_iterator_with_a_prefix_that_begins_no_key_finds_nothing(void)
{
    struct fkv_store store;
    struct fkv_iterator iterator;

    create_store(&store);
    begin_prefix(&store, "abcd", &iterator);
    expect_end(&iterator);
    begin_prefix(&store, "0", &iterator);
    expect_end(&iterator);
    begin_prefix(&store, "d", &iterator);
    expect_end(&iterator);
}

/* Keys of 15 and 16 bytes: a prefix of 16 bytes matches only the key it equals, one of 15 bytes
 * matches all three. */
static void test_iterator_prefix_of_the_longest_key_length_matches_the_equal_key_only(void)
{
    struct fkv_store store;
    struct fkv_iterator iterator;

    create_store(&store);
    put_text(&store, "pppppppppppppppq", "Q");
    put_text(&store, "pppppppppppppppp", "P");
    put_text(&store, "ppppppppppppppp", "F");
    begin_prefix(&store, "pppppppppppppppp", &iterator);
    expect_next(&iterator, "pppppppppppppppp", "P");
    expect_end(&iterator);
    begin_prefix(&store, "ppppppppppppppp", &iterator);
    expect_next(&iterator, "ppppppppppppppp", "F");
    expect_next(&iterator, "pppppppppppppppp", "P");
    expect_next(&iterator, "pppppppppppppppq", "Q");
    expect_end(&iterator);
}

static void test_iterator_range_includes_its_start_and_excludes_its_end(void)
{
    struct fkv_store store;
    struct fkv_iterator iterator;

    create_store(&store);
    begin_range(&store, "ab", "b", &iterator);
    expect_next(&iterator, "ab", "2");
    expect_next(&iterator, "abc", "3");
    expect_end(&iterator);
    begin_range(&store, "abc", "ba", &iterator);
    expect_next(&iterator, "abc", "3");
    expect_next(&iterator, "b", "4");
    expect_end(&iterator);
}

static void test_iterator_range_with_an_open_end_reaches_the_first_or_the_last_key(void)
{
    struct fkv_store store;
    struct fkv_iterator iterator;

    create_store(&store);
    begin_range(&store, "b", "", &iterator);
    expect_next(&iterator, "b", "4");
    expect_next(&iterator, "ba", "5");
    expect_next(&iterator, "c", "6");
    expect_end(&iterator);
    begin_range(&store, "", "ab", &iterator);
    expect_next(&iterator, "a", "1");
    expect_end(&iterator);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_iterator_begin_range(&store, NULL, 0U, NULL, 0U, &iterator));
    expect_next(&iterator, "a", "1");
    expect_next(&iterator, "ab", "2");
    expect_next(&iterator, "abc", "3");
    expect_next(&iterator, "b", "4");
    expect_next(&iterator, "ba", "5");
    expect_next(&iterator, "c", "6");
    expect_end(&iterator);
}

static void test_iterator_range_whose_start_is_not_below_its_end_is_empty(void)
{
    struct fkv_store store;
    struct fkv_iterator iterator;

    create_store(&store);
    begin_range(&store, "b", "b", &iterator);
    expect_end(&iterator);
    begin_range(&store, "c", "a", &iterator);
    expect_end(&iterator);
}

/* Both bounds 16 bytes long: the start is included and the end excluded. */
static void test_iterator_range_bounds_of_the_longest_key_length(void)
{
    struct fkv_store store;
    struct fkv_iterator iterator;

    create_store(&store);
    put_text(&store, "pppppppppppppppq", "Q");
    put_text(&store, "pppppppppppppppp", "P");
    put_text(&store, "ppppppppppppppp", "F");
    begin_range(&store, "pppppppppppppppp", "pppppppppppppppq", &iterator);
    expect_next(&iterator, "pppppppppppppppp", "P");
    expect_end(&iterator);
}

/* After "a", "aa" is added after it and "ab" deleted, so "aa" comes next. After "aa", "a0" is added
 * before it and is not returned, "abd" is added after it and is, and the new value of "b" is
 * returned. */
static void test_iterator_returns_keys_added_and_skips_keys_deleted_between_steps(void)
{
    struct fkv_store store;
    struct fkv_iterator iterator;

    create_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_iterator_begin_prefix(&store, NULL, 0U, &iterator));
    expect_next(&iterator, "a", "1");
    put_text(&store, "aa", "7");
    TEST_ASSERT_EQUAL(FKV_OK, fkv_delete(&store, text_bytes("ab"), 2U));
    expect_next(&iterator, "aa", "7");
    put_text(&store, "a0", "8");
    put_text(&store, "abd", "9");
    put_text(&store, "b", "X");
    expect_next(&iterator, "abc", "3");
    expect_next(&iterator, "abd", "9");
    expect_next(&iterator, "b", "X");
    expect_next(&iterator, "ba", "5");
    expect_next(&iterator, "c", "6");
    expect_end(&iterator);
}

static void test_iterator_at_its_end_returns_a_key_added_later(void)
{
    struct fkv_store store;
    struct fkv_iterator iterator;

    create_store(&store);
    begin_prefix(&store, "ab", &iterator);
    expect_next(&iterator, "ab", "2");
    expect_next(&iterator, "abc", "3");
    expect_end(&iterator);
    put_text(&store, "abd", "9");
    expect_next(&iterator, "abd", "9");
    expect_end(&iterator);
}

/* A key buffer of 0 bytes and then a value buffer of 0 bytes are each too small for "a" and "1":
 * both lengths are set and the iterator stays on "a". Buffers of exactly 1 byte then hold them. */
static void test_iterator_does_not_advance_when_a_buffer_is_too_small(void)
{
    struct fkv_store store;
    struct fkv_iterator iterator;
    uint8_t key[1] = {0U};
    uint8_t value[1] = {0U};
    size_t key_length = 0U;
    size_t value_length = 0U;

    create_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_iterator_begin_prefix(&store, NULL, 0U, &iterator));
    TEST_ASSERT_EQUAL(FKV_BUFFER_TOO_SMALL, fkv_iterator_next(&iterator, NULL, 0U, &key_length,
                                                              value, 1U, &value_length));
    TEST_ASSERT_EQUAL_UINT(1U, key_length);
    TEST_ASSERT_EQUAL_UINT(1U, value_length);
    TEST_ASSERT_EQUAL_HEX8(0x00U, value[0]);
    key_length = 0U;
    value_length = 0U;
    TEST_ASSERT_EQUAL(FKV_BUFFER_TOO_SMALL,
                      fkv_iterator_next(&iterator, key, 1U, &key_length, NULL, 0U, &value_length));
    TEST_ASSERT_EQUAL_UINT(1U, key_length);
    TEST_ASSERT_EQUAL_UINT(1U, value_length);
    TEST_ASSERT_EQUAL_HEX8(0x00U, key[0]);
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_iterator_next(&iterator, key, 1U, &key_length, value, 1U, &value_length));
    TEST_ASSERT_EQUAL_HEX8(0x61U, key[0]);
    TEST_ASSERT_EQUAL_HEX8(0x31U, value[0]);
    expect_next(&iterator, "ab", "2");
}

static void test_iterator_returns_an_empty_value_without_a_value_buffer(void)
{
    struct fkv_store store;
    struct fkv_iterator iterator;
    uint8_t key[1] = {0U};
    size_t key_length = 0U;
    size_t value_length = 99U;

    create_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, text_bytes("e"), 1U, NULL, 0U));
    begin_range(&store, "e", "", &iterator);
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_iterator_next(&iterator, key, 1U, &key_length, NULL, 0U, &value_length));
    TEST_ASSERT_EQUAL_HEX8(0x65U, key[0]);
    TEST_ASSERT_EQUAL_UINT(1U, key_length);
    TEST_ASSERT_EQUAL_UINT(0U, value_length);
    expect_end(&iterator);
}

/* Fills iterator with a pattern, expects begin to return INVALID_ARGUMENT, and expects the pattern
 * to remain. */
static void expect_begin_refused(enum fkv_status status, const struct fkv_iterator *iterator,
                                 const char *name)
{
    struct fkv_iterator untouched;

    memset(&untouched, 0xA5, sizeof(untouched));
    TEST_ASSERT_EQUAL_MESSAGE(FKV_INVALID_ARGUMENT, status, name);
    TEST_ASSERT_EQUAL_MEMORY_MESSAGE(&untouched, iterator, sizeof(untouched), name);
}

static void test_iterator_begin_refuses_invalid_arguments_and_leaves_the_iterator(void)
{
    static const uint8_t long_bound[FKV_MAX_KEY_BYTES + 1U] = {0x61U};
    struct fkv_store store;
    struct fkv_iterator iterator;

    create_store(&store);
    memset(&iterator, 0xA5, sizeof(iterator));
    expect_begin_refused(fkv_iterator_begin_prefix(NULL, NULL, 0U, &iterator), &iterator,
                         "prefix, no store");
    expect_begin_refused(fkv_iterator_begin_prefix(&store, long_bound, 17U, &iterator), &iterator,
                         "prefix of 17 bytes");
    expect_begin_refused(fkv_iterator_begin_prefix(&store, NULL, 1U, &iterator), &iterator,
                         "NULL prefix of 1 byte");
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_iterator_begin_prefix(&store, NULL, 0U, NULL));
    expect_begin_refused(fkv_iterator_begin_range(NULL, NULL, 0U, NULL, 0U, &iterator), &iterator,
                         "range, no store");
    expect_begin_refused(fkv_iterator_begin_range(&store, long_bound, 17U, NULL, 0U, &iterator),
                         &iterator, "start of 17 bytes");
    expect_begin_refused(fkv_iterator_begin_range(&store, NULL, 0U, long_bound, 17U, &iterator),
                         &iterator, "end of 17 bytes");
    expect_begin_refused(fkv_iterator_begin_range(&store, NULL, 1U, NULL, 0U, &iterator), &iterator,
                         "NULL start of 1 byte");
    expect_begin_refused(fkv_iterator_begin_range(&store, NULL, 0U, NULL, 1U, &iterator), &iterator,
                         "NULL end of 1 byte");
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT,
                      fkv_iterator_begin_range(&store, NULL, 0U, NULL, 0U, NULL));
}

/* Each refused step leaves the iterator on "a". A zeroed iterator has no store. */
static void test_iterator_next_refuses_invalid_arguments(void)
{
    struct fkv_store store;
    struct fkv_iterator iterator;
    struct fkv_iterator zeroed;
    uint8_t key[1] = {0U};
    uint8_t value[1] = {0U};
    size_t key_length = 0U;
    size_t value_length = 0U;

    create_store(&store);
    memset(&zeroed, 0, sizeof(zeroed));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_iterator_begin_prefix(&store, NULL, 0U, &iterator));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT,
                      fkv_iterator_next(NULL, key, 1U, &key_length, value, 1U, &value_length));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT,
                      fkv_iterator_next(&iterator, key, 1U, NULL, value, 1U, &value_length));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT,
                      fkv_iterator_next(&iterator, key, 1U, &key_length, value, 1U, NULL));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_iterator_next(&iterator, NULL, 1U, &key_length,
                                                              value, 1U, &value_length));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT,
                      fkv_iterator_next(&iterator, key, 1U, &key_length, NULL, 1U, &value_length));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT,
                      fkv_iterator_next(&zeroed, key, 1U, &key_length, value, 1U, &value_length));
    TEST_ASSERT_EQUAL_UINT(0U, key_length);
    TEST_ASSERT_EQUAL_UINT(0U, value_length);
    expect_next(&iterator, "a", "1");
}

static void test_iterator_on_a_closed_store_returns_not_open(void)
{
    struct fkv_store store;
    struct fkv_iterator iterator;
    struct fkv_iterator refused;
    struct fkv_iterator untouched;
    uint8_t key[1] = {0U};
    uint8_t value[1] = {0U};
    size_t key_length = 0U;
    size_t value_length = 0U;

    create_store(&store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_iterator_begin_prefix(&store, NULL, 0U, &iterator));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN,
                      fkv_iterator_next(&iterator, key, 1U, &key_length, value, 1U, &value_length));
    TEST_ASSERT_EQUAL_UINT(0U, key_length);
    memset(&refused, 0xA5, sizeof(refused));
    memset(&untouched, 0xA5, sizeof(untouched));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_iterator_begin_prefix(&store, NULL, 0U, &refused));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_iterator_begin_range(&store, NULL, 0U, NULL, 0U, &refused));
    TEST_ASSERT_EQUAL_MEMORY(&untouched, &refused, sizeof(refused));
}

static const uint64_t seeds[] = {UINT64_C(0x17), UINT64_C(0x5EED17), UINT64_C(0xA11CE)};
#define SEED_COUNT          (sizeof(seeds) / sizeof(seeds[0]))
#define GENERATED_CASES     64U
#define GENERATED_KEY_BYTES 3U

/* A key of the model: up to three bytes from "abc", with a one-byte value. */
struct model_key {
    size_t length;
    uint8_t value;
    uint8_t bytes[GENERATED_KEY_BYTES];
};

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

/* Draws 1 to 3 bytes from "abc", or 0 to 3 bytes from "abcd" for a bound. */
static size_t draw_text(struct input_generator *generator, uint8_t *bytes, bool bound)
{
    size_t length = bound ? (size_t)input_generator_below(generator, GENERATED_KEY_BYTES + 1U)
                          : 1U + (size_t)input_generator_below(generator, GENERATED_KEY_BYTES);

    for (size_t index = 0U; index < length; ++index) {
        bytes[index] = (uint8_t)(0x61U + input_generator_below(generator, bound ? 4U : 3U));
    }
    return length;
}

/* Sets the value of key in the model, keeping it sorted. */
static void model_put(struct model_key *model, size_t *count, const uint8_t *key, size_t length,
                      uint8_t value)
{
    size_t position = 0U;

    while (position < *count &&
           model_compare(model[position].bytes, model[position].length, key, length) < 0) {
        ++position;
    }
    if (position == *count ||
        model_compare(model[position].bytes, model[position].length, key, length) != 0) {
        memmove(&model[position + 1U], &model[position], (*count - position) * sizeof(*model));
        *count += 1U;
        memcpy(model[position].bytes, key, length);
        model[position].length = length;
    }
    model[position].value = value;
}

/* The bound of one generated case. */
struct generated_bound {
    bool by_prefix;
    uint8_t first[GENERATED_KEY_BYTES];
    size_t first_length;
    uint8_t end[GENERATED_KEY_BYTES];
    size_t end_length;
};

static bool model_within(const struct model_key *key, const struct generated_bound *bound)
{
    if (bound->by_prefix) {
        return key->length >= bound->first_length &&
               memcmp(key->bytes, bound->first, bound->first_length) == 0;
    }
    return (bound->first_length == 0U ||
            model_compare(key->bytes, key->length, bound->first, bound->first_length) >= 0) &&
           (bound->end_length == 0U ||
            model_compare(key->bytes, key->length, bound->end, bound->end_length) < 0);
}

/* Steps the iterator and expects the model key. */
static void expect_model_next(struct fkv_iterator *iterator, const struct model_key *expected,
                              const char *message)
{
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[FKV_MAX_VALUE_BYTES];
    size_t key_length = 0U;
    size_t value_length = 0U;

    TEST_ASSERT_EQUAL_MESSAGE(FKV_OK,
                              fkv_iterator_next(iterator, key, sizeof(key), &key_length, value,
                                                sizeof(value), &value_length),
                              message);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(expected->length, key_length, message);
    TEST_ASSERT_EQUAL_MEMORY_MESSAGE(expected->bytes, key, key_length, message);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(1U, value_length, message);
    TEST_ASSERT_EQUAL_HEX8_MESSAGE(expected->value, value[0], message);
}

/* Iterates over bound and expects exactly the model's keys within it, in order, then the end.
 * Returns their number. */
static size_t expect_generated_case(const struct fkv_store *store, const struct model_key *model,
                                    size_t model_count, const struct generated_bound *bound,
                                    const char *message)
{
    struct fkv_iterator iterator;
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[FKV_MAX_VALUE_BYTES];
    size_t key_length = 0U;
    size_t value_length = 0U;
    size_t matched = 0U;

    if (bound->by_prefix) {
        TEST_ASSERT_EQUAL_MESSAGE(
            FKV_OK, fkv_iterator_begin_prefix(store, bound->first, bound->first_length, &iterator),
            message);
    } else {
        TEST_ASSERT_EQUAL_MESSAGE(FKV_OK,
                                  fkv_iterator_begin_range(store, bound->first, bound->first_length,
                                                           bound->end, bound->end_length,
                                                           &iterator),
                                  message);
    }
    for (size_t index = 0U; index < model_count; ++index) {
        if (model_within(&model[index], bound)) {
            expect_model_next(&iterator, &model[index], message);
            ++matched;
        }
    }
    TEST_ASSERT_EQUAL_MESSAGE(FKV_NOT_FOUND,
                              fkv_iterator_next(&iterator, key, sizeof(key), &key_length, value,
                                                sizeof(value), &value_length),
                              message);
    return matched;
}

static void draw_bound(struct input_generator *generator, struct generated_bound *bound)
{
    bound->by_prefix = input_generator_below(generator, 2U) == 1U;
    bound->first_length = draw_text(generator, bound->first, true);
    bound->end_length = bound->by_prefix ? 0U : draw_text(generator, bound->end, true);
}

/* The classes that the generated cases reach. */
struct generated_classes {
    size_t empty_results;
    size_t every_key_results;
    size_t prefixes_equal_to_a_key;
    size_t reversed_ranges;
    size_t open_starts;
    size_t open_ends;
};

/* Puts up to 32 keys of 1 to 3 bytes from "abc" with one-byte values into the store and the model.
 */
static void put_generated_keys(struct input_generator *generator, struct fkv_store *store,
                               struct model_key *model, size_t *model_count)
{
    size_t put_count = (size_t)input_generator_below(generator, FKV_MAX_KEYS + 1U);

    for (size_t put = 0U; put < put_count; ++put) {
        uint8_t key[GENERATED_KEY_BYTES];
        size_t length = draw_text(generator, key, false);
        uint8_t value = (uint8_t)put;

        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, key, length, &value, 1U));
        model_put(model, model_count, key, length, value);
    }
}

static bool prefix_equals_a_key(const struct generated_bound *bound, const struct model_key *model,
                                size_t model_count)
{
    for (size_t index = 0U; index < model_count; ++index) {
        if (model_compare(model[index].bytes, model[index].length, bound->first,
                          bound->first_length) == 0) {
            return true;
        }
    }
    return false;
}

/* Counts the classes that one case reached; matched is the number of model keys within its bound.
 */
static void count_classes(const struct generated_bound *bound, const struct model_key *model,
                          size_t model_count, size_t matched, struct generated_classes *classes)
{
    classes->empty_results += matched == 0U ? 1U : 0U;
    classes->every_key_results += matched == model_count && model_count > 0U ? 1U : 0U;
    if (bound->by_prefix) {
        classes->prefixes_equal_to_a_key +=
            prefix_equals_a_key(bound, model, model_count) ? 1U : 0U;
        return;
    }
    classes->reversed_ranges +=
        bound->first_length > 0U && bound->end_length > 0U &&
                model_compare(bound->first, bound->first_length, bound->end, bound->end_length) >= 0
            ? 1U
            : 0U;
    classes->open_starts += bound->first_length == 0U ? 1U : 0U;
    classes->open_ends += bound->end_length == 0U ? 1U : 0U;
}

/* For each seed, up to 32 keys of 1 to 3 bytes from "abc" are put with one-byte values, then 64
 * prefixes and ranges of 0 to 3 bytes from "abcd" are iterated and compared with the model. The
 * classes: an empty result, every key, a prefix equal to a key, a range whose start is not below
 * its end, and an open start and an open end. */
static void test_iterator_matches_a_sorted_model_on_generated_keys_and_bounds(void)
{
    struct generated_classes classes = {0U, 0U, 0U, 0U, 0U, 0U};

    for (size_t seed_index = 0U; seed_index < SEED_COUNT; ++seed_index) {
        struct input_generator generator = {seeds[seed_index]};
        struct model_key model[FKV_MAX_KEYS];
        size_t model_count = 0U;
        struct fkv_store store;

        test_device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, &store);
        put_generated_keys(&generator, &store, model, &model_count);
        for (unsigned int case_index = 0U; case_index < GENERATED_CASES; ++case_index) {
            struct generated_bound bound;
            char message[64];

            draw_bound(&generator, &bound);
            (void)snprintf(message, sizeof(message), "seed %llu, case %u",
                           (unsigned long long)seeds[seed_index], case_index);
            count_classes(&bound, model, model_count,
                          expect_generated_case(&store, model, model_count, &bound, message),
                          &classes);
        }
        fsim_device_destroy(test_device);
        test_device = NULL;
    }
    ASSERT_CLASS_REACHED(classes.empty_results);
    ASSERT_CLASS_REACHED(classes.every_key_results);
    ASSERT_CLASS_REACHED(classes.prefixes_equal_to_a_key);
    ASSERT_CLASS_REACHED(classes.reversed_ranges);
    ASSERT_CLASS_REACHED(classes.open_starts);
    ASSERT_CLASS_REACHED(classes.open_ends);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_iterator_with_an_empty_prefix_visits_every_key_in_byte_order);
    RUN_TEST(test_iterator_visits_the_keys_that_begin_with_the_prefix);
    RUN_TEST(test_iterator_with_a_prefix_that_begins_no_key_finds_nothing);
    RUN_TEST(test_iterator_prefix_of_the_longest_key_length_matches_the_equal_key_only);
    RUN_TEST(test_iterator_range_includes_its_start_and_excludes_its_end);
    RUN_TEST(test_iterator_range_with_an_open_end_reaches_the_first_or_the_last_key);
    RUN_TEST(test_iterator_range_whose_start_is_not_below_its_end_is_empty);
    RUN_TEST(test_iterator_range_bounds_of_the_longest_key_length);
    RUN_TEST(test_iterator_returns_keys_added_and_skips_keys_deleted_between_steps);
    RUN_TEST(test_iterator_at_its_end_returns_a_key_added_later);
    RUN_TEST(test_iterator_does_not_advance_when_a_buffer_is_too_small);
    RUN_TEST(test_iterator_returns_an_empty_value_without_a_value_buffer);
    RUN_TEST(test_iterator_begin_refuses_invalid_arguments_and_leaves_the_iterator);
    RUN_TEST(test_iterator_next_refuses_invalid_arguments);
    RUN_TEST(test_iterator_on_a_closed_store_returns_not_open);
    RUN_TEST(test_iterator_matches_a_sorted_model_on_generated_keys_and_bounds);
    return UNITY_END();
}
