#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashdb_kv/flashdb_kv.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <refmodel/refmodel.h>
#include <unity.h>
#include <workload/workload.h>

#include "adapter_workload.h"

static struct fsim_device *test_device;
static struct flashdb_kv *test_adapter;
static struct ref_model *test_model;
static struct wl_operation *test_operations;

void setUp(void)
{
}

void tearDown(void)
{
    ref_model_destroy(test_model);
    test_model = NULL;
    free(test_operations);
    test_operations = NULL;
    flashdb_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* The common comparison geometry: 16 sectors of 4096 bytes, programmed one byte at a time. */
static enum fsim_status create_test_device(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    return fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device);
}

static enum flashdb_kv_status create_test_adapter(void)
{
    return flashdb_kv_create(test_device, &test_adapter);
}

static enum flashdb_kv_status create_format_test_store(void)
{
    enum flashdb_kv_status status = create_test_adapter();
    if (status == FLASHDB_KV_STATUS_OK) {
        status = flashdb_kv_format(test_adapter);
    }
    return status;
}

static void test_format_put_get_and_remove_round_trip(void)
{
    static const uint8_t key[] = {0x12U, 0x34U};
    static const uint8_t value[] = {0xA1U, 0xB2U, 0xC3U};
    uint8_t output[4] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.remove(store.context, key, sizeof(key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.remove(store.context, key, sizeof(key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

/* kvapi leaves context to the caller; a store over no adapter refuses every call instead of
 * reading through a null pointer. */
static void test_store_calls_refuse_a_null_adapter(void)
{
    static const uint8_t key[] = {0x01U};
    static const uint8_t value[] = {0x02U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    const struct kv_store store = flashdb_kv_as_store(NULL);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.get(store.context, key, sizeof(key), output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.remove(store.context, key, sizeof(key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.sync(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.reopen(store.context));
}

/* Counts the reads that cover any byte of the range from first_address to end_address. */
struct read_range_counter {
    uint64_t first_address;
    uint64_t end_address;
    unsigned reads;
};

static void count_reads_of_range(void *context, uint64_t operation_index,
                                 enum fsim_trace_operation operation, uint64_t address_bytes,
                                 uint64_t length_bytes)
{
    struct read_range_counter *counter = context;

    (void)operation_index;
    if (operation == FSIM_TRACE_OPERATION_READ && address_bytes < counter->end_address &&
        address_bytes + length_bytes > counter->first_address) {
        counter->reads += 1U;
    }
}

/* Returns the address of the first copy of pattern on the test device. */
static size_t find_on_device(const uint8_t *pattern, size_t length_bytes)
{
    static uint8_t flash[16U * 4096U];

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(test_device, 0U, flash, sizeof(flash)));
    for (size_t address = 0U; address + length_bytes <= sizeof(flash); ++address) {
        if (memcmp(&flash[address], pattern, length_bytes) == 0) {
            return address;
        }
    }
    TEST_FAIL_MESSAGE("pattern not on the device");
    return 0U;
}

/* A get makes one library lookup. FlashDB finds a key by reading the header of each record in turn
 * until the key matches, and the header holds the magic word "KV00". With one record stored, one
 * lookup reads that magic word once. */
static void test_get_makes_one_library_lookup(void)
{
    static const uint8_t key[] = {0x16U};
    static const uint8_t value[] = {0xA5U, 0x5AU};
    static const uint8_t record_magic[] = {0x4BU, 0x56U, 0x30U, 0x30U};
    struct read_range_counter counter = {0U, 0U, 0U};
    uint8_t output[sizeof(value)] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    counter.first_address = find_on_device(record_magic, sizeof(record_magic));
    counter.end_address = counter.first_address + sizeof(record_magic);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_operation_observer(
                                              test_device, count_reads_of_range, &counter));

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(1U, counter.reads);
    TEST_ASSERT_EQUAL_UINT(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
}

static void test_get_too_small_preserves_output(void)
{
    static const uint8_t key[] = {0x05U};
    static const uint8_t value[] = {0x11U, 0x22U, 0x33U, 0x44U};
    uint8_t output[2] = {0xEEU, 0xEEU};
    size_t output_length = 99U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_BUFFER_TOO_SMALL,
        store.get(store.context, key, sizeof(key), output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT8(0xEEU, output[0]);
    TEST_ASSERT_EQUAL_UINT8(0xEEU, output[1]);
    TEST_ASSERT_EQUAL_UINT(99U, output_length);
}

/* A NULL value buffer is valid only with a zero capacity. With a nonzero capacity the call is
 * refused before the library reads anything; with a zero capacity it reports that the value does
 * not fit. Neither call changes the length output. */
static void test_get_accepts_a_null_buffer_only_with_a_zero_capacity(void)
{
    static const uint8_t key[] = {0x05U};
    static const uint8_t value[] = {0x11U, 0x22U};
    size_t output_length = 99U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, key, sizeof(key), NULL, 16U, &output_length));
    TEST_ASSERT_EQUAL_UINT(99U, output_length);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_BUFFER_TOO_SMALL,
                          store.get(store.context, key, sizeof(key), NULL, 0U, &output_length));
    TEST_ASSERT_EQUAL_UINT(99U, output_length);
}

static void test_values_survive_reopen_and_deleted_keys_stay_absent(void)
{
    static const uint8_t kept_key[] = {0x01U, 0x02U};
    static const uint8_t deleted_key[] = {0x03U, 0x04U};
    static const uint8_t value[] = {0x5AU, 0xA5U};
    uint8_t output[2] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, kept_key, sizeof(kept_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, deleted_key, sizeof(deleted_key),
                                                  value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.remove(store.context, deleted_key, sizeof(deleted_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.sync(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));

    store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, kept_key, sizeof(kept_key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          store.get(store.context, deleted_key, sizeof(deleted_key), output,
                                    sizeof(output), &output_length));
}

static void test_mount_without_format_reads_the_formatted_image(void)
{
    static const uint8_t key[] = {0x77U};
    static const uint8_t value[] = {0x0FU};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    flashdb_kv_destroy(test_adapter);
    test_adapter = NULL;

    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_test_adapter());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_mount(test_adapter));
    const struct kv_store remounted = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, remounted.get(remounted.context, key, sizeof(key), output,
                                                      sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT8(0x0FU, output[0]);
}

static void test_only_one_adapter_may_drive_the_flash_at_a_time(void)
{
    struct flashdb_kv *second_adapter = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_test_adapter());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_BUSY, flashdb_kv_create(test_device, &second_adapter));
    TEST_ASSERT_NULL(second_adapter);
    flashdb_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_create(test_device, &test_adapter));
}

static void test_geometry_must_match_the_flash_layout(void)
{
    struct fsim_device *device = NULL;
    const struct fsim_geometry word_program = {.sector_size_bytes = 4096U,
                                               .sector_count = 16U,
                                               .read_unit_bytes = 1U,
                                               .program_unit_bytes = 16U};
    const struct fsim_geometry odd_sector = {.sector_size_bytes = 4000U,
                                             .sector_count = 16U,
                                             .read_unit_bytes = 1U,
                                             .program_unit_bytes = 1U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&word_program, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_INVALID_ARGUMENT,
                          flashdb_kv_create(device, &test_adapter));
    fsim_device_destroy(device);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&odd_sector, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_INVALID_ARGUMENT,
                          flashdb_kv_create(device, &test_adapter));
    fsim_device_destroy(device);
}

static void test_key_longer_than_the_name_limit_is_rejected(void)
{
    uint8_t key[FLASHDB_KV_MAX_KEY_BYTES + 1U] = {0U};
    const uint8_t value[] = {0x01U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
}

static void test_empty_value_is_rejected_and_stores_no_key(void)
{
    static const uint8_t key[] = {0x21U};
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0xEEU};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), value, 0U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

static void test_ten_thousand_seeded_operations_match_reference_after_each_step(void)
{
    const size_t operation_count = 10000U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    TEST_ASSERT_EQUAL_INT(REF_STATUS_OK,
                          ref_model_create(24U, WL_KEY_BYTES, WL_VALUE_BYTES, &test_model));
    test_operations = malloc(operation_count * sizeof(*test_operations));
    TEST_ASSERT_NOT_NULL(test_operations);
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK,
                          wl_generate(UINT64_C(0x7A11CE), 24U, test_operations, operation_count));
    struct adapter_workload workload = {.model = test_model};
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    workload.store = &store;
    TEST_ASSERT_TRUE(adapter_workload_run(&workload, test_operations, operation_count));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_put_get_and_remove_round_trip);
    RUN_TEST(test_get_too_small_preserves_output);
    RUN_TEST(test_get_accepts_a_null_buffer_only_with_a_zero_capacity);
    RUN_TEST(test_get_makes_one_library_lookup);
    RUN_TEST(test_store_calls_refuse_a_null_adapter);
    RUN_TEST(test_values_survive_reopen_and_deleted_keys_stay_absent);
    RUN_TEST(test_mount_without_format_reads_the_formatted_image);
    RUN_TEST(test_only_one_adapter_may_drive_the_flash_at_a_time);
    RUN_TEST(test_geometry_must_match_the_flash_layout);
    RUN_TEST(test_key_longer_than_the_name_limit_is_rejected);
    RUN_TEST(test_empty_value_is_rejected_and_stores_no_key);
    RUN_TEST(test_ten_thousand_seeded_operations_match_reference_after_each_step);
    return UNITY_END();
}
