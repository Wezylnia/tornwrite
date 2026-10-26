#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <unity.h>
#include <workload/workload.h>
#include <zms_kv/zms_kv.h>

/* The flash state that the two recorded ZMS cuts leave, and what the store does on it. Each test
 * runs the scan's update through the adapter on the scan's layout, with the scan's keys and values
 * for seed 0x20261018, cuts it as the shortest recorded sequence does, and reads the bytes that
 * show the cause. The operation indexes follow from zms.c as tests/adapters/zms/test_zms_scan.c
 * derives them: the format and mount make 439 operations, each put of a 16-byte value two programs
 * (its data, then its ATE), so the update of the plain case is operations 442 and 443, and after
 * 125 filler puts it starts at operation 692. */

static const struct fsim_geometry layout = {.sector_size_bytes = 4096U,
                                            .sector_count = 16U,
                                            .read_unit_bytes = 1U,
                                            .program_unit_bytes = 1U};

/* The workload key 0x20261018 and its probe key 0x20261019, little-endian, and their values:
 * "WLV1", the key id, the generation, and the bitwise inverse of the key id XOR the generation. */
static const uint8_t workload_key[] = {0x18U, 0x10U, 0x26U, 0x20U};
static const uint8_t probe_key[] = {0x19U, 0x10U, 0x26U, 0x20U};
static const uint8_t old_value[] = {0x57U, 0x4CU, 0x56U, 0x31U, 0x18U, 0x10U, 0x26U, 0x20U,
                                    0x01U, 0x00U, 0x00U, 0x00U, 0xE6U, 0xEFU, 0xD9U, 0xDFU};
static const uint8_t new_value[] = {0x57U, 0x4CU, 0x56U, 0x31U, 0x18U, 0x10U, 0x26U, 0x20U,
                                    0x02U, 0x00U, 0x00U, 0x00U, 0xE5U, 0xEFU, 0xD9U, 0xDFU};
static const uint8_t probe_value[] = {0x57U, 0x4CU, 0x56U, 0x31U, 0x19U, 0x10U, 0x26U, 0x20U,
                                      0x01U, 0x00U, 0x00U, 0x00U, 0xE7U, 0xEFU, 0xD9U, 0xDFU};

#define VALUE_BYTES     16U
#define ATE_BYTES       16U
#define FILLER_KEY_ID   0x2026101AU
#define FILLER_PUTS     125U
#define ERASED_BYTE     0xFFU
#define CRC8_POLYNOMIAL 0x07U
#define CRC8_INITIAL    0xFFU

static struct fsim_device *device;
static struct zms_kv *adapter;

void setUp(void)
{
    device = NULL;
    adapter = NULL;
}

void tearDown(void)
{
    zms_kv_destroy(adapter);
    fsim_device_destroy(device);
}

/* Formats a store on a fresh device and puts the old value of the workload key. */
static struct kv_store create_store_with_old_value(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&layout, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_create(device, &adapter));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_format(adapter));
    const struct kv_store store = zms_kv_as_store(adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, workload_key, sizeof(workload_key),
                                                  old_value, sizeof(old_value)));
    return store;
}

/* Asserts that the flash has made `count` operations. */
static void expect_operation_count(uint64_t count)
{
    struct fsim_stats stats = {0U, 0U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_UINT64(count, stats.operation_count);
}

/* Cuts the update's put at `operation_index` in the phase that `phase` chooses (0 before the
 * operation, 1 after it), then drops the adapter, reopens the flash and mounts a new adapter. */
static struct kv_store cut_update_and_remount(const struct kv_store *store,
                                              uint64_t operation_index, uint32_t phase)
{
    struct choice_driver *choices = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(&phase, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_clean_cut(device, operation_index, choices));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store->put(store->context, workload_key, sizeof(workload_key), new_value,
                                     sizeof(new_value)));
    zms_kv_destroy(adapter);
    adapter = NULL;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_create(device, &adapter));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_mount(adapter));
    return zms_kv_as_store(adapter);
}

