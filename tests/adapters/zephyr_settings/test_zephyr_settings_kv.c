/* Tests of the Zephyr settings adapter's store: round trips, refusals of arguments, the shortest
 * and the longest values, reopening, the one live binding, power cuts, a full store, the loaded
 * copy that answers the reads, and the calls before the first mount. The status that no test
 * returns is NO_MEMORY, from the host allocations of create and of the copy. No test arms a power
 * cut on a read of the mount's load after its first entry: the FCB walk then repeats without end,
 * because the library's getnext returns 0 without advancing on a refused read. So the mount's
 * post-load device check is reached by no test. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <refmodel/refmodel.h>
#include <unity.h>
#include <workload/workload.h>
#include <zephyr_settings_kv/zephyr_settings_kv.h>

#include "adapter_workload.h"

static struct fsim_device *test_device;
static struct zephyr_settings_kv *test_adapter;

/* Key 0x6B as the four-byte key of the store. */
static const uint8_t test_key[] = {0x6BU, 0x00U, 0x00U, 0x00U};

static const struct fsim_geometry test_layout = {.sector_size_bytes = 4096U,
                                                 .sector_count = 16U,
                                                 .read_unit_bytes = 1U,
                                                 .program_unit_bytes = 1U};

void setUp(void)
{
}

void tearDown(void)
{
    zephyr_settings_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Creates a device of `geometry` and an adapter on it, and formats the store. */
static void create_formatted_store_on(const struct fsim_geometry *geometry)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_SETTINGS_KV_STATUS_OK,
                          zephyr_settings_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_SETTINGS_KV_STATUS_OK, zephyr_settings_kv_format(test_adapter));
}

/* Creates a device of the test layout and an adapter on it, and formats the store. */
static void create_formatted_store(void)
{
    create_formatted_store_on(&test_layout);
}

static void test_format_put_get_and_remove_round_trip(void)
{
    static const uint8_t value[] = {0x01U, 0x02U, 0x03U};
    uint8_t output[3] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = zephyr_settings_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(3U, output_length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, output, 3U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.remove(store.context, test_key, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          store.remove(store.context, test_key, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.sync(store.context));
}

/* A value that does not fit leaves the output buffer and the length unchanged. */
static void test_get_too_small_preserves_output(void)
{
    static const uint8_t value[] = {0x01U, 0x02U, 0x03U};
    uint8_t output[2] = {0xAAU, 0xBBU};
    size_t output_length = 7U;

    create_formatted_store();
    const struct kv_store store = zephyr_settings_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_BUFFER_TOO_SMALL,
                          store.get(store.context, test_key, sizeof(test_key), output,
                                    sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_HEX8(0xAAU, output[0]);
    TEST_ASSERT_EQUAL_HEX8(0xBBU, output[1]);
    TEST_ASSERT_EQUAL_UINT(7U, output_length);
}

/* Over a NULL adapter every callback refuses its call. */
static void test_store_calls_refuse_a_null_adapter(void)
{
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    const struct kv_store store = zephyr_settings_kv_as_store(NULL);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, test_key, sizeof(test_key), output,
                                    sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.remove(store.context, test_key, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.sync(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.reopen(store.context));
}

/* Keys are four bytes: a shorter key, a longer key and a NULL key are refused by every callback
 * that takes one. */
static void test_key_must_be_four_bytes(void)
{
    static const uint8_t short_key[] = {0x6BU, 0x00U, 0x00U};
    static const uint8_t long_key[] = {0x6BU, 0x00U, 0x00U, 0x00U, 0x00U};
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = zephyr_settings_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, short_key, sizeof(short_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, NULL, ZEPHYR_SETTINGS_KV_KEY_BYTES, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, short_key, sizeof(short_key), output,
                                    sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.remove(store.context, long_key, sizeof(long_key)));
}

/* An empty value is refused and stores no key. The longest value is accepted and read back in full,
 * and a value one byte longer is refused. */
static void test_empty_and_oversized_values_are_refused(void)
{
    static const uint8_t one_byte[] = {0x01U};
    uint8_t longest[ZEPHYR_SETTINGS_KV_MAX_VALUE_BYTES] = {0U};
    uint8_t too_long[ZEPHYR_SETTINGS_KV_MAX_VALUE_BYTES + 1U] = {0U};
    uint8_t output[ZEPHYR_SETTINGS_KV_MAX_VALUE_BYTES] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = zephyr_settings_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, test_key, sizeof(test_key), one_byte, 0U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, test_key, sizeof(test_key), too_long, sizeof(too_long)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key),
                                                  longest, sizeof(longest)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(ZEPHYR_SETTINGS_KV_MAX_VALUE_BYTES, output_length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(longest, output, ZEPHYR_SETTINGS_KV_MAX_VALUE_BYTES);
}

/* A value survives a reopen of the store, and a removed key stays absent after a fresh mount. */
static void test_values_survive_reopen_and_removed_keys_stay_absent(void)
{
    static const uint8_t value[] = {0xA5U, 0x5AU};
    uint8_t output[2] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = zephyr_settings_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.remove(store.context, test_key, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_SETTINGS_KV_STATUS_OK, zephyr_settings_kv_mount(test_adapter));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         output, sizeof(output), &output_length));
}

/* Creation refuses a NULL argument and a flash whose read unit is more than one byte. A refused
 * creation clears the adapter output. */
static void test_create_refuses_a_null_argument_and_a_device_that_reads_words(void)
{
    const struct fsim_geometry word_read_layout = {.sector_size_bytes = 4096U,
                                                   .sector_count = 16U,
                                                   .read_unit_bytes = 4U,
                                                   .program_unit_bytes = 1U};
    struct fsim_device *word_device = NULL;
    struct zephyr_settings_kv *adapter = NULL;

    TEST_ASSERT_EQUAL_INT(ZEPHYR_SETTINGS_KV_STATUS_INVALID_ARGUMENT,
                          zephyr_settings_kv_create(NULL, &adapter));
    TEST_ASSERT_NULL(adapter);
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_create(&word_read_layout, &fsim_profile_generic_nor, &word_device));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_SETTINGS_KV_STATUS_INVALID_ARGUMENT,
                          zephyr_settings_kv_create(word_device, &adapter));
    TEST_ASSERT_NULL(adapter);
    TEST_ASSERT_EQUAL_INT(ZEPHYR_SETTINGS_KV_STATUS_INVALID_ARGUMENT,
                          zephyr_settings_kv_create(word_device, NULL));
    fsim_device_destroy(word_device);
}

