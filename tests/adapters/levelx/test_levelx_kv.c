/* Tests of the LevelX adapter: the key-value contract, the logical-sector mapping, power cuts, the
 * geometry limits and the seeded workloads against the reference model.
 *
 * Statuses that no test returns: NO_MEMORY, from the host allocation of the adapter in
 * levelx_kv_create. IO_ERROR from the failure of fsim_device_is_interrupted or fsim_device_reopen,
 * which a valid device does not make. A stored length above 508 bytes: the adapter writes at most
 * 508, and a program only clears bits, so no test can raise the length word of a stored sector. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <levelx_kv/levelx_kv.h>
#include <refmodel/refmodel.h>
#include <unity.h>
#include <workload/workload.h>

#include "adapter_workload.h"

static struct fsim_device *test_device;
static struct levelx_kv *test_adapter;
static struct ref_model *test_model;
static struct wl_operation *test_operations;
static struct choice_driver *test_choices;

/* The comparison geometry: 16 sectors of 4096 bytes, programmed one byte at a time. A block of it
 * holds 7 logical sectors (4096 / 512 words, less the block header), so the flash holds 112. */
#define COMPARISON_SECTOR_BYTES    4096U
#define COMPARISON_SECTOR_COUNT    16U
#define COMPARISON_LOGICAL_SECTORS 112U
#define VALUE_BYTES                16U

void setUp(void)
{
}

void tearDown(void)
{
    ref_model_destroy(test_model);
    test_model = NULL;
    free(test_operations);
    test_operations = NULL;
    levelx_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
    choice_driver_destroy(test_choices);
    test_choices = NULL;
}

static struct fsim_geometry comparison_geometry(size_t program_unit_bytes)
{
    return (struct fsim_geometry){.sector_size_bytes = COMPARISON_SECTOR_BYTES,
                                  .sector_count = COMPARISON_SECTOR_COUNT,
                                  .read_unit_bytes = 1U,
                                  .program_unit_bytes = program_unit_bytes};
}

static void create_adapter_on(const struct fsim_geometry *geometry)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_OK, levelx_kv_create(test_device, &test_adapter));
}

static void create_formatted_store_on(const struct fsim_geometry *geometry)
{
    create_adapter_on(geometry);
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_OK, levelx_kv_format(test_adapter));
}

static void create_formatted_store(void)
{
    const struct fsim_geometry geometry = comparison_geometry(1U);
    create_formatted_store_on(&geometry);
}

/* Writes `number` as the four little-endian key bytes. */
static void make_key(uint32_t number, uint8_t key[LEVELX_KV_KEY_BYTES])
{
    for (size_t index = 0U; index < LEVELX_KV_KEY_BYTES; ++index) {
        key[index] = (uint8_t)(number >> (8U * index));
    }
}

/* A 16-byte value that starts with `seed` and counts up. */
static void make_value(uint8_t seed, uint8_t value[VALUE_BYTES])
{
    for (size_t index = 0U; index < VALUE_BYTES; ++index) {
        value[index] = (uint8_t)(seed + index);
    }
}

static enum kv_status put_number(uint32_t number, const uint8_t *value, size_t value_length)
{
    uint8_t key[LEVELX_KV_KEY_BYTES];
    make_key(number, key);
    const struct kv_store store = levelx_kv_as_store(test_adapter);
    return store.put(store.context, key, sizeof(key), value, value_length);
}

static enum kv_status get_number(uint32_t number, uint8_t *value, size_t capacity,
                                 size_t *length_out)
{
    uint8_t key[LEVELX_KV_KEY_BYTES];
    make_key(number, key);
    const struct kv_store store = levelx_kv_as_store(test_adapter);
    return store.get(store.context, key, sizeof(key), value, capacity, length_out);
}

static enum kv_status remove_number(uint32_t number)
{
    uint8_t key[LEVELX_KV_KEY_BYTES];
    make_key(number, key);
    const struct kv_store store = levelx_kv_as_store(test_adapter);
    return store.remove(store.context, key, sizeof(key));
}

static uint64_t operation_count(void)
{
    struct fsim_stats stats = {0U, 0U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    return stats.operation_count;
}

/* Arms a clean cut before the operation `offset` operations after now (1 is the next). */
static void arm_cut_before(uint64_t offset)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &test_choices));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_clean_cut(test_device, operation_count() + offset, test_choices));
}

