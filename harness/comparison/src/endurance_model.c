#include "endurance_model.h"

#include <string.h>

#include <workload/workload.h>

void endurance_key_init(struct endurance_key *key)
{
    memset(key, 0, sizeof(*key));
}

/* Records an update that the library answered with an error: it left the state before it or the
 * state after it, and a second one before a read leaves any state. */
static void endurance_key_update_failed(struct endurance_key *key, bool new_present,
                                        uint32_t new_generation)
{
    if (key->state != ENDURANCE_KEY_CERTAIN) {
        key->state = ENDURANCE_KEY_ANY;
        return;
    }
    key->state = ENDURANCE_KEY_EITHER;
    key->alt_present = new_present;
    key->alt_generation = new_generation;
}

void endurance_key_put(struct endurance_key *key, enum kv_status status, uint32_t generation)
{
    if (status == KV_STATUS_OK) {
        key->state = ENDURANCE_KEY_CERTAIN;
        key->present = true;
        key->generation = generation;
    } else if (status != KV_STATUS_NO_SPACE) {
        endurance_key_update_failed(key, true, generation);
    }
}

void endurance_key_remove(struct endurance_key *key, enum kv_status status)
{
    if (status == KV_STATUS_OK) {
        key->state = ENDURANCE_KEY_CERTAIN;
        key->present = false;
        key->generation = 0U;
    } else {
        endurance_key_update_failed(key, false, 0U);
    }
}

/* Reports whether a read is the state `present` with `generation`. */
static bool endurance_state_explains(bool present, uint32_t generation, uint32_t key_id,
                                     enum kv_status status, const uint8_t *value,
                                     size_t value_length)
{
    uint8_t expected[WL_VALUE_BYTES];

    if (status == KV_STATUS_NOT_FOUND) {
        return !present;
    }
    return present && value_length == WL_VALUE_BYTES &&
           wl_encode_value(key_id, generation, expected) == WL_STATUS_OK &&
           memcmp(expected, value, WL_VALUE_BYTES) == 0;
}

enum endurance_observation endurance_key_observe(struct endurance_key *key, uint32_t key_id,
                                                 enum kv_status status, const uint8_t *value,
                                                 size_t value_length)
{
    if (key->state == ENDURANCE_KEY_ANY) {
        if (status == KV_STATUS_NOT_FOUND) {
            endurance_key_remove(key, KV_STATUS_OK);
        }
        return ENDURANCE_OBSERVED_CONSISTENT;
    }
    const bool old_state = endurance_state_explains(key->present, key->generation, key_id, status,
                                                    value, value_length);
    if (key->state == ENDURANCE_KEY_CERTAIN) {
        return old_state ? ENDURANCE_OBSERVED_CONSISTENT : ENDURANCE_OBSERVED_LOST;
    }
    if (old_state) {
        key->state = ENDURANCE_KEY_CERTAIN;
        return ENDURANCE_OBSERVED_CONSISTENT;
    }
    if (!endurance_state_explains(key->alt_present, key->alt_generation, key_id, status, value,
                                  value_length)) {
        return ENDURANCE_OBSERVED_LOST;
    }
    key->state = ENDURANCE_KEY_CERTAIN;
    key->present = key->alt_present;
    key->generation = key->alt_generation;
    return ENDURANCE_OBSERVED_CONSISTENT;
}
