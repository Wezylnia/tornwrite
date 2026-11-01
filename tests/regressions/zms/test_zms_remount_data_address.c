#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <unity.h>
#include <zms_kv/zms_kv.h>

/* The data write address that ZMS recovers when it mounts, and what a put does with it. A sector
 * switch closes the active sector, moves to the next one and copies the live entries of the sector
 * after it into the new active sector, newest first (zms_sector_close, zms_gc: zms.c:728-782,
 * 992-1147). A copied entry with data outside its ATE takes the first entry slot of the new sector
 * and its data the first bytes, and the gc-done ATE after them records the data write address in
 * its offset (zms.c:784-800, 1099-1118, 1130).
 *
 * The mount reads the close-ATE address of the open sector (zms.c:1198, 1235) and passes it to
 * zms_recover_last_ate (zms.c:1315), which steps back two ATEs before it reads the first slot
 * (zms.c:636). The two ATEs it skips are meant to be the empty and close ATEs, but the address is
 * already the close ATE, so the first entry slot is never read. The recovered data write address is
 * the end of the data of the last valid ATE that has data outside the ATE, among the slots that are
 * read (zms.c:643-658), and it is 0 when the first slot holds the only such ATE.
 *
 * The next put then writes its data at offset 0 (zms.c:579, 587-592) over the copied record. A NOR
 * program leaves old AND new (docs/fault-model.md, "Scope"), ZMS keeps no data CRC
 * (CONFIG_ZMS_DATA_CRC is off), so both keys read back the AND of the two values. No power cut
 * takes part: the sequence is calls of the library and a mount.
 *
 * The device is the comparison geometry, 16 sectors of 4096 bytes programmed one byte at a time.
 * The store starts in sector 0 with a gc-done ATE in its first slot (zms.c:1464-1466), and the call
 * number k of the collection activates sector k, so sector 15 is the active one after 15 calls and
 * the collected sector is sector 0. Sector 15 has never been used, so its cycle counter is 1: the
 * first erase gives the empty ATE the cycle 0 + 1 (zms.c:855-869). */

#define SECTOR_SIZE_BYTES       4096U
#define SECTOR_COUNT            16U
#define VALUE_BYTES             16U
#define SMALL_VALUE_BYTES       4U
#define ATE_BYTES               16U
#define KEY_BYTES               4U
#define LAST_SECTOR_START_BYTES ((size_t)(SECTOR_COUNT - 1U) * SECTOR_SIZE_BYTES)
#define COLLECTS_TO_LAST_SECTOR (SECTOR_COUNT - 1U)
/* Slot 0 is the first entry slot of a sector: the empty and close ATEs take the last two slots, so
 * it ends 3 ATEs before the sector end. */
#define RESERVED_SLOT_COUNT 3U
/* The small puts that switch the store from sector 0 into sector 15, counted from the layout:
 * - Sector 0 holds the gc-done ATE of the mount in slot 0 and the ATE of the 16-byte put in slot 1,
 *   whose data takes offset 0 to 15. A put that holds its data inside the ATE needs the slot and
 * one more ATE free (zms.c:1661-1668, 1688-1690), so the slots at offsets 4016 down to 32 take
 *   (4016 - 32) / 16 + 1 = 250 small puts.
 * - Each of the sectors 1 to 14 holds the gc-done ATE in slot 0 and takes the slots at offsets 4032
 *   down to 32, (4032 - 32) / 16 + 1 = 251 small puts: 14 * 251 = 3514.
 * - The put number 250 + 3514 + 1 closes sector 14, activates sector 15, and is stored there, after
 *   the copy of the 16-byte record of sector 0. */
#define SMALL_PUTS_TO_LAST_SECTOR 3765U

static struct fsim_device *test_device;
static struct zms_kv *test_adapter;

static const uint8_t key_one[] = {0x01U, 0x00U, 0x00U, 0x00U};
static const uint8_t key_two[] = {0x02U, 0x00U, 0x00U, 0x00U};
static const uint8_t key_three[] = {0x03U, 0x00U, 0x00U, 0x00U};
static const uint8_t value_a[VALUE_BYTES] = {0xA5U, 0xA5U, 0xA5U, 0xA5U, 0xA5U, 0xA5U,
                                             0xA5U, 0xA5U, 0xA5U, 0xA5U, 0xA5U, 0xA5U,
                                             0xA5U, 0xA5U, 0xA5U, 0xA5U};
