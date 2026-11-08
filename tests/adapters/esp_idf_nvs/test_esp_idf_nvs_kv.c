/* The ESP-IDF NVS adapter. Statuses that no test returns: NO_MEMORY, from the host allocation of
 * the adapter in esp_idf_nvs_kv_create and from an allocation of the library in a store callback,
 * since no test makes an allocation fail. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <esp_idf_nvs_kv/esp_idf_nvs_kv.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <nvs.h>
#include <refmodel/refmodel.h>
#include <unity.h>
#include <workload/workload.h>

#include "adapter_workload.h"
#include "inexact_assertions.h"
#include "input_generator.h"

static struct fsim_device *test_device;
static struct esp_idf_nvs_kv *test_adapter;
static struct choice_driver *test_choices;
static struct choice_driver *test_outcome_choices;
static struct ref_model *test_model;
static struct wl_operation *test_operations;

/* Key 0x6B 0x00 0x00 0x00, which the adapter stores under the NVS name "6b000000". */
static const uint8_t test_key[] = {0x6BU, 0x00U, 0x00U, 0x00U};

#define TEST_SECTOR_COUNT 16U

/* Releases the store of the current test: the model, the operations, the choice drivers, the
 * adapter and the device. A NULL pointer is skipped. */
static void release_store(void)
{
    ref_model_destroy(test_model);
    test_model = NULL;
    free(test_operations);
    test_operations = NULL;
    choice_driver_destroy(test_choices);
    test_choices = NULL;
    choice_driver_destroy(test_outcome_choices);
    test_outcome_choices = NULL;
    esp_idf_nvs_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

void setUp(void)
{
}

void tearDown(void)
{
    release_store();
}

/* The common comparison geometry: 16 sectors of 4096 bytes, read and programmed one byte at a time.
 */
static void create_device(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = TEST_SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
}

static struct kv_store create_formatted_store(void)
{
    create_device();
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_OK,
                          esp_idf_nvs_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_OK, esp_idf_nvs_kv_format(test_adapter));
    return esp_idf_nvs_kv_as_store(test_adapter);
}

static uint64_t operation_count(void)
{
    struct fsim_stats stats = {0U, 0U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    return stats.operation_count;
}

/* Arms a clean cut before the flash operation `operations_ahead` operations after the last one. */
static void cut_before_operation(uint64_t operations_ahead)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &test_choices));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_clean_cut(test_device, operation_count() + operations_ahead, test_choices));
}

static void test_format_put_get_and_remove_round_trip(void)
{
    const uint8_t value[3] = {0x61U, 0x62U, 0x63U};
    uint8_t out[sizeof(value)] = {0U};
    size_t length = 0U;
    const struct kv_store store = create_formatted_store();

    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), out,
                                                  sizeof(out), &length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value), length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, out, sizeof(value));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.remove(store.context, test_key, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          store.remove(store.context, test_key, sizeof(test_key)));
}

static void test_put_overwrites_the_value_of_the_key(void)
{
    const uint8_t first[3] = {0x61U, 0x62U, 0x63U};
    const uint8_t second[2] = {0x78U, 0x79U};
    uint8_t out[sizeof(first)] = {0U};
    size_t length = 0U;
    const struct kv_store store = create_formatted_store();

    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), first, sizeof(first)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), second, sizeof(second)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), out,
                                                  sizeof(out), &length));
    TEST_ASSERT_EQUAL_UINT(sizeof(second), length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(second, out, sizeof(second));
}

/* The adapter stores a key under its lowercase hexadecimal name in the namespace "kv", which NVS
 * itself reads back through its C interface. */
static void test_key_is_stored_under_its_lowercase_hexadecimal_name(void)
{
    static const uint8_t key[] = {0xA5U, 0x0FU, 0xF0U};
    static const uint8_t value[] = {0x01U, 0x02U};
    uint8_t out[sizeof(value)] = {0U};
    size_t length = sizeof(out);
    nvs_handle_t handle = 0U;
    const struct kv_store store = create_formatted_store();

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(ESP_OK, nvs_open_from_partition("nvs", "kv", NVS_READONLY, &handle));
    TEST_ASSERT_EQUAL_INT(ESP_OK, nvs_get_blob(handle, "a50ff0", out, &length));
    nvs_close(handle);
    TEST_ASSERT_EQUAL_UINT(sizeof(value), length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, out, sizeof(value));
}

/* The keys of one seed of the generated-key test, and how often each key length was drawn. */
enum { GENERATED_KEYS_PER_SEED = 40 };
struct generated_keys {
    uint8_t keys[GENERATED_KEYS_PER_SEED][ESP_IDF_NVS_KV_MAX_KEY_BYTES];
    size_t lengths[GENERATED_KEYS_PER_SEED];
    size_t length_counts[ESP_IDF_NVS_KV_MAX_KEY_BYTES + 1U];
};

