#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <comparison/comparison.h>
#include <workload/workload.h>

#include "session.h"

/* The number of keys that the capacity measure tries to store. The standard flash of 16 sectors of
 * 4096 bytes holds at most 3276 pairs of 4-byte keys and 16-byte values, so no library reaches the
 * cap, and every capacity ends with the library's own refusal. */
#define COMPARISON_CAPACITY_KEY_CAP 4096U

/* The generation of the values that the capacity measure writes. */
#define COMPARISON_CAPACITY_GENERATION 1U

/* Puts the keys in order, from key id zero, until the library refuses one or the cap is reached. */
static enum comparison_status
comparison_fill_until_refused(struct comparison_session *session,
                              struct comparison_capacity *capacity_out)
{
    for (uint32_t key_id = 0U; key_id < COMPARISON_CAPACITY_KEY_CAP; ++key_id) {
        const struct wl_operation put = {.kind = WL_OPERATION_PUT,
                                         .key_id = key_id,
                                         .generation = COMPARISON_CAPACITY_GENERATION};
        enum kv_status status = KV_STATUS_OK;
        const enum comparison_status result = comparison_session_apply(session, &put, &status);

        if (result != COMPARISON_STATUS_OK) {
            return result;
        }
        if (status != KV_STATUS_OK) {
            capacity_out->status_at_stop = status;
            return COMPARISON_STATUS_OK;
        }
        ++capacity_out->keys_stored;
    }
    capacity_out->status_at_stop = KV_STATUS_OK;
    return COMPARISON_STATUS_OK;
}

enum comparison_status comparison_measure_capacity(const struct comparison_config *config,
                                                   const struct comparison_library *library,
                                                   struct comparison_capacity *capacity_out)
{
    struct comparison_session session = {0};
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (config == NULL || library == NULL || library->target == NULL || capacity_out == NULL) {
        return status;
    }
    memset(capacity_out, 0, sizeof(*capacity_out));
    capacity_out->key_cap = COMPARISON_CAPACITY_KEY_CAP;
    capacity_out->key_limit = library->key_limit;
    status = comparison_session_create(config, library->target, &session);
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_session_format(&session);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_fill_until_refused(&session, capacity_out);
    }
    comparison_session_destroy(&session);
    if (status == COMPARISON_STATUS_OK) {
        capacity_out->usable_bytes = capacity_out->keys_stored * (WL_KEY_BYTES + WL_VALUE_BYTES);
    }
    return status;
}
