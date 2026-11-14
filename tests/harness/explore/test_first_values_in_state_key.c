/* Statuses that no test returns: NO_MEMORY from the host allocations of the runs, and DEVICE_ERROR
 * from the device statistics, which act on a device that the module creates itself. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <explore/explore.h>
#include <kvapi/kvapi.h>
#include <littlefs_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <workload/workload.h>

#include "state_set.h"

/* The state key of a checkpoint covers the values that the first instance returns for every key of
 * the case's models, not only the value of the workload key. After a preload those keys are the
 * workload key and the filler key, and the second mount is compared with all of them.
 *
 * The target wraps the LittleFS scan target and changes one thing: the get of the filler key that
 * the copy of the first instance makes returns its value with the lowest bit of the first byte
 * flipped. The flash, the workload key's value and every decision of the run are the same with and
 * without the change, so two runs differ only in the filler's first-instance value. */

#define FNV1A_64_OFFSET_BASIS UINT64_C(0xCBF29CE484222325)
#define FNV1A_64_PRIME        UINT64_C(0x100000001B3)
#define WORD_BYTES            8U
#define BYTE_BITS             8U
#define BYTE_MASK             0xFFU
#define COPIED_KEY_COUNT      2U
#define FLIPPED_BIT_MASK      0x01U

static const struct scan_config config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .preload_before_update = true,
};

/* The result of one get of the store. */
struct get_record {
    bool present;
    uint8_t value[WL_VALUE_BYTES];
    size_t length;
};

/* What the wrapped store has seen in the current run: the key of the first put, which is the
 * workload key's, the filler key (the first key of a put that differs from it), the number of gets
 * of the filler key, the get that returns a flipped value (0 for none), and the last two gets of
 * any key, the older one first. */
static struct {
    uint8_t first_key[WL_KEY_BYTES];
    bool have_first_key;
    uint8_t filler_key[WL_KEY_BYTES];
    bool have_filler_key;
    uint32_t filler_get_count;
    uint32_t flip_filler_get;
    struct get_record last_gets[COPIED_KEY_COUNT];
} seen;

/* The adapter of the wrapped target: the LittleFS adapter and the two store views. */
struct wrapper {
    void *inner;
    struct kv_store inner_store;
    struct kv_store store;
};

static struct scan_target wrapped_target;

void setUp(void)
{
}

void tearDown(void)
{
}

static enum kv_status wrapped_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                  const uint8_t *value, size_t value_length_bytes)
{
    const struct wrapper *wrapper = context;
    if (!seen.have_first_key) {
        memcpy(seen.first_key, key, key_length_bytes);
        seen.have_first_key = true;
    } else if (!seen.have_filler_key && memcmp(key, seen.first_key, key_length_bytes) != 0) {
        memcpy(seen.filler_key, key, key_length_bytes);
        seen.have_filler_key = true;
    }
    return wrapper->inner_store.put(wrapper->inner_store.context, key, key_length_bytes, value,
                                    value_length_bytes);
}

/* Returns whether `key` is the filler key. */
static bool is_filler_key(const uint8_t *key, size_t key_length_bytes)
{
    return seen.have_filler_key && key_length_bytes == WL_KEY_BYTES &&
           memcmp(key, seen.filler_key, WL_KEY_BYTES) == 0;
}

static enum kv_status wrapped_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                  uint8_t *value, size_t value_capacity_bytes,
                                  size_t *value_length_out)
{
    const struct wrapper *wrapper = context;
    const enum kv_status status =
        wrapper->inner_store.get(wrapper->inner_store.context, key, key_length_bytes, value,
                                 value_capacity_bytes, value_length_out);
    if (is_filler_key(key, key_length_bytes)) {
        ++seen.filler_get_count;
        if (status == KV_STATUS_OK && seen.filler_get_count == seen.flip_filler_get) {
            value[0] ^= FLIPPED_BIT_MASK;
        }
    }
    seen.last_gets[0] = seen.last_gets[1];
    seen.last_gets[1] = (struct get_record){0};
    if (status == KV_STATUS_OK) {
        seen.last_gets[1].present = true;
        seen.last_gets[1].length = *value_length_out;
        memcpy(seen.last_gets[1].value, value, *value_length_out);
    }
    return status;
}

static enum kv_status wrapped_remove(void *context, const uint8_t *key, size_t key_length_bytes)
{
    const struct wrapper *wrapper = context;
    return wrapper->inner_store.remove(wrapper->inner_store.context, key, key_length_bytes);
}

static enum kv_status wrapped_sync(void *context)
{
    const struct wrapper *wrapper = context;
    return wrapper->inner_store.sync(wrapper->inner_store.context);
}