/* Asserts that the workload key holds the old value: the cut update is not visible. */
static void expect_old_value(const struct kv_store *store)
{
    uint8_t output[VALUE_BYTES] = {0U};
    size_t output_length = 0U;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store->get(store->context, workload_key, sizeof(workload_key), output,
                                     sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(old_value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(old_value, output, sizeof(old_value));
}

/* Reads `length_bytes` of the flash from `address_bytes` into `output`. */
static void read_flash(size_t address_bytes, uint8_t *output, size_t length_bytes)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, address_bytes, output, length_bytes));
}

/* CRC-8 with polynomial 0x07 and initial value 0xFF, most significant bit first, as crc8_ccitt
 * computes it over the 15 ATE bytes after the CRC (zms_ate_crc8_update, zms.c:408-416). */
static uint8_t crc8_model(const uint8_t *bytes, size_t length)
{
    uint8_t crc = CRC8_INITIAL;
    for (size_t index = 0U; index < length; ++index) {
        crc ^= bytes[index];
        for (unsigned int bit = 0U; bit < 8U; ++bit) {
            crc = (uint8_t)((crc & 0x80U) != 0U ? (uint8_t)(crc << 1U) ^ CRC8_POLYNOMIAL
                                                : (uint8_t)(crc << 1U));
        }
    }
    return crc;
}

/* The cut before the update's ATE (operation 443, choice 0, the shortest recorded sequence) leaves
 * the update's data at offset 16 and the ATE slot at 4016 erased. The mount sets the data write
 * address from the old value's ATE to offset 16 (zms_recover_last_ate, zms.c:651-653) and checks
 * only the ATE slot (zms.c:1341-1354). The probe put programs its data at offset 16 over the
 * update's data; a NOR program leaves old AND new (docs/fault-model.md, "Scope"), so offset 16
 * holds byte 8 0x02 AND 0x01 = 0x00 and byte 12 0xE5 AND 0xE7 = 0xE5. The get returns those bytes,
 * not the probe value, since ZMS keeps no data CRC (CONFIG_ZMS_DATA_CRC is off). */
static void test_cut_before_the_update_ate_leaves_its_data_under_the_next_put(void)
{
    static const uint8_t erased_ate[ATE_BYTES] = {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
                                                  0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
                                                  0xFFU, 0xFFU, 0xFFU, 0xFFU};
    static const uint8_t probe_over_update[VALUE_BYTES] = {0x57U, 0x4CU, 0x56U, 0x31U, 0x18U, 0x10U,
                                                           0x26U, 0x20U, 0x00U, 0x00U, 0x00U, 0x00U,
                                                           0xE5U, 0xEFU, 0xD9U, 0xDFU};
    uint8_t flash_bytes[VALUE_BYTES] = {0U};
    uint8_t output[VALUE_BYTES] = {0U};
    size_t output_length = 0U;
    const struct kv_store store = create_store_with_old_value();
    expect_operation_count(441U);

    const struct kv_store recovered = cut_update_and_remount(&store, 443U, 0U);
    read_flash(16U, flash_bytes, sizeof(flash_bytes));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(new_value, flash_bytes, sizeof(new_value));
    read_flash(4016U, flash_bytes, sizeof(flash_bytes));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(erased_ate, flash_bytes, sizeof(erased_ate));
    expect_old_value(&recovered);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          recovered.put(recovered.context, probe_key, sizeof(probe_key),
                                        probe_value, sizeof(probe_value)));
    read_flash(16U, flash_bytes, sizeof(flash_bytes));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(probe_over_update, flash_bytes, sizeof(probe_over_update));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          recovered.get(recovered.context, probe_key, sizeof(probe_key), output,
                                        sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(probe_over_update), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(probe_over_update, output, sizeof(probe_over_update));
}

