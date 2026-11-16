#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <unity.h>
#include <zms_kv/zms_kv.h>

/* A torn close ATE that ZMS accepts, and the get that it makes fail for every key.
 *
 * When a put does not fit in the active sector, ZMS closes the sector by programming a close ATE
 * into the second to last slot of the sector (zms_sector_close, zms.c:728). The close ATE has the
 * 16 bytes: the CRC byte, the cycle byte, the length 0 (2 bytes), the id 0xFFFFFFFF (4 bytes), the
 * offset of the last ATE of the sector (bytes 8 to 11) and four bytes left at 0xFF. A torn
 * program of a NOR flash leaves the bytes before the interrupted one programmed, the interrupted
 * byte with some bits programmed and some erased, and the bytes after it erased
 * (docs/fault-model.md, "Torn program"). The CRC byte is the first byte, so it holds the CRC-8 of
 * the complete ATE, and zms_close_ate_valid accepts the entry when that byte equals the CRC-8 of
 * the 15 bytes that are read, the cycle byte is the sector's, the length is 0, the id is 0xFFFFFFFF
 * and the distance from the sector end to the offset is a multiple of 16 (zms.c:493-497).
 *
 * Sector 0 of a formatted store holds the gc-done ATE in the slot at offset 4048 and takes its
 * entries from offset 4032 down, while the data of the puts take the offsets from 0 up. A put of a
 * 16-byte value takes 16 bytes of data and one slot, so the put number k has its ATE at offset
 * 4032 - 16 * (k - 1), and the put number 126 has it at 2032 (0x7F0). The put number 127 does not
 * fit, and closes the sector with the close ATE
 *     74 01 00 00 FF FF FF FF F0 07 00 00 FF FF FF FF
 * at offset 4064, whose CRC byte 0x74 is the CRC-8 of the 15 bytes after it.
 *
 * The program of that ATE is torn after 9 bytes: bytes 0 to 8 are programmed, byte 9 is
 * interrupted, which has intended 0x07, and bytes 10 to 15 stay erased. Byte 9 reads one of the 32
 * values that keep the three low bits at 1 and leave the other five bits programmed or erased. For
 * one of them, 0x57, the CRC-8 of the bytes that are read is 0x74 again, so the entry reads
 *     74 01 00 00 FF FF FF FF F0 57 FF FF FF FF FF FF
 * and the mount accepts it, because the low byte 0xF0 of the offset keeps the distance a multiple
 * of 16. Its offset is 0xFFFF57F0.
 *
 * ZMS uses that offset without comparing it with the sector size. A walk over the entries goes
 * back from the active sector, and when it leaves a sector it reads the close ATE of the sector
 * before it and adds the offset of that ATE to the sector start as the address of the previous ATE
 * (zms_compute_prev_addr, zms.c:664-699). The next read is at the sector start plus 0xFFFF57F0,
 * the adapter's flash driver refuses a read off the device with -EINVAL, zms_read returns that
 * status, and the adapter's get returns IO_ERROR (zms_kv.c:113-118). Every get walks over the
 * entries of the sector that follows sector 0, which holds none, and then into sector 0, so every
 * key fails, the keys that the store holds and a key that it does not hold. */

#define SECTOR_SIZE_BYTES  4096U
#define SECTOR_COUNT       16U
#define KEY_BYTES          4U
#define VALUE_BYTES        16U
#define ATE_BYTES          16U
#define CRC8_POLYNOMIAL    0x07U
#define CRC8_INITIAL_VALUE 0xFFU
#define ERASED_BYTE        0xFFU
/* The second to last slot of sector 0: the empty ATE takes the last one. */
#define CLOSE_ENTRY_ADDRESS (SECTOR_SIZE_BYTES - (2U * ATE_BYTES))
#define TORN_BYTE_INDEX     9U
/* The puts that fill sector 0 to its last slot, and the put that closes it. */
#define FILLING_PUT_COUNT 126U
#define CLOSING_PUT_COUNT (FILLING_PUT_COUNT + 1U)
/* The value of the first put, which is the key that no later put changes. */
#define FIRST_KEY_FILL 0xA5U

static const uint8_t key_first[KEY_BYTES] = {0x24U, 0x00U, 0x00U, 0x00U};
static const uint8_t key_repeated[KEY_BYTES] = {0x23U, 0x00U, 0x00U, 0x00U};
static const uint8_t key_never_written[KEY_BYTES] = {0x63U, 0x00U, 0x00U, 0x00U};

