/* Statuses that no test returns: NO_MEMORY, from the host allocation of the adapter in
 * spiffs_kv_create. DEVICE_ERROR from spiffs_kv_create, which reports a failed geometry query of a
 * device that is not NULL; the simulator does not fail that query. */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <refmodel/refmodel.h>
#include <spiffs_kv/crc32c.h>
#include <spiffs_kv/spiffs_kv.h>
#include <unity.h>
#include <workload/workload.h>

#include "adapter_workload.h"
#include "spiffs_kv_internal.h"
#include "test_partition.h"

static struct fsim_device *test_device;
static struct spiffs_kv *test_adapter;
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
    spiffs_kv_destroy(test_adapter);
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

static enum spiffs_kv_status create_test_adapter(void)
{
    return spiffs_kv_create(test_device, &test_adapter);
}

static enum spiffs_kv_status create_format_test_store(void)
{
    enum spiffs_kv_status status = create_test_adapter();
    if (status == SPIFFS_KV_STATUS_OK) {
        status = spiffs_kv_format(test_adapter);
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
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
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
    const struct kv_store store = spiffs_kv_as_store(NULL);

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

static void test_get_too_small_preserves_output(void)
{
    static const uint8_t key[] = {0x05U};
    static const uint8_t value[] = {0x11U, 0x22U, 0x33U, 0x44U};
    uint8_t output[2] = {0xEEU, 0xEEU};
    size_t output_length = 99U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_BUFFER_TOO_SMALL,
        store.get(store.context, key, sizeof(key), output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT8(0xEEU, output[0]);
    TEST_ASSERT_EQUAL_UINT8(0xEEU, output[1]);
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
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    struct kv_store store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, kept_key, sizeof(kept_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, deleted_key, sizeof(deleted_key),
                                                  value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.remove(store.context, deleted_key, sizeof(deleted_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.sync(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));

    store = spiffs_kv_as_store(test_adapter);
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
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    spiffs_kv_destroy(test_adapter);
    test_adapter = NULL;

    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_test_adapter());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_mount(test_adapter));
    const struct kv_store remounted = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, remounted.get(remounted.context, key, sizeof(key), output,
                                                      sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT8(0x0FU, output[0]);
}

static void test_mount_of_an_unformatted_device_fails(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_test_adapter());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_LIBRARY_ERROR, spiffs_kv_mount(test_adapter));
}

/* Two adapters on two devices keep separate state: each callback reaches the adapter of its own
 * file system, so a value written through one never appears in the other. */
static void test_adapters_on_separate_devices_keep_separate_state(void)
{
    static const uint8_t key[] = {0x31U};
    static const uint8_t first_value[] = {0x11U, 0x12U};
    static const uint8_t second_value[] = {0x21U, 0x22U};
    uint8_t output[2] = {0U};
    size_t output_length = 0U;
    struct fsim_device *second_device = NULL;
    struct spiffs_kv *second_adapter = NULL;
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &second_device));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_create(second_device, &second_adapter));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_format(second_adapter));

    const struct kv_store first_store = spiffs_kv_as_store(test_adapter);
    const struct kv_store second_store = spiffs_kv_as_store(second_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, first_store.put(first_store.context, key, sizeof(key),
                                                        first_value, sizeof(first_value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, second_store.put(second_store.context, key, sizeof(key),
                                                         second_value, sizeof(second_value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, first_store.get(first_store.context, key, sizeof(key),
                                                        output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(first_value, output, sizeof(first_value));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, second_store.get(second_store.context, key, sizeof(key),
                                                         output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(second_value, output, sizeof(second_value));

    spiffs_kv_destroy(second_adapter);
    fsim_device_destroy(second_device);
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
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_INVALID_ARGUMENT,
                          spiffs_kv_create(device, &test_adapter));
    fsim_device_destroy(device);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&odd_sector, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_INVALID_ARGUMENT,
                          spiffs_kv_create(device, &test_adapter));
    fsim_device_destroy(device);
}

static void test_key_longer_than_the_name_limit_is_rejected(void)
{
    uint8_t key[SPIFFS_KV_MAX_KEY_BYTES + 1U] = {0U};
    const uint8_t value[] = {0x01U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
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
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), value, 0U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

/* The seeded workloads: keys of the reference model, and the sectors of the comparison geometry. */
#define SEEDED_KEY_COUNT    24U
#define SEEDED_SECTOR_COUNT 16U

/* The sum of the erase counts of every sector. */
static uint64_t total_erase_count(void)
{
    uint64_t total = 0U;
    TEST_ASSERT_TRUE(adapter_total_erase_count(test_device, SEEDED_SECTOR_COUNT, &total));
    return total;
}

/* Generates the seeded workload of `operation_total` operations into `test_operations`, and counts
 * the gets and the deletes of an absent key in it. The workload must meet both. */
static void generate_seeded_operations(uint64_t seed, size_t operation_total,
                                       size_t *absent_gets_out, size_t *absent_deletes_out)
{
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK,
                          wl_generate(seed, SEEDED_KEY_COUNT, test_operations, operation_total));
    TEST_ASSERT_TRUE(adapter_count_absent_operations(
        test_operations, operation_total, SEEDED_KEY_COUNT, absent_gets_out, absent_deletes_out));
}

/* Runs one seeded workload of `operation_total` operations, checked against the reference model
 * after every step. The workload must meet a get and a delete of an absent key, and it must erase a
 * sector: a slot write takes new pages, so the sectors are garbage-collected. Releases everything
 * it created. */
static void run_seeded_workload(uint64_t seed, size_t operation_total, size_t expected_absent_gets,
                                size_t expected_absent_deletes, uint64_t expected_erases)
{
    size_t absent_gets = 0U;
    size_t absent_deletes = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    TEST_ASSERT_EQUAL_INT(REF_STATUS_OK, ref_model_create(SEEDED_KEY_COUNT, WL_KEY_BYTES,
                                                          WL_VALUE_BYTES, &test_model));
    test_operations = malloc(operation_total * sizeof(*test_operations));
    TEST_ASSERT_NOT_NULL(test_operations);
    generate_seeded_operations(seed, operation_total, &absent_gets, &absent_deletes);
    TEST_ASSERT_EQUAL_UINT64(expected_absent_gets, absent_gets);
    TEST_ASSERT_EQUAL_UINT64(expected_absent_deletes, absent_deletes);

    struct adapter_workload workload = {.model = test_model};
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
    workload.store = &store;
    const uint64_t erases_before = total_erase_count();
    TEST_ASSERT_TRUE(adapter_workload_run(&workload, test_operations, operation_total));
    TEST_ASSERT_EQUAL_UINT64(expected_erases, total_erase_count() - erases_before);

    ref_model_destroy(test_model);
    test_model = NULL;
    free(test_operations);
    test_operations = NULL;
    spiffs_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Three seeds from a fixed list, each run for 3,000 operations. The garbage collection of SPIFFS
 * erases the 16 sectors in turn, so the traces show each sector erased 7 or 8 times: 11 sectors 8
 * times and 5 sectors 7 times for the first seed (123), 12 and 4 for the second (124), and 13 and 3
 * for the third (125). The absent counts come from the generator that docs/record-schema.md
 * describes and a model in which a put makes its key present and a delete absent, computed outside
 * the code under test. */
static void test_seeded_workloads_match_reference_and_erase_sectors(void)
{
    run_seeded_workload(UINT64_C(0x7A11CE), 3000U, 499U, 510U, 123U);
    run_seeded_workload(UINT64_C(0x20261018), 3000U, 467U, 523U, 124U);
    run_seeded_workload(UINT64_C(0x20261019), 3000U, 481U, 477U, 125U);
}

/* Keys of 1 to SPIFFS_KV_MAX_KEY_BYTES bytes are accepted, and the key of zero bytes is refused.
 * The longest key is read back. */
static void test_key_length_bounds_are_the_name_limit(void)
{
    uint8_t key[SPIFFS_KV_MAX_KEY_BYTES];
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    memset(key, 0x3A, sizeof(key));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, 0U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, key, 1U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, key, SPIFFS_KV_MAX_KEY_BYTES, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, SPIFFS_KV_MAX_KEY_BYTES,
                                                  output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT32(1U, output_length);
    TEST_ASSERT_EQUAL_HEX8(0x01U, output[0]);
}

/* Values of 1 and of SPIFFS_KV_MAX_VALUE_BYTES bytes are accepted. A capacity one below the longest
 * value is too small, and the capacity of the whole value reads it back. */
static void test_value_length_bounds_are_the_slot_limit(void)
{
    static const uint8_t key[] = {0x42U};
    uint8_t value[SPIFFS_KV_MAX_VALUE_BYTES];
    uint8_t output[SPIFFS_KV_MAX_VALUE_BYTES];
    size_t output_length = 0U;

    for (size_t index = 0U; index < sizeof(value); ++index) {
        value[index] = (uint8_t)(index + 1U);
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, key, sizeof(key), value, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_BUFFER_TOO_SMALL,
                          store.get(store.context, key, sizeof(key), output,
                                    SPIFFS_KV_MAX_VALUE_BYTES - 1U, &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT32(SPIFFS_KV_MAX_VALUE_BYTES, output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, SPIFFS_KV_MAX_VALUE_BYTES);
}

/* A NULL key or value, a NULL length output, and a NULL key to remove are each refused, and the
 * store keeps its contents. */
static void test_null_keys_values_and_length_outputs_are_refused(void)
{
    static const uint8_t key[] = {0x43U};
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, NULL, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), NULL, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.get(store.context, NULL, sizeof(key), output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, key, sizeof(key), output, sizeof(output), NULL));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.remove(store.context, NULL, sizeof(key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

/* A mounted store is neither formatted nor mounted again, and a NULL adapter is refused. */
static void test_format_and_mount_refuse_a_mounted_store(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_INVALID_ARGUMENT, spiffs_kv_format(test_adapter));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_INVALID_ARGUMENT, spiffs_kv_mount(test_adapter));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_INVALID_ARGUMENT, spiffs_kv_format(NULL));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_INVALID_ARGUMENT, spiffs_kv_mount(NULL));
}

/* A NULL device or output is refused, and the output stays NULL. */
static void test_create_refuses_null_arguments(void)
{
    struct spiffs_kv *adapter = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_INVALID_ARGUMENT, spiffs_kv_create(NULL, &adapter));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_INVALID_ARGUMENT, spiffs_kv_create(test_device, NULL));
    TEST_ASSERT_NULL(adapter);
}

/* A power cut during the erase of the first sector makes the format fail with LIBRARY_ERROR. */
static void test_format_reports_library_error_when_an_erase_is_cut(void)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_test_adapter());
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_LIBRARY_ERROR, spiffs_kv_format(test_adapter));
    choice_driver_destroy(choices);
}

