#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/trace.h>

#include "engine_fixture.h"

static struct fsim_device *test_device = NULL;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Keys "b", "j", "k" and "l", one byte each. Key set masks name the keys that a recovered store
 * holds. */
static const uint8_t key_b[1] = {0x62U};
static const uint8_t key_j[1] = {0x6AU};
static const uint8_t key_k[1] = {0x6BU};
static const uint8_t key_l[1] = {0x6CU};
static const uint8_t value_abc[3] = {0x61U, 0x62U, 0x63U};
static const uint8_t value_xyz[3] = {0x78U, 0x79U, 0x7AU};
#define KEY_SET_EMPTY 0U
#define KEY_SET_K     (1U << 0)
#define KEY_SET_J     (1U << 1)
#define KEY_SET_B     (1U << 2)
#define KEY_SET_L     (1U << 3)

/* The transaction counts that the fault tests program with the choice driver. */
#define COMMIT_VALUE_COUNT   9U
#define PUT_RECORD_OPERATION 1U

/* Expects exactly the keys named by keys to be present: k and b hold "abc", j and l hold "xyz". */
static void expect_key_set(const struct fkv_store *store, unsigned keys)
{
    if ((keys & KEY_SET_K) != 0U) {
        fixture_expect_value(store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    } else {
        fixture_expect_absent(store, key_k, sizeof(key_k));
    }
    if ((keys & KEY_SET_J) != 0U) {
        fixture_expect_value(store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    } else {
        fixture_expect_absent(store, key_j, sizeof(key_j));
    }
    if ((keys & KEY_SET_B) != 0U) {
        fixture_expect_value(store, key_b, sizeof(key_b), value_abc, sizeof(value_abc));
    } else {
        fixture_expect_absent(store, key_b, sizeof(key_b));
    }
    if ((keys & KEY_SET_L) != 0U) {
        fixture_expect_value(store, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz));
    } else {
        fixture_expect_absent(store, key_l, sizeof(key_l));
    }
}

/* The layout that allocation produces. The snapshot at index 8 has sequence 5. The sectors that
 * follow it have sequences 6 and 7, and index 0 is below the snapshot's index. The old state of the
 * store is key k = "abc", key j = "xyz" and key l = "xyz". */
#define OLD_CHAIN_KEYS (KEY_SET_K | KEY_SET_J | KEY_SET_L)

static void program_chain_with_low_index_successor(struct fsim_device *device)
{
    struct sector_image image;

    image_begin(&image, 5U, true);
    image_put(&image, 5U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 5U, 1U);
    fixture_program_sector(device, 8U, &image);
    image_begin(&image, 6U, false);
    image_put(&image, 6U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&image, 6U, 1U);
    fixture_program_sector(device, 0U, &image);
    image_begin(&image, 7U, false);
    image_put(&image, 7U, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz));
    image_commit(&image, 7U, 1U);
    fixture_program_sector(device, 9U, &image);
}

/* The operation index and the sector of each erase, in order. */
struct erase_log {
    uint64_t operation_indices[FIXTURE_SECTOR_COUNT];
    size_t sectors[FIXTURE_SECTOR_COUNT];
    size_t count;
};

static void log_erases(void *context, uint64_t operation_index, enum fsim_trace_operation operation,
                       uint64_t address_bytes, uint64_t length_bytes)
{
    struct erase_log *log = context;

    (void)length_bytes;
    if (operation == FSIM_TRACE_OPERATION_ERASE && log->count < FIXTURE_SECTOR_COUNT) {
        log->operation_indices[log->count] = operation_index;
        log->sectors[log->count] = (size_t)(address_bytes / FIXTURE_SECTOR_SIZE_BYTES);
        log->count += 1U;
    }
}

/* Formats the layout once without faults and logs its erases. */
static void log_format_erases(struct erase_log *log)
{
    struct fkv_store store;
    struct fkv_flash_port port = {0};

    test_device = fixture_create_device();
    program_chain_with_low_index_successor(test_device);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_operation_observer(test_device, log_erases, log));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Runs the format on the layout with a clean cut armed at cut_index. choice 0 leaves the erase
 * unstarted, and choice 1 completes it before the power is lost. Then reopens the flash and checks
 * that the recovered store holds exactly expected_keys. */