/* The close ATE that the put number 127 programs, and the torn ATE with byte 9 at 0x57. */
static const uint8_t close_entry[ATE_BYTES] = {0x74U, 0x01U, 0x00U, 0x00U, 0xFFU, 0xFFU,
                                               0xFFU, 0xFFU, 0xF0U, 0x07U, 0x00U, 0x00U,
                                               0xFFU, 0xFFU, 0xFFU, 0xFFU};
static const uint8_t torn_close_entry_with_matching_crc[ATE_BYTES] = {
    0x74U, 0x01U, 0x00U, 0x00U, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
    0xF0U, 0x57U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};

static struct fsim_device *test_device;
static struct zms_kv *test_adapter;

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

/* CRC-8 with polynomial 0x07 and initial value 0xFF, most significant bit first, as crc8_ccitt
 * computes it in zms_ate_crc8_update (zms.c:408-416). */
static uint8_t crc8_model(const uint8_t *bytes, size_t length)
{
    uint8_t crc = CRC8_INITIAL_VALUE;
    for (size_t index = 0U; index < length; ++index) {
        crc ^= bytes[index];
        for (unsigned int bit = 0U; bit < 8U; ++bit) {
            crc = (uint8_t)((crc & 0x80U) != 0U ? (uint8_t)(crc << 1U) ^ CRC8_POLYNOMIAL
                                                : (uint8_t)(crc << 1U));
        }
    }
    return crc;
}

static uint8_t crc_of_entry_bytes(const uint8_t *entry)
{
    return crc8_model(&entry[1], ATE_BYTES - 1U);
}

/* Creates a formatted store on a device of its own and releases the store of an earlier call. */
static struct kv_store create_formatted_store(void)
{
    zms_kv_destroy(test_adapter);
    fsim_device_destroy(test_device);
    test_adapter = NULL;
    test_device = NULL;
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

/* Drops the adapter and mounts the flash with another one, as a restart does. */
static struct kv_store remount(void)
{
    zms_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_mount(test_adapter));
    return zms_kv_as_store(test_adapter);
}

static void put_filled_value(const struct kv_store *store, const uint8_t *key, uint8_t fill)
{
    uint8_t value[VALUE_BYTES];
    memset(value, fill, sizeof(value));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store->put(store->context, key, KEY_BYTES, value, sizeof(value)));
}

/* Puts the first key once and then the repeated key, with a value that differs from the one before
 * it (a put of the value that a key holds writes nothing), until `count` puts have been made. The
 * repeated key holds the value filled with its put number. */
static void put_values(const struct kv_store *store, size_t count)
{
    put_filled_value(store, key_first, FIRST_KEY_FILL);
    for (size_t put = 2U; put <= count; ++put) {
        put_filled_value(store, key_repeated, (uint8_t)put);
    }
}

/* The store after the 126 puts that fill sector 0 to its last slot, on a device of its own. */
static void create_store_with_full_sector_zero(void)
{
    const struct kv_store store = create_formatted_store();
    put_values(&store, FILLING_PUT_COUNT);
}

static void read_close_slot(uint8_t *entry)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, CLOSE_ENTRY_ADDRESS, entry, ATE_BYTES));
}

static enum kv_status get_key(const struct kv_store *store, const uint8_t *key, uint8_t *value)
{
    size_t value_length = 0U;
    return store->get(store->context, key, KEY_BYTES, value, VALUE_BYTES, &value_length);
}

/* Programs `entry` into the close slot of sector 0 of the store with a full sector 0 and mounts the
 * flash again. */
static struct kv_store remount_with_close_slot(const uint8_t *entry)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_program(test_device, CLOSE_ENTRY_ADDRESS, entry, ATE_BYTES));
    return remount();
}

/* The put number 126 leaves the close slot erased, and the put number 127 programs the close ATE of
 * the layout above. The CRC byte of that ATE and the CRC-8 of the torn ATE with byte 9 at 0x57 are
 * both 0x74, from an independent bitwise computation. */
static void test_the_127th_put_closes_sector_zero_with_the_entry_that_the_torn_entry_repeats(void)
{
    uint8_t slot[ATE_BYTES];
    uint8_t erased[ATE_BYTES];

    memset(erased, ERASED_BYTE, sizeof(erased));
    create_store_with_full_sector_zero();
    const struct kv_store store = zms_kv_as_store(test_adapter);
    read_close_slot(slot);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(erased, slot, ATE_BYTES);
    put_filled_value(&store, key_repeated, (uint8_t)CLOSING_PUT_COUNT);
    read_close_slot(slot);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(close_entry, slot, ATE_BYTES);
    TEST_ASSERT_EQUAL_HEX8(0x74U, crc_of_entry_bytes(close_entry));
    TEST_ASSERT_EQUAL_HEX8(0x74U, crc_of_entry_bytes(torn_close_entry_with_matching_crc));
}

