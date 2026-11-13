/* Statuses that no test returns: NO_MEMORY, from the host allocation of the adapter in
 * flashdb_kv_create, and DEVICE_ERROR from that function when the device cannot report its
 * geometry, which no device the tests create does. LIBRARY_ERROR, from the library's
 * initialization, is not reached: the tests never build a partition that the library refuses to
 * initialize. INVALID_ARGUMENT from flashdb_kv_create when no partition of the table has the length
 * of the device is not reached either: each layout that flashdb_kv_supports_geometry takes has the
 * length of one partition, and every other geometry is refused before the partition is looked up.
 */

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
#include "test_partition.h"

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

/* The adapter takes three layouts, each programmed one byte at a time: 16 sectors of 4096 bytes, 4
 * sectors of 16,384 bytes and 7 sectors of 131,072 bytes. One more or one fewer sector, the large
 * sector with the small count, a two-byte program unit and a NULL geometry are refused. */
static void test_supports_geometry_takes_the_three_layouts_and_refuses_their_neighbours(void)
{
    const struct fsim_geometry taken[] = {
        {.sector_size_bytes = 4096U,
         .sector_count = 16U,
         .read_unit_bytes = 1U,
         .program_unit_bytes = 1U},
        {.sector_size_bytes = 16384U,
         .sector_count = 4U,
         .read_unit_bytes = 1U,
         .program_unit_bytes = 1U},
        {.sector_size_bytes = 131072U,
         .sector_count = 7U,
         .read_unit_bytes = 1U,
         .program_unit_bytes = 1U},
    };
    const struct fsim_geometry refused[] = {
        {.sector_size_bytes = 4096U,
         .sector_count = 17U,
         .read_unit_bytes = 1U,
         .program_unit_bytes = 1U},
        {.sector_size_bytes = 16384U,
         .sector_count = 3U,
         .read_unit_bytes = 1U,
         .program_unit_bytes = 1U},
        {.sector_size_bytes = 131072U,
         .sector_count = 8U,
         .read_unit_bytes = 1U,
         .program_unit_bytes = 1U},
        {.sector_size_bytes = 131072U,
         .sector_count = 4U,
         .read_unit_bytes = 1U,
         .program_unit_bytes = 1U},
        {.sector_size_bytes = 131072U,
         .sector_count = 7U,
         .read_unit_bytes = 1U,
         .program_unit_bytes = 2U},
    };

    for (size_t index = 0U; index < sizeof(taken) / sizeof(taken[0]); ++index) {
        TEST_ASSERT_TRUE_MESSAGE(flashdb_kv_supports_geometry(&taken[index]), "taken layout");
    }
    for (size_t index = 0U; index < sizeof(refused) / sizeof(refused[0]); ++index) {
        TEST_ASSERT_FALSE_MESSAGE(flashdb_kv_supports_geometry(&refused[index]), "refused layout");
    }
    TEST_ASSERT_FALSE(flashdb_kv_supports_geometry(NULL));
}

/* Creates a device of `layout`, formats a store on it, and checks where FlashDB put its sector
 * headers. The header of the second sector starts at the layout's sector size; its magic word
 * "FDB0" (0x30424446) sits at offset 4 of the header, after the one-byte store and dirty status
 * tables of a one-bit write granularity. Offset 4096 lies inside the first sector, so it stays
 * erased. A value put before a reopen is then read by a new adapter after it. */
static void assert_layout_sectors_and_round_trip(const struct fsim_geometry *layout)
{
    static const uint8_t magic[4] = {0x46U, 0x44U, 0x42U, 0x30U};
    static const uint8_t erased[4] = {0xFFU, 0xFFU, 0xFFU, 0xFFU};
    static const uint8_t key[4] = {0x01U, 0x02U, 0x03U, 0x04U};
    static const uint8_t value[2] = {0xA5U, 0x5AU};
    uint8_t bytes[4] = {0U};
    uint8_t output[sizeof(value)] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(layout, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, layout->sector_size_bytes + 4U, bytes, 4U));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(magic, bytes, 4U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(test_device, 4096U + 4U, bytes, 4U));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(erased, bytes, 4U);
    struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    flashdb_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_test_adapter());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_mount(test_adapter));
    store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
}

/* The 4 sectors of 16,384 bytes of the STM32F407 board are 16,384-byte database sectors. */
static void test_stm32f407_16k_layout_has_16k_sectors_and_keeps_a_value_across_a_reopen(void)
{
    const struct fsim_geometry layout_16k = {.sector_size_bytes = 16384U,
                                             .sector_count = 4U,
                                             .read_unit_bytes = 1U,
                                             .program_unit_bytes = 1U};
    assert_layout_sectors_and_round_trip(&layout_16k);
}