static enum kv_status wrapped_reopen(void *context)
{
    const struct wrapper *wrapper = context;
    return wrapper->inner_store.reopen(wrapper->inner_store.context);
}

static enum scan_status wrapped_create(struct fsim_device *device, void **adapter_out)
{
    struct wrapper *wrapper = calloc(1U, sizeof(*wrapper));
    if (wrapper == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    const enum scan_status status = littlefs_scan_target()->create(device, &wrapper->inner);
    if (status != SCAN_STATUS_OK) {
        free(wrapper);
        return status;
    }
    *adapter_out = wrapper;
    return SCAN_STATUS_OK;
}

static void wrapped_destroy(void *adapter)
{
    struct wrapper *wrapper = adapter;
    if (wrapper != NULL) {
        littlefs_scan_target()->destroy(wrapper->inner);
        free(wrapper);
    }
}

static enum scan_status wrapped_format_and_mount(void *adapter)
{
    const struct wrapper *wrapper = adapter;
    return littlefs_scan_target()->format_and_mount(wrapper->inner);
}

static enum scan_status wrapped_mount(void *adapter)
{
    const struct wrapper *wrapper = adapter;
    return littlefs_scan_target()->mount(wrapper->inner);
}

static struct kv_store wrapped_as_store(void *adapter)
{
    struct wrapper *wrapper = adapter;
    wrapper->inner_store = littlefs_scan_target()->as_store(wrapper->inner);
    wrapper->store = (struct kv_store){.context = wrapper,
                                       .put = wrapped_put,
                                       .get = wrapped_get,
                                       .remove = wrapped_remove,
                                       .sync = wrapped_sync,
                                       .reopen = wrapped_reopen,
                                       .maintenance = wrapper->inner_store.maintenance};
    return wrapper->store;
}

static void build_wrapped_target(void)
{
    wrapped_target = *littlefs_scan_target();
    wrapped_target.create = wrapped_create;
    wrapped_target.destroy = wrapped_destroy;
    wrapped_target.format_and_mount = wrapped_format_and_mount;
    wrapped_target.mount = wrapped_mount;
    wrapped_target.as_store = wrapped_as_store;
}

/* What a run's checkpoint receives, the key that the exploration derives from it, and what the
 * wrapped store had seen at that point. */
struct checkpoint_record {
    uint32_t calls;
    uint64_t flash_digest;
    uint64_t values_digest;
    uint64_t key;
    bool present;
    uint8_t value[WL_VALUE_BYTES];
    size_t value_length;
    uint32_t filler_get_count;
    struct get_record copied[COPIED_KEY_COUNT];
};

static bool record_checkpoint(void *context, uint64_t flash_digest, uint64_t first_values_digest,
                              const uint8_t *value, size_t value_length, bool present)
{
    struct checkpoint_record *record = context;
    ++record->calls;
    record->flash_digest = flash_digest;
    record->values_digest = first_values_digest;
    record->key =
        explore_state_key(flash_digest, first_values_digest, present, value, value_length);
    record->present = present;
    record->value_length = value_length;
    memcpy(record->value, value, value_length);
    record->filler_get_count = seen.filler_get_count;
    memcpy(record->copied, seen.last_gets, sizeof(record->copied));
    return true;
}

/* Runs the deferred case at the update's first program, with every draw 0, and the get of the
 * filler key that is number `flip_filler_get` flipped (0 flips none). */
static void run_first_program_case(uint32_t flip_filler_get, struct checkpoint_record *record)
{
    struct scan_preload_plan plan = {false, 0U};
    uint64_t *indices = NULL;
    size_t count = 0U;
    struct choice_driver *choices = NULL;
    struct scan_deferred_result result = {0};
    const struct scan_checkpoint checkpoint = {.continue_case = record_checkpoint,
                                               .context = record};

    build_wrapped_target();
    *record = (struct checkpoint_record){0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(&wrapped_target, &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_list_program_targets_planned(
                                              &wrapped_target, &config, &plan, &indices, &count));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    memset(&seen, 0, sizeof(seen));
    seen.flip_filler_get = flip_filler_get;
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, scan_run_deferred_case_planned(&wrapped_target, &config, &plan, indices[0],
                                                       0U, choices, &checkpoint, &result));
    TEST_ASSERT_EQUAL_UINT32(1U, record->calls);
    choice_driver_destroy(choices);
    free(indices);
}

/* Adds `count` bytes to a FNV-1a 64 hash. */
static uint64_t model_bytes(uint64_t hash, const uint8_t *bytes, size_t count)
{
    for (size_t index = 0U; index < count; ++index) {
        hash ^= (uint64_t)bytes[index];
        hash *= FNV1A_64_PRIME;
    }
    return hash;
}

/* Adds the eight bytes of `word`, least significant first. */
static uint64_t model_word(uint64_t hash, uint64_t word)
{
    uint8_t bytes[WORD_BYTES];
    for (size_t index = 0U; index < WORD_BYTES; ++index) {
        bytes[index] = (uint8_t)((word >> (index * BYTE_BITS)) & BYTE_MASK);
    }
    return model_bytes(hash, bytes, WORD_BYTES);
}

/* The digest of the copied values, from their layout: for each key in the order of the copy, a
 * presence byte, and for a present value its length as eight bytes and its bytes. */
static uint64_t model_values_digest(const struct get_record *records)
{
    uint64_t hash = FNV1A_64_OFFSET_BASIS;
    for (size_t index = 0U; index < COPIED_KEY_COUNT; ++index) {
        const uint8_t presence = records[index].present ? 1U : 0U;
        hash = model_bytes(hash, &presence, 1U);
        if (records[index].present) {
            hash = model_word(hash, (uint64_t)records[index].length);
            hash = model_bytes(hash, records[index].value, records[index].length);
        }
    }
    return hash;
}

/* The state key, from its layout: the flash digest, the digest of the copied values, the presence
 * byte and the length of the workload key's value as eight bytes, and its bytes. */
static uint64_t model_key(const struct checkpoint_record *record, uint64_t values_digest)
{
    const uint8_t presence = record->present ? 1U : 0U;
    uint64_t hash = model_word(FNV1A_64_OFFSET_BASIS, record->flash_digest);
    hash = model_word(hash, values_digest);
    hash = model_bytes(hash, &presence, 1U);
    hash = model_word(hash, (uint64_t)record->value_length);
    return model_bytes(hash, record->value, record->value_length);
}

/* Two runs of one case whose first instance returns the same value for the workload key and values
 * for the filler key that differ in one bit. Their flash digests and workload values are equal. The
 * digest of the copied values and the key of each run equal the models', which hash the filler's
 * bytes, so the two runs get different digests and different keys. The flip is the last get of the
 * filler key before the checkpoint, which is the copy's. */
static void test_state_key_follows_the_filler_value_of_the_first_instance(void)
{
    struct checkpoint_record unchanged;
    struct checkpoint_record flipped;

    run_first_program_case(0U, &unchanged);
    run_first_program_case(unchanged.filler_get_count, &flipped);

    TEST_ASSERT_EQUAL_UINT32(unchanged.filler_get_count, flipped.filler_get_count);
    TEST_ASSERT_EQUAL_HEX64(unchanged.flash_digest, flipped.flash_digest);
    TEST_ASSERT_TRUE(unchanged.present);
    TEST_ASSERT_TRUE(flipped.present);
    TEST_ASSERT_EQUAL_UINT(unchanged.value_length, flipped.value_length);
    TEST_ASSERT_EQUAL_MEMORY(unchanged.value, flipped.value, unchanged.value_length);

    /* The copy asks for the workload key first and for the filler key second. */
    const struct get_record *filler_before = &unchanged.copied[1];
    const struct get_record *filler_after = &flipped.copied[1];
    TEST_ASSERT_EQUAL_UINT(filler_before->length, filler_after->length);
    TEST_ASSERT_EQUAL_UINT8(filler_before->value[0] ^ FLIPPED_BIT_MASK, filler_after->value[0]);
    TEST_ASSERT_EQUAL_MEMORY(&filler_before->value[1], &filler_after->value[1],
                             filler_before->length - 1U);

    TEST_ASSERT_EQUAL_HEX64(model_values_digest(unchanged.copied), unchanged.values_digest);
    TEST_ASSERT_EQUAL_HEX64(model_values_digest(flipped.copied), flipped.values_digest);
    TEST_ASSERT_EQUAL_HEX64(model_key(&unchanged, model_values_digest(unchanged.copied)),
                            unchanged.key);
    TEST_ASSERT_EQUAL_HEX64(model_key(&flipped, model_values_digest(flipped.copied)), flipped.key);
}

/* Two runs of one case with the same changes give the same digest of the copied values and the same
 * key. */
static void test_repeated_runs_give_the_same_key(void)
{
    struct checkpoint_record first;
    struct checkpoint_record second;

    run_first_program_case(0U, &first);
    run_first_program_case(0U, &second);

    TEST_ASSERT_EQUAL_HEX64(first.values_digest, second.values_digest);
    TEST_ASSERT_EQUAL_HEX64(first.key, second.key);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_state_key_follows_the_filler_value_of_the_first_instance);
    RUN_TEST(test_repeated_runs_give_the_same_key);
    return UNITY_END();
}