static void expect_format_cut_to_recover(uint64_t cut_index, uint32_t choice,
                                         unsigned expected_keys)
{
    struct fkv_store store;
    struct fkv_flash_port port = {0};
    struct choice_driver *choices = NULL;
    uint32_t selected = choice;

    test_device = fixture_create_device();
    program_chain_with_low_index_successor(test_device);
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(&selected, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_clean_cut(test_device, cut_index, choices));
    choice_driver_destroy(choices);

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_format(&store, &port));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    expect_key_set(&store, expected_keys);
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Format erases the two anchor sectors first, then the valid sectors in sequence order: the
 * snapshot at index 8, then index 0, then index 9, then the erased sectors in index order. Until
 * the snapshot is erased, the old state is recovered, from the data sectors when the anchors are
 * gone; once it is erased, no snapshot is acknowledged, so the store is empty. */
static void test_format_cut_at_each_erase_leaves_the_old_state_or_the_empty_store(void)
{
    struct erase_log log = {{0U}, {0U}, 0U};

    log_format_erases(&log);
    TEST_ASSERT_EQUAL(FIXTURE_SECTOR_COUNT, log.count);
    TEST_ASSERT_EQUAL_UINT(14U, log.sectors[0]);
    TEST_ASSERT_EQUAL_UINT(15U, log.sectors[1]);
    TEST_ASSERT_EQUAL_UINT(8U, log.sectors[2]);
    TEST_ASSERT_EQUAL_UINT(0U, log.sectors[3]);
    TEST_ASSERT_EQUAL_UINT(9U, log.sectors[4]);
    TEST_ASSERT_EQUAL_UINT(1U, log.sectors[5]);

    for (size_t erase = 0U; erase < log.count; ++erase) {
        const unsigned unstarted_keys = erase <= 2U ? OLD_CHAIN_KEYS : KEY_SET_EMPTY;
        const unsigned completed_keys = erase <= 1U ? OLD_CHAIN_KEYS : KEY_SET_EMPTY;

        expect_format_cut_to_recover(log.operation_indices[erase], 0U, unstarted_keys);
        expect_format_cut_to_recover(log.operation_indices[erase], 1U, completed_keys);
    }
}

/* The first erase of the format, the erase of the snapshot, is torn: the 128 bits of its header
 * keep their value and every other bit is erased. The header stays valid, but the snapshot has no
 * records, so no snapshot is acknowledged. The two later sectors of the old chain are still valid,
 * and the store opens empty instead of applying them. */
static void test_torn_erase_of_the_snapshot_during_format_opens_empty(void)
{
    static uint32_t erase_values[FIXTURE_SECTOR_BIT_COUNT];
    struct erase_log log = {{0U}, {0U}, 0U};
    struct fkv_store store;
    struct fkv_flash_port port = {0};
    struct choice_driver *choices = NULL;
    struct fkv_sector_header header = {0U, false};
    uint8_t header_bytes[FKV_SECTOR_HEADER_BYTES] = {0U};

    log_format_erases(&log);
    for (size_t index = 0U; index < FIXTURE_SECTOR_BIT_COUNT; ++index) {
        erase_values[index] = index < (size_t)FKV_SECTOR_HEADER_BYTES * 8U ? 1U : 0U;
    }
    test_device = fixture_create_device();
    program_chain_with_low_index_successor(test_device);
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK,
                      choice_create_replay(erase_values, FIXTURE_SECTOR_BIT_COUNT, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_erase(
                                              test_device, log.operation_indices[2], 8U, choices));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_format(&store, &port));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, (size_t)8U * FIXTURE_SECTOR_SIZE_BYTES,
                                    header_bytes, sizeof(header_bytes)));
    TEST_ASSERT_EQUAL(FKV_SECTOR_VALID, fkv_sector_header_parse(header_bytes, &header));
    TEST_ASSERT_EQUAL_UINT32(5U, header.sequence);
    TEST_ASSERT_TRUE(header.snapshot);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    expect_key_set(&store, KEY_SET_EMPTY);
}

/* Formats the device and puts key k, so that the store holds key k in an open session. */
static void populate_open_session(struct fsim_device *device, struct fkv_store *store)
{
    struct fkv_flash_port port = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(store, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, key_k, sizeof(key_k), value_abc, sizeof(value_abc)));
}

/* Puts key k, closes the store and opens it again, so that the next write is the first write of a
 * new session. */
static void populate_new_session(struct fsim_device *device, struct fkv_store *store)
{
    populate_open_session(device, store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(store));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(device, store));
}

typedef void (*fixture_populate)(struct fsim_device *device, struct fkv_store *store);
typedef enum fkv_status (*fixture_operation)(struct fkv_store *store);

