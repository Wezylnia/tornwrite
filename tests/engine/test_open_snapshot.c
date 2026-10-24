#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/trace.h>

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
#define UNSTABLE_READ_VALUE_COUNT 16U
static const uint32_t valid_then_torn_reads[UNSTABLE_READ_VALUE_COUNT] = {
    0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};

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

/* A session that ended with a seal needs no snapshot at open: the open only reads. */
static void test_open_of_a_sealed_store_writes_nothing(void)
{
    struct fkv_store session;
    struct fkv_store store;

    format_and_put_k(FIXTURE_SECTOR_COUNT, &session);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&session));
    start_write_log();
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL_UINT64(0U, test_writes.count);
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
}

/* An open of a session left without a seal writes a snapshot: the erase of sector 1, its header
 * with sequence 2, the put of key k and the commit, four writes. The session has then started, so
 * a put appends its record and commit to sector 1, and the close seals it there. The next open
 * finds the seal and writes nothing. */
static void test_open_of_an_unsealed_store_writes_a_snapshot_that_its_session_continues(void)
{
    struct fkv_store session;
    struct fkv_store store;
    struct fkv_store reopened;

    format_and_put_k(FIXTURE_SECTOR_COUNT, &session);
    start_write_log();
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL_UINT64(4U, test_writes.count);
    expect_sector_header(1U, 2U, true);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL_UINT64(6U, test_writes.count);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL_UINT64(7U, test_writes.count);
    expect_sector_erased(2U);

    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    TEST_ASSERT_EQUAL_UINT64(7U, test_writes.count);
    fixture_expect_value(&reopened, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_value(&reopened, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
}

/* A seal followed by a torn record does not end the session cleanly. No choice sequence produces
 * this pattern, because nothing is written after a seal in its sector, so the record is damaged by
 * hand. The open writes its snapshot of key k: an erase, a header, a put and a commit. */
static void test_open_writes_a_snapshot_when_a_torn_record_follows_the_seal(void)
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
    TEST_ASSERT_EQUAL_UINT64(4U, test_writes.count);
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

/* Session A puts key k and closes, so sector 0 holds a sealed chain. Session B opens, which writes
 * nothing, and puts key j. That first write erases sector 1, writes its header, the snapshot's put
 * of k and the snapshot's commit. The commit, the fourth operation, is torn so that its last 8
 * bits are unstable, and the first read of them sees a valid commit, the second a torn one. */
static void leave_an_unstable_snapshot_commit(size_t sector_count)
{
    struct fkv_store session;

    format_and_put_k(sector_count, &session);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&session));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &session));
    cut_with_an_unstable_commit(&session, 4U);
    attach_reads(valid_then_torn_reads, UNSTABLE_READ_VALUE_COUNT);
}

/* The first open reads the unstable commit as valid and starts from the snapshot in sector 1. That
 * commit is the last record of the chain, so a later open may read it as torn and fall back to the
 * chain of sector 0. The open snapshot therefore leaves sector 0 alone and goes to sector 2. A cut
 * after the erase of sector 2 fails the open. The second open reads the commit as torn, rejects
 * sector 1, and recovers key k from sector 0. */
static void test_open_snapshot_keeps_the_chain_that_a_later_open_may_fall_back_to(void)
{
    static const uint32_t after_the_erase = 1U;
    struct fkv_store store;
    struct choice_driver *choices = NULL;
    uint64_t first_write = 0U;

    leave_an_unstable_snapshot_commit(FIXTURE_SECTOR_COUNT);
    start_write_log();
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL_UINT64(2U * FIXTURE_SECTOR_SIZE_BYTES, test_writes.first_address);
    first_write = test_writes.first_index;
    destroy_test_device();

    leave_an_unstable_snapshot_commit(FIXTURE_SECTOR_COUNT);
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(&after_the_erase, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_clean_cut(test_device, first_write, choices));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
}

/* Three sectors hold an unsealed chain that an open must keep whole: sector 0 a snapshot of key k
 * with sequence 1, sector 1 a put of key j with sequence 2, and sector 2 a snapshot of keys j and k
 * with sequence 3 whose commit is its last record. The open starts from sector 2 and, because that
 * commit is the last record, protects the older chain, sectors 0 and 1. No sector is left for the
 * open's snapshot, so the open returns NO_SPACE and writes nothing, the second time as well. The
 * chain limit of three sectors is 1, so no write of the engine leaves an older chain of two
 * sectors; the image is programmed by hand. */
