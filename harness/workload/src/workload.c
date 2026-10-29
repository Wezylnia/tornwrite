#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <workload/workload.h>

/* A basic operation draws its kind from GET, PUT and DELETE. */
#define WL_BASIC_KIND_COUNT 3U
/* A mixed stream draws plain kinds from GET to SNAPSHOT_CHECK and top-level kinds up to
 * TRANSACTION_BEGIN. A transaction needs its begin, one operation and its ending. */
#define WL_PLAIN_KIND_COUNT        6U
#define WL_TOP_LEVEL_KIND_COUNT    7U
#define WL_TRANSACTION_MIN_ENTRIES 3U
#define WL_U32_BYTES               4U
/* A value is the magic "WLV1", the key id, the generation and a check word, each four bytes. */
#define WL_VALUE_KEY_ID_OFFSET     4U
#define WL_VALUE_GENERATION_OFFSET 8U
#define WL_VALUE_CHECK_OFFSET      12U

static const uint8_t wl_value_magic[WL_U32_BYTES] = {0x57U, 0x4CU, 0x56U, 0x31U};

static void wl_write_u32_le(uint32_t value, uint8_t *output)
{
    for (size_t index = 0U; index < WL_U32_BYTES; ++index) {
        output[index] = (uint8_t)(value & UINT32_C(0xFF));
        value >>= 8U;
    }
}

static uint32_t wl_read_u32_le(const uint8_t *input)
{
    uint32_t value = 0U;
    for (size_t index = WL_U32_BYTES; index > 0U; --index) {
        value = (value << 8U) | input[index - 1U];
    }
    return value;
}

static WL_WARN_UNUSED_RESULT enum wl_status wl_pick(struct choice_driver *driver,
                                                    uint32_t upper_bound, uint32_t *value_out)
{
    const enum choice_status status = choice_pick(driver, upper_bound, value_out);
    return status == CHOICE_STATUS_OK ? WL_STATUS_OK : WL_STATUS_CHOICE_ERROR;
}

/* The parameters of a stream: the number of keys, and the mix of a mixed stream or NULL for a
 * basic one. */
struct wl_stream_parameters {
    uint32_t key_count;
    const struct wl_mix *mix;
};

typedef enum wl_status (*wl_fill_function)(struct choice_driver *driver,
                                           const struct wl_stream_parameters *parameters,
                                           struct wl_operation *staged, size_t operation_count);

static void wl_stage_operation(struct wl_operation *staged, size_t index,
                               enum wl_operation_kind kind, uint32_t key_id)
{
    staged[index].kind = kind;
    staged[index].key_id = key_id;
    staged[index].generation = (uint32_t)(index + 1U);
}

static enum wl_status wl_fill_basic(struct choice_driver *driver,
                                    const struct wl_stream_parameters *parameters,
                                    struct wl_operation *staged, size_t operation_count)
{
    enum wl_status status = WL_STATUS_OK;
    for (size_t index = 0U; index < operation_count && status == WL_STATUS_OK; ++index) {
        uint32_t kind = 0U;
        uint32_t key_id = 0U;
        status = wl_pick(driver, WL_BASIC_KIND_COUNT, &kind);
        if (status == WL_STATUS_OK) {
            status = wl_pick(driver, parameters->key_count, &key_id);
        }
        if (status == WL_STATUS_OK) {
            wl_stage_operation(staged, index, (enum wl_operation_kind)kind, key_id);
        }
    }
    return status;
}

/* Draws the stream into a staging array and copies it to `operations` only when it is complete. */
static enum wl_status wl_generate_stream(uint64_t seed,
                                         const struct wl_stream_parameters *parameters,
                                         struct wl_operation *operations, size_t operation_count,
                                         wl_fill_function fill)
{
    if (parameters->key_count == 0U || operations == NULL || operation_count == 0U) {
        return WL_STATUS_INVALID_ARGUMENT;
    }
    if (operation_count > UINT32_MAX || operation_count > SIZE_MAX / sizeof(*operations)) {
        return WL_STATUS_COUNTER_OVERFLOW;
    }
    struct wl_operation *staged = malloc(operation_count * sizeof(*staged));
    if (staged == NULL) {
        return WL_STATUS_NO_MEMORY;
    }
    struct choice_driver *driver = NULL;
    const enum choice_status create_status = choice_create_random(seed, &driver);
    if (create_status != CHOICE_STATUS_OK) {
        free(staged);
        return WL_STATUS_NO_MEMORY;
    }

    const enum wl_status status = fill(driver, parameters, staged, operation_count);
    choice_driver_destroy(driver);
    if (status == WL_STATUS_OK) {
        memcpy(operations, staged, operation_count * sizeof(*operations));
    }
    free(staged);
    return status;
}