/* Writes one slot file directly with the record layout: generation, value length, value, and the
 * CRC32C of those bytes. The CRC is flipped when `corrupt_crc` is set. */
static void write_slot_record(const uint8_t *key, size_t key_length_bytes, char slot,
                              uint32_t generation, const uint8_t *value, uint16_t value_length,
                              bool corrupt_crc)
{
    static uint8_t record[16];
    char path[SPIFFS_KV_PATH_CAPACITY];
    const size_t body_length = SPIFFS_KV_RECORD_HEADER_BYTES + value_length;
    if (body_length + SPIFFS_KV_RECORD_TRAILER_BYTES > sizeof(record)) {
        TEST_FAIL_MESSAGE("the record does not fit the buffer of the helper");
    }
    for (size_t index = 0U; index < 4U; ++index) {
        record[index] = (uint8_t)(generation >> (8U * index));
    }
    record[4U] = (uint8_t)(value_length & 0xFFU);
    record[5U] = (uint8_t)(value_length >> 8U);
    memcpy(&record[SPIFFS_KV_RECORD_HEADER_BYTES], value, value_length);
    uint32_t crc = spiffs_kv_crc32c_finish(
        spiffs_kv_crc32c_update(SPIFFS_KV_CRC32C_INITIAL, record, body_length));
    if (corrupt_crc) {
        crc ^= 1U;
    }
    for (size_t index = 0U; index < 4U; ++index) {
        record[body_length + index] = (uint8_t)(crc >> (8U * index));
    }
    TEST_ASSERT_TRUE(spiffs_kv_slot_path(key, key_length_bytes, slot, path));
    const spiffs_file file = SPIFFS_open(&test_adapter->filesystem, path,
                                         SPIFFS_CREAT | SPIFFS_TRUNC | SPIFFS_WRONLY, 0U);
    if (file < 0) {
        TEST_FAIL_MESSAGE("the slot file did not open for writing");
    }
    TEST_ASSERT_EQUAL_INT((int)(body_length + SPIFFS_KV_RECORD_TRAILER_BYTES),
                          SPIFFS_write(&test_adapter->filesystem, file, record,
                                       (s32_t)(body_length + SPIFFS_KV_RECORD_TRAILER_BYTES)));
    TEST_ASSERT_EQUAL_INT(SPIFFS_OK, SPIFFS_close(&test_adapter->filesystem, file));
}

