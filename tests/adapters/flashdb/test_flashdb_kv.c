/* Statuses that no test returns: NO_MEMORY, from the host allocation of the adapter in
 * flashdb_kv_create, and DEVICE_ERROR from that function when the device cannot report its
 * geometry, which no device the tests create does. LIBRARY_ERROR, from the library's
 * initialization, is not reached: the tests never build a partition that the library refuses to
 * initialize. INVALID_ARGUMENT from flashdb_kv_create when no partition of the table has the length
 * of the device is not reached either: each layout that flashdb_kv_supports_geometry takes has the
 * length of one partition, and every other geometry is refused before the partition is looked up.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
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

/* The library takes the address of a key that it has looked up from its cache, and it reports the
 * key as found even when the record there no longer checks. It then sets neither the length nor the
 * address of the value. The length field stands 4 bytes after the magic word "KV00", and a length
 * of 0 is shorter than a record header. The get reports IO_ERROR and leaves its outputs as they
 * are. */
static void test_get_of_a_record_with_an_invalid_length_reports_io_error(void)
{
    static const uint8_t key[] = {0x17U};
    static const uint8_t value[] = {0xA5U, 0x5AU};
    static const uint8_t record_magic[] = {0x4BU, 0x56U, 0x30U, 0x30U};
    static const uint8_t zero_length[4] = {0U};
    uint8_t output[sizeof(value)] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    const size_t length_address = find_on_device(record_magic, sizeof(record_magic)) + 4U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(test_device, length_address, zero_length,
                                                       sizeof(zero_length)));
    memset(output, 0xEE, sizeof(output));
    output_length = 7U;

    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.get(store.context, key, sizeof(key), output,
                                                        sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(7U, output_length);
    TEST_ASSERT_EACH_EQUAL_HEX8(0xEEU, output, sizeof(output));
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

/* The geometry of the second device that the suspension tests create next to the test device. */
static enum fsim_status create_second_device(struct fsim_device **device_out)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    return fsim_device_create(&geometry, &fsim_profile_generic_nor, device_out);
}

static void test_suspend_releases_the_binding_for_a_second_adapter(void)
{
    struct fsim_device *second_device = NULL;
    struct flashdb_kv *second_adapter = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_test_adapter());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_suspend(test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_second_device(&second_device));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_create(second_device, &second_adapter));
    flashdb_kv_destroy(second_adapter);
    fsim_device_destroy(second_device);
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_resume(test_adapter));
}

static void test_suspend_and_resume_refuse_a_null_or_an_unbound_adapter(void)
{
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_INVALID_ARGUMENT, flashdb_kv_suspend(NULL));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_INVALID_ARGUMENT, flashdb_kv_resume(NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_test_adapter());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_suspend(test_adapter));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_INVALID_ARGUMENT, flashdb_kv_suspend(test_adapter));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_resume(test_adapter));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_resume(test_adapter));
}

static void test_resume_reports_busy_while_another_adapter_holds_the_binding(void)
{
    struct fsim_device *second_device = NULL;
    struct flashdb_kv *second_adapter = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_test_adapter());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_suspend(test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_second_device(&second_device));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_create(second_device, &second_adapter));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_BUSY, flashdb_kv_resume(test_adapter));
    flashdb_kv_destroy(second_adapter);
    fsim_device_destroy(second_device);
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_resume(test_adapter));
}

/* While a second adapter uses the binding, the suspended adapter keeps its database, so its store
 * reads the values it wrote before the suspension once it is resumed. */
static void test_suspended_adapter_keeps_its_values_for_its_resume(void)
{
    static const uint8_t key[] = {0x12U, 0x34U};
    static const uint8_t value[] = {0x56U, 0x78U};
    uint8_t output[sizeof(value)] = {0U};
    size_t output_length = 0U;
    struct fsim_device *second_device = NULL;
    struct flashdb_kv *second_adapter = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_suspend(test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_second_device(&second_device));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_create(second_device, &second_adapter));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_format(second_adapter));
    flashdb_kv_destroy(second_adapter);
    fsim_device_destroy(second_device);
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_resume(test_adapter));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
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

/* A store with room. Operation 1 of an uncut put of a key on a formatted store is the read of
 * sector 8's header in the library's sector scan; the scan then reads sectors 8 to 15, sector 0 and
 * sectors 8 to 15 again, and programs the record from operation 18 on. A power cut before operation
 * 1 makes the first read fail, and the library reports the sector scan as full, so the put would
 * return NO_SPACE. The put reports IO_ERROR instead. The same put on a fresh store without a cut is
 * stored and reports OK. */