static const uint8_t value_b[VALUE_BYTES] = {0x0FU, 0x0FU, 0x0FU, 0x0FU, 0x0FU, 0x0FU,
                                             0x0FU, 0x0FU, 0x0FU, 0x0FU, 0x0FU, 0x0FU,
                                             0x0FU, 0x0FU, 0x0FU, 0x0FU};
static const uint8_t value_c[VALUE_BYTES] = {0x3CU, 0x3CU, 0x3CU, 0x3CU, 0x3CU, 0x3CU,
                                             0x3CU, 0x3CU, 0x3CU, 0x3CU, 0x3CU, 0x3CU,
                                             0x3CU, 0x3CU, 0x3CU, 0x3CU};
/* 0xA5 AND 0x0F, which is what a program of value_b leaves over value_a. */
static const uint8_t value_a_and_b[VALUE_BYTES] = {0x05U, 0x05U, 0x05U, 0x05U, 0x05U, 0x05U,
                                                   0x05U, 0x05U, 0x05U, 0x05U, 0x05U, 0x05U,
                                                   0x05U, 0x05U, 0x05U, 0x05U};
static const uint8_t small_value[SMALL_VALUE_BYTES] = {0x11U, 0x22U, 0x33U, 0x44U};

/* The ATEs of sector 15 as zms.c writes them: CRC, cycle, length, id, then the data offset and the
 * data CRC, or the data bytes for a short entry. The gc-done ATE has the id 0xFFFFFFFF, length 0
 * and the data write address in its offset, with the data CRC left at 0xFF. The CRC literals are
 * checked against crc8_model below. */
static const uint8_t copy_of_key_one_at_0[ATE_BYTES] = {0x02U, 0x01U, 0x10U, 0x00U, 0x01U, 0x00U,
                                                        0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
                                                        0x00U, 0x00U, 0x00U, 0x00U};
static const uint8_t copy_of_key_one_at_16[ATE_BYTES] = {0x35U, 0x01U, 0x10U, 0x00U, 0x01U, 0x00U,
                                                         0x00U, 0x00U, 0x10U, 0x00U, 0x00U, 0x00U,
                                                         0x00U, 0x00U, 0x00U, 0x00U};
static const uint8_t copy_of_key_two_at_0[ATE_BYTES] = {0xE5U, 0x01U, 0x10U, 0x00U, 0x02U, 0x00U,
                                                        0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
                                                        0x00U, 0x00U, 0x00U, 0x00U};
static const uint8_t gc_done_at_16[ATE_BYTES] = {0x6AU, 0x01U, 0x00U, 0x00U, 0xFFU, 0xFFU,
                                                 0xFFU, 0xFFU, 0x10U, 0x00U, 0x00U, 0x00U,
                                                 0xFFU, 0xFFU, 0xFFU, 0xFFU};
static const uint8_t gc_done_at_32[ATE_BYTES] = {0x33U, 0x01U, 0x00U, 0x00U, 0xFFU, 0xFFU,
                                                 0xFFU, 0xFFU, 0x20U, 0x00U, 0x00U, 0x00U,
                                                 0xFFU, 0xFFU, 0xFFU, 0xFFU};
static const uint8_t small_put_of_key_two[ATE_BYTES] = {0xA7U, 0x01U, 0x04U, 0x00U, 0x02U, 0x00U,
                                                        0x00U, 0x00U, 0x11U, 0x22U, 0x33U, 0x44U,
                                                        0x00U, 0x00U, 0x00U, 0x00U};
static const uint8_t put_of_key_three_at_0[ATE_BYTES] = {0xB8U, 0x01U, 0x10U, 0x00U, 0x03U, 0x00U,
                                                         0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
                                                         0x00U, 0x00U, 0x00U, 0x00U};
static const uint8_t put_of_key_three_at_16[ATE_BYTES] = {0x8FU, 0x01U, 0x10U, 0x00U, 0x03U, 0x00U,
                                                          0x00U, 0x00U, 0x10U, 0x00U, 0x00U, 0x00U,
                                                          0x00U, 0x00U, 0x00U, 0x00U};