static void assert_value_of(uint32_t number, uint8_t seed)
{
    uint8_t expected[VALUE_BYTES];
    uint8_t observed[VALUE_BYTES] = {0U};
    size_t length = 0U;
    make_value(seed, expected);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, get_number(number, observed, sizeof(observed), &length));
    TEST_ASSERT_EQUAL_UINT(VALUE_BYTES, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, observed, VALUE_BYTES);
}

static void test_format_put_get_and_remove_round_trip(void)
{
    static const uint8_t value[] = {0x01U, 0x02U, 0x03U};
    uint8_t output[3] = {0U};
    size_t output_length = 0U;

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(0x6BU, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, get_number(0x6BU, output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(3U, output_length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, output, 3U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, remove_number(0x6BU));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, remove_number(0x6BU));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          get_number(0x6BU, output, sizeof(output), &output_length));
    const struct kv_store store = levelx_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.sync(store.context));
}

/* A put replaces the value of a key; the other key keeps its own. */
static void test_put_replaces_the_value_of_one_key_only(void)
{
    uint8_t first[VALUE_BYTES];
    uint8_t second[VALUE_BYTES];
    make_value(0x10U, first);
    make_value(0x20U, second);

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(1U, first, sizeof(first)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(2U, first, sizeof(first)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(1U, second, sizeof(second)));
    assert_value_of(1U, 0x20U);
    assert_value_of(2U, 0x10U);
}

/* A value that does not fit leaves the output buffer and the length unchanged. */
static void test_get_too_small_preserves_output(void)
{
    static const uint8_t value[] = {0x01U, 0x02U, 0x03U};
    uint8_t output[2] = {0xAAU, 0xBBU};
    size_t output_length = 7U;

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(5U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_BUFFER_TOO_SMALL,
                          get_number(5U, output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(7U, output_length);
    TEST_ASSERT_EQUAL_HEX8(0xAAU, output[0]);
    TEST_ASSERT_EQUAL_HEX8(0xBBU, output[1]);
}

static void test_get_accepts_a_null_buffer_only_with_a_zero_capacity(void)
{
    static const uint8_t value[] = {0x01U};
    uint8_t key[LEVELX_KV_KEY_BYTES];
    uint8_t buffer[1] = {0U};
    size_t length = 9U;

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(5U, value, sizeof(value)));
    make_key(5U, key);
    const struct kv_store store = levelx_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_BUFFER_TOO_SMALL,
                          store.get(store.context, key, sizeof(key), NULL, 0U, &length));
    TEST_ASSERT_EQUAL_UINT(9U, length);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, key, sizeof(key), NULL, 1U, &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, key, sizeof(key), buffer, 1U, NULL));
}