static void test_put_cut_before_its_first_read_reports_io_error_on_a_store_with_room(void)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    static const uint8_t key[] = {0x00U, 0x00U, 0x00U, 0x01U};
    uint8_t value[64];
    uint8_t output[64];
    size_t output_length = 0U;
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;

    memset(value, 0x6E, sizeof(value));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    const struct kv_store cut_store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          cut_store.put(cut_store.context, key, sizeof(key), value, sizeof(value)));
    choice_driver_destroy(choices);
    flashdb_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store plain_store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, plain_store.put(plain_store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, plain_store.get(plain_store.context, key, sizeof(key),
                                                        output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(64U, output_length);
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

    memset(value, 0x6E, sizeof(value));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    /* Each record is a 24-byte header (struct kv_hdr_data with FDB_WRITE_GRAN 1), the name of 8
     * hexadecimal digits and the 64-byte value: 96 bytes. A sector has 4,080 bytes after its
     * 16-byte header, and it takes another record only while more than 96 + 88 bytes remain (in
     * alloc_kv_cb, where 88 is FDB_SEC_REMAIN_THRESHOLD), so it holds 41 records. FlashDB takes a
     * new empty sector only while more than one is left (in alloc_kv), so 15 of the 16 sectors
     * fill: 15 * 41 = 615 keys are accepted, each with OK, and the 616th put reports NO_SPACE. */
    for (uint32_t index = 0U; index < 615U; ++index) {
        key[0] = (uint8_t)(index >> 24U);
        key[1] = (uint8_t)(index >> 16U);
        key[2] = (uint8_t)(index >> 8U);
        key[3] = (uint8_t)index;
        TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                              store.put(store.context, key, sizeof(key), value, sizeof(value)));
    }
    key[0] = (uint8_t)(615U >> 24U);
    key[1] = (uint8_t)(615U >> 16U);
    key[2] = (uint8_t)(615U >> 8U);
    key[3] = (uint8_t)615U;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NO_SPACE,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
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

    memset(value, 0x6E, sizeof(value));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&layout_16k, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, create_format_test_store());
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    /* Each record is 96 bytes, as on the 4,096-byte layout. A 16,384-byte sector has 16,368 bytes
     * after its 16-byte header, and it takes another record only while more than 96 + 88 bytes
     * remain (in alloc_kv_cb, where 88 is FDB_SEC_REMAIN_THRESHOLD), so it holds 169 records.
     * FlashDB takes an empty sector only while more than one is left (in alloc_kv, where one is
     * FDB_GC_EMPTY_SEC_THRESHOLD), so 3 of the 4 sectors fill: 3 * 169 = 507 keys are accepted,
     * each with OK, and the 508th put reports NO_SPACE. */
    for (uint32_t index = 0U; index < 507U; ++index) {
        key[0] = (uint8_t)(index >> 24U);
        key[1] = (uint8_t)(index >> 16U);
        key[2] = (uint8_t)(index >> 8U);
        key[3] = (uint8_t)index;
        TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                              store.put(store.context, key, sizeof(key), value, sizeof(value)));
    }
    key[0] = (uint8_t)(507U >> 24U);
    key[1] = (uint8_t)(507U >> 16U);
    key[2] = (uint8_t)(507U >> 8U);
    key[3] = (uint8_t)507U;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NO_SPACE,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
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

/* Default values of the tests of flashdb_kv_create_with_defaults: two keys of one byte, with values
 * of two and one bytes. */
static const uint8_t default_key_a[] = {0x61U};
static const uint8_t default_key_b[] = {0x62U};
static const uint8_t default_value_a[] = {0x31U, 0x32U};
static const uint8_t default_value_b[] = {0x33U};
static const struct flashdb_kv_default default_values[] = {
    {.key = default_key_a,
     .key_length_bytes = sizeof(default_key_a),
     .value = default_value_a,
     .value_length_bytes = sizeof(default_value_a)},
    {.key = default_key_b,
     .key_length_bytes = sizeof(default_key_b),
     .value = default_value_b,
     .value_length_bytes = sizeof(default_value_b)},
};

static enum flashdb_kv_status
create_test_adapter_with_defaults(const struct flashdb_kv_default *defaults, size_t default_count)
{
    return flashdb_kv_create_with_defaults(test_device, defaults, default_count, &test_adapter);
}