/* Draws each key of `generated`, 1 to 7 bytes long, and puts the value {index, seed index} under
 * it. */
static void put_generated_keys(const struct kv_store *store, uint64_t seed, uint8_t seed_index,
                               struct generated_keys *generated)
{
    struct input_generator generator = {seed};
    for (size_t index = 0U; index < (size_t)GENERATED_KEYS_PER_SEED; ++index) {
        const size_t length =
            1U + (size_t)input_generator_below(&generator, ESP_IDF_NVS_KV_MAX_KEY_BYTES);
        for (size_t byte = 0U; byte < length; ++byte) {
            generated->keys[index][byte] = (uint8_t)input_generator_next(&generator);
        }
        generated->lengths[index] = length;
        generated->length_counts[length] += 1U;
        const uint8_t value[2] = {(uint8_t)index, seed_index};
        TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store->put(store->context, generated->keys[index],
                                                       length, value, sizeof(value)));
    }
}

/* The model of the test: the index of the last put whose key equals the key of put `index`. */
static size_t last_put_of_the_key(const struct generated_keys *generated, size_t index)
{
    size_t last = index;
    for (size_t later = index + 1U; later < (size_t)GENERATED_KEYS_PER_SEED; ++later) {
        if (generated->lengths[later] == generated->lengths[index] &&
            memcmp(generated->keys[later], generated->keys[index], generated->lengths[index]) ==
                0) {
            last = later;
        }
    }
    return last;
}

/* Keys of 1 to 7 bytes drawn from three seeds are stored together, each with a value of its own;
 * every key then reads back the value of its last put, as the model of the test holds it. Two keys
 * that differ in any byte or in their length must name different entries. */
static void test_generated_keys_of_every_length_name_distinct_entries(void)
{
    static const uint64_t seeds[] = {UINT64_C(0x45535031), UINT64_C(0x4E56), UINT64_C(0xC0DE5)};
    static struct generated_keys generated;
    size_t length_counts[ESP_IDF_NVS_KV_MAX_KEY_BYTES + 1U] = {0U};
    char message[64];

    for (size_t seed_index = 0U; seed_index < sizeof(seeds) / sizeof(seeds[0]); ++seed_index) {
        memset(&generated, 0, sizeof(generated));
        const struct kv_store store = create_formatted_store();
        put_generated_keys(&store, seeds[seed_index], (uint8_t)seed_index, &generated);
        for (size_t index = 0U; index < (size_t)GENERATED_KEYS_PER_SEED; ++index) {
            uint8_t out[2] = {0U};
            size_t length = 0U;
            const enum kv_status status =
                store.get(store.context, generated.keys[index], generated.lengths[index], out,
                          sizeof(out), &length);
            const uint8_t expected[2] = {(uint8_t)last_put_of_the_key(&generated, index),
                                         (uint8_t)seed_index};
            if (status != KV_STATUS_OK || length != 2U || memcmp(out, expected, 2U) != 0) {
                (void)snprintf(message, sizeof(message), "seed 0x%llX case %zu",
                               (unsigned long long)seeds[seed_index], index);
                TEST_FAIL_MESSAGE(message);
            }
        }
        for (size_t length = 1U; length <= ESP_IDF_NVS_KV_MAX_KEY_BYTES; ++length) {
            length_counts[length] += generated.length_counts[length];
        }
        release_store();
    }
    for (size_t length = 1U; length <= ESP_IDF_NVS_KV_MAX_KEY_BYTES; ++length) {
        ASSERT_CLASS_REACHED(length_counts[length]);
    }
}

static void test_get_too_small_preserves_output(void)
{
    const uint8_t value[10] = {1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 10U};
    uint8_t one_short[sizeof(value) - 1U];
    uint8_t untouched[sizeof(value) - 1U];
    size_t length = 77U;
    const struct kv_store store = create_formatted_store();

    memset(one_short, 0xAA, sizeof(one_short));
    memset(untouched, 0xAA, sizeof(untouched));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_BUFFER_TOO_SMALL,
                          store.get(store.context, test_key, sizeof(test_key), one_short,
                                    sizeof(one_short), &length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(untouched, one_short, sizeof(one_short));
    TEST_ASSERT_EQUAL_UINT(77U, length);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_BUFFER_TOO_SMALL,
                          store.get(store.context, test_key, sizeof(test_key), NULL, 0U, &length));
    TEST_ASSERT_EQUAL_UINT(77U, length);
}

static void test_get_refuses_a_null_value_with_a_capacity_and_a_null_length(void)
{
    uint8_t out[1] = {0U};
    size_t length = 0U;
    const struct kv_store store = create_formatted_store();

    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, test_key, sizeof(test_key), NULL, 1U, &length));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.get(store.context, test_key, sizeof(test_key), out, sizeof(out), NULL));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.get(store.context, NULL, sizeof(test_key), out, sizeof(out), &length));
}