/* The first put writes generation 1 to slot a: the header, the value, and the CRC32C, all in the
 * record layout. Slot b does not exist yet. */
static void test_first_put_writes_the_record_to_slot_a(void)
{
    static const uint8_t key[] = {0x12U};
    static const uint8_t value[] = {0xABU, 0xCDU};
    static const uint8_t expected_record[] = {0x01U, 0x00U, 0x00U, 0x00U, 0x02U, 0x00U,
                                              0xABU, 0xCDU, 0xE1U, 0xF4U, 0x6DU, 0x2BU};
    char path[SPIFFS_KV_PATH_CAPACITY];
    uint8_t stored[sizeof(expected_record)] = {0U};
    spiffs_stat status;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));

    TEST_ASSERT_TRUE(spiffs_kv_slot_path(key, sizeof(key), 'a', path));
    const spiffs_file file = SPIFFS_open(&test_adapter->filesystem, path, SPIFFS_RDONLY, 0U);
    if (file < 0) {
        TEST_FAIL_MESSAGE("the slot file did not open for reading");
    }
    TEST_ASSERT_EQUAL_INT((int)sizeof(stored),
                          SPIFFS_read(&test_adapter->filesystem, file, stored, sizeof(stored)));
    TEST_ASSERT_EQUAL_INT(SPIFFS_OK, SPIFFS_close(&test_adapter->filesystem, file));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_record, stored, sizeof(expected_record));

    TEST_ASSERT_TRUE(spiffs_kv_slot_path(key, sizeof(key), 'b', path));
    TEST_ASSERT_EQUAL_INT(SPIFFS_ERR_NOT_FOUND,
                          SPIFFS_stat(&test_adapter->filesystem, path, &status));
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

