#include <stdlib.h>
#include <string.h>

#include <refmodel/refmodel.h>

struct ref_entry {
    size_t key_length;
    size_t value_length;
    bool tracked;
    bool present;
};

struct ref_model {
    size_t capacity;
    size_t max_key_length;
    size_t max_value_length;
    size_t stride;
    size_t known_count;
    struct ref_entry *entries;
    uint8_t *storage;
};

static uint8_t *ref_key_bytes(const struct ref_model *model, size_t index)
{
    return model->storage + (index * model->stride);
}

static uint8_t *ref_value_bytes(const struct ref_model *model, size_t index)
{
    return ref_key_bytes(model, index) + model->max_key_length;
}

static size_t ref_find_key(const struct ref_model *model, const uint8_t *key,
                           size_t key_length_bytes)
{
    for (size_t index = 0U; index < model->capacity; ++index) {
        const struct ref_entry *entry = &model->entries[index];
        if (entry->tracked && entry->key_length == key_length_bytes &&
            memcmp(ref_key_bytes(model, index), key, key_length_bytes) == 0) {
            return index;
        }
    }
    return model->capacity;
}

static size_t ref_find_free(const struct ref_model *model)
{
    for (size_t index = 0U; index < model->capacity; ++index) {
        if (!model->entries[index].tracked) {
            return index;
        }
    }
    return model->capacity;
}

static REF_WARN_UNUSED_RESULT enum ref_status ref_track_at(struct ref_model *model,
                                                           const uint8_t *key,
                                                           size_t key_length_bytes,
                                                           size_t *index_out)
{
    size_t index = ref_find_key(model, key, key_length_bytes);
    if (index == model->capacity) {
        index = ref_find_free(model);
        if (index == model->capacity) {
            return REF_STATUS_CAPACITY;
        }
        memcpy(ref_key_bytes(model, index), key, key_length_bytes);
        model->entries[index].key_length = key_length_bytes;
        model->entries[index].tracked = true;
        ++model->known_count;
    }
    *index_out = index;
    return REF_STATUS_OK;
}

REF_WARN_UNUSED_RESULT enum ref_status ref_model_create(size_t max_keys,
                                                        size_t max_key_length_bytes,
                                                        size_t max_value_length_bytes,
                                                        struct ref_model **model_out)
{
    if (model_out == NULL) {
        return REF_STATUS_INVALID_ARGUMENT;
    }
    *model_out = NULL;
    if (max_keys == 0U || max_key_length_bytes == 0U || max_value_length_bytes == 0U) {
        return REF_STATUS_INVALID_ARGUMENT;
    }
    if (max_key_length_bytes > SIZE_MAX - max_value_length_bytes ||
        max_keys > SIZE_MAX / sizeof(struct ref_entry)) {
        return REF_STATUS_COUNTER_OVERFLOW;
    }
    const size_t stride = max_key_length_bytes + max_value_length_bytes;
    if (max_keys > SIZE_MAX / stride) {
        return REF_STATUS_COUNTER_OVERFLOW;
    }

    struct ref_model *model = calloc(1U, sizeof(*model));
    if (model == NULL) {
        return REF_STATUS_NO_MEMORY;
    }
    model->entries = calloc(max_keys, sizeof(*model->entries));
    model->storage = calloc(max_keys, stride);
    if (model->entries == NULL || model->storage == NULL) {
        ref_model_destroy(model);
        return REF_STATUS_NO_MEMORY;
    }
    model->capacity = max_keys;
    model->max_key_length = max_key_length_bytes;
    model->max_value_length = max_value_length_bytes;
    model->stride = stride;
    *model_out = model;
    return REF_STATUS_OK;
}

REF_WARN_UNUSED_RESULT enum ref_status ref_model_clone(const struct ref_model *source,
                                                       struct ref_model **clone_out)
{
    if (clone_out == NULL) {
        return REF_STATUS_INVALID_ARGUMENT;
    }
    *clone_out = NULL;
    if (source == NULL) {
        return REF_STATUS_INVALID_ARGUMENT;
    }
    struct ref_model *clone = NULL;
    const enum ref_status status = ref_model_create(source->capacity, source->max_key_length,
                                                    source->max_value_length, &clone);
    if (status != REF_STATUS_OK) {
        return status;
    }
    memcpy(clone->entries, source->entries, source->capacity * sizeof(*source->entries));
    memcpy(clone->storage, source->storage, source->capacity * source->stride);
    clone->known_count = source->known_count;
    *clone_out = clone;
    return REF_STATUS_OK;
}

void ref_model_destroy(struct ref_model *model)
{
    if (model == NULL) {
        return;
    }
    free(model->storage);
    free(model->entries);
    free(model);
}

REF_WARN_UNUSED_RESULT enum ref_status ref_model_put(struct ref_model *model, const uint8_t *key,
                                                     size_t key_length_bytes, const uint8_t *value,
                                                     size_t value_length_bytes)
{
    if (model == NULL || key == NULL || key_length_bytes == 0U ||
        key_length_bytes > model->max_key_length || value_length_bytes > model->max_value_length ||
        (value_length_bytes > 0U && value == NULL)) {
        return REF_STATUS_INVALID_ARGUMENT;
    }
    size_t index = 0U;
    const enum ref_status status = ref_track_at(model, key, key_length_bytes, &index);
    if (status != REF_STATUS_OK) {
        return status;
    }
    if (value_length_bytes > 0U) {
        memcpy(ref_value_bytes(model, index), value, value_length_bytes);
    }
    model->entries[index].value_length = value_length_bytes;
    model->entries[index].present = true;
    return REF_STATUS_OK;
}