static void test_store_calls_refuse_a_null_adapter(void)
{
    const uint8_t value[1] = {0x01U};
    uint8_t out[1] = {0U};
    size_t length = 0U;
    const struct kv_store store = esp_idf_nvs_kv_as_store(NULL);

    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.get(store.context, test_key, sizeof(test_key), out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.remove(store.context, test_key, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.sync(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_INVALID_ARGUMENT, esp_idf_nvs_kv_format(NULL));
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_INVALID_ARGUMENT, esp_idf_nvs_kv_mount(NULL));
}

/* Before a format or a mount, NVS holds no partition and no namespace, so every call fails in the
 * library. */
static void test_store_calls_on_an_unmounted_adapter_report_io_error(void)
{
    const uint8_t value[1] = {0x01U};
    uint8_t out[1] = {0U};
    size_t length = 0U;

    create_device();
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_OK,
                          esp_idf_nvs_kv_create(test_device, &test_adapter));
    const struct kv_store store = esp_idf_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.put(store.context, test_key, sizeof(test_key),
                                                        value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.get(store.context, test_key, sizeof(test_key),
                                                        out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.remove(store.context, test_key, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.sync(store.context));
}

static void test_sync_of_a_mounted_store_returns_ok_and_writes_nothing(void)
{
    const struct kv_store store = create_formatted_store();
    const uint64_t operations_before = operation_count();

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.sync(store.context));
    TEST_ASSERT_EQUAL_UINT64(operations_before, operation_count());
}

static void test_empty_or_null_value_is_rejected_and_stores_no_key(void)
{
    const uint8_t value[1] = {0x01U};
    uint8_t out[1] = {0U};
    size_t length = 0U;
    const struct kv_store store = create_formatted_store();

    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, test_key, sizeof(test_key), value, 0U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, test_key, sizeof(test_key), NULL, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         out, sizeof(out), &length));
}

/* Keys hold 1 to 7 bytes: 0 and 8 bytes are refused by put, get and remove, 1 and 7 bytes are
 * stored. */
static void test_keys_hold_one_to_seven_bytes(void)
{
    static const uint8_t long_key[8] = {1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U};
    const uint8_t value[1] = {0x01U};
    uint8_t out[1] = {0U};
    size_t length = 0U;
    const struct kv_store store = create_formatted_store();

    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, long_key, 0U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, long_key, 8U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, NULL, 1U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, long_key, 8U, out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.remove(store.context, long_key, 0U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.remove(store.context, long_key, 8U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, long_key, 1U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, long_key, 7U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.get(store.context, long_key, 7U, out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.remove(store.context, long_key, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.get(store.context, long_key, 7U, out, sizeof(out), &length));
}

static void test_longest_value_round_trips_and_one_byte_more_is_refused(void)
{
    uint8_t value[ESP_IDF_NVS_KV_MAX_VALUE_BYTES + 1U];
    uint8_t out[ESP_IDF_NVS_KV_MAX_VALUE_BYTES + 1U] = {0U};
    size_t length = 0U;
    const struct kv_store store = create_formatted_store();

    for (size_t index = 0U; index < sizeof(value); ++index) {
        value[index] = (uint8_t)index;
    }
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value,
                                                  ESP_IDF_NVS_KV_MAX_VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), out,
                                                  sizeof(out), &length));
    TEST_ASSERT_EQUAL_UINT(ESP_IDF_NVS_KV_MAX_VALUE_BYTES, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, out, ESP_IDF_NVS_KV_MAX_VALUE_BYTES);
}

/* A value of one byte, the shortest, round trips. */
static void test_one_byte_value_round_trips(void)
{
    const uint8_t value[1] = {0x00U};
    uint8_t out[1] = {0xFFU};
    size_t length = 0U;
    const struct kv_store store = create_formatted_store();

    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), out,
                                                  sizeof(out), &length));
    TEST_ASSERT_EQUAL_UINT(1U, length);
    TEST_ASSERT_EQUAL_HEX8(0x00U, out[0]);
}

/* A new adapter on the same flash mounts the entries of the first. Destroying the first writes
 * nothing to the flash. */
static void test_values_survive_a_new_adapter_on_the_same_flash(void)
{
    const uint8_t value[2] = {0x6FU, 0x6BU};
    uint8_t out[sizeof(value)] = {0U};
    size_t length = 0U;
    struct kv_store store = create_formatted_store();

    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    const uint64_t operations_before = operation_count();
    esp_idf_nvs_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_UINT64(operations_before, operation_count());
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_OK,
                          esp_idf_nvs_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_OK, esp_idf_nvs_kv_mount(test_adapter));
    store = esp_idf_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), out,
                                                  sizeof(out), &length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, out, sizeof(value));
}

