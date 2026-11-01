#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/trace.h>

#include "anchor.h"
#include "engine_fixture.h"

static struct fsim_device *test_device = NULL;
static struct choice_driver *read_choices = NULL;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
    choice_driver_destroy(read_choices);
    read_choices = NULL;
}

/* Keys "j" and "k", one byte each. */
static const uint8_t key_j[1] = {0x6AU};
static const uint8_t key_k[1] = {0x6BU};
static const uint8_t value_abc[3] = {0x61U, 0x62U, 0x63U};
static const uint8_t value_xyz[3] = {0x78U, 0x79U, 0x7AU};

/* The program and erase operations of the device since start_write_log: their number, and the
 * index and address of the first one. */
struct write_log {
    uint64_t count;
    uint64_t first_index;
    uint64_t first_address;
};

static struct write_log test_writes;

static void log_writes(void *context, uint64_t operation_index, enum fsim_trace_operation operation,
                       uint64_t address_bytes, uint64_t length_bytes)
{
    struct write_log *log = context;

    (void)length_bytes;
    if (operation != FSIM_TRACE_OPERATION_PROGRAM && operation != FSIM_TRACE_OPERATION_ERASE) {
        return;
    }
    if (log->count == 0U) {
        log->first_index = operation_index;
        log->first_address = address_bytes;
    }
    log->count += 1U;
}

static void start_write_log(void)
{
    memset(&test_writes, 0, sizeof(test_writes));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_set_operation_observer(test_device, log_writes, &test_writes));
}

static void expect_sector_header(size_t sector, uint32_t sequence, bool snapshot)
{
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, sector, sequence,
                                 snapshot);
}

static void expect_sector_erased(size_t sector)
{
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES] = {0U};
    struct fkv_sector_header header = {0U, false};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(test_device, sector * FIXTURE_SECTOR_SIZE_BYTES,
                                                    bytes, sizeof(bytes)));
    TEST_ASSERT_EQUAL(FKV_SECTOR_ERASED, fkv_sector_header_parse(bytes, &header));
}

/* Creates a device of sector_count sectors of 4096 bytes, formats it and puts key k, so that
 * sector 0 holds the snapshot of the empty store and the put. The store stays open, as a power cut
 * leaves it. */
static void format_and_put_k(size_t sector_count, struct fkv_store *store)
{
    test_device = fixture_create_formatted_device(sector_count, store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, key_k, sizeof(key_k), value_abc, sizeof(value_abc)));
}

static void destroy_test_device(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
    choice_driver_destroy(read_choices);
    read_choices = NULL;
}

/* The values of a torn program of a 16-byte commit: 15 bytes complete, and the 8 bits of the last
 * byte, each programmed from 1 to 0, become unstable. */
#define UNSTABLE_COMMIT_VALUE_COUNT 9U
static const uint32_t unstable_commit[UNSTABLE_COMMIT_VALUE_COUNT] = {15U, 2U, 2U, 2U, 2U,
                                                                      2U,  2U, 2U, 2U};

/* Reads of the unstable byte. Each read draws one value per bit: 0 reads the bit as programmed,
 * which makes the commit valid, and 1 reads it as erased, which makes the commit torn. The first
 * read sees a valid commit and the second a torn one. */
#define UNSTABLE_READ_VALUE_COUNT 32U
static const uint32_t valid_then_torn_reads[UNSTABLE_READ_VALUE_COUNT] = {
    0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U,
    1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};

static void attach_reads(const uint32_t *values, size_t value_count)
{
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(values, value_count, &read_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(test_device, read_choices));
}

/* Runs the operation of store with a torn program at its offset-th flash operation, as
 * unstable_commit describes, and restarts the device. */
static void cut_with_an_unstable_commit(struct fkv_store *store, uint64_t offset)
{
    struct choice_driver *choices = NULL;
    uint64_t base = fixture_operation_count(test_device);

    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK,
                      choice_create_replay(unstable_commit, UNSTABLE_COMMIT_VALUE_COUNT, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_program(test_device, base + offset, choices));
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR,
                      fkv_put(store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz)));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
}

