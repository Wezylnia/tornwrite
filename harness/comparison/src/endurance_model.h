#ifndef COMPARISON_ENDURANCE_MODEL_H
#define COMPARISON_ENDURANCE_MODEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <kvapi/kvapi.h>

/* What the library's answers allow a key to hold, as the model of the endurance measure keeps it.
 * The base is the last state that the library certified: the empty store, or the last update that
 * it answered with OK, or the state that a read found.
 * CERTAIN: no update was answered with an error since the base, so the key holds the base.
 * EITHER: one update was answered with an error, which leaves the base or the state after it.
 * ANY: two or more updates were answered with an error before a read told which state they left.
 * The key then holds the base; or absent, when a delete failed; or the value of a put that failed,
 * which is any generation above the floor up to the highest generation of a failed put.
 * A read that the allowed states explain narrows the key to the state that it found. */
enum endurance_key_state {
    ENDURANCE_KEY_CERTAIN = 0,
    ENDURANCE_KEY_EITHER = 1,
    ENDURANCE_KEY_ANY = 2
};

/* The model of one key. `present` and `generation` are the base; `generation` is 0 for an absent
 * key. `failed_put_generation` is the highest generation of a put answered with an error since the
 * base, or 0 when none; `failed_delete` tells that a delete was answered with an error since the
 * base. `highest_put_generation` is the generation of the latest put that was answered with OK or
 * an error, or 0 when none. `floor_generation` is the value that it had when the base was fixed:
 * a value of that generation or an older one was overwritten or deleted before the base and
 * cannot be explained by a later failed put. */
struct endurance_key {
    enum endurance_key_state state;
    bool present;
    uint32_t generation;
    uint32_t failed_put_generation;
    bool failed_delete;
    uint32_t highest_put_generation;
    uint32_t floor_generation;
};

/* The result of comparing a read with the allowed states. */
enum endurance_observation { ENDURANCE_OBSERVED_CONSISTENT = 0, ENDURANCE_OBSERVED_LOST = 1 };

/* Sets the model of a key of an empty store: certainly absent. */
void endurance_key_init(struct endurance_key *key);

/* Applies a put of `generation`, which is at least 1 and larger than that of every earlier put of
 * the key, that the library answered with `status`. OK fixes the key at the value; NO_SPACE changes
 * nothing; any other status is a failed update. */
void endurance_key_put(struct endurance_key *key, enum kv_status status, uint32_t generation);

/* Applies a delete that the library answered with `status`. OK fixes the key as absent; NO_SPACE
 * changes nothing; any other status is a failed update. A NOT_FOUND answer is a read: it goes to
 * endurance_key_observe. */
void endurance_key_remove(struct endurance_key *key, enum kv_status status);

/* Compares a read of key `key_id` with the allowed states. `status` is OK, with the value that the
 * library returned and its length, or NOT_FOUND; the value is not read for NOT_FOUND. A value that
 * is not a value of the workload for the key, with its check word, is not explained. A read that
 * the allowed states explain narrows the model to the state that it found and returns CONSISTENT.
 * Returns LOST when no allowed state explains the read, and leaves the model unchanged. */
enum endurance_observation endurance_key_observe(struct endurance_key *key, uint32_t key_id,
                                                 enum kv_status status, const uint8_t *value,
                                                 size_t value_length);

#endif
