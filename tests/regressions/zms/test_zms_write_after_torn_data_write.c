#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <kvapi/kvapi.h>
#include <unity.h>
#include <zms_kv/zms_kv.h>

/* A ZMS data write torn by a power cut, and the put that follows the restart.
 *
 * ZMS writes a value's data before its ATE (zms_write, zms_flash_data_wrt in zms.c). A cut that
 * tears the data program leaves the first program units programmed and no ATE. After the restart,
 * zms_recover_last_ate sets the data write address to the end of the last valid ATE's data
 * (zms.c:626-661), which is the first torn byte, and zms_init adopts it (zms.c:1315-1324). The
 * check that follows examines only the ATE slots (zms.c:1331-1340), so the data area from the write
 * address on is not checked for erased bytes.
 *
 * The next put programs its data at that address. The generic NOR program stores the AND of the
 * stored bytes and the requested bytes (fsim_generic_nor_program, harness/flashsim/src/device.c)
 * and reports success. The put therefore returns OK, and its value reads back with the torn bytes
 * ANDed in.
 *
 * The cut is recorded as the first choice of the torn program, which selects how many of the
 * program units complete (harness/flashsim/src/access_program.c). The second put's data is 64
 * bytes, so the choice is bounded by 64 and answers TORN_PREFIX_UNITS. The interrupted unit and the
 * units after it draw nothing further: the choice driver answers 0, which leaves each bit of the
 * interrupted unit unchanged. The device is the generic NOR profile with 16 sectors of 4096 bytes
 * and one-byte read and program units, as in the other ZMS regressions. */

#define SECTOR_SIZE_BYTES 4096U
#define SECTOR_COUNT      16U
#define KEY_BYTES         4U
#define VALUE_BYTES       64U
#define TORN_PREFIX_UNITS 16U
/* The data program of the second put, found by the dry run. Operation 442 is the first program of
 * the full value length after the first put: the observer counts 441 operations before it, which
 * are the format of the store and the first put, from the device's creation. The first put's data
 * takes bytes 0 to 63 of sector 0, so the second put's data starts at address 64. */
#define TORN_PROGRAM_OPERATION 442U
#define TORN_DATA_ADDRESS      64U

static const uint8_t key_a[KEY_BYTES] = {0x01U, 0x00U, 0x00U, 0x00U};
static const uint8_t key_b[KEY_BYTES] = {0x02U, 0x00U, 0x00U, 0x00U};
static const uint8_t key_c[KEY_BYTES] = {0x03U, 0x00U, 0x00U, 0x00U};

static struct fsim_device *test_device;
static struct zms_kv *test_adapter;
static struct choice_driver *test_choices;
static uint64_t data_program_index;
static uint64_t data_program_address;
static bool recording_data_program;

void setUp(void)
{
    test_device = NULL;
    test_adapter = NULL;
    test_choices = NULL;
    data_program_index = 0U;
    data_program_address = 0U;
    recording_data_program = false;
}

void tearDown(void)
{
    zms_kv_destroy(test_adapter);
    fsim_device_destroy(test_device);
    choice_driver_destroy(test_choices);
}

static void create_device(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = SECTOR_SIZE_BYTES,
                                           .sector_count = SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
}

/* Records the first program of a full data write (VALUE_BYTES long) after recording starts. */
static void record_data_program(void *context, uint64_t operation_index,
                                enum fsim_trace_operation operation, uint64_t address_bytes,
                                uint64_t length_bytes)
{
    (void)context;
    if (recording_data_program && operation == FSIM_TRACE_OPERATION_PROGRAM &&
        length_bytes == VALUE_BYTES) {
        data_program_index = operation_index;
        data_program_address = address_bytes;
        recording_data_program = false;
    }
}

static void fill(uint8_t *bytes, size_t length, uint8_t value)
{
    memset(bytes, (int)value, length);
}

/* Formats a store, puts value A under key A, and starts the second put with the data program torn
 * after TORN_PREFIX_UNITS units. The second put returns IO_ERROR, and the device is reopened. */
