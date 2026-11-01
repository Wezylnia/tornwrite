#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>

#include "engine_fixture.h"

/* Compaction. When a write needs a sector and the chain already holds as many sectors as the chain
 * limit, the engine writes a snapshot of the live keys into a new sector, which becomes the whole
 * chain. With 4096-byte sectors the reserve is 1, so the limit is the smaller of
 * FKV_MAX_CHAIN_SECTORS, 4, and the data sector count minus 2, the data sectors being the sectors
 * less the two anchor sectors. Sectors are allocated in cyclic order after the most recently
 * allocated one.
 *
 * Sectors are programmed one byte at a time. The first write of a formatted store takes 32 bytes:
 * the 16-byte header and the 16-byte COMMIT of the empty snapshot. A put of the one-byte key "k"
 * with an n-byte value takes an operations record of 12 + 4 + 1 + n bytes and a COMMIT of 16 bytes,
 * 97 bytes for 64 bytes. Sector 0 then holds 41 such puts up to byte 4009, and any later sector,
 * after its 16-byte header, 42 puts up to byte 4090. Put n of a formatted store has transaction
 * n + 1, plus one for each snapshot that is written before it. */

static struct fsim_device *test_device;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

static const uint8_t key_k[1] = {0x6BU};
static const uint8_t key_j[1] = {0x6AU};
static const uint8_t value_j[1] = {0x6AU};

#define CHAIN_SECTOR_COUNT  11U
#define SINGLE_SECTOR_CHAIN 5U
#define SECTOR_FOUR_BYTES   (4U * FIXTURE_SECTOR_SIZE_BYTES)

/* Puts key k count times with a value of value_length bytes of fill, and checks each status. */
static void put_values(struct fkv_store *store, size_t count, uint8_t fill, size_t value_length)
{
    uint8_t value[FKV_MAX_VALUE_BYTES];

    memset(value, fill, sizeof(value));
    for (size_t index = 0U; index < count; ++index) {
        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, key_k, sizeof(key_k), value, value_length));
    }
}

static void expect_key_k_filled(const struct fkv_store *store, uint8_t fill, size_t value_length)
{
    uint8_t expected[FKV_MAX_VALUE_BYTES];

    memset(expected, fill, sizeof(expected));
    fixture_expect_value(store, key_k, sizeof(key_k), expected, value_length);
}

/* Formats eleven sectors and fills the chain to its limit of 4: sector 0 with 41 puts of 64-byte
 * values of 0x58, sectors 1 to 3 with 42 each, 167 puts in all. Sector 3 then has 6 bytes left,
 * fewer than a put needs. */
static void populate_full_chain(struct fsim_device *device, struct fkv_store *store)
{
    struct fkv_flash_port port = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(store, &port));
    put_values(store, 167U, 0x58U, 64U);
}

static enum fkv_status put_fill_59(struct fkv_store *store)
{
    uint8_t value[FKV_MAX_VALUE_BYTES];

    memset(value, 0x59, sizeof(value));
    return fkv_put(store, key_k, sizeof(key_k), value, sizeof(value));
}

/* Put 168 compacts. It erases sector 4, the next after sector 3, writes its header with sequence 5,
 * the snapshot's operations record of key k with transaction 169 (0xA9) at byte 16 and its COMMIT
 * at byte 97, then its own operations record with transaction 170 (0xAA) at byte 113 and its COMMIT
 * at byte 194: eight flash operations. The snapshot's anchor is programmed after its COMMIT and
 * read back once, so it is the fifth and the sixth of them. */
static void test_put_at_the_chain_limit_compacts_into_a_snapshot_sector(void)
{
    static const uint8_t snapshot_operations[8] = {0x05U, 0x00U, 0x45U, 0x00U,
                                                   0xA9U, 0x00U, 0x00U, 0x00U};
    static const uint8_t snapshot_commit[8] = {0x03U, 0x00U, 0x04U, 0x00U,
                                               0xA9U, 0x00U, 0x00U, 0x00U};
    static const uint8_t operations_put[8] = {0x05U, 0x00U, 0x45U, 0x00U,
                                              0xAAU, 0x00U, 0x00U, 0x00U};
    static const uint8_t commit_put[8] = {0x03U, 0x00U, 0x04U, 0x00U, 0xAAU, 0x00U, 0x00U, 0x00U};
    static const uint8_t count_one[4] = {0x01U, 0x00U, 0x00U, 0x00U};
    struct fkv_store store;
    uint64_t before = 0U;

    test_device = fixture_create_sized_device(FIXTURE_SECTOR_SIZE_BYTES, CHAIN_SECTOR_COUNT);
    populate_full_chain(test_device, &store);
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_OK, put_fill_59(&store));
    TEST_ASSERT_EQUAL_UINT64(8U, fixture_operation_count(test_device) - before);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 4U, 5U, true);
    fixture_expect_flash(test_device, SECTOR_FOUR_BYTES + 16U, snapshot_operations,
                         sizeof(snapshot_operations));
    fixture_expect_flash(test_device, SECTOR_FOUR_BYTES + 97U, snapshot_commit,
                         sizeof(snapshot_commit));
    fixture_expect_flash(test_device, SECTOR_FOUR_BYTES + 109U, count_one, sizeof(count_one));
    fixture_expect_flash(test_device, SECTOR_FOUR_BYTES + 113U, operations_put,
                         sizeof(operations_put));
    fixture_expect_flash(test_device, SECTOR_FOUR_BYTES + 194U, commit_put, sizeof(commit_put));
    fixture_expect_flash(test_device, SECTOR_FOUR_BYTES + 206U, count_one, sizeof(count_one));
    expect_key_k_filled(&store, 0x59U, 64U);
}