/* The torn close ATE programmed whole into the close slot: the mount accepts it, and the get of
 * every key reads at the sector start plus 0xFFFF57F0 and fails with IO_ERROR. */
static void test_a_torn_close_entry_with_a_matching_crc_fails_the_get_of_every_key(void)
{
    uint8_t value[VALUE_BYTES];

    create_store_with_full_sector_zero();
    const struct kv_store store = remount_with_close_slot(torn_close_entry_with_matching_crc);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, get_key(&store, key_first, value));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, get_key(&store, key_repeated, value));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, get_key(&store, key_never_written, value));
}

/* Byte 9 reads one of 32 values: the three low bits stay 1, and each of the five others is
 * programmed or erased. `crc` is the CRC-8 of the 15 bytes after the CRC byte for that value, from
 * an independent bitwise computation. Only 0x57 gives 0x74, the CRC byte that the cut programmed,
 * and only then does the get of the first key fail; for the other 31 values the entry is skipped,
 * the sector is not closed, and the get returns the value that the put stored. */
static void test_the_get_fails_only_for_the_torn_byte_0x57_whose_crc_matches(void)
{
    static const struct {
        uint8_t torn_byte;
        uint8_t crc;
    } rows[] = {{0x07U, 0xE2U}, {0x0FU, 0x08U}, {0x17U, 0x31U}, {0x1FU, 0xDBU}, {0x27U, 0x43U},
                {0x2FU, 0xA9U}, {0x37U, 0x90U}, {0x3FU, 0x7AU}, {0x47U, 0xA7U}, {0x4FU, 0x4DU},
                {0x57U, 0x74U}, {0x5FU, 0x9EU}, {0x67U, 0x06U}, {0x6FU, 0xECU}, {0x77U, 0xD5U},
                {0x7FU, 0x3FU}, {0x87U, 0x68U}, {0x8FU, 0x82U}, {0x97U, 0xBBU}, {0x9FU, 0x51U},
                {0xA7U, 0xC9U}, {0xAFU, 0x23U}, {0xB7U, 0x1AU}, {0xBFU, 0xF0U}, {0xC7U, 0x2DU},
                {0xCFU, 0xC7U}, {0xD7U, 0xFEU}, {0xDFU, 0x14U}, {0xE7U, 0x8CU}, {0xEFU, 0x66U},
                {0xF7U, 0x5FU}, {0xFFU, 0xB5U}};
    uint8_t entry[ATE_BYTES];
    uint8_t value[VALUE_BYTES];
    uint8_t expected[VALUE_BYTES];

    memset(expected, FIRST_KEY_FILL, sizeof(expected));
    memcpy(entry, torn_close_entry_with_matching_crc, sizeof(entry));
    for (size_t row = 0U; row < sizeof(rows) / sizeof(rows[0]); ++row) {
        entry[TORN_BYTE_INDEX] = rows[row].torn_byte;
        TEST_ASSERT_EQUAL_HEX8_MESSAGE(rows[row].crc, crc_of_entry_bytes(entry),
                                       "CRC of the entry for this value of the torn byte");
        create_store_with_full_sector_zero();
        const struct kv_store store = remount_with_close_slot(entry);
        const enum kv_status status = get_key(&store, key_first, value);
        if (rows[row].torn_byte == torn_close_entry_with_matching_crc[TORN_BYTE_INDEX]) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(KV_STATUS_IO_ERROR, status,
                                          "status of the get for the matching torn byte");
        } else {
            TEST_ASSERT_EQUAL_INT_MESSAGE(KV_STATUS_OK, status,
                                          "status of the get for another torn byte");
            TEST_ASSERT_EQUAL_HEX8_ARRAY_MESSAGE(expected, value, VALUE_BYTES,
                                                 "value of the get for another torn byte");
        }
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_127th_put_closes_sector_zero_with_the_entry_that_the_torn_entry_repeats);
    RUN_TEST(test_a_torn_close_entry_with_a_matching_crc_fails_the_get_of_every_key);
    RUN_TEST(test_the_get_fails_only_for_the_torn_byte_0x57_whose_crc_matches);
    return UNITY_END();
}