/* A second adapter is refused while the first one is alive, and accepted once it is destroyed. */
static void test_create_refuses_a_second_adapter_while_one_is_alive(void)
{
    struct esp_idf_nvs_kv *second = NULL;
    struct fsim_device *other_device = NULL;
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = TEST_SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};

    (void)create_formatted_store();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &other_device));
    second = test_adapter;
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_BUSY, esp_idf_nvs_kv_create(other_device, &second));
    TEST_ASSERT_NULL(second);
    esp_idf_nvs_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_OK, esp_idf_nvs_kv_create(other_device, &second));
    esp_idf_nvs_kv_destroy(second);
    fsim_device_destroy(other_device);
}

static void test_create_refuses_a_null_argument_and_a_device_that_does_not_read_single_bytes(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = TEST_SECTOR_COUNT,
                                           .read_unit_bytes = 4U,
                                           .program_unit_bytes = 4U};
    struct esp_idf_nvs_kv *refused = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_INVALID_ARGUMENT,
                          esp_idf_nvs_kv_create(test_device, &refused));
    TEST_ASSERT_NULL(refused);
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_INVALID_ARGUMENT,
                          esp_idf_nvs_kv_create(NULL, &refused));
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_INVALID_ARGUMENT,
                          esp_idf_nvs_kv_create(test_device, NULL));
}

static void test_reopen_callback_keeps_the_written_value(void)
{
    const uint8_t value[1] = {0x5AU};
    uint8_t out[1] = {0U};
    size_t length = 0U;
    const struct kv_store store = create_formatted_store();

    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), out,
                                                  sizeof(out), &length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, out, sizeof(value));
}

/* A removed key stays absent after the store is mounted again. */
static void test_remove_persists_across_reopen(void)
{
    const uint8_t value[1] = {0x5AU};
    uint8_t out[1] = {0U};
    size_t length = 0U;
    const struct kv_store store = create_formatted_store();

    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.remove(store.context, test_key, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         out, sizeof(out), &length));
}

/* The keys and values of the full-store test: id `id` is its four-byte little-endian key, and each
 * value is 256 bytes of `id` modulo 256. */
static void fill_id_key(uint32_t id, uint8_t key[4])
{
    for (size_t byte = 0U; byte < 4U; ++byte) {
        key[byte] = (uint8_t)(id >> (byte * 8U));
    }
}

/* The full-store test stops after this many puts. The store refuses a put well before this count.
 */
#define FULL_STORE_ATTEMPT_LIMIT 2000U

/* Each put stores a new key until the store refuses one. The refusal is NO_SPACE, the refused key
 * stays absent, and the first and the last stored entries still read back their values. */
static void test_put_into_a_full_store_reports_no_space(void)
{
    uint8_t key[4];
    uint8_t value[ESP_IDF_NVS_KV_MAX_VALUE_BYTES];
    uint8_t output[ESP_IDF_NVS_KV_MAX_VALUE_BYTES];
    size_t output_length = 0U;
    uint32_t stored = 0U;
    bool refused = false;
    const struct kv_store store = create_formatted_store();

    for (uint32_t id = 0U; id < FULL_STORE_ATTEMPT_LIMIT && !refused; ++id) {
        fill_id_key(id, key);
        memset(value, (int)(id & 0xFFU), sizeof(value));
        const enum kv_status status =
            store.put(store.context, key, sizeof(key), value, sizeof(value));
        refused = status == KV_STATUS_NO_SPACE;
        if (!refused) {
            TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, status);
            stored = id + 1U;
        }
    }
    TEST_ASSERT_TRUE(refused);
    ASSERT_CLASS_REACHED(stored);
    fill_id_key(0U, key);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(ESP_IDF_NVS_KV_MAX_VALUE_BYTES, output_length);
    TEST_ASSERT_EQUAL_HEX8(0x00U, output[0]);
    fill_id_key(stored - 1U, key);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_HEX8((uint8_t)((stored - 1U) & 0xFFU), output[0]);
    fill_id_key(stored, key);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

/* A power cut before the first flash operation of a put makes the put return IO_ERROR. The put
 * stores nothing, and the entry stored before it reads back after the reopen. */