/* Takes the defaults: the adapter is created, and destroyed again. */
static void expect_defaults_taken(const struct flashdb_kv_default *defaults, size_t default_count)
{
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK,
                          create_test_adapter_with_defaults(defaults, default_count));
    flashdb_kv_destroy(test_adapter);
    test_adapter = NULL;
}

/* Refuses the defaults with INVALID_ARGUMENT, and leaves the adapter NULL. */
static void expect_defaults_refused(const struct flashdb_kv_default *defaults, size_t default_count)
{
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_INVALID_ARGUMENT,
                          create_test_adapter_with_defaults(defaults, default_count));
    TEST_ASSERT_NULL(test_adapter);
}

/* The first format writes every default value, and the store reads each one before any put. */
static void test_format_with_defaults_stores_each_default_value(void)
{
    uint8_t output[2] = {0U, 0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK,
                          create_test_adapter_with_defaults(default_values, 2U));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_format(test_adapter));
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.get(store.context, default_key_a, sizeof(default_key_a), output,
                                    sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(2U, output_length);
    TEST_ASSERT_EQUAL_HEX8(0x31U, output[0]);
    TEST_ASSERT_EQUAL_HEX8(0x32U, output[1]);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.get(store.context, default_key_b, sizeof(default_key_b), output,
                                    sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(1U, output_length);
    TEST_ASSERT_EQUAL_HEX8(0x33U, output[0]);
}

/* A count of zero takes no list, and a NULL list with a count is refused. */
static void test_create_with_defaults_takes_no_list_when_the_count_is_zero(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    expect_defaults_taken(NULL, 0U);
}

static void test_create_with_defaults_refuses_a_null_list_with_a_count(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    expect_defaults_refused(NULL, 1U);
}

/* The list takes FLASHDB_KV_MAX_DEFAULT_VALUES entries, and refuses one more. */
static void test_create_with_defaults_takes_the_maximum_count_and_refuses_one_more(void)
{
    static const uint8_t keys[FLASHDB_KV_MAX_DEFAULT_VALUES + 1U] = {
        0x41U, 0x42U, 0x43U, 0x44U, 0x45U, 0x46U, 0x47U, 0x48U, 0x49U};
    static const uint8_t value[] = {0x01U};
    struct flashdb_kv_default defaults[FLASHDB_KV_MAX_DEFAULT_VALUES + 1U];

    for (size_t index = 0U; index < sizeof(defaults) / sizeof(defaults[0]); ++index) {
        defaults[index].key = &keys[index];
        defaults[index].key_length_bytes = 1U;
        defaults[index].value = value;
        defaults[index].value_length_bytes = sizeof(value);
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    expect_defaults_taken(defaults, FLASHDB_KV_MAX_DEFAULT_VALUES);
    expect_defaults_refused(defaults, FLASHDB_KV_MAX_DEFAULT_VALUES + 1U);
}

/* A key takes one to FLASHDB_KV_MAX_KEY_BYTES bytes; an empty key and a longer key are refused. */
static void test_create_with_defaults_takes_keys_of_one_to_sixteen_bytes(void)
{
    static const uint8_t key[FLASHDB_KV_MAX_KEY_BYTES + 1U] = {0x4BU};
    static const uint8_t value[] = {0x01U};
    struct flashdb_kv_default defaults = {
        .key = key, .key_length_bytes = 0U, .value = value, .value_length_bytes = sizeof(value)};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    expect_defaults_refused(&defaults, 1U);
    defaults.key_length_bytes = FLASHDB_KV_MAX_KEY_BYTES + 1U;
    expect_defaults_refused(&defaults, 1U);
    defaults.key_length_bytes = FLASHDB_KV_MAX_KEY_BYTES;
    expect_defaults_taken(&defaults, 1U);
    defaults.key_length_bytes = 1U;
    expect_defaults_taken(&defaults, 1U);
}

/* A value takes one or more bytes, and a NULL value with a length is refused. */
static void test_create_with_defaults_refuses_empty_or_missing_values(void)
{
    static const uint8_t key[] = {0x4CU};
    static const uint8_t value[] = {0x01U};
    struct flashdb_kv_default defaults = {
        .key = key, .key_length_bytes = sizeof(key), .value = value, .value_length_bytes = 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    expect_defaults_refused(&defaults, 1U);
    defaults.value = NULL;
    defaults.value_length_bytes = sizeof(value);
    expect_defaults_refused(&defaults, 1U);
}

/* Two defaults with one key are refused, because the database would hold two values for it. */
static void test_create_with_defaults_refuses_a_repeated_key(void)
{
    static const uint8_t key[] = {0x4DU};
    static const uint8_t value[] = {0x01U};
    const struct flashdb_kv_default defaults[] = {
        {.key = key,
         .key_length_bytes = sizeof(key),
         .value = value,
         .value_length_bytes = sizeof(value)},
        {.key = key,
         .key_length_bytes = sizeof(key),
         .value = value,
         .value_length_bytes = sizeof(value)},
    };

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    expect_defaults_refused(defaults, 2U);
}

/* A value stored before the database is mounted again is kept: a default is written only by the
 * first format, so a mount does not replace the stored value. */
static void test_mount_with_defaults_keeps_a_stored_value(void)
{
    static const uint8_t stored_value[] = {0x7AU};
    uint8_t output[2] = {0U, 0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK,
                          create_test_adapter_with_defaults(default_values, 2U));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_format(test_adapter));
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, default_key_a, sizeof(default_key_a),
                                    stored_value, sizeof(stored_value)));
    flashdb_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK,
                          create_test_adapter_with_defaults(default_values, 2U));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_mount(test_adapter));
    const struct kv_store mounted = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          mounted.get(mounted.context, default_key_a, sizeof(default_key_a), output,
                                      sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(1U, output_length);
    TEST_ASSERT_EQUAL_HEX8(0x7AU, output[0]);
}