static void test_store_calls_refuse_a_null_adapter(void)
{
    static const uint8_t value[] = {0x01U};
    static const uint8_t key[LEVELX_KV_KEY_BYTES] = {1U, 0U, 0U, 0U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    const struct kv_store store = levelx_kv_as_store(NULL);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.get(store.context, key, sizeof(key), output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.remove(store.context, key, sizeof(key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.sync(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.maintenance->collect(store.context));
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_INVALID_ARGUMENT, levelx_kv_format(NULL));
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_INVALID_ARGUMENT, levelx_kv_mount(NULL));
    levelx_kv_destroy(NULL);
}

static void test_null_keys_values_and_the_missing_value_are_refused(void)
{
    static const uint8_t value[] = {0x01U};
    uint8_t key[LEVELX_KV_KEY_BYTES];
    uint8_t output[1] = {0U};
    size_t length = 0U;

    create_formatted_store();
    make_key(1U, key);
    const struct kv_store store = levelx_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, NULL, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), NULL, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, NULL, sizeof(key), output, 1U, &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.remove(store.context, NULL, sizeof(key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, get_number(1U, output, 1U, &length));
}

/* A key is exactly four bytes: lengths 0, 3 and 5 are refused, 4 is accepted. */
static void test_key_length_boundaries(void)
{
    static const uint8_t value[] = {0x01U};
    static const uint8_t key[8] = {7U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    uint8_t output[1] = {0U};
    size_t length = 0U;

    create_formatted_store();
    const struct kv_store store = levelx_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, 0U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, 3U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, 5U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, key, 3U, output, 1U, &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.remove(store.context, key, 5U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, key, 4U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, 4U, output, 1U, &length));
    TEST_ASSERT_EQUAL_UINT(1U, length);
}

/* The key number is the logical sector number: 0, 1 and 0x1FFFFFFE are valid, 0x1FFFFFFF is the
 * number LevelX reserves (the all-ones 29-bit mask), and 0x20000000 and 0xFFFFFFFF do not fit the
 * 29 bits. A refused put leaves the store as it was. */
static void test_key_number_boundaries(void)
{
    uint8_t value[VALUE_BYTES];
    make_value(0x30U, value);

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(0U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(1U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(0x1FFFFFFEU, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          put_number(0x1FFFFFFFU, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          put_number(0x20000000U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          put_number(0xFFFFFFFFU, value, sizeof(value)));
    uint8_t output[VALUE_BYTES];
    size_t length = 0U;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          get_number(0x1FFFFFFFU, output, sizeof(output), &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, remove_number(0x20000000U));
    assert_value_of(0U, 0x30U);
    assert_value_of(1U, 0x30U);
    assert_value_of(0x1FFFFFFEU, 0x30U);
}

/* A value is 1 to 508 bytes: the sector is 512 bytes and the length takes 4. The longest value
 * reads back in full, with every byte. */
static void test_value_length_boundaries(void)
{
    uint8_t value[LEVELX_KV_MAX_VALUE_BYTES + 1U];
    uint8_t output[LEVELX_KV_MAX_VALUE_BYTES + 1U];
    size_t length = 0U;
    for (size_t index = 0U; index < sizeof(value); ++index) {
        value[index] = (uint8_t)(index * 7U);
    }

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, put_number(1U, value, 0U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(1U, value, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, get_number(1U, output, sizeof(output), &length));
    TEST_ASSERT_EQUAL_UINT(1U, length);
    TEST_ASSERT_EQUAL_HEX8(value[0], output[0]);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(2U, value, 507U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, get_number(2U, output, sizeof(output), &length));
    TEST_ASSERT_EQUAL_UINT(507U, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, output, 507U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(3U, value, 508U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, get_number(3U, output, sizeof(output), &length));
    TEST_ASSERT_EQUAL_UINT(508U, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, output, 508U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, put_number(4U, value, 509U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, get_number(4U, output, sizeof(output), &length));
}

static void test_values_survive_reopen_and_removed_keys_stay_absent(void)
{
    uint8_t first[VALUE_BYTES];
    uint8_t output[VALUE_BYTES];
    size_t length = 0U;
    make_value(0x40U, first);

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(10U, first, sizeof(first)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(11U, first, sizeof(first)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, remove_number(11U));
    const struct kv_store store = levelx_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    assert_value_of(10U, 0x40U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, get_number(11U, output, sizeof(output), &length));
}

/* A new adapter opens the image that an earlier adapter left on the device. */
static void test_mount_opens_the_image_of_an_earlier_adapter(void)
{
    uint8_t value[VALUE_BYTES];
    make_value(0x50U, value);

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(21U, value, sizeof(value)));
    levelx_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_OK, levelx_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_OK, levelx_kv_mount(test_adapter));
    assert_value_of(21U, 0x50U);
}

/* A mount that is cut before its first flash operation returns LIBRARY_ERROR, and a later mount of
 * the reopened device succeeds. */
static void test_mount_reports_library_error_when_the_first_read_is_cut(void)
{
    create_formatted_store();
    levelx_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_OK, levelx_kv_create(test_device, &test_adapter));
    arm_cut_before(1U);
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_LIBRARY_ERROR, levelx_kv_mount(test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_OK, levelx_kv_mount(test_adapter));
}

/* A power cut during the erase of the first sector makes the format fail with LIBRARY_ERROR. */
static void test_format_reports_library_error_when_an_erase_is_cut(void)
{
    const struct fsim_geometry geometry = comparison_geometry(1U);
    create_adapter_on(&geometry);
    arm_cut_before(1U);
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_LIBRARY_ERROR, levelx_kv_format(test_adapter));
}

/* A replacing put makes 9 flash operations: two reads and one write of the free-sector word of the
 * block, the write of the sector, the read of the old mapping word, and four writes of mapping
 * words (lx_nor_flash_sector_write: the old word without its superseded bit, the new word not yet
 * valid, the new word valid, the old word without its valid bit). A cut before the first leaves the
 * old value on reopen; a cut before the last one leaves both mappings valid, and the open obsoletes
 * the old one, so the new value is there. */
#define REPLACING_PUT_OPERATIONS 9U

static void test_a_cut_before_the_first_operation_of_a_put_keeps_the_old_value(void)
{
    uint8_t old_value[VALUE_BYTES];
    uint8_t new_value[VALUE_BYTES];
    make_value(0x60U, old_value);
    make_value(0x70U, new_value);

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(30U, old_value, sizeof(old_value)));
    arm_cut_before(1U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, put_number(30U, new_value, sizeof(new_value)));
    const struct kv_store store = levelx_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    assert_value_of(30U, 0x60U);
}

static void test_a_cut_before_the_last_operation_of_a_put_keeps_the_new_value(void)
{
    uint8_t old_value[VALUE_BYTES];
    uint8_t new_value[VALUE_BYTES];
    make_value(0x60U, old_value);
    make_value(0x70U, new_value);

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(30U, old_value, sizeof(old_value)));
    arm_cut_before(REPLACING_PUT_OPERATIONS);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, put_number(30U, new_value, sizeof(new_value)));
    const struct kv_store store = levelx_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    assert_value_of(30U, 0x70U);
}

/* A put of 9 operations that is not cut: the cut one operation past the end never fires. */
static void test_a_replacing_put_makes_nine_flash_operations(void)
{
    uint8_t value[VALUE_BYTES];
    make_value(0x61U, value);

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(30U, value, sizeof(value)));
    const uint64_t before = operation_count();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(30U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_UINT64(REPLACING_PUT_OPERATIONS, operation_count() - before);
}

/* Every call that runs on an interrupted device reports IO_ERROR, an absent key included: LevelX
 * treats a search that failed to read as a sector that is not there. After the reopen the put that
 * was cut left nothing. */
static void test_calls_on_an_interrupted_device_report_io_error(void)
{
    uint8_t value[VALUE_BYTES];
    uint8_t output[VALUE_BYTES];
    size_t length = 0U;
    make_value(0x62U, value);

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(40U, value, sizeof(value)));
    arm_cut_before(1U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, put_number(41U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, get_number(40U, output, sizeof(output), &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, get_number(41U, output, sizeof(output), &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, remove_number(40U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, remove_number(41U));
    const struct kv_store store = levelx_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, store.maintenance->collect(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    assert_value_of(40U, 0x62U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, get_number(41U, output, sizeof(output), &length));
}

/* A get or a remove of an absent key writes nothing: the flash image is the same after. LevelX's
 * own read of an unmapped sector maps a free sector to it, which the adapter avoids. */
static void test_a_get_or_remove_of_an_absent_key_leaves_the_flash_unchanged(void)
{
    static uint8_t before[COMPARISON_SECTOR_BYTES * COMPARISON_SECTOR_COUNT];
    static uint8_t after[COMPARISON_SECTOR_BYTES * COMPARISON_SECTOR_COUNT];
    uint8_t value[VALUE_BYTES];
    uint8_t output[VALUE_BYTES];
    size_t length = 0U;
    make_value(0x63U, value);

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(50U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(test_device, 0U, before, sizeof(before)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, get_number(51U, output, sizeof(output), &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, remove_number(51U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(test_device, 0U, after, sizeof(after)));
    TEST_ASSERT_EQUAL_MEMORY(before, after, sizeof(before));
}

/* The first put on a formatted flash writes the first physical sector of block 0, after the block's
 * header sector of 512 bytes. */
#define STORED_SECTOR_OFFSET_BYTES 512U

/* A mapped sector whose length word is 0 is not a value the adapter wrote: get reports IO_ERROR and
 * leaves the output unchanged. The test clears the length byte of a stored two-byte value. */
static void test_a_stored_length_of_zero_is_an_io_error(void)
{
    static uint8_t image[COMPARISON_SECTOR_BYTES * COMPARISON_SECTOR_COUNT];
    static const uint8_t value[] = {0xC3U, 0x3CU};
    static const uint8_t stored_prefix[] = {0x02U, 0x00U, 0x00U, 0x00U, 0xC3U, 0x3CU, 0xFFU, 0xFFU};
    static const uint8_t zero = 0x00U;
    uint8_t output[2] = {0xAAU, 0xBBU};
    size_t length = 7U;

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(60U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(test_device, 0U, image, sizeof(image)));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(stored_prefix, &image[STORED_SECTOR_OFFSET_BYTES],
                                 sizeof(stored_prefix));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_program(test_device, STORED_SECTOR_OFFSET_BYTES, &zero, 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, get_number(60U, output, sizeof(output), &length));
    TEST_ASSERT_EQUAL_UINT(7U, length);
    TEST_ASSERT_EQUAL_HEX8(0xAAU, output[0]);
    TEST_ASSERT_EQUAL_HEX8(0xBBU, output[1]);
}

/* The flash holds 112 logical sectors, one for each of 16 blocks of 7. The 113th key is refused
 * with NO_SPACE. A remove frees no space: the one obsolete sector sits in a block that still holds
 * six mapped sectors, and LevelX moves them only when enough free sectors lie outside the block
 * (lx_nor_flash_block_reclaim), so the put is refused again. The reopened store holds the other
 * keys. */
static void test_put_into_a_full_store_reports_no_space(void)
{
    uint8_t value[VALUE_BYTES];
    make_value(0x11U, value);

    create_formatted_store();
    for (uint32_t number = 0U; number < COMPARISON_LOGICAL_SECTORS; ++number) {
        TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(number, value, sizeof(value)));
    }
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NO_SPACE,
                          put_number(COMPARISON_LOGICAL_SECTORS, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, remove_number(0U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NO_SPACE,
                          put_number(COMPARISON_LOGICAL_SECTORS, value, sizeof(value)));
    const struct kv_store store = levelx_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    uint8_t output[VALUE_BYTES];
    size_t length = 0U;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, get_number(0U, output, sizeof(output), &length));
    assert_value_of(1U, 0x11U);
    assert_value_of(COMPARISON_LOGICAL_SECTORS - 1U, 0x11U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          get_number(COMPARISON_LOGICAL_SECTORS, output, sizeof(output), &length));
}

static uint64_t erase_count_of(size_t sector)
{
    uint64_t count = 0U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(test_device, sector, &count));
    return count;
}

/* The collection reclaims every block that holds an obsolete sector. After 16 puts of one key, the
 * puts 1 to 14 fill blocks 0 and 1 with obsolete sectors, block 2 holds the obsolete put 15 and the
 * live put 16, and the other blocks are free. Each sector has the erase count 1 from the format;
 * the collection erases blocks 0 and 1, then moves the live sector out of block 2 and erases it, so
 * the counts of sectors 0 to 2 are 2. The key keeps the value of the 16th put. */
static void test_collect_erases_the_blocks_that_hold_obsolete_sectors(void)
{
    uint8_t value[VALUE_BYTES];

    create_formatted_store();
    for (uint8_t put = 0U; put < 16U; ++put) {
        make_value(put, value);
        TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(70U, value, sizeof(value)));
    }
    const struct kv_store store = levelx_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.maintenance->collect(store.context));
    for (size_t sector = 0U; sector < COMPARISON_SECTOR_COUNT; ++sector) {
        TEST_ASSERT_EQUAL_UINT64(sector < 3U ? 2U : 1U, erase_count_of(sector));
    }
    assert_value_of(70U, 15U);
}

/* A collection of a store with no obsolete sector erases nothing. */
static void test_collect_of_a_store_without_obsolete_sectors_erases_nothing(void)
{
    uint8_t value[VALUE_BYTES];
    make_value(0x12U, value);

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(80U, value, sizeof(value)));
    const struct kv_store store = levelx_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.maintenance->collect(store.context));
    for (size_t sector = 0U; sector < COMPARISON_SECTOR_COUNT; ++sector) {
        TEST_ASSERT_EQUAL_UINT64(1U, erase_count_of(sector));
    }
    assert_value_of(80U, 0x12U);
}

/* The limits of the flash that the adapter accepts. Sizes 1532, 1536, 1537: a sector of three
 * logical sectors is the smallest, and a size that is not a multiple of 4 is refused. Counts 1
 * and 2. Units: 1, 2 and 4 divide the 4-byte word; 8 does not. */
static enum levelx_kv_status create_on(size_t sector_size, size_t sector_count, size_t read_unit,
                                       size_t program_unit)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = sector_size,
                                           .sector_count = sector_count,
                                           .read_unit_bytes = read_unit,
                                           .program_unit_bytes = program_unit};
    struct fsim_device *device = NULL;
    struct levelx_kv *adapter = NULL;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &device));
    const enum levelx_kv_status status = levelx_kv_create(device, &adapter);
    if (status == LEVELX_KV_STATUS_OK) {
        TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_OK, levelx_kv_format(adapter));
    } else {
        TEST_ASSERT_NULL(adapter);
    }
    levelx_kv_destroy(adapter);
    fsim_device_destroy(device);
    return status;
}