static enum fkv_status put_key_j(struct fkv_store *store)
{
    return fkv_put(store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
}

/* Puts key b, deletes key k and puts key l in one transaction. */
static enum fkv_status transaction_without_k(struct fkv_store *store)
{
    enum fkv_status status = fkv_transaction_begin(store);

    if (status == FKV_OK) {
        status = fkv_transaction_put(store, key_b, sizeof(key_b), value_abc, sizeof(value_abc));
    }
    if (status == FKV_OK) {
        status = fkv_transaction_delete(store, key_k, sizeof(key_k));
    }
    if (status == FKV_OK) {
        status = fkv_transaction_put(store, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz));
    }
    if (status == FKV_OK) {
        status = fkv_transaction_commit(store);
    }
    return status;
}

static enum fkv_status close_store(struct fkv_store *store)
{
    return fkv_close(store);
}

/* Counts the flash operations of the operation on a store that populate prepares, and checks the
 * count. */
static void expect_operation_count(fixture_populate populate, fixture_operation operation,
                                   uint64_t expected_operations)
{
    struct fkv_store store;
    uint64_t base = 0U;

    test_device = fixture_create_device();
    populate(test_device, &store);
    base = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_OK, operation(&store));
    TEST_ASSERT_EQUAL_UINT64(expected_operations, fixture_operation_count(test_device) - base);
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Runs the operation on a store that populate prepares, with a clean cut at each of its flash
 * operations, once with the cut operation unstarted (choice 0) and once completed (choice 1). After
 * each cut the store is reopened, and it must hold exactly the key set
 * expected_keys[2 * (cut - 1) + choice]. */
static void expect_clean_cut_at_each_operation(fixture_populate populate,
                                               fixture_operation operation,
                                               uint64_t operation_count,
                                               const unsigned *expected_keys)
{
    expect_operation_count(populate, operation, operation_count);
    for (uint64_t cut = 1U; cut <= operation_count; ++cut) {
        for (uint32_t choice = 0U; choice < 2U; ++choice) {
            struct fkv_store store;
            struct fkv_store reopened;
            struct choice_driver *choices = NULL;
            uint64_t base = 0U;

            test_device = fixture_create_device();
            populate(test_device, &store);
            base = fixture_operation_count(test_device);
            TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(&choice, 1U, &choices));
            TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                                  fsim_device_arm_clean_cut(test_device, base + cut, choices));
            choice_driver_destroy(choices);
            TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, operation(&store));
            TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
            TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
            expect_key_set(&reopened, expected_keys[(2U * (cut - 1U)) + choice]);
            fsim_device_destroy(test_device);
            test_device = NULL;
        }
    }
}

/* A put in an open session writes its record, then its commit. Only the completed commit adds key
 * j; every other cut leaves key k alone. */
static void test_clean_cut_at_each_operation_of_a_put_leaves_before_or_after(void)
{
    static const unsigned expected_keys[4] = {KEY_SET_K, KEY_SET_K, KEY_SET_K,
                                              KEY_SET_K | KEY_SET_J};

    expect_clean_cut_at_each_operation(populate_open_session, put_key_j, 2U, expected_keys);
}

/* The first write of a session writes six operations: the erase of a new sector, its snapshot
 * header, the snapshot's put of key k and its commit, then the put of key j and its commit. The
 * old chain stays intact until the snapshot is committed, and the snapshot holds the same key, so
 * only the completed last commit adds key j. */
static void test_clean_cut_at_each_operation_of_a_first_session_write_leaves_before_or_after(void)
{
    static const unsigned expected_keys[16] = {
        KEY_SET_K, KEY_SET_K, KEY_SET_K, KEY_SET_K,
        KEY_SET_K, KEY_SET_K, KEY_SET_K, KEY_SET_K,
        KEY_SET_K, KEY_SET_K, KEY_SET_K, KEY_SET_K,
        KEY_SET_K, KEY_SET_K, KEY_SET_K, KEY_SET_K | KEY_SET_J};

    expect_clean_cut_at_each_operation(populate_new_session, put_key_j, 8U, expected_keys);
}

/* A three-operation transaction is written only at its commit: its three records, then the commit.
 * The store holds key k before the transaction, and keys b and l only once the commit completes. */
