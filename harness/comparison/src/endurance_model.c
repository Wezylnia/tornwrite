#include "endurance_model.h"

#include <string.h>

#include <workload/workload.h>

/* Clears what failed since the base. */
static void endurance_key_clear_failures(struct endurance_key *key)
{
    key->state = ENDURANCE_KEY_CERTAIN;
    key->failed_put_generation = 0U;
    key->failed_delete = false;
}

void endurance_key_init(struct endurance_key *key)
{
    memset(key, 0, sizeof(*key));
}

/* Fixes the key at a state: it becomes the base, nothing has failed since, and every put seen so
 * far is older than it. */
static void endurance_key_certify(struct endurance_key *key, bool present, uint32_t generation)
{
    endurance_key_clear_failures(key);
    key->present = present;
    key->generation = generation;
    key->floor_generation = key->highest_put_generation;
}

/* Records an update that the library answered with an error. A put keeps the highest generation
 * of the puts that failed. The first failure leaves two states and a second leaves several. */
static void endurance_key_update_failed(struct endurance_key *key, bool is_put, uint32_t generation)
{
    key->state = key->state == ENDURANCE_KEY_CERTAIN ? ENDURANCE_KEY_EITHER : ENDURANCE_KEY_ANY;
    if (!is_put) {
        key->failed_delete = true;
    } else if (generation > key->failed_put_generation) {
        key->failed_put_generation = generation;
    }
}

void endurance_key_put(struct endurance_key *key, enum kv_status status, uint32_t generation)
{
    if (status == KV_STATUS_NO_SPACE) {
        return;
    }
    key->highest_put_generation = generation;
    if (status == KV_STATUS_OK) {
        endurance_key_certify(key, true, generation);
    } else {
        endurance_key_update_failed(key, true, generation);
    }
}

void endurance_key_remove(struct endurance_key *key, enum kv_status status)
{
    if (status == KV_STATUS_NO_SPACE) {
        return;
    }
    if (status == KV_STATUS_OK) {
        endurance_key_certify(key, false, 0U);
    } else {
        endurance_key_update_failed(key, false, 0U);
    }
}

/* Decodes a read of the key `key_id` to the state that it found: absent for NOT_FOUND, and for OK
 * the generation of a value of the workload that names the key. Returns false for any other read.
 */
static bool endurance_read_state(enum kv_status status, uint32_t key_id, const uint8_t *value,
                                 size_t value_length, bool *present_out, uint32_t *generation_out)
{
    uint32_t value_key_id = 0U;

    if (status == KV_STATUS_NOT_FOUND) {
        *present_out = false;
        *generation_out = 0U;
        return true;
    }
    if (status != KV_STATUS_OK ||
        !wl_decode_value(value, value_length, &value_key_id, generation_out) ||
        value_key_id != key_id) {
        return false;
    }
    *present_out = true;
    return true;
}

/* Reports whether a failed update allows the state: absent when a delete failed, and a value that
 * a put of that generation left. After one failure the value is that of the failed put; after
 * several it is any generation above the floor up to the highest that failed. */
static bool endurance_failure_allows(const struct endurance_key *key, bool present,
                                     uint32_t generation)
{
    if (!present) {
        return key->failed_delete;
    }
    if (key->failed_put_generation == 0U) {
        return false;
    }
    if (key->state == ENDURANCE_KEY_EITHER) {
        return generation == key->failed_put_generation;
    }
    return generation > key->floor_generation && generation <= key->failed_put_generation;
}

/* Reports whether the key may hold the state: the base, or the state that a failure left. */
static bool endurance_key_allows(const struct endurance_key *key, bool present, uint32_t generation)
{
    const bool is_base = present == key->present && generation == key->generation;

    return is_base || endurance_failure_allows(key, present, generation);
}

enum endurance_observation endurance_key_observe(struct endurance_key *key, uint32_t key_id,
                                                 enum kv_status status, const uint8_t *value,
                                                 size_t value_length)
{
    bool present = false;
    uint32_t generation = 0U;

    if (!endurance_read_state(status, key_id, value, value_length, &present, &generation) ||
        !endurance_key_allows(key, present, generation)) {
        return ENDURANCE_OBSERVED_LOST;
    }
    endurance_key_certify(key, present, generation);
    return ENDURANCE_OBSERVED_CONSISTENT;
}