static void test_create_enforces_the_flash_limits(void)
{
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_INVALID_ARGUMENT, create_on(1532U, 2U, 1U, 1U));
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_OK, create_on(1536U, 2U, 1U, 1U));
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_INVALID_ARGUMENT, create_on(1537U, 2U, 1U, 1U));
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_INVALID_ARGUMENT, create_on(4096U, 1U, 1U, 1U));
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_OK, create_on(4096U, 2U, 1U, 1U));
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_OK, create_on(4096U, 2U, 2U, 2U));
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_OK, create_on(4096U, 2U, 4U, 4U));
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_INVALID_ARGUMENT, create_on(4096U, 2U, 8U, 4U));
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_INVALID_ARGUMENT, create_on(4096U, 2U, 1U, 8U));
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_INVALID_ARGUMENT, create_on(1536U, 2U, 3U, 3U));
}

/* A format erases the content of an earlier store. */
static void test_format_erases_the_content_of_an_earlier_store(void)
{
    uint8_t value[VALUE_BYTES];
    uint8_t output[VALUE_BYTES];
    size_t length = 0U;
    make_value(0x14U, value);

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(90U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_OK, levelx_kv_format(test_adapter));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, get_number(90U, output, sizeof(output), &length));
    TEST_ASSERT_EQUAL_UINT64(2U, erase_count_of(0U));
}