/* An open writes a snapshot of the recovered state even when the last session ended with a seal:
 * the erase of sector 1, its header with sequence 12 (the newest anchor's sequence 1 plus the span
 * 10 plus 1), the put of key k, the commit, and the anchor of the snapshot in slot 3, which skips
 * slot 2. Five writes in all. */
static void test_open_of_a_sealed_store_writes_a_snapshot_of_its_state(void)
{
    struct fkv_store session;
    struct fkv_store store;

    format_and_put_k(FIXTURE_SECTOR_COUNT, &session);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&session));
    start_write_log();
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL_UINT64(5U, test_writes.count);
    expect_sector_header(1U, 12U, true);
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
}

/* An open of a session left without a seal writes the same five writes: the erase of sector 1, its
 * header with sequence 12, the operations record of key k, its commit and the anchor. The session
 * has then started, so a put appends its record and commit to sector 1, eight writes in all with
 * the close, which seals it there. The next open writes its own snapshot into sector 2, with
 * sequence 12 plus the span 10 plus 1 = 23: the erase, the header, the operations record of keys k
 * and j, its commit and the anchor, five writes, so the count is 13. */
static void test_open_of_an_unsealed_store_writes_a_snapshot_that_its_session_continues(void)
{
    struct fkv_store session;
    struct fkv_store store;
    struct fkv_store reopened;

    format_and_put_k(FIXTURE_SECTOR_COUNT, &session);
    start_write_log();
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL_UINT64(5U, test_writes.count);
    expect_sector_header(1U, 12U, true);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL_UINT64(7U, test_writes.count);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL_UINT64(8U, test_writes.count);
    expect_sector_erased(2U);

    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    TEST_ASSERT_EQUAL_UINT64(13U, test_writes.count);
    expect_sector_header(2U, 23U, true);
    fixture_expect_value(&reopened, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_value(&reopened, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
}

/* A torn record after a seal is discarded. No choice sequence produces this pattern, because
 * nothing is written after a seal in its sector, so the record is damaged by hand. The device has
 * no anchor, so the open scans every data sector and numbers its snapshot after sector 0's sequence
 * 1: the erase of sector 1, its header with sequence 2, the put of key k, the commit and the
 * anchor. */
static void test_open_discards_a_torn_record_after_the_seal(void)
{
    struct sector_image image;
    struct fkv_store store;
    size_t torn_start = 0U;

    test_device = fixture_create_device();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    image_seal(&image, 1U);
    torn_start = image.length;
    image_put(&image, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_damage_record(&image, torn_start);
    fixture_program_sector(test_device, 0U, &image);
    start_write_log();
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL_UINT64(5U, test_writes.count);
    expect_sector_header(1U, 2U, true);
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
}

/* The commit of key j, the second operation of its put, holds 8 unstable bits. The first open
 * reads them as programmed, so j is acknowledged, and writes a snapshot of j and k. A later read of
 * the same bits as erased would make that commit torn, but the second open starts from the
 * snapshot of the first, which holds j: both opens give the same content. */
static void test_a_commit_read_valid_then_torn_gives_the_same_content_at_both_opens(void)
{
    struct fkv_store session;
    struct fkv_store first;
    struct fkv_store second;

    format_and_put_k(FIXTURE_SECTOR_COUNT, &session);
    cut_with_an_unstable_commit(&session, 2U);
    attach_reads(valid_then_torn_reads, UNSTABLE_READ_VALUE_COUNT);

    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &first));
    fixture_expect_value(&first, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_value(&first, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &second));
    fixture_expect_value(&second, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_value(&second, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
}

/* Session A puts key k and closes, so sector 0 holds a sealed chain. Session B's open writes its
 * snapshot of key k into sector 1 with sequence 12 and anchors it, and B then puts key j there. The
 * put's commit, its second operation, is torn so that its last 8 bits are unstable, and the first
 * read of them sees a valid commit, the second a torn one. */
static void leave_an_unstable_commit_after_the_open_snapshot(size_t sector_count)
{
    struct fkv_store session;

    format_and_put_k(sector_count, &session);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&session));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &session));
    cut_with_an_unstable_commit(&session, 2U);
    attach_reads(valid_then_torn_reads, UNSTABLE_READ_VALUE_COUNT);
}