WL_WARN_UNUSED_RESULT enum wl_status wl_generate(uint64_t seed, uint32_t key_count,
                                                 struct wl_operation *operations,
                                                 size_t operation_count)
{
    const struct wl_stream_parameters parameters = {key_count, NULL};
    return wl_generate_stream(seed, &parameters, operations, operation_count, wl_fill_basic);
}

static uint64_t wl_weight_sum(const struct wl_mix *mix, size_t first_kind, size_t kind_count)
{
    uint64_t sum = 0U;
    for (size_t kind = first_kind; kind < first_kind + kind_count; ++kind) {
        sum += mix->weights[kind];
    }
    return sum;
}

static bool wl_mix_is_usable(const struct wl_mix *mix)
{
    const uint64_t plain = wl_weight_sum(mix, WL_OPERATION_GET, WL_PLAIN_KIND_COUNT);
    const uint64_t begin = mix->weights[WL_OPERATION_TRANSACTION_BEGIN];
    if (plain == 0U || plain + begin > UINT32_MAX) {
        return false;
    }
    if (begin == 0U) {
        return true;
    }
    const uint64_t ending = wl_weight_sum(mix, WL_OPERATION_TRANSACTION_COMMIT, 2U);
    return wl_weight_sum(mix, WL_OPERATION_PUT, 2U) > 0U && ending > 0U && ending <= UINT32_MAX;
}

/* Draws the kind of a top-level operation below `bound`: the weights are consumed in kind order,
 * and a draw that passes the weights of the plain kinds is a transaction begin. */
static enum wl_status wl_draw_top_level_kind(struct choice_driver *driver, const struct wl_mix *mix,
                                             uint64_t bound, enum wl_operation_kind *kind_out)
{
    uint32_t pick = 0U;
    const enum wl_status status = wl_pick(driver, (uint32_t)bound, &pick);
    if (status != WL_STATUS_OK) {
        return status;
    }
    size_t kind = 0U;
    while (kind < WL_TOP_LEVEL_KIND_COUNT - 1U && pick >= mix->weights[kind]) {
        pick -= mix->weights[kind];
        ++kind;
    }
    *kind_out = (enum wl_operation_kind)kind;
    return WL_STATUS_OK;
}

/* Draws whether a choice is the first of two kinds, which has probability `first_weight` over
 * `bound`. */
static enum wl_status wl_draw_one_of_two(struct choice_driver *driver, uint64_t bound,
                                         uint32_t first_weight, bool *first_out)
{
    uint32_t pick = 0U;
    const enum wl_status status = wl_pick(driver, (uint32_t)bound, &pick);
    *first_out = pick < first_weight;
    return status;
}

static enum wl_status wl_draw_inner_operation(struct choice_driver *driver,
                                              const struct wl_stream_parameters *parameters,
                                              struct wl_operation *staged, size_t index)
{
    const struct wl_mix *mix = parameters->mix;
    bool is_put = false;
    uint32_t key_id = 0U;
    enum wl_status status = wl_draw_one_of_two(driver, wl_weight_sum(mix, WL_OPERATION_PUT, 2U),
                                               mix->weights[WL_OPERATION_PUT], &is_put);
    if (status == WL_STATUS_OK) {
        status = wl_pick(driver, parameters->key_count, &key_id);
    }
    if (status == WL_STATUS_OK) {
        wl_stage_operation(staged, index, is_put ? WL_OPERATION_PUT : WL_OPERATION_DELETE, key_id);
    }
    return status;
}

/* Draws a transaction at `index`, which `remaining` entries start, and stores its entry count in
 * `used_out`. */
static enum wl_status wl_draw_transaction(struct choice_driver *driver,
                                          const struct wl_stream_parameters *parameters,
                                          struct wl_operation *staged, size_t index,
                                          size_t remaining, size_t *used_out)
{
    const size_t room = remaining - (WL_TRANSACTION_MIN_ENTRIES - 1U);
    const uint32_t most =
        (uint32_t)(room < WL_TRANSACTION_MAX_OPERATIONS ? room : WL_TRANSACTION_MAX_OPERATIONS);
    uint32_t inner_index = 0U;
    enum wl_status status = wl_pick(driver, most, &inner_index);
    const size_t inner_count = (size_t)inner_index + 1U;

    wl_stage_operation(staged, index, WL_OPERATION_TRANSACTION_BEGIN, 0U);
    for (size_t inner = 0U; inner < inner_count && status == WL_STATUS_OK; ++inner) {
        status = wl_draw_inner_operation(driver, parameters, staged, index + 1U + inner);
    }
    bool commits = false;
    if (status == WL_STATUS_OK) {
        const struct wl_mix *mix = parameters->mix;
        status = wl_draw_one_of_two(driver, wl_weight_sum(mix, WL_OPERATION_TRANSACTION_COMMIT, 2U),
                                    mix->weights[WL_OPERATION_TRANSACTION_COMMIT], &commits);
    }
    if (status == WL_STATUS_OK) {
        wl_stage_operation(
            staged, index + 1U + inner_count,
            commits ? WL_OPERATION_TRANSACTION_COMMIT : WL_OPERATION_TRANSACTION_ABORT, 0U);
        *used_out = inner_count + 2U;
    }
    return status;
}