static void test_open_returns_no_space_when_every_free_sector_is_protected(void)
{
    struct sector_image image;
    struct fkv_store store;

    test_device = fixture_create_sized_device(FIXTURE_SECTOR_SIZE_BYTES, 3U);
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    fixture_program_sector(test_device, 0U, &image);
    image_begin(&image, 2U, false);
    image_put(&image, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&image, 2U, 1U);
    fixture_program_sector(test_device, 1U, &image);
    image_begin(&image, 3U, true);
    image_put(&image, 3U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_put(&image, 3U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 3U, 2U);
    fixture_program_sector(test_device, 2U, &image);
    start_write_log();
    TEST_ASSERT_EQUAL(FKV_NO_SPACE, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL(FKV_NO_SPACE, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL_UINT64(0U, test_writes.count);
}

/* The protected chain includes the sectors that join the older snapshot. With three sectors, index
 * 0 holds a snapshot of key k with sequence 1, and index 1 a put of key j with sequence 2 and a
 * seal. The first write of the next session puts its snapshot of j and k into index 2. Its commit,
 * the fifth operation after the erase, the header and two puts, is torn with unstable bits. The
 * first open reads that commit as valid: index 2 is the chain and indexes 0 and 1 are protected,
 * so the open returns NO_SPACE and writes nothing. The second open reads the commit as torn and
 * recovers both keys from indexes 0 and 1. */
static void test_open_protects_every_sector_of_the_older_chain(void)
{
    struct sector_image image;
    struct fkv_store session;
    struct fkv_store store;

    test_device = fixture_create_sized_device(FIXTURE_SECTOR_SIZE_BYTES, 3U);
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    fixture_program_sector(test_device, 0U, &image);
    image_begin(&image, 2U, false);
    image_put(&image, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&image, 2U, 1U);
    image_seal(&image, 2U);
    fixture_program_sector(test_device, 1U, &image);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &session));
    cut_with_an_unstable_commit(&session, 5U);
    attach_reads(valid_then_torn_reads, UNSTABLE_READ_VALUE_COUNT);

    start_write_log();
    TEST_ASSERT_EQUAL(FKV_NO_SPACE, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL_UINT64(0U, test_writes.count);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL_UINT64(0U, test_writes.count);
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_value(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
}

/* The open of an unsealed session writes four operations. A clean cut at any of them, with the
 * write unstarted (choice 0) or completed (choice 1), fails the open, and the next open recovers
 * key k. */
static void test_cut_at_each_write_of_the_open_snapshot_leaves_the_recovered_state(void)
{
    struct fkv_store session;
    struct fkv_store store;
    uint64_t first_write = 0U;

    format_and_put_k(FIXTURE_SECTOR_COUNT, &session);
    start_write_log();
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL_UINT64(4U, test_writes.count);
    first_write = test_writes.first_index;
    destroy_test_device();

    for (uint64_t write = 0U; write < 4U; ++write) {
        for (uint32_t choice = 0U; choice < 2U; ++choice) {
            struct choice_driver *choices = NULL;

            format_and_put_k(FIXTURE_SECTOR_COUNT, &session);
            TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(&choice, 1U, &choices));
            TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                                      test_device, first_write + write, choices));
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

/* The open snapshot frees the sectors of the old chain, and allocation reaches them again in cyclic
 * order. On four sectors, whose chain limit is 2, index 0 holds a snapshot of key k with sequence 1
 * and index 1 a put of key j with sequence 2, without a seal. The open writes its snapshot to index
 * 2, the next after the chain, with sequence 3: a header and three 16-byte records, 64 bytes. Each
 * put of key k with a 64-byte value then takes a 77-byte record and a 16-byte commit, 93 bytes, so
 * puts 0 to 42 fill index 2 up to byte 4063. Put 43 takes index 3 with sequence 4, and puts 43 to
 * 85 fill it up to byte 16 + 43 * 93 = 4015. The chain, indices 2 and 3, is then at its limit, so
 * put 86 compacts into index 0, the next in cyclic order and a sector of the old chain, with
 * sequence 5. Index 1 keeps its header. */
static void test_sectors_of_the_old_chain_are_reused_after_the_open_snapshot(void)
{
    struct sector_image image;
    struct fkv_store store;
    struct fkv_store reopened;
    uint8_t value[FKV_MAX_VALUE_BYTES];
    uint8_t expected[FKV_MAX_VALUE_BYTES];

    test_device = fixture_create_sized_device(FIXTURE_SECTOR_SIZE_BYTES, 4U);
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    fixture_program_sector(test_device, 0U, &image);
    image_begin(&image, 2U, false);
    image_put(&image, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&image, 2U, 1U);
    fixture_program_sector(test_device, 1U, &image);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    expect_sector_header(2U, 3U, true);

    memset(value, 0x58, sizeof(value));
    for (uint8_t put = 0U; put < 86U; ++put) {
        value[0] = put;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value, sizeof(value)));
    }
    expect_sector_header(3U, 4U, false);
    expect_sector_header(0U, 1U, true);
    value[0] = 86U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value, sizeof(value)));
    expect_sector_header(0U, 5U, true);
    expect_sector_header(1U, 2U, false);

    memset(expected, 0x58, sizeof(expected));
    expected[0] = 0x56U;
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), expected, sizeof(expected));
    fixture_expect_value(&reopened, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
}