/* FlashDB#106. The library writes the default values in fdb_kv_set_default
 * (third_party/flashdb/src/fdb_kvdb.c), which the mount calls only when every sector header fails
 * its check. A cut that leaves some sector headers valid and others blank, or leaves all headers
 * valid, makes the next mount skip fdb_kv_set_default, so an unwritten default stays unwritten, and
 * the mount reports success. The loop of fdb_kv_set_default also drops the result of each write, so
 * a cut inside a default's write is not reported either. The test cuts the first format before each
 * of its 155 operations, mounts the flash again, and reads the first default. The uncut format's
 * operations are: 1 to 16 erase the sectors, 17 to 64 read and program each sector header (the last
 * header is programmed at operation 64), 65 to 96 erase and program each sector again, 97 to 112
 * read the sector headers, and 113 to 119 write the first default; operations 120 to 155 write the
 * second default and read the headers. The 16 erases return DEVICE_ERROR from flashdb_kv_format,
 * and the other 139 cut points return OK. A cut before operation 20 leaves sector 0 with a valid
 * header and the others blank, so the cut points 20 to 119 lose the first default; the cut points 1
 * to 19 leave every header blank, and the cut points 120 to 155 find the first default written. */
/* Returns the number of operations of the first format of a fresh device that has the defaults. */
static uint64_t count_first_format_operations(void)
{
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK,
                          create_test_adapter_with_defaults(default_values, 2U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    const uint64_t operations_before_format = stats.operation_count;
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_format(test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    flashdb_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
    return stats.operation_count - operations_before_format;
}

/* Cuts the first format of a fresh device before its operation `cut`, mounts the flash again with
 * the defaults, and reads the first default. Returns the status of the format and of the read, and
 * the value that the read returned when it succeeded. */
static void read_first_default_after_cut_of_first_format(uint64_t cut,
                                                         enum flashdb_kv_status *format_status_out,
                                                         enum kv_status *read_status_out,
                                                         uint8_t value_out[2],
                                                         size_t *value_length_out)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    uint8_t output[2] = {0U, 0U};
    size_t output_length = 0U;
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;
    bool interrupted = false;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK,
                          create_test_adapter_with_defaults(default_values, 2U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + cut, choices));
    *format_status_out = flashdb_kv_format(test_adapter);
    flashdb_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(test_device, &interrupted));
    if (interrupted) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    }
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK,
                          create_test_adapter_with_defaults(default_values, 2U));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_mount(test_adapter));
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    *read_status_out = store.get(store.context, default_key_a, sizeof(default_key_a), output,
                                 sizeof(output), &output_length);
    memcpy(value_out, output, sizeof(output));
    *value_length_out = output_length;
    flashdb_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
    choice_driver_destroy(choices);
}

/* Length of the message that names a cut in a failing assertion. */
#define FIRST_FORMAT_MESSAGE_BYTES 64U

