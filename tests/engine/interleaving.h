#ifndef FLASHKV_TESTS_ENGINE_INTERLEAVING_H
#define FLASHKV_TESTS_ENGINE_INTERLEAVING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <flashkv/lock_port.h>

/* A test utility that runs a reader at every point where a reader task can run while the writer
 * works: before each flash call of the writer, and right after each release of the store's lock by
 * the writer. The writer changes the entries and the open flag only while it holds the lock, and
 * makes no flash call while it holds it, so these points see every state that a reader can see.
 *
 * The utility wraps the flash port and supplies the lock port of the store. A test arms it with
 * the store, the kind of reader, and the states before and after the write. At each point the
 * reader reads the whole store and records what it saw: 'B' for the state before, 'A' for the state
 * after, 'C' for a closed store and 'X' for any other state; a state equal to both is 'B'. The
 * kinds of the points go to `kinds`, 'F' for a flash call and 'R' for a release, and the
 * observations to `observations`, as strings of the first INTERLEAVING_MAX_POINTS points;
 * `point_count` counts every point. The utility also counts the flash calls made while the lock is
 * held and the acquires of a held lock. The reader's own lock calls are not points. */

#define INTERLEAVING_MAX_POINTS 64U

/* A key and its value in an expected state. */
struct interleaving_entry {
    size_t key_length;
    uint8_t key[FKV_MAX_KEY_BYTES];
    size_t value_length;
    uint8_t value[FKV_MAX_VALUE_BYTES];
};

/* An expected state of the store: its entries, sorted as the engine sorts them. */
struct interleaving_state {
    size_t count;
    struct interleaving_entry entries[FKV_MAX_KEYS];
};

/* How the reader reads the whole store at a point. */
enum interleaving_reader {
    /* fkv_get of every key of the states before and after. */
    INTERLEAVING_READ_BY_GET,
    /* An iteration over every key of the store. */
    INTERLEAVING_READ_BY_ITERATION,
    /* fkv_snapshot_take, then an iteration over every key of the snapshot. */
    INTERLEAVING_READ_BY_SNAPSHOT
};
#define INTERLEAVING_READER_COUNT 3U

struct interleaving {
    struct fkv_flash_port inner;
    const struct fkv_store *store;
    enum interleaving_reader reader;
    const struct interleaving_state *before;
    const struct interleaving_state *after;
    bool armed;
    bool held;
    bool reading;
    size_t flash_calls_under_lock;
    size_t acquires_while_held;
    size_t point_count;
    char kinds[INTERLEAVING_MAX_POINTS + 1U];
    char observations[INTERLEAVING_MAX_POINTS + 1U];
};

/* Appends a key and its value to state; the caller appends the keys in the engine's order. */
static inline void interleaving_state_add(struct interleaving_state *state, const uint8_t *key,
                                          size_t key_length, const uint8_t *value,
                                          size_t value_length)
{
    struct interleaving_entry *entry = &state->entries[state->count];

    entry->key_length = key_length;
    memcpy(entry->key, key, key_length);
    entry->value_length = value_length;
    if (value_length > 0U) {
        memcpy(entry->value, value, value_length);
    }
    state->count += 1U;
}

static inline bool interleaving_entries_equal(const struct interleaving_entry *left,
                                              const struct interleaving_entry *right)
{
    return left->key_length == right->key_length &&
           memcmp(left->key, right->key, left->key_length) == 0 &&
           left->value_length == right->value_length &&
           memcmp(left->value, right->value, left->value_length) == 0;
}

static inline bool interleaving_states_equal(const struct interleaving_state *left,
                                             const struct interleaving_state *right)
{
    if (left->count != right->count) {
        return false;
    }
    for (size_t index = 0U; index < left->count; ++index) {
        if (!interleaving_entries_equal(&left->entries[index], &right->entries[index])) {
            return false;
        }
    }
    return true;
}

/* Classifies an observed state of an open store. */
static inline char interleaving_classify(const struct interleaving *interleaving,
                                         const struct interleaving_state *observed)
{
    if (interleaving_states_equal(observed, interleaving->before)) {
        return 'B';
    }
    return interleaving_states_equal(observed, interleaving->after) ? 'A' : 'X';
}