/* The first open walks from the anchor of sequence 12, reads the unstable commit as valid and
 * recovers keys k and j from sector 1. A later open may read that commit as torn and recover key k
 * alone from the same sector, so the open's snapshot leaves sector 1 alone and goes to sector 2. A
 * cut after the erase of sector 2 fails the open. The second open reads the commit as torn and
 * recovers key k from sector 1. */
static void test_open_snapshot_keeps_the_chain_that_a_later_open_reads_again(void)
{
    static const uint32_t after_the_erase = 1U;
    struct fkv_store store;
    struct choice_driver *choices = NULL;
    uint64_t first_write = 0U;

    leave_an_unstable_commit_after_the_open_snapshot(FIXTURE_SECTOR_COUNT);
    start_write_log();
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    /* The first write of the open is the erase of sector 2: sector 1 holds the snapshot that
     * session B's open wrote, so the chain is sector 1 and the next free sector is sector 2. */
    TEST_ASSERT_EQUAL_UINT64(2U * (uint64_t)FIXTURE_SECTOR_SIZE_BYTES, test_writes.first_address);
    first_write = test_writes.first_index;
    destroy_test_device();

    leave_an_unstable_commit_after_the_open_snapshot(FIXTURE_SECTOR_COUNT);
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(&after_the_erase, 1U, &choices));
    /* The erase of sector 2 is the first write of the open, so the cut completes it. */
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_clean_cut(test_device, first_write, choices));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
}

/* The open of an unsealed session makes five writes, counted from its first write, the erase of
 * sector 1: its header, the snapshot's OPERATIONS record and COMMIT, and the snapshot's anchor.
 * Offset 5 is the read-back of that anchor, which is not a write. A clean cut at any of the five
 * writes, with the write unstarted (choice 0) or completed (choice 1), fails the open, and the next
 * open recovers key k. */
static void test_cut_at_each_write_of_the_open_snapshot_leaves_the_recovered_state(void)
{
    static const uint64_t write_offsets[5] = {0U, 1U, 2U, 3U, 4U};
    struct fkv_store session;
    struct fkv_store store;
    uint64_t first_write = 0U;

    format_and_put_k(FIXTURE_SECTOR_COUNT, &session);
    start_write_log();
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL_UINT64(5U, test_writes.count);
    first_write = test_writes.first_index;
    destroy_test_device();

    for (size_t index = 0U; index < 5U; ++index) {
        for (uint32_t choice = 0U; choice < 2U; ++choice) {
            struct choice_driver *choices = NULL;

            format_and_put_k(FIXTURE_SECTOR_COUNT, &session);
            TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(&choice, 1U, &choices));
            TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                                  fsim_device_arm_clean_cut(
                                      test_device, first_write + write_offsets[index], choices));
            choice_driver_destroy(choices);
            TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fixture_open(test_device, &store));
            TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
            TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
            fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
            fixture_expect_absent(&store, key_j, sizeof(key_j));
            destroy_test_device();
        }
    }
}

/* Index 0 holds an unsealed snapshot of key k with sequence 2, and index 1 an older sector with
 * sequence 1 and key j. */
static void program_snapshot_and_an_older_sector(void)
{
    struct sector_image image;

    test_device = fixture_create_device();
    image_begin(&image, 2U, true);
    image_put(&image, 2U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 2U, 1U);
    fixture_program_sector(test_device, 0U, &image);
    image_begin(&image, 1U, false);
    image_put(&image, 1U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&image, 1U, 1U);
    fixture_program_sector(test_device, 1U, &image);
}

/* The open snapshot goes into index 1, the first free sector, so the first write of the open is
 * the erase of index 1. That erase is torn with every bit unchanged, so the open fails and the old
 * header stays readable. The next open must not read that sector, so key j stays absent. */