static void test_put_cut_before_its_first_operation_reports_io_error_and_keeps_earlier_entries(void)
{
    static const uint8_t earlier_value[] = {0x11U};
    static const uint8_t cut_key[] = {0x6DU, 0x00U, 0x00U, 0x00U};
    static const uint8_t cut_value[] = {0x22U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    const struct kv_store store = create_formatted_store();

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key),
                                                  earlier_value, sizeof(earlier_value)));
    cut_before_operation(1U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.put(store.context, cut_key, sizeof(cut_key),
                                                        cut_value, sizeof(cut_value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, cut_key, sizeof(cut_key),
                                                         output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(earlier_value, output, sizeof(earlier_value));
}

/* Puts the one-byte value 0x33 under the test key and arms a clean cut before the flash operation
 * `operations_ahead` operations later. The put programs the data item, the data entry and the blob
 * index, each 32 bytes at 96, 128 and 160, each followed by the 4-byte word of its entry state at
 * 32 (Page::writeEntry and Page::writeItem, nvs_page.cpp). */
static struct kv_store put_and_cut_before_operation(uint64_t operations_ahead)
{
    static const uint8_t value[] = {0x33U};
    const struct kv_store store = create_formatted_store();
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    cut_before_operation(operations_ahead);
    return store;
}

/* Mounts the store again and checks that the test key still holds 0x33. */
static void expect_the_value_after_a_reopen(const struct kv_store *store)
{
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store->reopen(store->context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store->get(store->context, test_key, sizeof(test_key),
                                                   output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(1U, output_length);
    TEST_ASSERT_EQUAL_HEX8(0x33U, output[0]);
}

/* A get reads the blob index twice, at 160 (getItemDataSize, then readMultiPageBlob in
 * nvs_storage.cpp), then the data item at 96 and the data entry at 128. A cut before the fourth
 * read, of the value, makes the read fail, which NVS returns (readVariableLengthItemData,
 * nvs_page.cpp): the get reports IO_ERROR and leaves its outputs unchanged. */
static void test_get_whose_value_read_is_cut_reports_io_error_and_keeps_the_value(void)
{
    uint8_t output[1] = {0x5AU};
    size_t output_length = 9U;
    const struct kv_store store = put_and_cut_before_operation(4U);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.get(store.context, test_key, sizeof(test_key),
                                                        output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_HEX8(0x5AU, output[0]);
    TEST_ASSERT_EQUAL_UINT(9U, output_length);
    expect_the_value_after_a_reopen(&store);
}

/* A cut before the first read of a get or a remove, the lookup of the blob index, makes NVS report
 * the key absent: Page::findItem marks the page invalid when a read fails (nvs_page.cpp), and
 * Storage::findItem returns ESP_ERR_NVS_NOT_FOUND after the lookup of every page failed or missed
 * (nvs_storage.cpp). The flash is unchanged, so the value reads back after a reopen. */
static void test_get_and_remove_whose_lookup_read_is_cut_report_the_key_absent(void)
{
    uint8_t output[1] = {0x5AU};
    size_t output_length = 9U;
    const struct kv_store store = put_and_cut_before_operation(1U);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_HEX8(0x5AU, output[0]);
    TEST_ASSERT_EQUAL_UINT(9U, output_length);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          store.remove(store.context, test_key, sizeof(test_key)));
    expect_the_value_after_a_reopen(&store);
}

/* A remove reads the blob index three times (eraseItem, eraseMultiPageBlob and eraseEntryAndSpan),
 * then programs its entry state word at 32. A cut before that program, the fourth operation, makes
 * the remove report IO_ERROR, and the index is still written, so the value reads back after a
 * reopen. */
static void test_remove_whose_first_program_is_cut_reports_io_error_and_keeps_the_value(void)
{
    const struct kv_store store = put_and_cut_before_operation(4U);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.remove(store.context, test_key, sizeof(test_key)));
    expect_the_value_after_a_reopen(&store);
}

/* The outcome that the choice driver gives an end-of-life program: 0 completes the program and 1
 * fails it, as the choice contract of flashsim.h states. */
#define TEST_OUTCOME_COMPLETES 0U
#define TEST_OUTCOME_FAILS     1U

/* The program that the failing-program tests fail: the 32-byte entry at page address 192, which is
 * the first entry of the second put (key 0x02). The nine programs before it are the page header at
 * address 0, the namespace entry at 64 with its state write at 32, and the three entries of the
 * first put (96, 128 and 160), each with its state write at 32.
 * test_second_put_starts_at_the_failing_program_index counts them with a dry run. */
#define TEST_FAILING_PROGRAM_INDEX 9U

static uint64_t programs_started;

/* Counts the programs that the device starts, through its operation observer. */
static void count_programs_started(void *context, uint64_t operation_index,
                                   enum fsim_trace_operation operation, uint64_t address_bytes,
                                   uint64_t length_bytes)
{
    (void)context;
    (void)operation_index;
    (void)address_bytes;
    (void)length_bytes;
    if (operation == FSIM_TRACE_OPERATION_PROGRAM) {
        ++programs_started;
    }
}

static uint64_t operations_started;

static void count_operations_started(void *context, uint64_t operation_index,
                                     enum fsim_trace_operation operation, uint64_t address_bytes,
                                     uint64_t length_bytes)
{
    (void)context;
    (void)operation_index;
    (void)operation;
    (void)address_bytes;
    (void)length_bytes;
    ++operations_started;
}

/* Creates a device of the generic profile at the endurance of 1, so that after its first erase of
 * a sector every program draws an end-of-life outcome from the attached driver. The driver answers
 * `outcomes` in order and then 0, which completes each later program. */
static void create_worn_device(const uint32_t *outcomes, size_t outcome_count)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = TEST_SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    struct fsim_profile profile = fsim_profile_generic_nor;
    profile.endurance_erases = 1U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_create(&geometry, &profile, &test_device));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_prefix(outcomes, outcome_count, &test_outcome_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_choice_driver(test_device, test_outcome_choices));
}

/* Formats a store and puts one key on a device where no program fails, and returns how many
 * programs had started when that put returned. The first program of the next put has that index. */
static uint64_t programs_before_the_next_put(void)
{
    static const uint8_t first_key[] = {0x01U, 0x00U, 0x00U, 0x00U};
    static const uint8_t first_value[] = {0xA1U, 0xA2U, 0xA3U, 0xA4U};
    create_worn_device(NULL, 0U);
    programs_started = 0U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_operation_observer(
                                              test_device, count_programs_started, NULL));
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_OK,
                          esp_idf_nvs_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_OK, esp_idf_nvs_kv_format(test_adapter));
    const struct kv_store store = esp_idf_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, first_key, sizeof(first_key),
                                                  first_value, sizeof(first_value)));
    const uint64_t programs = programs_started;
    release_store();
    return programs;
}