/* Steps iterator to its end and collects the keys and values it returns. Returns false when a step
 * fails or returns more than FKV_MAX_KEYS keys. */
static inline bool interleaving_collect(struct fkv_iterator *iterator,
                                        struct interleaving_state *observed)
{
    struct interleaving_entry entry;

    observed->count = 0U;
    while (true) {
        const enum fkv_status status =
            fkv_iterator_next(iterator, entry.key, sizeof(entry.key), &entry.key_length,
                              entry.value, sizeof(entry.value), &entry.value_length);

        if (status != FKV_OK) {
            return status == FKV_NOT_FOUND;
        }
        if (observed->count == FKV_MAX_KEYS) {
            return false;
        }
        observed->entries[observed->count] = entry;
        observed->count += 1U;
    }
}

static inline char interleaving_observe_by_iteration(const struct interleaving *interleaving)
{
    struct interleaving_state observed;
    struct fkv_iterator iterator;
    const enum fkv_status status =
        fkv_iterator_begin_prefix(interleaving->store, NULL, 0U, &iterator);

    if (status == FKV_NOT_OPEN) {
        return 'C';
    }
    if (status != FKV_OK || !interleaving_collect(&iterator, &observed)) {
        return 'X';
    }
    return interleaving_classify(interleaving, &observed);
}

static inline char interleaving_observe_by_snapshot(const struct interleaving *interleaving)
{
    struct fkv_snapshot snapshot;
    struct interleaving_state observed;
    struct fkv_iterator iterator;
    const enum fkv_status status = fkv_snapshot_take(interleaving->store, &snapshot);

    if (status == FKV_NOT_OPEN) {
        return 'C';
    }
    if (status != FKV_OK ||
        fkv_snapshot_iterator_begin_prefix(&snapshot, NULL, 0U, &iterator) != FKV_OK ||
        !interleaving_collect(&iterator, &observed)) {
        return 'X';
    }
    return interleaving_classify(interleaving, &observed);
}

/* Reports whether a get of key that returned status, value and length agrees with state. */
static inline bool interleaving_get_agrees(const struct interleaving_state *state,
                                           const struct interleaving_entry *got,
                                           enum fkv_status status)
{
    for (size_t index = 0U; index < state->count; ++index) {
        const struct interleaving_entry *entry = &state->entries[index];

        if (entry->key_length == got->key_length &&
            memcmp(entry->key, got->key, got->key_length) == 0) {
            return status == FKV_OK && interleaving_entries_equal(entry, got);
        }
    }
    return status == FKV_NOT_FOUND;
}

/* Gets each key of side and compares the results with both states. Returns false when the store
 * is closed. */
static inline bool interleaving_get_side(const struct interleaving *interleaving,
                                         const struct interleaving_state *side,
                                         bool *matches_before, bool *matches_after)
{
    for (size_t index = 0U; index < side->count; ++index) {
        struct interleaving_entry got = side->entries[index];
        const enum fkv_status status = fkv_get(interleaving->store, got.key, got.key_length,
                                               got.value, sizeof(got.value), &got.value_length);

        if (status == FKV_NOT_OPEN) {
            return false;
        }
        *matches_before =
            *matches_before && interleaving_get_agrees(interleaving->before, &got, status);
        *matches_after =
            *matches_after && interleaving_get_agrees(interleaving->after, &got, status);
    }
    return true;
}

static inline char interleaving_observe_by_get(const struct interleaving *interleaving)
{
    bool matches_before = true;
    bool matches_after = true;

    if (!interleaving_get_side(interleaving, interleaving->before, &matches_before,
                               &matches_after) ||
        !interleaving_get_side(interleaving, interleaving->after, &matches_before,
                               &matches_after)) {
        return 'C';
    }
    if (matches_before) {
        return 'B';
    }
    return matches_after ? 'A' : 'X';
}

static inline char interleaving_observe(const struct interleaving *interleaving)
{
    switch (interleaving->reader) {
    case INTERLEAVING_READ_BY_GET:
        return interleaving_observe_by_get(interleaving);
    case INTERLEAVING_READ_BY_ITERATION:
        return interleaving_observe_by_iteration(interleaving);
    default:
        return interleaving_observe_by_snapshot(interleaving);
    }
}