static void test_clean_cut_at_each_operation_of_a_transaction_leaves_before_or_after(void)
{
    static const unsigned expected_keys[8] = {
        KEY_SET_K, KEY_SET_K, KEY_SET_K, KEY_SET_K,
        KEY_SET_K, KEY_SET_K, KEY_SET_K, KEY_SET_B | KEY_SET_L};

    expect_clean_cut_at_each_operation(populate_open_session, transaction_without_k, 4U,
                                       expected_keys);
}

/* A close writes only the seal, and the seal does not change the keys. A cut at the seal leaves
 * key k in either case. */
static void test_clean_cut_at_each_operation_of_a_close_leaves_the_same_keys(void)
{
    static const unsigned expected_keys[2] = {KEY_SET_K, KEY_SET_K};

    expect_clean_cut_at_each_operation(populate_open_session, close_store, 1U, expected_keys);
}

/* Puts key j with a torn program of its commit. The commit is the second program operation after
 * the populated store. Choice 15 completes the first 15 bytes, and the 8 eligible bits of the last
 * byte take the value 1, programmed, so the commit reads valid. */
static void test_torn_commit_that_reads_valid_is_acknowledged(void)
{
    struct fkv_store store;
    struct fkv_store reopened;
    struct choice_driver *choices = NULL;
    const uint32_t values[COMMIT_VALUE_COUNT] = {15U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
    uint64_t base = 0U;

    test_device = fixture_create_device();
    populate_open_session(test_device, &store);
    base = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(values, COMMIT_VALUE_COUNT, &choices));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_torn_program(test_device, base + PUT_RECORD_OPERATION + 1U, choices));
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, put_key_j(&store));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    expect_key_set(&reopened, KEY_SET_K | KEY_SET_J);
}

/* The same put with the last byte of its commit torn: the eight eligible bits keep their old value,
 * so the commit does not match its checksum and key j is not acknowledged. */
static void test_torn_commit_that_reads_torn_is_not_acknowledged(void)
{
    struct fkv_store store;
    struct fkv_store reopened;
    struct choice_driver *choices = NULL;
    const uint32_t values[COMMIT_VALUE_COUNT] = {15U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    uint64_t base = 0U;

    test_device = fixture_create_device();
    populate_open_session(test_device, &store);
    base = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(values, COMMIT_VALUE_COUNT, &choices));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_torn_program(test_device, base + PUT_RECORD_OPERATION + 1U, choices));
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, put_key_j(&store));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    expect_key_set(&reopened, KEY_SET_K);
}

/* Puts key j with the record torn after its first five bytes: the record cannot match its checksum,
 * recovery stops at it, and the commit is never written. */
static void test_torn_put_record_leaves_the_transaction_unacknowledged(void)
{
    struct fkv_store store;
    struct fkv_store reopened;
    struct choice_driver *choices = NULL;
    const uint32_t values[COMMIT_VALUE_COUNT] = {5U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    uint64_t base = 0U;

    test_device = fixture_create_device();
    populate_open_session(test_device, &store);
    base = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(values, COMMIT_VALUE_COUNT, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_program(test_device, base + 1U, choices));
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, put_key_j(&store));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    expect_key_set(&reopened, KEY_SET_K);
}

/* The snapshot at index 0 is sealed, so the open writes nothing. The first write then puts its new
 * snapshot into a free sector that still holds an older valid header, a sequence-1 sector with key
 * j. Its erase is torn with every bit unchanged, so the old header and its record stay readable.
 * Recovery must not read the old sector, so key j stays absent. */
static void test_torn_erase_of_a_fresh_sector_keeps_the_old_header_readable(void)
{
    static uint32_t unchanged_erase_values[FIXTURE_SECTOR_BIT_COUNT];
    struct sector_image image;
    struct fkv_store store;
    struct fkv_store reopened;
    struct fkv_flash_port port = {0};
    struct fkv_sector_header header = {0U, false};
    struct choice_driver *choices = NULL;
    uint8_t header_bytes[FKV_SECTOR_HEADER_BYTES] = {0U};
    uint64_t base = 0U;

    test_device = fixture_create_device();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    image_begin(&image, 2U, true);
    image_put(&image, 2U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 2U, 1U);
    image_seal(&image, 2U);
    fixture_program_sector(test_device, 0U, &image);
    image_begin(&image, 1U, false);
    image_put(&image, 1U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&image, 1U, 1U);
    fixture_program_sector(test_device, 1U, &image);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    base = fixture_operation_count(test_device);

    for (size_t index = 0U; index < FIXTURE_SECTOR_BIT_COUNT; ++index) {
        unchanged_erase_values[index] = 1U;
    }
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(unchanged_erase_values,
                                                             FIXTURE_SECTOR_BIT_COUNT, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_erase(test_device, base + 1U, 1U, choices));
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR,
                      fkv_put(&store, key_b, sizeof(key_b), value_abc, sizeof(value_abc)));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(test_device, FIXTURE_SECTOR_SIZE_BYTES,
                                                    header_bytes, sizeof(header_bytes)));
    TEST_ASSERT_EQUAL(FKV_SECTOR_VALID, fkv_sector_header_parse(header_bytes, &header));
    TEST_ASSERT_EQUAL_UINT32(1U, header.sequence);
    TEST_ASSERT_FALSE(header.snapshot);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    expect_key_set(&reopened, KEY_SET_K);
}