/* get returns the bytes that its CRC32C check read. The first value byte, 0x00, is made unstable:
 * its sector gets a torn erase that keeps every bit except the eight of that byte, which become
 * unstable. The first read of the byte sees 0x00, so the CRC32C matches; a second read sees 0xFF.
 * A get that read the value from flash again after the check would return 0xFF. */
static void test_get_returns_the_bytes_that_its_crc_check_read(void)
{
    static const uint8_t key[] = {0x16U};
    static const uint8_t value[] = {0x00U, 0x5AU, 0x5AU, 0x5AU};
    static const uint8_t record_start[] = {0x01U, 0x00U, 0x00U, 0x00U, 0x04U,
                                           0x00U, 0x00U, 0x5AU, 0x5AU, 0x5AU};
    static const uint32_t read_values[16] = {0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
                                             1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
    static uint32_t erase_values[(size_t)4096U * 8U];
    struct choice_driver *erase_choices = NULL;
    struct choice_driver *read_choices = NULL;
    struct fsim_stats stats = {0U, 0U};
    uint8_t output[sizeof(value)] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    const size_t value_address =
        find_on_device(record_start, sizeof(record_start)) + SPIFFS_KV_RECORD_HEADER_BYTES;

    for (size_t index = 0U; index < (size_t)4096U * 8U; ++index) {
        erase_values[index] = 1U;
    }
    for (size_t bit = 0U; bit < 8U; ++bit) {
        erase_values[((value_address % 4096U) * 8U) + bit] = 2U;
    }
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(erase_values, (size_t)4096U * 8U, &erase_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_erase(test_device, stats.operation_count + 1U,
                                                     value_address / 4096U, erase_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT,
                          fsim_erase_sector(test_device, value_address / 4096U));
    choice_driver_destroy(erase_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(read_values, 16U, &read_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(test_device, read_choices));

    const enum kv_status get_status =
        store.get(store.context, key, sizeof(key), output, sizeof(output), &output_length);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(test_device, NULL));
    choice_driver_destroy(read_choices);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, get_status);
    TEST_ASSERT_EQUAL_UINT(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
}

/* A newer slot whose CRC does not match is not a value. The older, valid slot is returned. */
static void test_corrupt_newer_slot_falls_back_to_the_older_value(void)
{
    static const uint8_t key[] = {0x13U};
    static const uint8_t old_value[] = {0x01U, 0x02U};
    static const uint8_t newer_value[] = {0x03U, 0x04U};
    uint8_t output[2] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), old_value, sizeof(old_value)));
    write_slot_record(key, sizeof(key), 'b', 2U, newer_value, sizeof(newer_value), true);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(old_value, output, sizeof(old_value));
}