/* The 7 sectors of 131,072 bytes of the other STM32F407 board are 131,072-byte database sectors. */
static void test_stm32f407_128k_layout_has_128k_sectors_and_keeps_a_value_across_a_reopen(void)
{
    const struct fsim_geometry layout_128k = {.sector_size_bytes = 131072U,
                                              .sector_count = 7U,
                                              .read_unit_bytes = 1U,
                                              .program_unit_bytes = 1U};
    assert_layout_sectors_and_round_trip(&layout_128k);
}

/* Layouts next to those of the STM32F407 boards are refused, and the output stays cleared: 5
 * sectors of 16,384 bytes, 4 sectors of 131,072 bytes, and 16,384-byte sectors written in 4-byte
 * words. */
static void test_layouts_next_to_the_stm32f407_layouts_are_refused(void)
{
    const struct fsim_geometry layouts[] = {
        {.sector_size_bytes = 16384U,
         .sector_count = 5U,
         .read_unit_bytes = 1U,
         .program_unit_bytes = 1U},
        {.sector_size_bytes = 131072U,
         .sector_count = 4U,
         .read_unit_bytes = 1U,
         .program_unit_bytes = 1U},
        {.sector_size_bytes = 16384U,
         .sector_count = 4U,
         .read_unit_bytes = 1U,
         .program_unit_bytes = 4U},
    };

    for (size_t index = 0U; index < sizeof(layouts) / sizeof(layouts[0]); ++index) {
        TEST_ASSERT_EQUAL_INT(
            FSIM_STATUS_OK,
            fsim_device_create(&layouts[index], &fsim_profile_generic_nor, &test_device));
        TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_INVALID_ARGUMENT, create_test_adapter());
        TEST_ASSERT_NULL(test_adapter);
        fsim_device_destroy(test_device);
        test_device = NULL;
    }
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

/* Keys of 1 to FLASHDB_KV_MAX_KEY_BYTES bytes are accepted, and the key of zero bytes is refused.
 */
static void test_key_length_bounds_are_the_name_limit(void)
{
    uint8_t key[FLASHDB_KV_MAX_KEY_BYTES];
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    memset(key, 0x3C, sizeof(key));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, 0U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, key, FLASHDB_KV_MAX_KEY_BYTES,
                                                  value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, FLASHDB_KV_MAX_KEY_BYTES,
                                                  output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT32(1U, output_length);
    TEST_ASSERT_EQUAL_HEX8(0x01U, output[0]);
}

/* An open database is neither formatted nor mounted again, and a NULL adapter is refused. */
static void test_format_and_mount_refuse_an_open_database(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_INVALID_ARGUMENT, flashdb_kv_format(test_adapter));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_INVALID_ARGUMENT, flashdb_kv_mount(test_adapter));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_INVALID_ARGUMENT, flashdb_kv_format(NULL));
}

/* A power cut during the erase of the first sector makes the format fail with DEVICE_ERROR. */
static void test_format_reports_device_error_when_an_erase_is_cut(void)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_test_adapter());
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_DEVICE_ERROR, flashdb_kv_format(test_adapter));
    choice_driver_destroy(choices);
}

/* After a put is cut by a power cut, the device refuses every read until it is reopened. A key
 * stored before the cut is then reported as IO_ERROR, never as absent: the adapter reads the value
 * from flash after the lookup, so no get can succeed. A key that was never stored is IO_ERROR too,
 * because the library's empty lookup cannot tell an absent key from a failed read. The output
 * buffer and length are left unchanged. */
static void test_get_after_a_power_cut_never_reports_a_stored_key_absent(void)
{
    static const uint8_t kept_key[] = {0x51U};
    static const uint8_t cut_key[] = {0x52U};
    static const uint8_t value[] = {0x0AU};
    static const uint32_t cut_before_the_operation[] = {0U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, kept_key, sizeof(kept_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.put(store.context, cut_key, sizeof(cut_key), value, sizeof(value)));
    const enum kv_status kept_status = store.get(store.context, kept_key, sizeof(kept_key), output,
                                                 sizeof(output), &output_length);
    const enum kv_status never_stored_status =
        store.get(store.context, cut_key, sizeof(cut_key), output, sizeof(output), &output_length);
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, kept_status);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, never_stored_status);
    TEST_ASSERT_EQUAL_HEX8(0x00U, output[0]);
    TEST_ASSERT_EQUAL_UINT(0U, output_length);
}

/* Keys of four bytes fill the partition until it refuses one with NO_SPACE. A put that a power cut
 * interrupts at its first flash operation then reports the interruption as IO_ERROR, the status
 * that get and remove give for an interrupted lookup. The library's failed read in the sector scan
 * would otherwise turn the interrupted put into FDB_SAVED_FULL and NO_SPACE. */