static const uint8_t put_of_key_three_at_32[ATE_BYTES] = {0xD6U, 0x01U, 0x10U, 0x00U, 0x03U, 0x00U,
                                                          0x00U, 0x00U, 0x20U, 0x00U, 0x00U, 0x00U,
                                                          0x00U, 0x00U, 0x00U, 0x00U};

void setUp(void)
{
    test_device = NULL;
    test_adapter = NULL;
}

void tearDown(void)
{
    zms_kv_destroy(test_adapter);
    fsim_device_destroy(test_device);
}

static struct kv_store create_formatted_store(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = SECTOR_SIZE_BYTES,
                                           .sector_count = SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_format(test_adapter));
    return zms_kv_as_store(test_adapter);
}

/* Drops the adapter and mounts the flash with a new one, as a restart does. */
static struct kv_store remount(void)
{
    zms_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_mount(test_adapter));
    return zms_kv_as_store(test_adapter);
}

static void put_value(const struct kv_store *store, const uint8_t *key, const uint8_t *value,
                      size_t value_length)
{
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store->put(store->context, key, KEY_BYTES, value, value_length));
}

static void collect_calls(const struct kv_store *store, uint32_t count)
{
    TEST_ASSERT_NOT_NULL(store->maintenance);
    for (uint32_t call = 0U; call < count; ++call) {
        TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store->maintenance->collect(store->context));
    }
}

static void expect_value(const struct kv_store *store, const uint8_t *key, const uint8_t *expected)
{
    uint8_t output[VALUE_BYTES] = {0U};
    size_t output_length = 0U;
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store->get(store->context, key, KEY_BYTES, output,
                                                   sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(VALUE_BYTES, output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, output, VALUE_BYTES);
}

/* Asserts the data bytes at `offset_bytes` of sector 15. */
static void expect_data_at(size_t offset_bytes, const uint8_t *expected)
{
    uint8_t flash_bytes[VALUE_BYTES] = {0U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, LAST_SECTOR_START_BYTES + offset_bytes,
                                    flash_bytes, sizeof(flash_bytes)));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, flash_bytes, VALUE_BYTES);
}

/* CRC-8 with polynomial 0x07 and initial value 0xFF, most significant bit first, over the 15 ATE
 * bytes after the CRC, as crc8_ccitt computes it in zms_ate_crc8_update (zms.c:408-416). */
static uint8_t crc8_model(const uint8_t *bytes, size_t length)
{
    uint8_t crc = 0xFFU;
    for (size_t index = 0U; index < length; ++index) {
        crc ^= bytes[index];
        for (unsigned int bit = 0U; bit < 8U; ++bit) {
            crc = (uint8_t)((crc & 0x80U) != 0U ? (uint8_t)(crc << 1U) ^ 0x07U
                                                : (uint8_t)(crc << 1U));
        }
    }
    return crc;
}

/* Asserts the ATE in entry slot `slot` of sector 15, whole, and that its CRC byte is the CRC of
 * the other 15. */
static void expect_ate_in_slot(size_t slot, const uint8_t *expected)
{
    uint8_t flash_bytes[ATE_BYTES] = {0U};
    const size_t address =
        LAST_SECTOR_START_BYTES + SECTOR_SIZE_BYTES - ((RESERVED_SLOT_COUNT + slot) * ATE_BYTES);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, address, flash_bytes, sizeof(flash_bytes)));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, flash_bytes, ATE_BYTES);
    TEST_ASSERT_EQUAL_HEX8(expected[0], crc8_model(&expected[1], ATE_BYTES - 1U));
}

/* Key one holds a 16-byte value in sector 0. After 15 collections its entry is the only one that
 * the collection of sector 0 copies: slot 0 of sector 15 holds the copy with the data offset 0, and
 * slot 1 the gc-done ATE with the data write address 16. The mount reads from slot 1, so it
 * recovers the data write address 0, and the put of key three programs its data over the copy: both
 * keys read back 0xA5 AND 0x0F. The put's ATE names offset 0. */
static void test_remount_after_a_collect_that_copied_one_record_puts_the_next_value_over_it(void)
{
    struct kv_store store = create_formatted_store();
    put_value(&store, key_one, value_a, sizeof(value_a));
    collect_calls(&store, COLLECTS_TO_LAST_SECTOR);
    expect_data_at(0U, value_a);
    expect_ate_in_slot(0U, copy_of_key_one_at_0);
    expect_ate_in_slot(1U, gc_done_at_16);

    store = remount();
    expect_value(&store, key_one, value_a);
    put_value(&store, key_three, value_b, sizeof(value_b));
    expect_ate_in_slot(2U, put_of_key_three_at_0);
    expect_data_at(0U, value_a_and_b);
    expect_value(&store, key_one, value_a_and_b);
    expect_value(&store, key_three, value_a_and_b);
}