/* A power cut at any operation of a replacement leaves either the old value or the new one, never
 * nothing and never a partial value. The operations of an uncut replacement are counted first, and
 * the loop cuts before and after each of them, so every cut lands inside the replacement. */
static const uint8_t replacement_key[] = {0x42U};
static const uint8_t replacement_old_value[] = {0x01U, 0x02U};
static const uint8_t replacement_new_value[] = {0x03U, 0x04U, 0x05U};

/* Cuts the replacement of the key's old value at the operation `offset` after its first operation,
 * in `phase` (0 before that operation, 1 after it). After the reopen the key reads the new value
 * when `expect_new` is set, and the old value otherwise. */
static void check_cut_of_replacement(uint64_t offset, uint32_t phase, bool expect_new)
{
    uint8_t output[sizeof(replacement_new_value)] = {0U};
    size_t output_length = 0U;
    struct choice_driver *choices = NULL;
    struct fsim_stats stats = {0U, 0U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, replacement_key, sizeof(replacement_key),
                                    replacement_old_value, sizeof(replacement_old_value)));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(&phase, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(test_device, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_clean_cut(test_device, stats.operation_count + offset, choices));

    const enum kv_status put_status =
        store.put(store.context, replacement_key, sizeof(replacement_key), replacement_new_value,
                  sizeof(replacement_new_value));
    bool interrupted = false;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(test_device, &interrupted));
    TEST_ASSERT_TRUE(interrupted);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, put_status);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.get(store.context, replacement_key, sizeof(replacement_key), output,
                                    sizeof(output), &output_length));
    const uint8_t *expected_value = expect_new ? replacement_new_value : replacement_old_value;
    const size_t expected_length =
        expect_new ? sizeof(replacement_new_value) : sizeof(replacement_old_value);
    TEST_ASSERT_EQUAL_UINT(expected_length, output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_value, output, expected_length);
    spiffs_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
    choice_driver_destroy(choices);
}

static void test_cut_during_replacement_leaves_the_old_or_the_new_value(void)
{
    struct fsim_stats before = {0U, 0U};
    struct fsim_stats after = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store counting_store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          counting_store.put(counting_store.context, replacement_key,
                                             sizeof(replacement_key), replacement_old_value,
                                             sizeof(replacement_old_value)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &before));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          counting_store.put(counting_store.context, replacement_key,
                                             sizeof(replacement_key), replacement_new_value,
                                             sizeof(replacement_new_value)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &after));
    const uint64_t replacement_operations = after.operation_count - before.operation_count;
    spiffs_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
    /* The replacement is 73 flash operations on this layout. The cut after its last operation,
     * offset 73 in phase 1, which is cut 145 of the loop, is the only cut that reads the new value.
     */
    TEST_ASSERT_EQUAL_UINT64(73U, replacement_operations);

    for (uint64_t cut = 0U; cut < replacement_operations * 2U; ++cut) {
        check_cut_of_replacement((cut / 2U) + 1U, (uint32_t)(cut % 2U),
                                 cut == replacement_operations * 2U - 1U);
    }
}

/* A slot holds a value of at most SPIFFS_KV_MAX_VALUE_BYTES; a longer value is refused and nothing
 * is stored. */