static void test_put_cut_into_a_full_partition_reports_io_error(void)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    uint8_t key[4];
    uint8_t value[64];
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;
    bool refused = false;

    memset(value, 0x6E, sizeof(value));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    for (uint32_t index = 0U; index < 4000U && !refused; ++index) {
        key[0] = (uint8_t)(index >> 24U);
        key[1] = (uint8_t)(index >> 16U);
        key[2] = (uint8_t)(index >> 8U);
        key[3] = (uint8_t)index;
        const enum kv_status status =
            store.put(store.context, key, sizeof(key), value, sizeof(value));
        refused = status == KV_STATUS_NO_SPACE;
        if (!refused) {
            TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, status);
        }
    }
    TEST_ASSERT_TRUE(refused);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    memset(key, 0xFFU, sizeof(key));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    choice_driver_destroy(choices);
}

/* Keys of four bytes are put with 64-byte values until the partition refuses one with NO_SPACE. The
 * refused key stays absent. */
static void test_put_into_a_full_partition_reports_no_space(void)
{
    uint8_t key[4];
    uint8_t value[64];
    uint32_t stored = 0U;
    bool refused = false;

    memset(value, 0x6E, sizeof(value));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    for (uint32_t index = 0U; index < 4000U && !refused; ++index) {
        key[0] = (uint8_t)(index >> 24U);
        key[1] = (uint8_t)(index >> 16U);
        key[2] = (uint8_t)(index >> 8U);
        key[3] = (uint8_t)index;
        const enum kv_status status =
            store.put(store.context, key, sizeof(key), value, sizeof(value));
        refused = status == KV_STATUS_NO_SPACE;
        if (!refused) {
            TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, status);
            stored = index + 1U;
        }
    }
    TEST_ASSERT_TRUE(refused);
    /* Each record is a 24-byte header (struct kv_hdr_data with FDB_WRITE_GRAN 1), the name of 8
     * hexadecimal digits and the 64-byte value: 96 bytes. A sector has 4,080 bytes after its
     * 16-byte header, and it takes another record only while more than 96 + 88 bytes remain
     * (fdb_kvdb.c line 905, where 88 is FDB_SEC_REMAIN_THRESHOLD), so it holds 41 records. FlashDB
     * takes a new empty sector only while more than one is left (line 928), so 15 of the 16 sectors
     * fill: 15 * 41 = 615 keys before the first NO_SPACE. */
    TEST_ASSERT_EQUAL_UINT32(615U, stored);
    key[0] = (uint8_t)(stored >> 24U);
    key[1] = (uint8_t)(stored >> 16U);
    key[2] = (uint8_t)(stored >> 8U);
    key[3] = (uint8_t)stored;
    size_t output_length = 0U;
    uint8_t output[64];
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

/* Keys of four bytes are put with 64-byte values into the 16 Kbyte layout until the partition
 * refuses one with NO_SPACE. The refused key stays absent. */
static void test_put_into_a_full_16k_partition_reports_no_space(void)
{
    const struct fsim_geometry layout_16k = {.sector_size_bytes = 16384U,
                                             .sector_count = 4U,
                                             .read_unit_bytes = 1U,
                                             .program_unit_bytes = 1U};
    uint8_t key[4];
    uint8_t value[64];
    uint32_t stored = 0U;
    bool refused = false;

    memset(value, 0x6E, sizeof(value));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&layout_16k, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    for (uint32_t index = 0U; index < 4000U && !refused; ++index) {
        key[0] = (uint8_t)(index >> 24U);
        key[1] = (uint8_t)(index >> 16U);
        key[2] = (uint8_t)(index >> 8U);
        key[3] = (uint8_t)index;
        const enum kv_status status =
            store.put(store.context, key, sizeof(key), value, sizeof(value));
        refused = status == KV_STATUS_NO_SPACE;
        if (!refused) {
            TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, status);
            stored = index + 1U;
        }
    }
    TEST_ASSERT_TRUE(refused);
    /* Each record is 96 bytes, as on the 4,096-byte layout. A 16,384-byte sector has 16,368 bytes
     * after its 16-byte header, and it takes another record only while more than 96 + 88 bytes
     * remain (fdb_kvdb.c alloc_kv_cb, where 88 is FDB_SEC_REMAIN_THRESHOLD), so it holds 169
     * records. FlashDB takes an empty sector only while more than one is left (fdb_kvdb.c alloc_kv,
     * where one is FDB_GC_EMPTY_SEC_THRESHOLD), so 3 of the 4 sectors fill: 3 * 169 = 507 keys
     * before the first NO_SPACE. */
    TEST_ASSERT_EQUAL_UINT32(507U, stored);
    key[0] = (uint8_t)(stored >> 24U);
    key[1] = (uint8_t)(stored >> 16U);
    key[2] = (uint8_t)(stored >> 8U);
    key[3] = (uint8_t)stored;
    size_t output_length = 0U;
    uint8_t output[64];
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