/* The same state without the mount: the data write address 16 that the sector switch left in RAM
 * places the put's data after the copy and its ATE names offset 16. */
static void test_put_without_a_remount_after_the_same_collections_stores_after_the_copy(void)
{
    const struct kv_store store = create_formatted_store();
    put_value(&store, key_one, value_a, sizeof(value_a));
    collect_calls(&store, COLLECTS_TO_LAST_SECTOR);
    expect_ate_in_slot(1U, gc_done_at_16);

    put_value(&store, key_three, value_b, sizeof(value_b));
    expect_ate_in_slot(2U, put_of_key_three_at_16);
    expect_data_at(0U, value_a);
    expect_data_at(VALUE_BYTES, value_b);
    expect_value(&store, key_one, value_a);
    expect_value(&store, key_three, value_b);
}

/* Keys one and two hold 16-byte values in sector 0, key two written last. The collection copies
 * the newest entry first: slot 0 holds key two with offset 0, slot 1 key one with offset 16, slot 2
 * the gc-done ATE with the data write address 32. The mount reads slot 1, whose data ends at 32, so
 * the put of key three is stored at offset 32 and every key reads back its own value. */
static void test_remount_after_a_collect_that_copied_two_records_stores_after_both(void)
{
    struct kv_store store = create_formatted_store();
    put_value(&store, key_one, value_a, sizeof(value_a));
    put_value(&store, key_two, value_c, sizeof(value_c));
    collect_calls(&store, COLLECTS_TO_LAST_SECTOR);
    expect_ate_in_slot(0U, copy_of_key_two_at_0);
    expect_ate_in_slot(1U, copy_of_key_one_at_16);
    expect_ate_in_slot(2U, gc_done_at_32);

    store = remount();
    put_value(&store, key_three, value_b, sizeof(value_b));
    expect_ate_in_slot(3U, put_of_key_three_at_32);
    expect_data_at(0U, value_c);
    expect_data_at(VALUE_BYTES, value_a);
    expect_data_at((size_t)2U * VALUE_BYTES, value_b);
    expect_value(&store, key_one, value_a);
    expect_value(&store, key_two, value_c);
    expect_value(&store, key_three, value_b);
}

/* Puts alone reach the same state: 3765 puts of the short key two, which holds its 4 data bytes in
 * the ATE, switch the store into sector 15 and copy key one's record into its slot 0. The put that
 * made the switch is stored in slot 2, after the gc-done ATE, and has no data outside its ATE, so
 * the mount recovers the data write address 0 and the put of key three goes over the copy. */
static void test_remount_after_a_sector_switch_by_puts_puts_the_next_value_over_the_copy(void)
{
    struct kv_store store = create_formatted_store();
    put_value(&store, key_one, value_a, sizeof(value_a));
    for (uint32_t put = 0U; put < SMALL_PUTS_TO_LAST_SECTOR; ++put) {
        put_value(&store, key_two, small_value, sizeof(small_value));
    }
    expect_data_at(0U, value_a);
    expect_ate_in_slot(0U, copy_of_key_one_at_0);
    expect_ate_in_slot(1U, gc_done_at_16);
    expect_ate_in_slot(2U, small_put_of_key_two);

    store = remount();
    put_value(&store, key_three, value_b, sizeof(value_b));
    expect_ate_in_slot(3U, put_of_key_three_at_0);
    expect_data_at(0U, value_a_and_b);
    expect_value(&store, key_one, value_a_and_b);
    expect_value(&store, key_three, value_a_and_b);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_remount_after_a_collect_that_copied_one_record_puts_the_next_value_over_it);
    RUN_TEST(test_put_without_a_remount_after_the_same_collections_stores_after_the_copy);
    RUN_TEST(test_remount_after_a_collect_that_copied_two_records_stores_after_both);
    RUN_TEST(test_remount_after_a_sector_switch_by_puts_puts_the_next_value_over_the_copy);
    return UNITY_END();
}
