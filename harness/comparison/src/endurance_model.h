#ifndef COMPARISON_ENDURANCE_MODEL_H
#define COMPARISON_ENDURANCE_MODEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <kvapi/kvapi.h>

/* What the library's answers allow a key to hold, as the model of the endurance measure keeps it.
 * CERTAIN: the last update that the library answered with OK, or the empty store, fixes one state.
 * EITHER: the last update was answered with an error, which leaves the state before it or the
 * state after it. ANY: a second update was answered with an error before a read told which state
 * the first left, so any state is allowed. A read that the allowed states explain narrows EITHER to
 * the state that it saw and NOT_FOUND narrows ANY to absent. */
enum endurance_key_state {
    ENDURANCE_KEY_CERTAIN = 0,
    ENDURANCE_KEY_EITHER = 1,
    ENDURANCE_KEY_ANY = 2
};

/* The model of one key. `present` and `generation` are the certain state, or the state before the
 * failed update; `alt_present` and `alt_generation` are the state after it, for EITHER. */
struct endurance_key {
    enum endurance_key_state state;
    bool present;
    uint32_t generation;
    bool alt_present;
    uint32_t alt_generation;
};

/* The result of comparing a read with the allowed states. */
enum endurance_observation { ENDURANCE_OBSERVED_CONSISTENT = 0, ENDURANCE_OBSERVED_LOST = 1 };

/* Sets the model of a key of an empty store: certainly absent. */
void endurance_key_init(struct endurance_key *key);

/* Applies a put of `generation` that the library answered with `status`. OK fixes the key at the
 * value; NO_SPACE changes nothing; any other status leaves the old state or the new one. */
void endurance_key_put(struct endurance_key *key, enum kv_status status, uint32_t generation);

/* Applies a delete that the library answered with `status`. OK fixes the key as absent; any other
 * status leaves the old state or an absent key. A NOT_FOUND answer is a read: it goes to
 * endurance_key_observe. */
void endurance_key_remove(struct endurance_key *key, enum kv_status status);

/* Compares a read of key `key_id` with the allowed states. `status` is OK, with the value that the
 * library returned and its length, or NOT_FOUND; the value is not read for NOT_FOUND. A read that
 * a single allowed state explains narrows the model to that state. Returns LOST when no allowed
 * state explains the read, and leaves the model unchanged. */
enum endurance_observation endurance_key_observe(struct endurance_key *key, uint32_t key_id,
                                                 enum kv_status status, const uint8_t *value,
                                                 size_t value_length);

#endif