static void test_torn_erase_at_open_leaves_an_old_header_that_is_not_read(void)
{
    static uint32_t unchanged_erase_values[FIXTURE_SECTOR_BIT_COUNT];
    struct fkv_store store;
    struct choice_driver *choices = NULL;
    uint64_t first_write = 0U;

    program_snapshot_and_an_older_sector();
    start_write_log();
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL_UINT64(FIXTURE_SECTOR_SIZE_BYTES, test_writes.first_address);
    first_write = test_writes.first_index;
    destroy_test_device();

    program_snapshot_and_an_older_sector();
    for (size_t index = 0U; index < FIXTURE_SECTOR_BIT_COUNT; ++index) {
        unchanged_erase_values[index] = 1U;
    }
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(unchanged_erase_values,
                                                             FIXTURE_SECTOR_BIT_COUNT, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_erase(test_device, first_write, 1U, choices));
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fixture_open(test_device, &store));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));

    expect_sector_header(1U, 1U, false);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
}

/* Programs an unsealed snapshot of key k with the given numbers at index 0. The open's snapshot
 * needs a sequence number and a transaction number. When either counter is used up, the open writes
 * nothing and the store opens with key k; a put then returns NO_SPACE, still without a write. */
static void expect_open_without_writing_for_numbers(uint32_t sequence, uint32_t transaction)
{
    struct sector_image image;
    struct fkv_store store;

    test_device = fixture_create_device();
    image_begin(&image, sequence, true);
    image_put(&image, transaction, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, transaction, 1U);
    fixture_program_sector(test_device, 0U, &image);
    start_write_log();
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    TEST_ASSERT_EQUAL(FKV_NO_SPACE,
                      fkv_put(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL_UINT64(0U, test_writes.count);
    destroy_test_device();
}

static void test_open_that_cannot_number_its_snapshot_opens_without_writing(void)
{
    expect_open_without_writing_for_numbers(UINT32_MAX, 5U);
    expect_open_without_writing_for_numbers(1U, UINT32_MAX);
}

/* The first write of the open of an unsealed session is the erase of sector 1 for its snapshot. A
 * dry run of that open gives the index of that erase, and a clean cut that completes it fails the
 * open. The next open erases sector 1 again and recovers key k. Sector 1 is erased by the format,
 * by the cut open and by the final open: three erases. */
static void test_open_cut_at_its_snapshot_erase_recovers_the_state(void)
{
    static const uint32_t completed = 1U;
    struct fkv_store session;
    struct fkv_store store;
    struct choice_driver *choices = NULL;
    uint64_t first_write = 0U;
    uint64_t sector_one_erases = 0U;

    format_and_put_k(FIXTURE_SECTOR_COUNT, &session);
    start_write_log();
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    first_write = test_writes.first_index;
    destroy_test_device();

    format_and_put_k(FIXTURE_SECTOR_COUNT, &session);
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(&completed, 1U, &choices));
    /* The erase is the first write of the open, so the cut completes it. */
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_clean_cut(test_device, first_write, choices));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_get_erase_count(test_device, 1U, &sector_one_erases));
    TEST_ASSERT_EQUAL_UINT64(3U, sector_one_erases);
}

/* The data sectors that the flash reads of an operation touch. */
struct read_sectors {
    bool read[FIXTURE_SECTOR_COUNT];
};

static void log_reads(void *context, uint64_t operation_index, enum fsim_trace_operation operation,
                      uint64_t address_bytes, uint64_t length_bytes)
{
    (void)operation_index;
    (void)length_bytes;
    if (operation == FSIM_TRACE_OPERATION_READ) {
        struct read_sectors *log = context;

        log->read[address_bytes / FIXTURE_SECTOR_SIZE_BYTES] = true;
    }
}

/* After an open, the next anchor skips the slot after the last used one, because that slot may hold
 * a program that was cut. Slots 0 and 1 hold the format's anchor and the anchor of the snapshot of
 * key k, so the anchor of the open's snapshot, sequence 12 in sector 1, goes to slot 3, and slot 2
 * stays erased. Slots lie in the first anchor sector, sector 14 of 16. */