/* Keys and values of the tests of the reinitialisation. Key A is committed before the failed
 * program, the put of key B fails, and the put of key C reports INVALID_STATE, which leaves the
 * reinitialisation pending for the next call. */
static const uint8_t reinit_key_a[] = {0x01U, 0x00U, 0x00U, 0x00U};
static const uint8_t reinit_key_b[] = {0x02U, 0x00U, 0x00U, 0x00U};
static const uint8_t reinit_key_c[] = {0x03U, 0x00U, 0x00U, 0x00U};
static const uint8_t reinit_value_a[] = {0xA1U, 0xA2U, 0xA3U, 0xA4U};
static const uint8_t reinit_value_b[] = {0xB1U, 0xB2U};
static const uint8_t reinit_value_c[] = {0xC1U};

/* Creates a store whose program at TEST_FAILING_PROGRAM_INDEX fails, formats it, and runs the three
 * puts above. Returns the store, whose reinitialisation is pending. */
static struct kv_store store_with_pending_reinitialisation(void)
{
    uint32_t outcomes[TEST_FAILING_PROGRAM_INDEX + 1U];
    memset(outcomes, 0, sizeof(outcomes));
    outcomes[TEST_FAILING_PROGRAM_INDEX] = TEST_OUTCOME_FAILS;
    create_worn_device(outcomes, TEST_FAILING_PROGRAM_INDEX + 1U);
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_OK,
                          esp_idf_nvs_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_OK, esp_idf_nvs_kv_format(test_adapter));
    const struct kv_store store = esp_idf_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, reinit_key_a, sizeof(reinit_key_a),
                                                  reinit_value_a, sizeof(reinit_value_a)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.put(store.context, reinit_key_b, sizeof(reinit_key_b),
                                    reinit_value_b, sizeof(reinit_value_b)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.put(store.context, reinit_key_c, sizeof(reinit_key_c),
                                    reinit_value_c, sizeof(reinit_value_c)));
    return store;
}

/* The program at TEST_FAILING_PROGRAM_INDEX is the first entry of the second put. Its failure makes
 * the page refuse its writes, so the third put reports INVALID_STATE. The adapter reinitialises NVS
 * before its next call, which reads the first key back from the same page. The failed put is not
 * retried. */
static void test_failed_program_then_invalid_state_reinitialises_and_keeps_the_earlier_key(void)
{
    uint8_t out[4] = {0U, 0U, 0U, 0U};
    size_t length = 0U;
    const struct kv_store store = store_with_pending_reinitialisation();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, reinit_key_a, sizeof(reinit_key_a),
                                                  out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_UINT(sizeof(reinit_value_a), length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(reinit_value_a, out, sizeof(reinit_value_a));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_NOT_FOUND,
        store.get(store.context, reinit_key_b, sizeof(reinit_key_b), out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, reinit_key_c, sizeof(reinit_key_c),
                                                  reinit_value_c, sizeof(reinit_value_c)));
}

/* The dry run counts the programs of the format and of the first put: nine. The first program of
 * the second put therefore has the index that the failing program of the store above uses. */
static void test_second_put_starts_at_the_failing_program_index(void)
{
    TEST_ASSERT_EQUAL_UINT64(TEST_FAILING_PROGRAM_INDEX, programs_before_the_next_put());
}

/* A remove that follows the pending reinitialisation runs on the reopened namespace. Without the
 * reinitialisation, the invalid page refuses the lookup and the remove reports NOT_FOUND. */