/* Puts generations 1 to 125 of the filler key 0x2026101A, as the preload of the scan does. */
static void put_filler_values(const struct kv_store *store)
{
    uint8_t filler_key[WL_KEY_BYTES];
    uint8_t filler_value[WL_VALUE_BYTES];
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(FILLER_KEY_ID, filler_key));
    for (uint32_t generation = 1U; generation <= FILLER_PUTS; ++generation) {
        TEST_ASSERT_EQUAL_INT(WL_STATUS_OK,
                              wl_encode_value(FILLER_KEY_ID, generation, filler_value));
        TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                              store->put(store->context, filler_key, sizeof(filler_key),
                                         filler_value, sizeof(filler_value)));
    }
}

/* The cut after the close ATE of sector 0 (operation 693, choice 1, the shortest recorded sequence)
 * leaves sector 0 closed and the empty ATE of sector 1, at 8176, erased.
 * - The close ATE at 4064 (zms_sector_close, zms.c:735-766): CRC, the cycle 1 of sector 0, length
 *   0, the id 0xFFFFFFFF, the offset 2032 of the last ATE (0x7F0, taken before the garbage ATE is
 *   written at 2016), and four bytes left at 0xFF.
 * - The mount takes sector 1 as the open sector after the closed one (zms.c:1235-1249), and its
 *   cycle from the erased empty ATE, 0xFF (zms.c:1244).
 * - The probe's ATE at 8128 carries that cycle (zms.c:572): CRC, 0xFF, length 16, the id
 *   0x20261019, the data offset 0 in sector 1 and a zero data CRC.
 * - A lookup checks the ATE against the cycle of zms_get_sector_cycle, which finds no valid empty
 *   ATE and gives 0 (zms.c:469-481, 901-907, 974), so the probe is not found. */
static void test_cut_after_the_close_ate_leaves_entries_that_are_never_found(void)
{
    static const uint8_t close_ate[ATE_BYTES] = {0x74U, 0x01U, 0x00U, 0x00U, 0xFFU, 0xFFU,
                                                 0xFFU, 0xFFU, 0xF0U, 0x07U, 0x00U, 0x00U,
                                                 0xFFU, 0xFFU, 0xFFU, 0xFFU};
    static const uint8_t probe_ate[ATE_BYTES] = {0xA4U, 0xFFU, 0x10U, 0x00U, 0x19U, 0x10U,
                                                 0x26U, 0x20U, 0x00U, 0x00U, 0x00U, 0x00U,
                                                 0x00U, 0x00U, 0x00U, 0x00U};
    uint8_t flash_bytes[ATE_BYTES] = {0U};
    uint8_t output[VALUE_BYTES] = {0U};
    size_t output_length = 0U;
    const struct kv_store store = create_store_with_old_value();
    put_filler_values(&store);
    expect_operation_count(691U);

    const struct kv_store recovered = cut_update_and_remount(&store, 693U, 1U);
    read_flash(4064U, flash_bytes, sizeof(flash_bytes));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(close_ate, flash_bytes, sizeof(close_ate));
    TEST_ASSERT_EQUAL_HEX8(close_ate[0], crc8_model(&close_ate[1], ATE_BYTES - 1U));
    read_flash(8176U, flash_bytes, sizeof(flash_bytes));
    TEST_ASSERT_EACH_EQUAL_HEX8(ERASED_BYTE, flash_bytes, sizeof(flash_bytes));
    expect_old_value(&recovered);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          recovered.put(recovered.context, probe_key, sizeof(probe_key),
                                        probe_value, sizeof(probe_value)));
    read_flash(8128U, flash_bytes, sizeof(flash_bytes));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(probe_ate, flash_bytes, sizeof(probe_ate));
    TEST_ASSERT_EQUAL_HEX8(probe_ate[0], crc8_model(&probe_ate[1], ATE_BYTES - 1U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          recovered.get(recovered.context, probe_key, sizeof(probe_key), output,
                                        sizeof(output), &output_length));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cut_before_the_update_ate_leaves_its_data_under_the_next_put);
    RUN_TEST(test_cut_after_the_close_ate_leaves_entries_that_are_never_found);
    return UNITY_END();
}