/* Programs an unsealed snapshot of key k with the given numbers at index 0. Its open must write a
 * snapshot, which needs a sequence number and a transaction number. When the counter is used up,
 * the open returns NO_SPACE before any write and the store stays closed. */
static void expect_open_refused_for_numbers(uint32_t sequence, uint32_t transaction)
{
    struct sector_image image;
    struct fkv_store store;
    uint8_t value[1] = {0U};
    size_t length = 0U;

    test_device = fixture_create_device();
    image_begin(&image, sequence, true);
    image_put(&image, transaction, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, transaction, 1U);
    fixture_program_sector(test_device, 0U, &image);
    start_write_log();
    TEST_ASSERT_EQUAL(FKV_NO_SPACE, fixture_open(test_device, &store));
    TEST_ASSERT_EQUAL_UINT64(0U, test_writes.count);
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN,
                      fkv_get(&store, key_k, sizeof(key_k), value, sizeof(value), &length));
    destroy_test_device();
}

static void test_open_that_cannot_number_its_snapshot_returns_no_space_without_writing(void)
{
    expect_open_refused_for_numbers(UINT32_MAX, 5U);
    expect_open_refused_for_numbers(1U, UINT32_MAX);
}

/* An open whose snapshot is cut keeps its progress. Key k is in an unsealed session in sector 0, so
 * each open writes a snapshot into sector 1, the next after the chain. The first open reads the 16
 * headers and 7 times in sector 0, then erases sector 1 and programs its header, its 25th flash
 * operation; a cut that completes the header leaves sector 1 a snapshot without records. The next
 * opens also read that sector's first slot, so their header is the 26th operation. After three such
 * cuts the fourth open completes. Each open erased sector 1 once, five erases with the format's,
 * sector 0 has the two of the format and the first session, and no other sector is erased again. */
static void test_opens_cut_at_their_snapshot_erase_the_same_sector_once_each(void)
{
    static const uint64_t header_operations[3] = {25U, 26U, 26U};
    static const uint64_t expected_erases[FIXTURE_SECTOR_COUNT] = {2U, 5U, 1U, 1U, 1U, 1U, 1U, 1U,
                                                                   1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
    const uint32_t completed = 1U;
    uint64_t erases[FIXTURE_SECTOR_COUNT] = {0U};
    struct fkv_store session;
    struct fkv_store store;

    format_and_put_k(FIXTURE_SECTOR_COUNT, &session);
    for (size_t open = 0U; open < 3U; ++open) {
        struct choice_driver *choices = NULL;

        TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(&completed, 1U, &choices));
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                              fsim_device_arm_clean_cut(test_device,
                                                        fixture_operation_count(test_device) +
                                                            header_operations[open],
                                                        choices));
        choice_driver_destroy(choices);
        TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fixture_open(test_device, &store));
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    }
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    for (size_t sector = 0U; sector < FIXTURE_SECTOR_COUNT; ++sector) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                              fsim_get_erase_count(test_device, sector, &erases[sector]));
    }
    TEST_ASSERT_EQUAL_UINT64_ARRAY(expected_erases, erases, FIXTURE_SECTOR_COUNT);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_open_of_a_sealed_store_writes_nothing);
    RUN_TEST(test_open_of_an_unsealed_store_writes_a_snapshot_that_its_session_continues);
    RUN_TEST(test_open_writes_a_snapshot_when_a_torn_record_follows_the_seal);
    RUN_TEST(test_a_commit_read_valid_then_torn_gives_the_same_content_at_both_opens);
    RUN_TEST(test_open_snapshot_keeps_the_chain_that_a_later_open_may_fall_back_to);
    RUN_TEST(test_open_returns_no_space_when_every_free_sector_is_protected);
    RUN_TEST(test_open_protects_every_sector_of_the_older_chain);
    RUN_TEST(test_cut_at_each_write_of_the_open_snapshot_leaves_the_recovered_state);
    RUN_TEST(test_torn_erase_at_open_leaves_an_old_header_that_is_not_read);
    RUN_TEST(test_sectors_of_the_old_chain_are_reused_after_the_open_snapshot);
    RUN_TEST(test_open_that_cannot_number_its_snapshot_returns_no_space_without_writing);
    RUN_TEST(test_opens_cut_at_their_snapshot_erase_the_same_sector_once_each);
    return UNITY_END();
}