static void test_remove_after_invalid_state_reinitialises_before_erasing(void)
{
    uint8_t out[4] = {0U, 0U, 0U, 0U};
    size_t length = 0U;
    const struct kv_store store = store_with_pending_reinitialisation();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.remove(store.context, reinit_key_a, sizeof(reinit_key_a)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_NOT_FOUND,
        store.get(store.context, reinit_key_a, sizeof(reinit_key_a), out, sizeof(out), &length));
}

/* A sync that follows the pending reinitialisation reopens the namespace first, so the key
 * committed before the failed program stays readable. The sync starts 157 device operations, all of
 * them the mount that the reinitialisation runs: NVSHandleSimple::commit makes no device operation,
 * so without the reinitialisation the sync starts none. */
static void test_sync_after_invalid_state_reinitialises_before_committing(void)
{
    uint8_t out[4] = {0U, 0U, 0U, 0U};
    size_t length = 0U;
    const struct kv_store store = store_with_pending_reinitialisation();
    operations_started = 0U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_operation_observer(
                                              test_device, count_operations_started, NULL));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.sync(store.context));
    TEST_ASSERT_EQUAL_UINT64(157U, operations_started);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, reinit_key_a, sizeof(reinit_key_a),
                                                  out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_UINT(sizeof(reinit_value_a), length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(reinit_value_a, out, sizeof(reinit_value_a));
}

/* A power cut before the first read of the reinitialisation makes its mount fail, so the sync
 * reports IO_ERROR and does not commit. The flash is unchanged, so the earlier key reads back after
 * the reopen. */
static void
test_sync_whose_reinitialisation_first_read_is_cut_reports_io_error_and_keeps_the_key(void)
{
    uint8_t out[4] = {0U, 0U, 0U, 0U};
    size_t length = 0U;
    const struct kv_store store = store_with_pending_reinitialisation();
    cut_before_operation(1U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.sync(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, reinit_key_a, sizeof(reinit_key_a),
                                                  out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_UINT(sizeof(reinit_value_a), length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(reinit_value_a, out, sizeof(reinit_value_a));
}

/* A format of a store that holds a key erases the partition, so the key is absent afterwards. */
static void test_format_of_a_store_that_holds_a_key_leaves_it_absent(void)
{
    const uint8_t value[1] = {0x44U};
    uint8_t out[1] = {0U};
    size_t length = 0U;
    const struct kv_store store = create_formatted_store();

    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_OK, esp_idf_nvs_kv_format(test_adapter));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         out, sizeof(out), &length));
}

/* The library erases the partition sector by sector, from the first (nvs_flash_erase_partition_ptr
 * calls esp_partition_erase_range over the whole partition). A power cut before the sixteenth erase
 * makes the format fail with LIBRARY_ERROR, after the first sector was erased and before the last
 * one is. */
static void test_format_reports_library_error_when_the_erase_of_the_last_sector_is_cut(void)
{
    static const uint8_t zero[1] = {0x00U};
    uint8_t first_sector_byte[1] = {0U};
    uint8_t last_sector_byte[1] = {0xAAU};

    create_device();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(test_device, 0U, zero, sizeof(zero)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(test_device, 61440U, zero, sizeof(zero)));
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_OK,
                          esp_idf_nvs_kv_create(test_device, &test_adapter));
    cut_before_operation(TEST_SECTOR_COUNT);
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_LIBRARY_ERROR, esp_idf_nvs_kv_format(test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(test_device, 0U, first_sector_byte, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(test_device, 61440U, last_sector_byte, 1U));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, first_sector_byte[0]);
    TEST_ASSERT_EQUAL_HEX8(0x00U, last_sector_byte[0]);
}

/* A power cut before the first read of a mount makes the mount fail with LIBRARY_ERROR, and leaves
 * the adapter unmounted: its store calls report IO_ERROR. */
static void test_mount_reports_library_error_when_its_first_read_is_cut(void)
{
    const uint8_t value[1] = {0x01U};

    (void)create_formatted_store();
    cut_before_operation(1U);
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_KV_STATUS_LIBRARY_ERROR, esp_idf_nvs_kv_mount(test_adapter));
    const struct kv_store store = esp_idf_nvs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.put(store.context, test_key, sizeof(test_key),
                                                        value, sizeof(value)));
}

#define SEEDED_KEY_COUNT 24U

static uint64_t total_erase_count(void)
{
    uint64_t total = 0U;
    TEST_ASSERT_TRUE(adapter_total_erase_count(test_device, TEST_SECTOR_COUNT, &total));
    return total;
}

/* Runs `operation_total` operations of the seeded workload over 24 keys, compares each result with
 * the reference model, and checks the counts of gets and deletes of an absent key, which the
 * presence model of adapter_count_absent_operations gives. When `must_erase` is set, the workload
 * must make NVS erase a sector: NVS frees a page by moving its live entries to a free page and
 * erasing it once only one free page is left (PageManager::requestNewPage, nvs_pagemanager.cpp). */