/* Draws one operation that is not a transaction at `index`. */
static enum wl_status wl_draw_plain_operation(struct choice_driver *driver,
                                              const struct wl_stream_parameters *parameters,
                                              struct wl_operation *staged, size_t index,
                                              enum wl_operation_kind kind)
{
    uint32_t key_id = 0U;
    const bool keyed =
        kind == WL_OPERATION_GET || kind == WL_OPERATION_PUT || kind == WL_OPERATION_DELETE;
    const enum wl_status status =
        keyed ? wl_pick(driver, parameters->key_count, &key_id) : WL_STATUS_OK;
    if (status == WL_STATUS_OK) {
        wl_stage_operation(staged, index, kind, key_id);
    }
    return status;
}

static enum wl_status wl_fill_mixed(struct choice_driver *driver,
                                    const struct wl_stream_parameters *parameters,
                                    struct wl_operation *staged, size_t operation_count)
{
    const struct wl_mix *mix = parameters->mix;
    const uint64_t plain = wl_weight_sum(mix, WL_OPERATION_GET, WL_PLAIN_KIND_COUNT);
    enum wl_status status = WL_STATUS_OK;
    size_t index = 0U;
    while (index < operation_count && status == WL_STATUS_OK) {
        const size_t remaining = operation_count - index;
        const uint64_t begin = remaining >= WL_TRANSACTION_MIN_ENTRIES
                                   ? mix->weights[WL_OPERATION_TRANSACTION_BEGIN]
                                   : 0U;
        enum wl_operation_kind kind = WL_OPERATION_GET;
        size_t used = 1U;
        status = wl_draw_top_level_kind(driver, mix, plain + begin, &kind);
        if (status == WL_STATUS_OK && kind == WL_OPERATION_TRANSACTION_BEGIN) {
            status = wl_draw_transaction(driver, parameters, staged, index, remaining, &used);
        } else if (status == WL_STATUS_OK) {
            status = wl_draw_plain_operation(driver, parameters, staged, index, kind);
        }
        index += used;
    }
    return status;
}

WL_WARN_UNUSED_RESULT enum wl_status wl_generate_mixed(uint64_t seed, uint32_t key_count,
                                                       const struct wl_mix *mix,
                                                       struct wl_operation *operations,
                                                       size_t operation_count)
{
    if (mix == NULL || !wl_mix_is_usable(mix)) {
        return WL_STATUS_INVALID_ARGUMENT;
    }
    const struct wl_stream_parameters parameters = {key_count, mix};
    return wl_generate_stream(seed, &parameters, operations, operation_count, wl_fill_mixed);
}

WL_WARN_UNUSED_RESULT enum wl_status wl_encode_key(uint32_t key_id, uint8_t output[WL_KEY_BYTES])
{
    if (output == NULL) {
        return WL_STATUS_INVALID_ARGUMENT;
    }
    wl_write_u32_le(key_id, output);
    return WL_STATUS_OK;
}

WL_WARN_UNUSED_RESULT enum wl_status wl_encode_value(uint32_t key_id, uint32_t generation,
                                                     uint8_t output[WL_VALUE_BYTES])
{
    if (output == NULL) {
        return WL_STATUS_INVALID_ARGUMENT;
    }
    memcpy(output, wl_value_magic, sizeof(wl_value_magic));
    wl_write_u32_le(key_id, output + WL_VALUE_KEY_ID_OFFSET);
    wl_write_u32_le(generation, output + WL_VALUE_GENERATION_OFFSET);
    wl_write_u32_le(~(key_id ^ generation), output + WL_VALUE_CHECK_OFFSET);
    return WL_STATUS_OK;
}

bool wl_decode_value(const uint8_t *value, size_t value_length, uint32_t *key_id_out,
                     uint32_t *generation_out)
{
    if (value == NULL || key_id_out == NULL || generation_out == NULL ||
        value_length != WL_VALUE_BYTES ||
        memcmp(value, wl_value_magic, sizeof(wl_value_magic)) != 0) {
        return false;
    }

    const uint32_t key_id = wl_read_u32_le(value + WL_VALUE_KEY_ID_OFFSET);
    const uint32_t generation = wl_read_u32_le(value + WL_VALUE_GENERATION_OFFSET);
    if (wl_read_u32_le(value + WL_VALUE_CHECK_OFFSET) != ~(key_id ^ generation)) {
        return false;
    }
    *key_id_out = key_id;
    *generation_out = generation;
    return true;
}