/* A refused create clears the adapter output, which held an adapter before. */
static void test_create_refuses_null_arguments(void)
{
    struct levelx_kv *adapter = NULL;
    const struct fsim_geometry geometry = comparison_geometry(1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_OK, levelx_kv_create(test_device, &adapter));
    struct levelx_kv *created = adapter;
    TEST_ASSERT_NOT_NULL(created);
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_INVALID_ARGUMENT, levelx_kv_create(NULL, &adapter));
    TEST_ASSERT_NULL(adapter);
    TEST_ASSERT_EQUAL_INT(LEVELX_KV_STATUS_INVALID_ARGUMENT, levelx_kv_create(test_device, NULL));
    levelx_kv_destroy(created);
}

/* The smallest flash holds two blocks of two logical sectors: four keys, then NO_SPACE. */
static void test_the_smallest_flash_holds_four_keys(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 1536U,
                                           .sector_count = 2U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    uint8_t value[VALUE_BYTES];
    make_value(0x13U, value);

    create_formatted_store_on(&geometry);
    for (uint32_t number = 0U; number < 4U; ++number) {
        TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, put_number(number, value, sizeof(value)));
    }
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NO_SPACE, put_number(4U, value, sizeof(value)));
    assert_value_of(3U, 0x13U);
}

#define SEEDED_KEY_COUNT 24U