static void test_value_beyond_the_slot_value_limit_is_rejected(void)
{
    static const uint8_t key[] = {0x14U};
    static uint8_t value[SPIFFS_KV_MAX_VALUE_BYTES + 1U];
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

/* A valid slot that holds the largest generation makes the next put fail with NO_SPACE, and the
 * value it holds stays readable. */
static void test_generation_limit_refuses_the_next_put(void)
{
    static const uint8_t key[] = {0x15U};
    static const uint8_t stored_value[] = {0x05U};
    static const uint8_t refused_value[] = {0x06U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    write_slot_record(key, sizeof(key), 'a', UINT32_MAX, stored_value, sizeof(stored_value), false);
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NO_SPACE, store.put(store.context, key, sizeof(key),
                                                        refused_value, sizeof(refused_value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(stored_value, output, sizeof(stored_value));
}

/* The erase callback refuses a range that is not whole sectors of the device, or that does not fit
 * in it, before it erases anything. The library never passes such a range, so the test calls the
 * callback directly. */
static void test_erase_callback_refuses_a_range_outside_the_device_before_any_erase(void)
{
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    const uint64_t operations_before_refusals = stats.operation_count;

    TEST_ASSERT_EQUAL_INT32(SPIFFS_ERR_INTERNAL,
                            spiffs_kv_hal_erase(&test_adapter->filesystem, 65536U, 4096U));
    TEST_ASSERT_EQUAL_INT32(SPIFFS_ERR_INTERNAL,
                            spiffs_kv_hal_erase(&test_adapter->filesystem, 0U, 65536U + 4096U));
    TEST_ASSERT_EQUAL_INT32(SPIFFS_ERR_INTERNAL,
                            spiffs_kv_hal_erase(&test_adapter->filesystem, 0xFFFFF000U, 4096U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_UINT64(operations_before_refusals, stats.operation_count);

    TEST_ASSERT_EQUAL_INT32(SPIFFS_OK,
                            spiffs_kv_hal_erase(&test_adapter->filesystem, 4096U, 4096U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_UINT64(operations_before_refusals + 1U, stats.operation_count);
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
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_BUFFER_TOO_SMALL,
                          store.get(store.context, key, sizeof(key), NULL, 0U, &output_length));
    TEST_ASSERT_EQUAL_UINT(99U, output_length);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, key, sizeof(key), NULL, 16U, &output_length));
    TEST_ASSERT_EQUAL_UINT(99U, output_length);
}

/* A put that finds the image full returns NO_SPACE, and the values stored before it stay readable.
 * The workload's keys and values fill this geometry at 104 keys under the library's default
 * garbage-collection weights: SPIFFS reports the image full when it writes the record of key id
 * 104. The count is read from a run of this test, not derived by hand. */
static void test_put_on_a_full_image_returns_no_space_and_keeps_stored_values(void)
{
    static const uint32_t keys_that_fit = 104U;
    static const uint32_t refused_key_id = 104U;
    uint8_t key[WL_KEY_BYTES] = {0U};
    uint8_t value[WL_VALUE_BYTES] = {0U};
    uint8_t expected[WL_VALUE_BYTES] = {0U};
    uint8_t output[WL_VALUE_BYTES] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = spiffs_kv_as_store(test_adapter);
    for (uint32_t key_id = 0U; key_id < keys_that_fit; ++key_id) {
        TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(key_id, key));
        TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(key_id, 1U, value));
        TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                              store.put(store.context, key, sizeof(key), value, sizeof(value)));
    }
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(refused_key_id, key));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(refused_key_id, 1U, value));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NO_SPACE,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(0U, key));
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_value(0U, 1U, expected));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, output, sizeof(expected));
}

/* Creates a device of `geometry` with the one-byte program profile, and an adapter on it, which
 * formats the device. The adapter and the device are the globals, which tearDown releases. */
static void create_formatted_store_on_layout(const struct fsim_geometry *geometry)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_format(test_adapter));
}

/* Puts the key 0x10 0x11 0x12 0x13 with the value 0xa5 0x5a 0x01 on the STM32F407 layout of
 * `geometry`, then destroys the adapter, creates and mounts it again on the same device, and reads
 * the value back. */