static void test_open_skips_one_anchor_slot_before_its_next_anchor(void)
{
    const struct fkv_anchor anchor = {.sequence = 12U, .sector_index = 1U};
    const size_t first_anchor_sector_bytes =
        (size_t)(FIXTURE_SECTOR_COUNT - 2U) * FIXTURE_SECTOR_SIZE_BYTES;
    uint8_t erased[FKV_ANCHOR_RECORD_BYTES];
    uint8_t expected[FKV_ANCHOR_RECORD_BYTES];
    struct fkv_store session;
    struct fkv_store store;

    memset(erased, 0xFF, sizeof(erased));
    fkv_anchor_encode(&anchor, expected);
    format_and_put_k(FIXTURE_SECTOR_COUNT, &session);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&session));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    fixture_expect_flash(test_device,
                         first_anchor_sector_bytes + ((size_t)2U * FKV_ANCHOR_RECORD_BYTES), erased,
                         sizeof(erased));
    fixture_expect_flash(test_device,
                         first_anchor_sector_bytes + ((size_t)3U * FKV_ANCHOR_RECORD_BYTES),
                         expected, sizeof(expected));
}

/* A formatted store holds no snapshot, and its initial anchor names the empty state. The open walks
 * from that anchor: the walk reads the header of sector 0, finds it erased and stops. No other data
 * sector is read, and the store is empty. */
static void test_open_of_a_formatted_store_reads_only_the_first_data_sector(void)
{
    struct fkv_store store;
    struct fkv_store reopened;
    struct read_sectors reads = {{false}};

    test_device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, &store);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_operation_observer(test_device, log_reads, &reads));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_absent(&reopened, key_k, sizeof(key_k));
    TEST_ASSERT_TRUE(reads.read[0]);
    for (size_t sector = 1U; sector < FIXTURE_SECTOR_COUNT - 2U; ++sector) {
        TEST_ASSERT_FALSE(reads.read[sector]);
    }
}

/* An anchor slot that is neither erased nor valid does not make the open scan every data sector.
 * Slot 2 of the first anchor sector, sector 14 of 16, is erased after the format and the snapshot's
 * anchor in slot 1; programming it with zero bytes gives a record whose checksum fails. The open
 * walks from the newest valid anchor, slot 1, which names sector 0: it reads that snapshot and the
 * header of sector 1, where the walk stops. No other data sector is read, and the open finds key k.
 */
static void test_open_walks_from_the_newest_anchor_when_an_anchor_slot_is_torn(void)
{
    static const uint8_t torn_anchor[12] = {0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
                                            0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    const size_t first_anchor_sector = FIXTURE_SECTOR_COUNT - 2U;
    const size_t slot_two_offset = 2U * sizeof(torn_anchor);
    struct fkv_store session;
    struct fkv_store store;
    struct read_sectors reads = {{false}};

    format_and_put_k(FIXTURE_SECTOR_COUNT, &session);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&session));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_program(test_device,
                     (first_anchor_sector * FIXTURE_SECTOR_SIZE_BYTES) + slot_two_offset,
                     torn_anchor, sizeof(torn_anchor)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_operation_observer(test_device, log_reads, &reads));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
    for (size_t sector = 2U; sector < first_anchor_sector; ++sector) {
        TEST_ASSERT_FALSE(reads.read[sector]);
    }
}

/* A walk joins only the sectors numbered within the span of its anchor, 10 on sixteen sectors. The
 * device holds a snapshot of key k in sector 0 with sequence 1, anchored in slot 0 of the first
 * anchor sector, and sectors 1 to 11 with sequences 2 to 12, the last of which puts key j. The walk
 * joins sectors 0 to 10, sequences 1 to 11, and stops without reading sector 11: its sequence 12
 * lies above 1 + 10, a number that the engine assigns only after it appends a newer anchor. Key j
 * is absent, and no data sector after sector 10 is read. */