/* The subsystem keeps one store in process globals, so a second adapter is refused with BUSY while
 * the first is live, and it is accepted after the first is destroyed. */
static void test_second_adapter_is_refused_until_the_first_is_destroyed(void)
{
    struct fsim_device *second_device = NULL;
    struct zephyr_settings_kv *second_adapter = NULL;

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_create(&test_layout, &fsim_profile_generic_nor, &second_device));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_SETTINGS_KV_STATUS_BUSY,
                          zephyr_settings_kv_create(second_device, &second_adapter));
    TEST_ASSERT_NULL(second_adapter);
    zephyr_settings_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(ZEPHYR_SETTINGS_KV_STATUS_OK,
                          zephyr_settings_kv_create(second_device, &second_adapter));
    zephyr_settings_kv_destroy(second_adapter);
    fsim_device_destroy(second_device);
}

/* A power cut at the first erase of the format refuses the format with LIBRARY_ERROR. The erase is
 * the first flash operation of the format, so the cut keeps every sector as it was. */
static void test_format_refused_by_a_power_cut_reports_library_error(void)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;

    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_create(&test_layout, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_SETTINGS_KV_STATUS_OK,
                          zephyr_settings_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_SETTINGS_KV_STATUS_LIBRARY_ERROR,
                          zephyr_settings_kv_format(test_adapter));
    choice_driver_destroy(choices);
}

/* A power cut before the first flash operation of a put refuses the put with IO_ERROR, and the
 * record is not written. After the reopen, the value stored before the cut is read back and the
 * refused key is absent. */
static void test_put_refused_by_a_power_cut_reports_io_error(void)
{
    static const uint8_t kept_key[] = {0x51U, 0x00U, 0x00U, 0x00U};
    static const uint8_t cut_key[] = {0x52U, 0x00U, 0x00U, 0x00U};
    static const uint8_t value[] = {0x0AU};
    static const uint32_t cut_before_the_operation[] = {0U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;

    create_formatted_store();
    const struct kv_store store = zephyr_settings_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, kept_key, sizeof(kept_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.put(store.context, cut_key, sizeof(cut_key), value, sizeof(value)));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, kept_key, sizeof(kept_key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_HEX8(0x0AU, output[0]);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, cut_key, sizeof(cut_key),
                                                         output, sizeof(output), &output_length));
}

/* Keys of four bytes are put with full-length values until the store refuses one with NO_SPACE. The
 * refused key stays absent, and the last accepted key still reads back its value in full. */