/* After the compaction and a close, sectors 0 to 3 are erased by hand: the store opens from the
 * compaction's snapshot alone and holds the value of put 168. */
static void test_store_reopens_from_the_compaction_snapshot_alone(void)
{
    struct fkv_store store;
    struct fkv_store reopened;

    test_device = fixture_create_sized_device(FIXTURE_SECTOR_SIZE_BYTES, CHAIN_SECTOR_COUNT);
    populate_full_chain(test_device, &store);
    TEST_ASSERT_EQUAL(FKV_OK, put_fill_59(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    for (size_t sector = 0U; sector < 4U; ++sector) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(test_device, sector));
    }
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    expect_key_k_filled(&reopened, 0x59U, 64U);
}

/* Put 168 compacts into sector 4, and 40 more puts fill sector 4 to byte 4090, so 41 puts of the
 * second call end there. Put 209 takes sector 5 with sequence 6, and 41 more puts fill it to byte
 * 4090 too. The chain is then sectors 4 and 5, below its limit of 4, so the next put takes the next
 * sector in cyclic order, sector 6, with sequence 7: an erase, a header, an operations record and a
 * COMMIT, four flash operations. Its transaction is 253 (0xFD): 251 puts, one snapshot. */
static void test_allocation_after_a_compaction_takes_the_next_unused_sector(void)
{
    static const uint8_t operations_put[8] = {0x05U, 0x00U, 0x45U, 0x00U,
                                              0xFDU, 0x00U, 0x00U, 0x00U};
    struct fkv_store store;
    uint64_t before = 0U;

    test_device = fixture_create_sized_device(FIXTURE_SECTOR_SIZE_BYTES, CHAIN_SECTOR_COUNT);
    populate_full_chain(test_device, &store);
    put_values(&store, 41U, 0x58U, 64U);
    put_values(&store, 1U, 0x58U, 64U);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 5U, 6U, false);
    put_values(&store, 41U, 0x58U, 64U);
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_OK, put_fill_59(&store));
    TEST_ASSERT_EQUAL_UINT64(4U, fixture_operation_count(test_device) - before);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 6U, 7U, false);
    fixture_expect_flash(test_device, (6U * FIXTURE_SECTOR_SIZE_BYTES) + 16U, operations_put,
                         sizeof(operations_put));
    expect_key_k_filled(&store, 0x59U, 64U);
}

/* Formats five sectors, whose chain limit is 1, and fills sector 0 with 41 puts of 64-byte values
 * of 0x58, transactions 2 to 42, up to byte 4009, then puts a value of value_length bytes of 0x59
 * with transaction 43. */
static void populate_single_sector_chain(struct fkv_store *store, size_t value_length)
{
    test_device = fixture_create_formatted_device(SINGLE_SECTOR_CHAIN, store);
    put_values(store, 41U, 0x58U, 64U);
    put_values(store, 1U, 0x59U, value_length);
}

/* A 43-byte value takes 76 bytes and ends at byte 4085, leaving 11 bytes, fewer than a SEAL's 12.
 * The close compacts into sector 1 with sequence 2: the snapshot's operations record of key k, 60
 * bytes with transaction 44 (0x2C), and its COMMIT end at byte 92, and the SEAL at byte 92 carries
 * transaction 44: seven flash operations, the snapshot's anchor and its read-back among them. The
 * reopened store holds the 43-byte value. */
static void test_close_at_the_chain_limit_compacts_before_its_seal(void)
{
    static const uint8_t seal_record[8] = {0x04U, 0x00U, 0x00U, 0x00U, 0x2CU, 0x00U, 0x00U, 0x00U};
    struct fkv_store store;
    struct fkv_store reopened;
    uint64_t before = 0U;

    populate_single_sector_chain(&store, 43U);
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL_UINT64(7U, fixture_operation_count(test_device) - before);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 1U, 2U, true);
    fixture_expect_flash(test_device, FIXTURE_SECTOR_SIZE_BYTES + 92U, seal_record,
                         sizeof(seal_record));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    expect_key_k_filled(&reopened, 0x59U, 43U);
}