/* The bits of a torn erase that the choices name 0 are erased and the bits named 1 keep their
 * value. The first 128 bits, the 16-byte header, are erased and the others keep their value. */
static void choose_an_erased_header_and_the_rest_unchanged(uint32_t *values)
{
    for (size_t index = 0U; index < FIXTURE_SECTOR_BIT_COUNT; ++index) {
        values[index] = index < 128U ? 0U : 1U;
    }
}

/* A sealed session of key k is in sector 0, and sector 1 holds an older sector with sequence 9 and
 * a put of key j with a 64-byte value, which ends at byte 16 + 77 + 16 = 109. The first write of
 * the next session allocates sector 1, and its erase is torn: the header is erased and the rest
 * keeps the old bytes. The reopened store sees sector 1 as erased, and the next put allocates it
 * again: it erases it a second time, three erases with the format's, before it writes its snapshot
 * and the put, 80 bytes, so byte 100 of the old record reads 0xFF. */
static void test_sector_left_half_erased_by_a_cut_is_erased_again_before_its_next_use(void)
{
    static uint32_t erase_values[FIXTURE_SECTOR_BIT_COUNT];
    static const uint8_t erased_byte[1] = {0xFFU};
    uint8_t long_value[FKV_MAX_VALUE_BYTES];
    struct sector_image image;
    struct fkv_store store;
    struct fkv_store reopened;
    struct choice_driver *choices = NULL;
    uint64_t sector_one_erases = 0U;

    memset(long_value, 0x4A, sizeof(long_value));
    test_device = fixture_create_formatted_device(FIXTURE_SECTOR_COUNT, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    image_begin(&image, 9U, false);
    image_put(&image, 9U, key_j, sizeof(key_j), long_value, sizeof(long_value));
    image_commit(&image, 9U, 1U);
    fixture_program_sector(test_device, 1U, &image);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));

    choose_an_erased_header_and_the_rest_unchanged(erase_values);
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK,
                      choice_create_replay(erase_values, FIXTURE_SECTOR_BIT_COUNT, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_erase(
                              test_device, fixture_operation_count(test_device) + 2U, 1U, choices));
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR,
                      fkv_put(&store, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz)));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));

    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_put(&reopened, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_get_erase_count(test_device, 1U, &sector_one_erases));
    TEST_ASSERT_EQUAL_UINT64(3U, sector_one_erases);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 1U, 22U, true);
    fixture_expect_flash(test_device, FIXTURE_SECTOR_SIZE_BYTES + 100U, erased_byte, 1U);
    expect_key_set(&reopened, KEY_SET_K | KEY_SET_L);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_cut_at_each_erase_leaves_the_old_state_or_the_empty_store);
    RUN_TEST(test_torn_erase_of_the_snapshot_during_format_opens_empty);
    RUN_TEST(test_clean_cut_at_each_operation_of_a_put_leaves_before_or_after);
    RUN_TEST(test_clean_cut_at_each_operation_of_a_first_session_write_leaves_before_or_after);
    RUN_TEST(test_clean_cut_at_each_operation_of_a_transaction_leaves_before_or_after);
    RUN_TEST(test_clean_cut_at_each_operation_of_a_close_leaves_the_same_keys);
    RUN_TEST(test_torn_commit_that_reads_valid_is_acknowledged);
    RUN_TEST(test_torn_commit_that_reads_torn_is_not_acknowledged);
    RUN_TEST(test_torn_put_record_leaves_the_transaction_unacknowledged);
    RUN_TEST(test_torn_erase_of_a_fresh_sector_keeps_the_old_header_readable);
    RUN_TEST(test_sector_left_half_erased_by_a_cut_is_erased_again_before_its_next_use);
    return UNITY_END();
}