static void test_put_into_a_full_store_reports_no_space(void)
{
    uint8_t key[ZEPHYR_SETTINGS_KV_KEY_BYTES] = {0U};
    uint8_t value[ZEPHYR_SETTINGS_KV_MAX_VALUE_BYTES];
    uint8_t output[ZEPHYR_SETTINGS_KV_MAX_VALUE_BYTES] = {0U};
    size_t output_length = 0U;
    uint32_t last_accepted_index = 0U;
    uint32_t refused_index = 0U;
    bool refused = false;

    memset(value, 0x6E, sizeof(value));
    create_formatted_store();
    const struct kv_store store = zephyr_settings_kv_as_store(test_adapter);
    for (uint32_t index = 0U; index < 1000U && !refused; ++index) {
        key[0] = (uint8_t)(index >> 24U);
        key[1] = (uint8_t)(index >> 16U);
        key[2] = (uint8_t)(index >> 8U);
        key[3] = (uint8_t)index;
        const enum kv_status status =
            store.put(store.context, key, sizeof(key), value, sizeof(value));
        refused = status == KV_STATUS_NO_SPACE;
        if (refused) {
            refused_index = index;
        } else {
            TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, status);
            last_accepted_index = index;
        }
    }
    TEST_ASSERT_TRUE(refused);
    key[0] = (uint8_t)(refused_index >> 24U);
    key[1] = (uint8_t)(refused_index >> 16U);
    key[2] = (uint8_t)(refused_index >> 8U);
    key[3] = (uint8_t)refused_index;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
    key[0] = (uint8_t)(last_accepted_index >> 24U);
    key[1] = (uint8_t)(last_accepted_index >> 16U);
    key[2] = (uint8_t)(last_accepted_index >> 8U);
    key[3] = (uint8_t)last_accepted_index;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(ZEPHYR_SETTINGS_KV_MAX_VALUE_BYTES, output_length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, output, ZEPHYR_SETTINGS_KV_MAX_VALUE_BYTES);
}

/* A sector whose erase count has reached the endurance of the profile draws one end-of-life outcome
 * from the choice driver. An outcome of 1 fails the erase with OPERATION_FAILED and no power cut.
 * The failed erase still counts, and it draws its partial states from the same driver. The prefix
 * driver answers 0 to every pick after the outcome, so the format reports LIBRARY_ERROR at that
 * sector and erases no sector after it. */
static void test_format_stops_at_a_failed_erase_and_reports_library_error(void)
{
    static const uint32_t end_of_life_outcome[] = {1U};
    static struct fsim_profile worn_profile;
    struct choice_driver *choices = NULL;
    uint64_t erase_count = 0U;

    worn_profile = fsim_profile_generic_nor;
    worn_profile.endurance_erases = 1U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&test_layout, &worn_profile, &test_device));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_SETTINGS_KV_STATUS_OK,
                          zephyr_settings_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(test_device, 2U));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_prefix(end_of_life_outcome, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(test_device, choices));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_SETTINGS_KV_STATUS_LIBRARY_ERROR,
                          zephyr_settings_kv_format(test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(test_device, NULL));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(test_device, 0U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64(1U, erase_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(test_device, 1U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64(1U, erase_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(test_device, 2U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64(2U, erase_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(test_device, 3U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64(0U, erase_count);
}

/* After a mount, gets of present and absent keys answer from the loaded copy, so they run no flash
 * operation. */
static void test_get_after_mount_answers_without_flash_operation(void)
{
    static const uint8_t first_key[] = {0x51U, 0x00U, 0x00U, 0x00U};
    static const uint8_t second_key[] = {0x52U, 0x00U, 0x00U, 0x00U};
    static const uint8_t first_value[] = {0x01U, 0x02U};
    static const uint8_t second_value[] = {0x03U};
    uint8_t output[2] = {0U, 0U};
    size_t output_length = 0U;
    struct fsim_stats before = {0U, 0U};
    struct fsim_stats after = {0U, 0U};

    create_formatted_store();
    const struct kv_store store = zephyr_settings_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, first_key, sizeof(first_key),
                                                  first_value, sizeof(first_value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, second_key, sizeof(second_key),
                                                  second_value, sizeof(second_value)));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_SETTINGS_KV_STATUS_OK, zephyr_settings_kv_mount(test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &before));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, first_key, sizeof(first_key),
                                                  output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(first_value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(first_value, output, sizeof(first_value));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, second_key, sizeof(second_key),
                                                  output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(second_value), output_length);
    TEST_ASSERT_EQUAL_HEX8(0x03U, output[0]);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &after));
    TEST_ASSERT_EQUAL_UINT64(before.operation_count, after.operation_count);
}

/* A removed key is answered as absent from the loaded copy, and a remove of an absent key writes
 * nothing. Neither of these calls runs a flash operation. */
static void test_remove_updates_copy_so_lookups_run_no_flash_operation(void)
{
    static const uint8_t value[] = {0x0BU};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    struct fsim_stats before = {0U, 0U};
    struct fsim_stats after = {0U, 0U};

    create_formatted_store();
    const struct kv_store store = zephyr_settings_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.remove(store.context, test_key, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &before));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, test_key, sizeof(test_key),
                                                         output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          store.remove(store.context, test_key, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &after));
    TEST_ASSERT_EQUAL_UINT64(before.operation_count, after.operation_count);
}