static void test_open_walk_stops_at_the_span_of_its_anchor(void)
{
    const struct fkv_anchor anchor = {.sequence = 1U, .sector_index = 0U};
    uint8_t slot[FKV_ANCHOR_RECORD_BYTES];
    struct sector_image image;
    struct fkv_store store;
    struct read_sectors reads = {{false}};

    test_device = fixture_create_device();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    fixture_program_sector(test_device, 0U, &image);
    for (uint32_t sequence = 2U; sequence <= 11U; ++sequence) {
        image_begin(&image, sequence, false);
        fixture_program_sector(test_device, sequence - 1U, &image);
    }
    image_begin(&image, 12U, false);
    image_put(&image, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&image, 2U, 1U);
    fixture_program_sector(test_device, 11U, &image);
    fkv_anchor_encode(&anchor, slot);
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_program(test_device, (size_t)(FIXTURE_SECTOR_COUNT - 2U) * FIXTURE_SECTOR_SIZE_BYTES,
                     slot, sizeof(slot)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_operation_observer(test_device, log_reads, &reads));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
    for (size_t sector = 0U; sector <= 10U; ++sector) {
        TEST_ASSERT_TRUE(reads.read[sector]);
    }
    for (size_t sector = 11U; sector < FIXTURE_SECTOR_COUNT - 2U; ++sector) {
        TEST_ASSERT_FALSE(reads.read[sector]);
    }
}

/* The walk also stops after the sector numbered UINT32_MAX, since no sector can be numbered above
 * it. The anchor names sector 0, a snapshot of key k with sequence UINT32_MAX - 1, and sector 1,
 * with sequence UINT32_MAX, puts key j. The walk joins both sectors and reads no header after them,
 * though its span would reach UINT32_MAX - 1 + 10. The open's snapshot would need a number above
 * UINT32_MAX, so the open writes nothing and reads no other data sector. */
static void test_open_walk_stops_after_the_largest_sequence_number(void)
{
    const struct fkv_anchor anchor = {.sequence = UINT32_MAX - 1U, .sector_index = 0U};
    uint8_t slot[FKV_ANCHOR_RECORD_BYTES];
    struct sector_image image;
    struct fkv_store store;
    struct read_sectors reads = {{false}};

    test_device = fixture_create_device();
    image_begin(&image, UINT32_MAX - 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    fixture_program_sector(test_device, 0U, &image);
    image_begin(&image, UINT32_MAX, false);
    image_put(&image, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&image, 2U, 1U);
    fixture_program_sector(test_device, 1U, &image);
    fkv_anchor_encode(&anchor, slot);
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_program(test_device, (size_t)(FIXTURE_SECTOR_COUNT - 2U) * FIXTURE_SECTOR_SIZE_BYTES,
                     slot, sizeof(slot)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_operation_observer(test_device, log_reads, &reads));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_value(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    TEST_ASSERT_TRUE(reads.read[0]);
    TEST_ASSERT_TRUE(reads.read[1]);
    for (size_t sector = 2U; sector < FIXTURE_SECTOR_COUNT - 2U; ++sector) {
        TEST_ASSERT_FALSE(reads.read[sector]);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_open_of_a_sealed_store_writes_a_snapshot_of_its_state);
    RUN_TEST(test_open_of_an_unsealed_store_writes_a_snapshot_that_its_session_continues);
    RUN_TEST(test_open_discards_a_torn_record_after_the_seal);
    RUN_TEST(test_a_commit_read_valid_then_torn_gives_the_same_content_at_both_opens);
    RUN_TEST(test_open_snapshot_keeps_the_chain_that_a_later_open_reads_again);
    RUN_TEST(test_cut_at_each_write_of_the_open_snapshot_leaves_the_recovered_state);
    RUN_TEST(test_torn_erase_at_open_leaves_an_old_header_that_is_not_read);
    RUN_TEST(test_open_that_cannot_number_its_snapshot_opens_without_writing);
    RUN_TEST(test_open_cut_at_its_snapshot_erase_recovers_the_state);
    RUN_TEST(test_open_walks_from_the_newest_anchor_when_an_anchor_slot_is_torn);
    RUN_TEST(test_open_of_a_formatted_store_reads_only_the_first_data_sector);
    RUN_TEST(test_open_skips_one_anchor_slot_before_its_next_anchor);
    RUN_TEST(test_open_walk_stops_at_the_span_of_its_anchor);
    RUN_TEST(test_open_walk_stops_after_the_largest_sequence_number);
    return UNITY_END();
}