/* Runs the reader at a point of the given kind while the utility is armed. */
static inline void interleaving_point(struct interleaving *interleaving, char kind)
{
    if (!interleaving->armed || interleaving->reading) {
        return;
    }
    interleaving->reading = true;
    if (interleaving->point_count < INTERLEAVING_MAX_POINTS) {
        interleaving->kinds[interleaving->point_count] = kind;
        interleaving->observations[interleaving->point_count] = interleaving_observe(interleaving);
        interleaving->kinds[interleaving->point_count + 1U] = '\0';
        interleaving->observations[interleaving->point_count + 1U] = '\0';
    }
    interleaving->point_count += 1U;
    interleaving->reading = false;
}

static inline void interleaving_flash_call(struct interleaving *interleaving)
{
    if (interleaving->held && !interleaving->reading) {
        interleaving->flash_calls_under_lock += 1U;
    }
    interleaving_point(interleaving, 'F');
}

static inline enum fkv_port_status interleaving_read(void *context, size_t address_bytes,
                                                     uint8_t *buffer, size_t length_bytes)
{
    struct interleaving *interleaving = context;

    interleaving_flash_call(interleaving);
    return interleaving->inner.read(interleaving->inner.context, address_bytes, buffer,
                                    length_bytes);
}

static inline enum fkv_port_status interleaving_program(void *context, size_t address_bytes,
                                                        const uint8_t *buffer, size_t length_bytes)
{
    struct interleaving *interleaving = context;

    interleaving_flash_call(interleaving);
    return interleaving->inner.program(interleaving->inner.context, address_bytes, buffer,
                                       length_bytes);
}

static inline enum fkv_port_status interleaving_erase(void *context, size_t sector_index)
{
    struct interleaving *interleaving = context;

    interleaving_flash_call(interleaving);
    return interleaving->inner.erase(interleaving->inner.context, sector_index);
}

static inline void interleaving_acquire(void *context)
{
    struct interleaving *interleaving = context;

    if (interleaving->held) {
        interleaving->acquires_while_held += 1U;
    }
    interleaving->held = true;
}

static inline void interleaving_release(void *context)
{
    struct interleaving *interleaving = context;

    interleaving->held = false;
    interleaving_point(interleaving, 'R');
}

/* Clears interleaving, stores a copy of inner, and returns a port that forwards every call to inner
 * after the point it makes. interleaving must outlive the store that the port is given to. */
static inline struct fkv_flash_port interleaving_wrap(struct interleaving *interleaving,
                                                      const struct fkv_flash_port *inner)
{
    struct fkv_flash_port port = *inner;

    memset(interleaving, 0, sizeof(*interleaving));
    interleaving->inner = *inner;
    port.context = interleaving;
    port.read = interleaving_read;
    port.program = interleaving_program;
    port.erase = interleaving_erase;
    return port;
}

/* Returns the lock port that records the releases of interleaving as points. */
static inline struct fkv_lock_port interleaving_lock_port(struct interleaving *interleaving)
{
    const struct fkv_lock_port lock = {
        .context = interleaving, .acquire = interleaving_acquire, .release = interleaving_release};

    return lock;
}

/* Clears the points and the counts, and runs reader on store at each later point, classifying what
 * it sees against before and after. */
static inline void interleaving_arm(struct interleaving *interleaving,
                                    const struct fkv_store *store, enum interleaving_reader reader,
                                    const struct interleaving_state *before,
                                    const struct interleaving_state *after)
{
    interleaving->store = store;
    interleaving->reader = reader;
    interleaving->before = before;
    interleaving->after = after;
    interleaving->flash_calls_under_lock = 0U;
    interleaving->acquires_while_held = 0U;
    interleaving->point_count = 0U;
    interleaving->kinds[0] = '\0';
    interleaving->observations[0] = '\0';
    interleaving->armed = true;
}

/* Stops running the reader; the points stay for the test to read. */
static inline void interleaving_disarm(struct interleaving *interleaving)
{
    interleaving->armed = false;
}

#endif