/* A 36-byte value takes 69 bytes and leaves 18 bytes of sector 0. The delete of key k needs an
 * operations record of 17 bytes and a COMMIT of 16, so it compacts into sector 1: the snapshot's
 * operations record of key k, 53 bytes with transaction 44, and its COMMIT end at byte 85, then the
 * delete's operations record with transaction 45 (0x2D) at byte 85 and its COMMIT: eight flash
 * operations, the snapshot's anchor and its read-back among them. Key k is absent, also after a
 * reopen. */
static void test_delete_at_the_chain_limit_compacts_before_its_record(void)
{
    static const uint8_t delete_record[8] = {0x05U, 0x00U, 0x05U, 0x00U,
                                             0x2DU, 0x00U, 0x00U, 0x00U};
    struct fkv_store store;
    struct fkv_store reopened;
    uint64_t before = 0U;

    populate_single_sector_chain(&store, 36U);
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_delete(&store, key_k, sizeof(key_k)));
    TEST_ASSERT_EQUAL_UINT64(8U, fixture_operation_count(test_device) - before);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 1U, 2U, true);
    fixture_expect_flash(test_device, FIXTURE_SECTOR_SIZE_BYTES + 85U, delete_record,
                         sizeof(delete_record));
    fixture_expect_absent(&store, key_k, sizeof(key_k));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_absent(&reopened, key_k, sizeof(key_k));
}

/* After the same 36-byte value, a transaction that puts key j needs an operations record of 18
 * bytes and a COMMIT of 16, so its commit compacts into sector 1: the snapshot of key k ends at
 * byte 85, and the operations record of key j with transaction 45 starts there: eight flash
 * operations, the snapshot's anchor and its read-back among them. Both keys are present. */
static void test_commit_at_the_chain_limit_compacts_before_its_records(void)
{
    static const uint8_t operations_put[8] = {0x05U, 0x00U, 0x06U, 0x00U,
                                              0x2DU, 0x00U, 0x00U, 0x00U};
    struct fkv_store store;
    uint64_t before = 0U;

    populate_single_sector_chain(&store, 36U);
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_transaction_put(&store, key_j, sizeof(key_j), value_j, sizeof(value_j)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL_UINT64(8U, fixture_operation_count(test_device) - before);
    fixture_expect_flash(test_device, FIXTURE_SECTOR_SIZE_BYTES + 85U, operations_put,
                         sizeof(operations_put));
    expect_key_k_filled(&store, 0x59U, 36U);
    fixture_expect_value(&store, key_j, sizeof(key_j), value_j, sizeof(value_j));
}

/* Runs put 168 with a clean cut at its operation cut: choice 0 leaves the operation unstarted and
 * choice 1 completes it before the power is lost. The reopened store must hold key k with 64
 * bytes of expected_fill. */
static void expect_compaction_cut_to_recover(uint64_t cut, uint32_t choice, uint8_t expected_fill)
{
    struct fkv_store store;
    struct fkv_store reopened;
    struct choice_driver *choices = NULL;
    uint32_t selected = choice;

    test_device = fixture_create_sized_device(FIXTURE_SECTOR_SIZE_BYTES, CHAIN_SECTOR_COUNT);
    populate_full_chain(test_device, &store);
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(&selected, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_clean_cut(
                              test_device, fixture_operation_count(test_device) + cut, choices));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, put_fill_59(&store));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    expect_key_k_filled(&reopened, expected_fill, 64U);
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* A cut at each of the eight operations of put 168 leaves the old value, except a cut after its
 * completed last commit, the eighth operation. A cut after the snapshot's commit, its anchor or the
 * read-back of the anchor leaves that commit as the last record of the chain, so the open keeps the
 * old chain, sectors 0 to 3, and writes its own snapshot into sector 5, the one free sector. */
static void test_cut_at_each_operation_of_a_compaction_reopens_before_or_after(void)
{
    for (uint64_t cut = 1U; cut <= 8U; ++cut) {
        expect_compaction_cut_to_recover(cut, 0U, 0x58U);
        expect_compaction_cut_to_recover(cut, 1U, cut == 8U ? 0x59U : 0x58U);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_put_at_the_chain_limit_compacts_into_a_snapshot_sector);
    RUN_TEST(test_store_reopens_from_the_compaction_snapshot_alone);
    RUN_TEST(test_allocation_after_a_compaction_takes_the_next_unused_sector);
    RUN_TEST(test_close_at_the_chain_limit_compacts_before_its_seal);
    RUN_TEST(test_delete_at_the_chain_limit_compacts_before_its_record);
    RUN_TEST(test_commit_at_the_chain_limit_compacts_before_its_records);
    RUN_TEST(test_cut_at_each_operation_of_a_compaction_reopens_before_or_after);
    return UNITY_END();
}