/* Each seeded workload is checked against the reference model after every step, and it meets a get
 * and a delete of an absent key. The first seed's workload is long enough to erase a sector of the
 * partition, and the test asserts that erase. */
#define SEEDED_KEY_COUNT    24U
#define SEEDED_SECTOR_COUNT 16U

/* The sum of the erase counts of every sector. */
static uint64_t total_erase_count(void)
{
    uint64_t total = 0U;
    TEST_ASSERT_TRUE(adapter_total_erase_count(test_device, SEEDED_SECTOR_COUNT, &total));
    return total;
}

/* Runs one seeded workload of `operation_total` operations, releases everything it created, and
 * returns the number of sector erases that the workload made. */
static uint64_t run_seeded_workload(uint64_t seed, size_t operation_total,
                                    size_t expected_absent_gets, size_t expected_absent_deletes)
{
    size_t absent_gets = 0U;
    size_t absent_deletes = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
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

    struct adapter_workload workload = {.model = test_model};
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    workload.store = &store;
    const uint64_t erases_before = total_erase_count();
    TEST_ASSERT_TRUE(adapter_workload_run(&workload, test_operations, operation_total));
    const uint64_t erases = total_erase_count() - erases_before;

    ref_model_destroy(test_model);
    test_model = NULL;
    free(test_operations);
    test_operations = NULL;
    flashdb_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
    return erases;
}

/* Three seeds from a fixed list. The 4,000 operations of the first seed program 64,033 bytes, close
 * to the 65,536 bytes of the 16 sectors, so FlashDB's garbage collection (gc_collect) formats the
 * two oldest sectors: its trace shows the erases of sectors 0 and 1, in that order. The 1,000
 * operations of each other seed program about 16,300 bytes, a quarter of the partition, and erase
 * no sector. The absent counts come from the generator that docs/record-schema.md describes and a
 * model in which a put makes its key present and a delete absent, computed outside the code under
 * test. */
static void test_seeded_workloads_match_reference_and_erase_sectors(void)
{
    TEST_ASSERT_EQUAL_UINT64(2U, run_seeded_workload(UINT64_C(0x7A11CE), 4000U, 697U, 679U));
    TEST_ASSERT_EQUAL_UINT64(0U, run_seeded_workload(UINT64_C(0x20261018), 1000U, 154U, 166U));
    TEST_ASSERT_EQUAL_UINT64(0U, run_seeded_workload(UINT64_C(0x20261019), 1000U, 143U, 151U));
}

static const struct test_entry tests[] = {
    TEST_ENTRY(test_format_put_get_and_remove_round_trip),
    TEST_ENTRY(test_get_too_small_preserves_output),
    TEST_ENTRY(test_get_accepts_a_null_buffer_only_with_a_zero_capacity),
    TEST_ENTRY(test_get_makes_one_library_lookup),
    TEST_ENTRY(test_store_calls_refuse_a_null_adapter),
    TEST_ENTRY(test_values_survive_reopen_and_deleted_keys_stay_absent),
    TEST_ENTRY(test_mount_without_format_reads_the_formatted_image),
    TEST_ENTRY(test_only_one_adapter_may_drive_the_flash_at_a_time),
    TEST_ENTRY(test_geometry_must_match_the_flash_layout),
    TEST_ENTRY(test_stm32f407_16k_layout_has_16k_sectors_and_keeps_a_value_across_a_reopen),
    TEST_ENTRY(test_stm32f407_128k_layout_has_128k_sectors_and_keeps_a_value_across_a_reopen),
    TEST_ENTRY(test_layouts_next_to_the_stm32f407_layouts_are_refused),
    TEST_ENTRY(test_supports_geometry_takes_the_three_layouts_and_refuses_their_neighbours),
    TEST_ENTRY(test_key_longer_than_the_name_limit_is_rejected),
    TEST_ENTRY(test_empty_value_is_rejected_and_stores_no_key),
    TEST_ENTRY(test_key_length_bounds_are_the_name_limit),
    TEST_ENTRY(test_format_and_mount_refuse_an_open_database),
    TEST_ENTRY(test_format_reports_device_error_when_an_erase_is_cut),
    TEST_ENTRY(test_get_after_a_power_cut_never_reports_a_stored_key_absent),
    TEST_ENTRY(test_put_into_a_full_partition_reports_no_space),
    TEST_ENTRY(test_put_cut_into_a_full_partition_reports_io_error),
    TEST_ENTRY(test_put_into_a_full_16k_partition_reports_no_space),
    TEST_ENTRY(test_seeded_workloads_match_reference_and_erase_sectors),
};

int main(int argc, char **argv)
{
    UNITY_BEGIN();
    run_selected_tests(argc, argv, tests, sizeof(tests) / sizeof(tests[0]));
    return UNITY_END();
}