static struct kv_store store_after_the_torn_put(void)
{
    static const uint32_t prefix[] = {TORN_PREFIX_UNITS};
    uint8_t value_a[VALUE_BYTES];
    uint8_t value_b[VALUE_BYTES];

    fill(value_a, sizeof(value_a), 0xA5U);
    fill(value_b, sizeof(value_b), 0x00U);
    create_device();
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(prefix, 1U, &test_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(test_device, test_choices));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_format(test_adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              test_device, TORN_PROGRAM_OPERATION, test_choices));
    const struct kv_store store = zms_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key_a, KEY_BYTES, value_a, sizeof(value_a)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.put(store.context, key_b, KEY_BYTES, value_b, sizeof(value_b)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    return store;
}

/* The dry run: the data program of the second put has the operation index and the address that the
 * torn program is armed with. The device is not torn in this run. */
static void test_the_second_put_data_program_has_the_recorded_index_and_address(void)
{
    uint8_t value_a[VALUE_BYTES];
    uint8_t value_b[VALUE_BYTES];

    fill(value_a, sizeof(value_a), 0xA5U);
    fill(value_b, sizeof(value_b), 0x00U);
    create_device();
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_format(test_adapter));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_set_operation_observer(test_device, record_data_program, NULL));
    const struct kv_store store = zms_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key_a, KEY_BYTES, value_a, sizeof(value_a)));
    recording_data_program = true;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key_b, KEY_BYTES, value_b, sizeof(value_b)));
    TEST_ASSERT_EQUAL_UINT64(TORN_PROGRAM_OPERATION, data_program_index);
    TEST_ASSERT_EQUAL_UINT64(TORN_DATA_ADDRESS, data_program_address);
}

/* The torn data write leaves the first TORN_PREFIX_UNITS bytes programmed to 0x00, the interrupted
 * unit and the rest erased, and no entry for key B: the get of key B reports the key absent. */
static void test_torn_data_write_leaves_the_prefix_programmed_and_no_entry(void)
{
    uint8_t expected_torn[VALUE_BYTES];
    uint8_t bytes[VALUE_BYTES];
    uint8_t output[VALUE_BYTES];
    size_t output_length = 0U;
    const struct kv_store store = store_after_the_torn_put();

    fill(expected_torn, sizeof(expected_torn), 0xFFU);
    fill(expected_torn, TORN_PREFIX_UNITS, 0x00U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, TORN_DATA_ADDRESS, bytes, sizeof(bytes)));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected_torn, bytes, sizeof(bytes));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key_b, KEY_BYTES, output,
                                                         sizeof(output), &output_length));
}

/* A put after the restart is acknowledged, and its get returns the torn bytes ANDed with its value:
 * 0x00 where the torn prefix is programmed and 0x5A (the value 0x5A ANDed with 0xFF) elsewhere. */
static void test_put_after_a_torn_data_write_reads_back_the_torn_bytes(void)
{
    uint8_t value_c[VALUE_BYTES];
    uint8_t expected_read[VALUE_BYTES];
    uint8_t output[VALUE_BYTES] = {0U};
    size_t output_length = 0U;
    const struct kv_store store = store_after_the_torn_put();

    fill(value_c, sizeof(value_c), 0x5AU);
    fill(expected_read, sizeof(expected_read), 0x5AU);
    fill(expected_read, TORN_PREFIX_UNITS, 0x00U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key_c, KEY_BYTES, value_c, sizeof(value_c)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key_c, KEY_BYTES, output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(VALUE_BYTES, output_length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected_read, output, sizeof(output));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_second_put_data_program_has_the_recorded_index_and_address);
    RUN_TEST(test_torn_data_write_leaves_the_prefix_programmed_and_no_entry);
    RUN_TEST(test_put_after_a_torn_data_write_reads_back_the_torn_bytes);
    return UNITY_END();
}