/* Runs one seeded workload of `operation_total` operations on a fresh store of `geometry`, checked
 * against the reference model after every step. The workload meets a get and a delete of an absent
 * key, and the flash erases `expected_erases` times. Releases everything it created. */
static void run_seeded_workload(const struct fsim_geometry *geometry, uint64_t seed,
                                size_t operation_total, size_t expected_absent_gets,
                                size_t expected_absent_deletes, uint64_t expected_erases)
{
    size_t absent_gets = 0U;
    size_t absent_deletes = 0U;
    uint64_t erases = 0U;

    create_formatted_store_on(geometry);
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
    const struct kv_store store = levelx_kv_as_store(test_adapter);
    workload.store = &store;
    const bool completed = adapter_workload_run(&workload, test_operations, operation_total);
    TEST_ASSERT_TRUE(adapter_total_erase_count(test_device, geometry->sector_count, &erases));
    TEST_ASSERT_TRUE(completed);
    TEST_ASSERT_EQUAL_UINT64(expected_erases + geometry->sector_count, erases);

    ref_model_destroy(test_model);
    test_model = NULL;
    free(test_operations);
    test_operations = NULL;
    levelx_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Three seeds from a fixed list: 10,000 operations for the first, 3,000 for the others. Each put
 * maps one fresh physical sector; LevelX reclaims a block when 7 or fewer sectors are free, which
 * a flash of 16 blocks of 7 reaches after 105 puts, and then erases one block for every 7 further
 * puts. The generator gives 3,378, 1,013, 1,023 and 979 puts for the seeds 0x7A11CE, 0x20261018,
 * 0x20261019 and 0x20261020, so the erases of the workloads are ceil((puts - 105) / 7): 468, 130,
 * 132 and 125. The erase counts include the 16 erases of the format. The absent counts are those
 * of the generator that docs/record-schema.md describes. */
static void test_seeded_workloads_match_reference_and_erase_blocks(void)
{
    const struct fsim_geometry geometry = comparison_geometry(1U);
    run_seeded_workload(&geometry, UINT64_C(0x7A11CE), 10000U, 1667U, 1673U, 468U);
    run_seeded_workload(&geometry, UINT64_C(0x20261018), 3000U, 467U, 523U, 130U);
    run_seeded_workload(&geometry, UINT64_C(0x20261019), 3000U, 481U, 477U, 132U);
}

/* The same seeds on 4-byte program units: LevelX writes 32-bit words, so the allocation and the
 * erases are those of the byte-programmed flash. */
static void test_seeded_workloads_on_the_word_program_geometry(void)
{
    const struct fsim_geometry geometry = comparison_geometry(4U);
    run_seeded_workload(&geometry, UINT64_C(0x20261018), 3000U, 467U, 523U, 130U);
    run_seeded_workload(&geometry, UINT64_C(0x20261019), 3000U, 481U, 477U, 132U);
    run_seeded_workload(&geometry, UINT64_C(0x20261020), 3000U, 505U, 524U, 125U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_put_get_and_remove_round_trip);
    RUN_TEST(test_put_replaces_the_value_of_one_key_only);
    RUN_TEST(test_get_too_small_preserves_output);
    RUN_TEST(test_get_accepts_a_null_buffer_only_with_a_zero_capacity);
    RUN_TEST(test_store_calls_refuse_a_null_adapter);
    RUN_TEST(test_null_keys_values_and_the_missing_value_are_refused);
    RUN_TEST(test_key_length_boundaries);
    RUN_TEST(test_key_number_boundaries);
    RUN_TEST(test_value_length_boundaries);
    RUN_TEST(test_values_survive_reopen_and_removed_keys_stay_absent);
    RUN_TEST(test_mount_opens_the_image_of_an_earlier_adapter);
    RUN_TEST(test_mount_reports_library_error_when_the_first_read_is_cut);
    RUN_TEST(test_format_reports_library_error_when_an_erase_is_cut);
    RUN_TEST(test_a_replacing_put_makes_nine_flash_operations);
    RUN_TEST(test_a_cut_before_the_first_operation_of_a_put_keeps_the_old_value);
    RUN_TEST(test_a_cut_before_the_last_operation_of_a_put_keeps_the_new_value);
    RUN_TEST(test_calls_on_an_interrupted_device_report_io_error);
    RUN_TEST(test_a_get_or_remove_of_an_absent_key_leaves_the_flash_unchanged);
    RUN_TEST(test_a_stored_length_of_zero_is_an_io_error);
    RUN_TEST(test_put_into_a_full_store_reports_no_space);
    RUN_TEST(test_collect_erases_the_blocks_that_hold_obsolete_sectors);
    RUN_TEST(test_collect_of_a_store_without_obsolete_sectors_erases_nothing);
    RUN_TEST(test_create_enforces_the_flash_limits);
    RUN_TEST(test_format_erases_the_content_of_an_earlier_store);
    RUN_TEST(test_create_refuses_null_arguments);
    RUN_TEST(test_the_smallest_flash_holds_four_keys);
    RUN_TEST(test_seeded_workloads_match_reference_and_erase_blocks);
    RUN_TEST(test_seeded_workloads_on_the_word_program_geometry);
    return UNITY_END();
}