REF_WARN_UNUSED_RESULT enum ref_status ref_model_get(const struct ref_model *model,
                                                     const uint8_t *key, size_t key_length_bytes,
                                                     uint8_t *value, size_t value_capacity_bytes,
                                                     size_t *value_length_out)
{
    if (model == NULL || key == NULL || key_length_bytes == 0U || value_length_out == NULL ||
        (value_capacity_bytes > 0U && value == NULL)) {
        return REF_STATUS_INVALID_ARGUMENT;
    }
    const size_t index = ref_find_key(model, key, key_length_bytes);
    if (index == model->capacity || !model->entries[index].present) {
        return REF_STATUS_NOT_FOUND;
    }
    const size_t value_length = model->entries[index].value_length;
    if (value_length > value_capacity_bytes) {
        return REF_STATUS_BUFFER_TOO_SMALL;
    }
    if (value_length > 0U) {
        memcpy(value, ref_value_bytes(model, index), value_length);
    }
    *value_length_out = value_length;
    return REF_STATUS_OK;
}

REF_WARN_UNUSED_RESULT enum ref_status
ref_model_track_key(struct ref_model *model, const uint8_t *key, size_t key_length_bytes)
{
    if (model == NULL || key == NULL || key_length_bytes == 0U ||
        key_length_bytes > model->max_key_length) {
        return REF_STATUS_INVALID_ARGUMENT;
    }
    size_t index = 0U;
    return ref_track_at(model, key, key_length_bytes, &index);
}

REF_WARN_UNUSED_RESULT enum ref_status ref_model_delete(struct ref_model *model, const uint8_t *key,
                                                        size_t key_length_bytes)
{
    if (model == NULL || key == NULL || key_length_bytes == 0U) {
        return REF_STATUS_INVALID_ARGUMENT;
    }
    const size_t index = ref_find_key(model, key, key_length_bytes);
    if (index == model->capacity || !model->entries[index].present) {
        return REF_STATUS_NOT_FOUND;
    }
    model->entries[index].present = false;
    model->entries[index].value_length = 0U;
    return REF_STATUS_OK;
}

REF_WARN_UNUSED_RESULT enum ref_status ref_model_key_at(const struct ref_model *model, size_t index,
                                                        uint8_t *key, size_t key_capacity_bytes,
                                                        size_t *key_length_out, bool *present_out)
{
    if (model == NULL || key_length_out == NULL || (key_capacity_bytes > 0U && key == NULL)) {
        return REF_STATUS_INVALID_ARGUMENT;
    }
    if (index >= model->capacity || !model->entries[index].tracked) {
        return REF_STATUS_OUT_OF_RANGE;
    }
    const struct ref_entry *entry = &model->entries[index];
    if (entry->key_length > key_capacity_bytes) {
        return REF_STATUS_BUFFER_TOO_SMALL;
    }
    memcpy(key, ref_key_bytes(model, index), entry->key_length);
    *key_length_out = entry->key_length;
    if (present_out != NULL) {
        *present_out = entry->present;
    }
    return REF_STATUS_OK;
}

size_t ref_model_known_key_count(const struct ref_model *model)
{
    return model == NULL ? 0U : model->known_count;
}

size_t ref_model_max_key_length(const struct ref_model *model)
{
    return model == NULL ? 0U : model->max_key_length;
}

size_t ref_model_max_value_length(const struct ref_model *model)
{
    return model == NULL ? 0U : model->max_value_length;
}

static enum kv_status ref_map_status(enum ref_status status)
{
    switch (status) {
    case REF_STATUS_OK:
        return KV_STATUS_OK;
    case REF_STATUS_NOT_FOUND:
        return KV_STATUS_NOT_FOUND;
    case REF_STATUS_BUFFER_TOO_SMALL:
        return KV_STATUS_BUFFER_TOO_SMALL;
    case REF_STATUS_CAPACITY:
        return KV_STATUS_NO_SPACE;
    case REF_STATUS_NO_MEMORY:
        return KV_STATUS_NO_MEMORY;
    default:
        return KV_STATUS_INVALID_ARGUMENT;
    }
}

/* The model holds empty values, but kvapi refuses them, so the view does too. */
static enum kv_status ref_store_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                    const uint8_t *value, size_t value_length_bytes)
{
    if (value_length_bytes == 0U) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    return ref_map_status(ref_model_put(context, key, key_length_bytes, value, value_length_bytes));
}

static enum kv_status ref_store_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                    uint8_t *value, size_t value_capacity_bytes,
                                    size_t *value_length_out)
{
    return ref_map_status(ref_model_get(context, key, key_length_bytes, value, value_capacity_bytes,
                                        value_length_out));
}

static enum kv_status ref_store_remove(void *context, const uint8_t *key, size_t key_length_bytes)
{
    return ref_map_status(ref_model_delete(context, key, key_length_bytes));
}

static enum kv_status ref_store_noop(void *context)
{
    return context == NULL ? KV_STATUS_INVALID_ARGUMENT : KV_STATUS_OK;
}

struct kv_store ref_model_as_store(struct ref_model *model)
{
    const struct kv_store store = {.context = model,
                                   .put = ref_store_put,
                                   .get = ref_store_get,
                                   .remove = ref_store_remove,
                                   .sync = ref_store_noop,
                                   .reopen = ref_store_noop};
    return store;
}