static void expect_round_trip_on_stm32f407_layout(const struct fsim_geometry *geometry)
{
    const uint8_t key[4] = {0x10U, 0x11U, 0x12U, 0x13U};
    const uint8_t value[3] = {0xa5U, 0x5aU, 0x01U};
    uint8_t read_value[3] = {0U, 0U, 0U};
    size_t read_length = 0U;
    create_formatted_store_on_layout(geometry);
    struct kv_store store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    spiffs_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(SPIFFS_KV_STATUS_OK, spiffs_kv_mount(test_adapter));
    store = spiffs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), read_value,
                                                  sizeof(read_value), &read_length));
    TEST_ASSERT_EQUAL_UINT(3U, read_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, read_value, sizeof(value));
}

static void test_spiffs_kv_round_trips_a_literal_value_on_the_16k_stm32f407_layout(void)
{
    const struct fsim_geometry layout = {.sector_size_bytes = 16384U,
                                         .sector_count = 4U,
                                         .read_unit_bytes = 1U,
                                         .program_unit_bytes = 1U};
    expect_round_trip_on_stm32f407_layout(&layout);
}

static void test_spiffs_kv_round_trips_a_literal_value_on_the_128k_stm32f407_layout(void)
{
    const struct fsim_geometry layout = {.sector_size_bytes = 131072U,
                                         .sector_count = 7U,
                                         .read_unit_bytes = 1U,
                                         .program_unit_bytes = 1U};
    expect_round_trip_on_stm32f407_layout(&layout);
}

static const struct test_entry tests[] = {
    TEST_ENTRY(test_format_put_get_and_remove_round_trip),
    TEST_ENTRY(test_get_too_small_preserves_output),
    TEST_ENTRY(test_store_calls_refuse_a_null_adapter),
    TEST_ENTRY(test_values_survive_reopen_and_deleted_keys_stay_absent),
    TEST_ENTRY(test_mount_without_format_reads_the_formatted_image),
    TEST_ENTRY(test_mount_of_an_unformatted_device_fails),
    TEST_ENTRY(test_adapters_on_separate_devices_keep_separate_state),
    TEST_ENTRY(test_geometry_must_match_the_flash_layout),
    TEST_ENTRY(test_key_longer_than_the_name_limit_is_rejected),
    TEST_ENTRY(test_empty_value_is_rejected_and_stores_no_key),
    TEST_ENTRY(test_first_put_writes_the_record_to_slot_a),
    TEST_ENTRY(test_get_returns_the_bytes_that_its_crc_check_read),
    TEST_ENTRY(test_corrupt_newer_slot_falls_back_to_the_older_value),
    TEST_ENTRY(test_cut_during_replacement_leaves_the_old_or_the_new_value),
    TEST_ENTRY(test_value_beyond_the_slot_value_limit_is_rejected),
    TEST_ENTRY(test_generation_limit_refuses_the_next_put),
    TEST_ENTRY(test_erase_callback_refuses_a_range_outside_the_device_before_any_erase),
    TEST_ENTRY(test_get_accepts_a_null_buffer_only_with_a_zero_capacity),
    TEST_ENTRY(test_key_length_bounds_are_the_name_limit),
    TEST_ENTRY(test_value_length_bounds_are_the_slot_limit),
    TEST_ENTRY(test_null_keys_values_and_length_outputs_are_refused),
    TEST_ENTRY(test_format_and_mount_refuse_a_mounted_store),
    TEST_ENTRY(test_create_refuses_null_arguments),
    TEST_ENTRY(test_format_reports_library_error_when_an_erase_is_cut),
    TEST_ENTRY(test_seeded_workloads_match_reference_and_erase_sectors),
    TEST_ENTRY(test_put_on_a_full_image_returns_no_space_and_keeps_stored_values),
    TEST_ENTRY(test_spiffs_kv_round_trips_a_literal_value_on_the_16k_stm32f407_layout),
    TEST_ENTRY(test_spiffs_kv_round_trips_a_literal_value_on_the_128k_stm32f407_layout),
};

int main(int argc, char **argv)
{
    UNITY_BEGIN();
    run_selected_tests(argc, argv, tests, sizeof(tests) / sizeof(tests[0]));
    return UNITY_END();
}