/* A put that a power cut refuses leaves the loaded copy as the last successful call left it. While
 * the device is interrupted, the copy still answers: the refused key is absent and the kept key
 * keeps its value. */
static void test_refused_put_leaves_loaded_copy_unchanged(void)
{
    static const uint8_t kept_key[] = {0x51U, 0x00U, 0x00U, 0x00U};
    static const uint8_t cut_key[] = {0x52U, 0x00U, 0x00U, 0x00U};
    static const uint8_t value[] = {0x0AU};
    static const uint32_t cut_before_the_operation[] = {0U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;

    create_formatted_store();
    const struct kv_store store = zephyr_settings_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, kept_key, sizeof(kept_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.put(store.context, cut_key, sizeof(cut_key), value, sizeof(value)));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, cut_key, sizeof(cut_key),
                                                         output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, kept_key, sizeof(kept_key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_HEX8(0x0AU, output[0]);
}

/* Before the first mount there is no loaded copy, so every store call refuses with IO_ERROR without
 * running a flash operation. */
static void test_store_calls_refuse_before_the_first_mount(void)
{
    static const uint8_t value[] = {0x01U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    struct fsim_stats before = {0U, 0U};
    struct fsim_stats after = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_create(&test_layout, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_SETTINGS_KV_STATUS_OK,
                          zephyr_settings_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &before));
    const struct kv_store store = zephyr_settings_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.put(store.context, test_key, sizeof(test_key),
                                                        value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.get(store.context, test_key, sizeof(test_key),
                                                        output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.remove(store.context, test_key, sizeof(test_key)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &after));
    TEST_ASSERT_EQUAL_UINT64(before.operation_count, after.operation_count);
}

/* A put of a key that the store already holds updates the copy, so a get returns the latest value.
 */
static void test_overwrite_updates_copy_so_get_returns_latest_value(void)
{
    static const uint8_t first_value[] = {0x11U};
    static const uint8_t second_value[] = {0x22U, 0x23U};
    static const uint8_t last_value[] = {0x33U};
    uint8_t output[2] = {0U, 0U};
    size_t output_length = 0U;

    create_formatted_store();
    const struct kv_store store = zephyr_settings_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key),
                                                  first_value, sizeof(first_value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key),
                                                  second_value, sizeof(second_value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, test_key, sizeof(test_key),
                                                  last_value, sizeof(last_value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, test_key, sizeof(test_key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(last_value), output_length);
    TEST_ASSERT_EQUAL_HEX8(0x33U, output[0]);
}

/* A power cut that lands on a read of the mount's load refuses the mount with LIBRARY_ERROR,
 * because the library reports no failed read during the load. The store then refuses its calls. */
static void test_mount_refuses_a_power_cut_during_the_load(void)
{
    static const uint8_t kept_key[] = {0x51U, 0x00U, 0x00U, 0x00U};
    static const uint8_t value[] = {0x0AU};
    static const uint32_t cut_before_the_operation[] = {0U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;

    create_formatted_store();
    const struct kv_store store = zephyr_settings_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, kept_key, sizeof(kept_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    TEST_ASSERT_EQUAL_INT(ZEPHYR_SETTINGS_KV_STATUS_LIBRARY_ERROR,
                          zephyr_settings_kv_mount(test_adapter));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.get(store.context, kept_key, sizeof(kept_key),
                                                        output, sizeof(output), &output_length));
}

/* The seeded workloads: the reference model holds SEEDED_KEY_COUNT keys, and the store runs on
 * SEEDED_SECTOR_COUNT sectors of 512 bytes. The store fills and compacts during each seed's run,
 * and every get of the workload walks the whole store, so the store is kept small. */
#define SEEDED_KEY_COUNT    24U
#define SEEDED_SECTOR_COUNT 8U
static const struct fsim_geometry seeded_layout = {.sector_size_bytes = 512U,
                                                   .sector_count = SEEDED_SECTOR_COUNT,
                                                   .read_unit_bytes = 1U,
                                                   .program_unit_bytes = 1U};

/* Runs one seeded workload of `operation_total` operations against the store and the reference
 * model, checked after every step. The workload must make the given numbers of gets and deletes of
 * an absent key, and the store must erase `expected_erases` sectors in all. Releases everything it
 * created. */
static void run_seeded_workload(uint64_t seed, size_t operation_total, size_t expected_absent_gets,
                                size_t expected_absent_deletes, uint64_t expected_erases)
{
    size_t absent_gets = 0U;
    size_t absent_deletes = 0U;
    struct ref_model *model = NULL;
    struct wl_operation *operations = NULL;

    create_formatted_store_on(&seeded_layout);
    TEST_ASSERT_EQUAL_INT(REF_STATUS_OK,
                          ref_model_create(SEEDED_KEY_COUNT, WL_KEY_BYTES, WL_VALUE_BYTES, &model));
    operations = malloc(operation_total * sizeof(*operations));
    TEST_ASSERT_NOT_NULL(operations);
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK,
                          wl_generate(seed, SEEDED_KEY_COUNT, operations, operation_total));
    TEST_ASSERT_TRUE(adapter_count_absent_operations(operations, operation_total, SEEDED_KEY_COUNT,
                                                     &absent_gets, &absent_deletes));
    TEST_ASSERT_EQUAL_UINT64(expected_absent_gets, absent_gets);
    TEST_ASSERT_EQUAL_UINT64(expected_absent_deletes, absent_deletes);

    struct adapter_workload workload = {.model = model};
    const struct kv_store store = zephyr_settings_kv_as_store(test_adapter);
    workload.store = &store;
    uint64_t erases_before = 0U;
    TEST_ASSERT_TRUE(adapter_total_erase_count(test_device, SEEDED_SECTOR_COUNT, &erases_before));
    TEST_ASSERT_TRUE(adapter_workload_run(&workload, operations, operation_total));
    uint64_t erases_after = 0U;
    TEST_ASSERT_TRUE(adapter_total_erase_count(test_device, SEEDED_SECTOR_COUNT, &erases_after));
    TEST_ASSERT_EQUAL_UINT64(expected_erases, erases_after - erases_before);

    ref_model_destroy(model);
    free(operations);
    zephyr_settings_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Three seeds from a fixed list, 1,000 operations each. The absent counts are those of each seed's
 * operations, counted by adapter_count_absent_operations from a presence model in which a put makes
 * its key present and a delete makes it absent. Every erase of the store is one compaction, which
 * erases the oldest sector (fcb_rotate). The compactions of the first 1,000 operations are 18, 19
 * and 19 for the three seeds; the 8 erases of the format are not counted. */
static void test_seeded_workloads_match_reference_and_erase_sectors(void)
{
    run_seeded_workload(UINT64_C(0x7A11CE), 1000U, 188U, 191U, 18U);
    run_seeded_workload(UINT64_C(0x20261018), 1000U, 154U, 166U, 19U);
    run_seeded_workload(UINT64_C(0x20261019), 1000U, 143U, 151U, 19U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_put_get_and_remove_round_trip);
    RUN_TEST(test_get_too_small_preserves_output);
    RUN_TEST(test_store_calls_refuse_a_null_adapter);
    RUN_TEST(test_key_must_be_four_bytes);
    RUN_TEST(test_empty_and_oversized_values_are_refused);
    RUN_TEST(test_values_survive_reopen_and_removed_keys_stay_absent);
    RUN_TEST(test_create_refuses_a_null_argument_and_a_device_that_reads_words);
    RUN_TEST(test_second_adapter_is_refused_until_the_first_is_destroyed);
    RUN_TEST(test_format_refused_by_a_power_cut_reports_library_error);
    RUN_TEST(test_put_refused_by_a_power_cut_reports_io_error);
    RUN_TEST(test_put_into_a_full_store_reports_no_space);
    RUN_TEST(test_format_stops_at_a_failed_erase_and_reports_library_error);
    RUN_TEST(test_get_after_mount_answers_without_flash_operation);
    RUN_TEST(test_remove_updates_copy_so_lookups_run_no_flash_operation);
    RUN_TEST(test_refused_put_leaves_loaded_copy_unchanged);
    RUN_TEST(test_store_calls_refuse_before_the_first_mount);
    RUN_TEST(test_overwrite_updates_copy_so_get_returns_latest_value);
    RUN_TEST(test_mount_refuses_a_power_cut_during_the_load);
    RUN_TEST(test_seeded_workloads_match_reference_and_erase_sectors);
    return UNITY_END();
}