/* The first format of a fresh device, cut before each of its 155 operations in turn. The cuts 1 to
 * 16 fail the format with DEVICE_ERROR. The cuts 20 to 119 leave the first default unwritten, so
 * the read finds no key. Every other cut keeps the default, which reads back as the bytes 0x31
 * 0x32. Each assertion depends only on the cut index. */
static void test_clean_cut_in_first_format_can_leave_a_default_unwritten(void)
{
    const uint64_t format_operations = count_first_format_operations();
    const uint8_t first_default[2] = {0x31U, 0x32U};

    TEST_ASSERT_EQUAL_UINT64(155U, format_operations);
    for (uint64_t cut = 1U; cut <= format_operations; ++cut) {
        enum flashdb_kv_status format_status = FLASHDB_KV_STATUS_OK;
        enum kv_status read_status = KV_STATUS_OK;
        uint8_t value[2] = {0U, 0U};
        size_t value_length = 0U;
        char message[FIRST_FORMAT_MESSAGE_BYTES];
        const enum flashdb_kv_status expected_format_status =
            (cut <= 16U) ? FLASHDB_KV_STATUS_DEVICE_ERROR : FLASHDB_KV_STATUS_OK;

        read_first_default_after_cut_of_first_format(cut, &format_status, &read_status, value,
                                                     &value_length);
        (void)snprintf(message, sizeof(message), "first format cut %" PRIu64 ": format status",
                       cut);
        TEST_ASSERT_EQUAL_INT_MESSAGE(expected_format_status, format_status, message);
        if (cut >= 20U && cut <= 119U) {
            (void)snprintf(message, sizeof(message), "first format cut %" PRIu64 ": default lost",
                           cut);
            TEST_ASSERT_EQUAL_INT_MESSAGE(KV_STATUS_NOT_FOUND, read_status, message);
        } else {
            (void)snprintf(message, sizeof(message), "first format cut %" PRIu64 ": default kept",
                           cut);
            TEST_ASSERT_EQUAL_INT_MESSAGE(KV_STATUS_OK, read_status, message);
            TEST_ASSERT_EQUAL_UINT64_MESSAGE((uint64_t)2U, (uint64_t)value_length, message);
            TEST_ASSERT_EQUAL_UINT8_ARRAY_MESSAGE(first_default, value, sizeof(first_default),
                                                  message);
        }
    }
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
    TEST_ENTRY(test_get_of_a_record_with_an_invalid_length_reports_io_error),
    TEST_ENTRY(test_store_calls_refuse_a_null_adapter),
    TEST_ENTRY(test_values_survive_reopen_and_deleted_keys_stay_absent),
    TEST_ENTRY(test_mount_without_format_reads_the_formatted_image),
    TEST_ENTRY(test_only_one_adapter_may_drive_the_flash_at_a_time),
    TEST_ENTRY(test_suspend_releases_the_binding_for_a_second_adapter),
    TEST_ENTRY(test_suspend_and_resume_refuse_a_null_or_an_unbound_adapter),
    TEST_ENTRY(test_resume_reports_busy_while_another_adapter_holds_the_binding),
    TEST_ENTRY(test_suspended_adapter_keeps_its_values_for_its_resume),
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
    TEST_ENTRY(test_format_with_defaults_stores_each_default_value),
    TEST_ENTRY(test_create_with_defaults_takes_no_list_when_the_count_is_zero),
    TEST_ENTRY(test_create_with_defaults_refuses_a_null_list_with_a_count),
    TEST_ENTRY(test_create_with_defaults_takes_the_maximum_count_and_refuses_one_more),
    TEST_ENTRY(test_create_with_defaults_takes_keys_of_one_to_sixteen_bytes),
    TEST_ENTRY(test_create_with_defaults_refuses_empty_or_missing_values),
    TEST_ENTRY(test_create_with_defaults_refuses_a_repeated_key),
    TEST_ENTRY(test_mount_with_defaults_keeps_a_stored_value),
    TEST_ENTRY(test_clean_cut_in_first_format_can_leave_a_default_unwritten),
    TEST_ENTRY(test_put_cut_before_its_first_read_reports_io_error_on_a_store_with_room),
    TEST_ENTRY(test_seeded_workloads_match_reference_and_erase_sectors),
};

int main(int argc, char **argv)
{
    UNITY_BEGIN();
    run_selected_tests(argc, argv, tests, sizeof(tests) / sizeof(tests[0]));
    return UNITY_END();
}
