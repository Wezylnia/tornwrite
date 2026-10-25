#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/flashsim.h>
#include <unity.h>

#include "anchor.h"
#include "engine_fixture.h"
#include "format.h"

/* Format v2 keeps the last two sectors of the device as anchor sectors. They hold no sector header:
 * each holds anchor records of 12 bytes, one after another from offset 0. On the 16-sector fixture
 * the anchor sectors are 14 and 15, and the data sectors are 0 to 13. */

#define ANCHOR_SECTOR_FIRST  14U
#define ANCHOR_SECTOR_SECOND 15U
#define ANCHOR_RECORD_BYTES  12U
/* The smallest device whose data pool, the sectors that are not anchor sectors, is larger than
 * twice the chain limit of the default capacities, which is 4. */
#define SMALLEST_DEVICE_SECTORS  11U
#define TOO_SMALL_DEVICE_SECTORS 10U

static struct fsim_device *test_device;

void setUp(void)
{
    test_device = NULL;
}

void tearDown(void)
{
    if (test_device != NULL) {
        fsim_device_destroy(test_device);
        test_device = NULL;
    }
}

/* Formats a device of sector_count sectors and returns the status of the format. */
static enum fkv_status format_device(size_t sector_count, struct fkv_store *store)
{
    struct fkv_flash_port port = {0};

    test_device = fixture_create_sized_device(FIXTURE_SECTOR_SIZE_BYTES, sector_count);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    return fkv_format(store, &port);
}

static void test_format_writes_the_initial_anchor_to_the_first_anchor_sector(void)
{
    struct fkv_store store;
    /* The initial anchor names sequence 0 and data sector 0; its checksum is 0x8C28B28A. */
    const uint8_t initial_anchor[ANCHOR_RECORD_BYTES] = {0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
                                                         0x00U, 0x00U, 0x8AU, 0xB2U, 0x28U, 0x8CU};

    TEST_ASSERT_EQUAL(FKV_OK, format_device(FIXTURE_SECTOR_COUNT, &store));
    fixture_expect_flash(test_device, (size_t)ANCHOR_SECTOR_FIRST * FIXTURE_SECTOR_SIZE_BYTES,
                         initial_anchor, sizeof(initial_anchor));
}

static void test_format_leaves_the_second_anchor_sector_erased(void)
{
    struct fkv_store store;
    const uint8_t erased[ANCHOR_RECORD_BYTES] = {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
                                                 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};

    TEST_ASSERT_EQUAL(FKV_OK, format_device(FIXTURE_SECTOR_COUNT, &store));
    fixture_expect_flash(test_device, (size_t)ANCHOR_SECTOR_SECOND * FIXTURE_SECTOR_SIZE_BYTES,
                         erased, sizeof(erased));
}

static void test_first_snapshot_is_anchored_after_its_commit(void)
{
    struct fkv_store store;
    const uint8_t key[1] = {0x6BU};
    const uint8_t value[3] = {0x61U, 0x62U, 0x63U};
    /* The first snapshot is sequence 1 in data sector 0. Its anchor is the second record of the
     * first anchor sector, with checksum 0xC514CFAD. */
    const uint8_t snapshot_anchor[ANCHOR_RECORD_BYTES] = {0x01U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
                                                          0x00U, 0x00U, 0xADU, 0xCFU, 0x14U, 0xC5U};

    TEST_ASSERT_EQUAL(FKV_OK, format_device(FIXTURE_SECTOR_COUNT, &store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key, sizeof(key), value, sizeof(value)));
    fixture_expect_flash(test_device,
                         ((size_t)ANCHOR_SECTOR_FIRST * FIXTURE_SECTOR_SIZE_BYTES) +
                             ANCHOR_RECORD_BYTES,
                         snapshot_anchor, sizeof(snapshot_anchor));
}

static void test_geometry_refuses_a_data_pool_of_eight_sectors(void)
{
    struct fkv_store store;

    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, format_device(TOO_SMALL_DEVICE_SECTORS, &store));
}

static void
test_geometry_accepts_the_smallest_device_with_a_data_pool_above_twice_the_chain_limit(void)
{
    struct fkv_store store;

    TEST_ASSERT_EQUAL(FKV_OK, format_device(SMALLEST_DEVICE_SECTORS, &store));
}

/* The newest anchor may name a sector that a power cut left erased: the cut came after the anchor's
 * program and before the erase and header of that sector. The open then takes the previous anchor,
 * which names the snapshot of the put, and finds the value. The newest anchor is programmed by hand
 * in slot 2 of the first anchor sector, with sequence 99 and data sector 5, which stays erased. The
 * open numbers from the newest anchor, 99 + 10 + 1 = 110 for a span of 10, and its own snapshot
 * takes 110 after a reservation anchor that names 109, so the store holds 111 after the open. */
static void test_open_falls_back_to_the_previous_anchor_when_the_newest_names_an_erased_sector(void)
{
    const struct fkv_anchor newest = {.sequence = 99U, .sector_index = 5U};
    const uint8_t key[1] = {0x6BU};
    const uint8_t value[3] = {0x61U, 0x62U, 0x63U};
    uint8_t slot[ANCHOR_RECORD_BYTES];
    struct fkv_store store;
    struct fkv_store reopened;
    const size_t slot_address = ((size_t)ANCHOR_SECTOR_FIRST * FIXTURE_SECTOR_SIZE_BYTES) +
                                (2U * (size_t)ANCHOR_RECORD_BYTES);

    TEST_ASSERT_EQUAL(FKV_OK, format_device(FIXTURE_SECTOR_COUNT, &store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key, sizeof(key), value, sizeof(value)));
    fkv_anchor_encode(&newest, slot);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_program(test_device, slot_address, slot, sizeof(slot)));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key, sizeof(key), value, sizeof(value));
    TEST_ASSERT_EQUAL_UINT(111U, reopened.next_sequence);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_writes_the_initial_anchor_to_the_first_anchor_sector);
    RUN_TEST(test_format_leaves_the_second_anchor_sector_erased);
    RUN_TEST(test_first_snapshot_is_anchored_after_its_commit);
    RUN_TEST(test_geometry_refuses_a_data_pool_of_eight_sectors);
    RUN_TEST(
        test_geometry_accepts_the_smallest_device_with_a_data_pool_above_twice_the_chain_limit);
    RUN_TEST(test_open_falls_back_to_the_previous_anchor_when_the_newest_names_an_erased_sector);
    return UNITY_END();
}
