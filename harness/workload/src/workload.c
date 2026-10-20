#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <workload/workload.h>

/* An operation draws its kind from GET, PUT and DELETE. */
#define WL_OPERATION_KIND_COUNT 3U
#define WL_U32_BYTES            4U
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

static WL_WARN_UNUSED_RESULT enum wl_status wl_pick(struct choice_driver *driver,
                                                    uint32_t upper_bound, uint32_t *value_out)
{
    const enum choice_status status = choice_pick(driver, upper_bound, value_out);
    return status == CHOICE_STATUS_OK ? WL_STATUS_OK : WL_STATUS_CHOICE_ERROR;
}

WL_WARN_UNUSED_RESULT enum wl_status wl_generate(uint64_t seed, uint32_t key_count,
                                                 struct wl_operation *operations,
                                                 size_t operation_count)
{
    if (key_count == 0U || operations == NULL || operation_count == 0U) {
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

    enum wl_status status = WL_STATUS_OK;
    for (size_t index = 0U; index < operation_count && status == WL_STATUS_OK; ++index) {
        uint32_t kind = 0U;
        uint32_t key_id = 0U;
        status = wl_pick(driver, WL_OPERATION_KIND_COUNT, &kind);
        if (status == WL_STATUS_OK) {
            status = wl_pick(driver, key_count, &key_id);
        }
        if (status == WL_STATUS_OK) {
            staged[index].kind = (enum wl_operation_kind)kind;
            staged[index].key_id = key_id;
            staged[index].generation = (uint32_t)(index + 1U);
        }
    }
    choice_driver_destroy(driver);
    if (status == WL_STATUS_OK) {
        memcpy(operations, staged, operation_count * sizeof(*operations));
    }
    free(staged);
    return status;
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