static void run_seeded_workload(uint64_t seed, size_t operation_total, size_t expected_absent_gets,
                                size_t expected_absent_deletes, bool must_erase)
{
    size_t absent_gets = 0U;
    size_t absent_deletes = 0U;

    const struct kv_store store = create_formatted_store();
    TEST_ASSERT_EQUAL_INT(REF_STATUS_OK, ref_model_create(SEEDED_KEY_COUNT, WL_KEY_BYTES,
                                                          WL_VALUE_BYTES, &test_model));
    test_operations = malloc(operation_total * sizeof(*test_operations));
    TEST_ASSERT_NOT_NULL(test_operations);
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK,
                          wl_generate(seed, SEEDED_KEY_COUNT, test_operations, operation_total));
    TEST_ASSERT_TRUE(adapter_count_absent_operations(
        test_operations, operation_total, SEEDED_KEY_COUNT, &absent_gets, &absent_deletes));
    TEST_ASSERT_EQUAL_UINT64(expected_absent_gets, absent_gets);
    TEST_ASSERT_EQUAL_UINT64(expected_absent_deletes, absent_deletes);

    struct adapter_workload workload = {.store = &store, .model = test_model};
    const uint64_t erases_before = total_erase_count();
    TEST_ASSERT_TRUE(adapter_workload_run(&workload, test_operations, operation_total));
    if (must_erase) {
        ASSERT_CLASS_REACHED(total_erase_count() - erases_before);
    }
    release_store();
}

/* Three seeds from a fixed list. The first runs 10,000 operations and erases a sector; the others
 * run 3,000 each. The absent counts are those of the generator, which every library shares. */
static void test_seeded_workloads_match_the_reference_model(void)
{
    run_seeded_workload(UINT64_C(0x7A11CE), 10000U, 1667U, 1673U, true);
    run_seeded_workload(UINT64_C(0x20261018), 3000U, 467U, 523U, false);
    run_seeded_workload(UINT64_C(0x20261019), 3000U, 481U, 477U, false);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_put_get_and_remove_round_trip);
    RUN_TEST(test_put_overwrites_the_value_of_the_key);
    RUN_TEST(test_key_is_stored_under_its_lowercase_hexadecimal_name);
    RUN_TEST(test_generated_keys_of_every_length_name_distinct_entries);
    RUN_TEST(test_get_too_small_preserves_output);
    RUN_TEST(test_get_refuses_a_null_value_with_a_capacity_and_a_null_length);
    RUN_TEST(test_store_calls_refuse_a_null_adapter);
    RUN_TEST(test_store_calls_on_an_unmounted_adapter_report_io_error);
    RUN_TEST(test_sync_of_a_mounted_store_returns_ok_and_writes_nothing);
    RUN_TEST(test_empty_or_null_value_is_rejected_and_stores_no_key);
    RUN_TEST(test_keys_hold_one_to_seven_bytes);
    RUN_TEST(test_longest_value_round_trips_and_one_byte_more_is_refused);
    RUN_TEST(test_one_byte_value_round_trips);
    RUN_TEST(test_values_survive_a_new_adapter_on_the_same_flash);
    RUN_TEST(test_create_refuses_a_second_adapter_while_one_is_alive);
    RUN_TEST(test_create_refuses_a_null_argument_and_a_device_that_does_not_read_single_bytes);
    RUN_TEST(test_reopen_callback_keeps_the_written_value);
    RUN_TEST(test_remove_persists_across_reopen);
    RUN_TEST(test_put_into_a_full_store_reports_no_space);
    RUN_TEST(test_put_cut_before_its_first_operation_reports_io_error_and_keeps_earlier_entries);
    RUN_TEST(test_get_whose_value_read_is_cut_reports_io_error_and_keeps_the_value);
    RUN_TEST(test_get_and_remove_whose_lookup_read_is_cut_report_the_key_absent);
    RUN_TEST(test_failed_program_then_invalid_state_reinitialises_and_keeps_the_earlier_key);
    RUN_TEST(test_second_put_starts_at_the_failing_program_index);
    RUN_TEST(test_remove_after_invalid_state_reinitialises_before_erasing);
    RUN_TEST(test_sync_after_invalid_state_reinitialises_before_committing);
    RUN_TEST(test_sync_whose_reinitialisation_first_read_is_cut_reports_io_error_and_keeps_the_key);
    RUN_TEST(test_remove_whose_first_program_is_cut_reports_io_error_and_keeps_the_value);
    RUN_TEST(test_format_of_a_store_that_holds_a_key_leaves_it_absent);
    RUN_TEST(test_format_reports_library_error_when_the_erase_of_the_last_sector_is_cut);
    RUN_TEST(test_mount_reports_library_error_when_its_first_read_is_cut);
    RUN_TEST(test_seeded_workloads_match_the_reference_model);
    return UNITY_END();
}
