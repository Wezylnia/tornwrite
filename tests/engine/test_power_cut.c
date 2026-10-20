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

/* Keys "j", "k" and "l", one byte each. */
static const uint8_t key_j[1] = {0x6AU};
static const uint8_t key_k[1] = {0x6BU};
static const uint8_t key_l[1] = {0x6CU};
static const uint8_t value_abc[3] = {0x61U, 0x62U, 0x63U};
static const uint8_t value_xyz[3] = {0x78U, 0x79U, 0x7AU};

/* The layout that allocation produces. The snapshot at index 8 has sequence 5. The sectors that
 * follow it have sequences 6 and 7, and index 0 is below the snapshot's index. The old state of the
 * store is key k = "abc", key j = "xyz" and key l = "xyz". */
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

/* The state of a recovered store is the old state or the empty store, and nothing between. */
static void expect_old_state_or_empty(struct fkv_store *store)
{
    uint8_t value[FKV_MAX_VALUE_BYTES] = {0U};
    size_t length = 0U;
    enum fkv_status status = fkv_get(store, key_k, sizeof(key_k), value, sizeof(value), &length);

    if (status == FKV_OK) {
        fixture_expect_value(store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
        fixture_expect_value(store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
        fixture_expect_value(store, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz));
        return;
    }
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, status);
    fixture_expect_absent(store, key_j, sizeof(key_j));
    fixture_expect_absent(store, key_l, sizeof(key_l));
}

struct erase_log {
    uint64_t operation_indices[FIXTURE_SECTOR_COUNT];
    size_t count;
};

static void log_erases(void *context, uint64_t operation_index, enum fsim_trace_operation operation,
                       uint64_t address_bytes, uint64_t length_bytes)
{
    struct erase_log *log = context;

    (void)address_bytes;
    (void)length_bytes;
    if (operation == FSIM_TRACE_OPERATION_ERASE && log->count < FIXTURE_SECTOR_COUNT) {
        log->operation_indices[log->count] = operation_index;
        log->count += 1U;
    }
}

/* Runs the format on the layout with a clean cut armed at cut_index. choice 0 leaves the erase
 * unstarted, and choice 1 completes it before the power is lost. Then reopens the flash and checks
 * the recovered state. */
static void expect_format_cut_leaves_old_state_or_empty(uint64_t cut_index, uint32_t choice)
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
    expect_old_state_or_empty(&store);
}

/* Format erases the valid sectors in sequence order, so the snapshot goes first and a cut after any
 * erase leaves either the old state or the empty store. Every erase of the format is cut, once with
 * the erase unstarted and once completed. */
static void test_format_cut_at_each_erase_leaves_the_old_state_or_the_empty_store(void)
{
    struct erase_log log = {{0U}, 0U};
    struct fkv_store store;
    struct fkv_flash_port port = {0};

    test_device = fixture_create_device();
    program_chain_with_low_index_successor(test_device);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_operation_observer(test_device, log_erases, &log));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    TEST_ASSERT_EQUAL(FIXTURE_SECTOR_COUNT, log.count);
    fsim_device_destroy(test_device);
    test_device = NULL;

    for (size_t erase = 0U; erase < log.count; ++erase) {
        expect_format_cut_leaves_old_state_or_empty(log.operation_indices[erase], 0U);
        fsim_device_destroy(test_device);
        test_device = NULL;
        expect_format_cut_leaves_old_state_or_empty(log.operation_indices[erase], 1U);
        fsim_device_destroy(test_device);
        test_device = NULL;
    }
}

/* Key "b" for the transaction. Key set masks name the keys that a recovered store holds. */
static const uint8_t key_b[1] = {0x62U};
#define KEY_SET_K (1U << 0)
#define KEY_SET_J (1U << 1)
#define KEY_SET_B (1U << 2)
#define KEY_SET_L (1U << 3)

/* The transaction counts that the fault tests program with the choice driver. */
#define COMMIT_VALUE_COUNT   9U
#define PUT_RECORD_OPERATION 1U

/* Expects exactly the keys named by keys to be present, with their literal values. */
static void expect_key_set(struct fkv_store *store, unsigned keys)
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

/* Reads the key set that a recovered store holds. Each present key is checked by expect_key_set. */
static unsigned key_set_of(struct fkv_store *store)
{
    uint8_t value[FKV_MAX_VALUE_BYTES] = {0U};
    size_t length = 0U;
    unsigned keys = 0U;

    if (fkv_get(store, key_k, sizeof(key_k), value, sizeof(value), &length) == FKV_OK) {
        keys |= KEY_SET_K;
    }
    if (fkv_get(store, key_j, sizeof(key_j), value, sizeof(value), &length) == FKV_OK) {
        keys |= KEY_SET_J;
    }
    if (fkv_get(store, key_b, sizeof(key_b), value, sizeof(value), &length) == FKV_OK) {
        keys |= KEY_SET_B;
    }
    if (fkv_get(store, key_l, sizeof(key_l), value, sizeof(value), &length) == FKV_OK) {
        keys |= KEY_SET_L;
    }
    return keys;
}

/* Formats the test device and puts key k, so that the store holds key k in an open session. */
static void populate_store(struct fsim_device *device, struct fkv_store *store)
{
    struct fkv_flash_port port = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(store, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, key_k, sizeof(key_k), value_abc, sizeof(value_abc)));
}

static uint64_t device_operation_count(const struct fsim_device *device)
{
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    return stats.operation_count;
}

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

/* Runs the operation with a clean cut at each of its flash operations, once with the cut operation
 * unstarted (choice 0) and once completed (choice 1). After each cut the store is reopened, and its
 * key set must be the set before or the set after the operation. */
static void expect_clean_cut_at_each_operation(fixture_operation operation,
                                               uint64_t expected_operations, unsigned before_keys,
                                               unsigned after_keys)
{
    struct fsim_device *device = NULL;
    struct fkv_store store;
    struct fkv_store reopened;
    uint64_t base = 0U;
    uint64_t operation_count = 0U;
    unsigned recovered = 0U;

    device = fixture_create_device();
    populate_store(device, &store);
    base = device_operation_count(device);
    TEST_ASSERT_EQUAL(FKV_OK, operation(&store));
    operation_count = device_operation_count(device) - base;
    TEST_ASSERT_EQUAL(expected_operations, operation_count);
    fsim_device_destroy(device);

    for (uint64_t cut = 1U; cut <= operation_count; ++cut) {
        for (uint32_t choice = 0U; choice < 2U; ++choice) {
            struct choice_driver *choices = NULL;

            device = fixture_create_device();
            populate_store(device, &store);
            base = device_operation_count(device);
            TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(&choice, 1U, &choices));
            TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                                  fsim_device_arm_clean_cut(device, base + cut, choices));
            choice_driver_destroy(choices);
            TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, operation(&store));
            TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
            TEST_ASSERT_EQUAL(FKV_OK, fixture_open(device, &reopened));
            recovered = key_set_of(&reopened);
            TEST_ASSERT_TRUE(recovered == before_keys || recovered == after_keys);
            expect_key_set(&reopened, recovered);
            fsim_device_destroy(device);
        }
    }
    device = NULL;
}

/* A put that is cut at any of its two program operations, the record and the commit, leaves the
 * store with key k alone or with keys k and j. */
static void test_clean_cut_at_each_operation_of_a_put_leaves_before_or_after(void)
{
    expect_clean_cut_at_each_operation(put_key_j, 2U, KEY_SET_K, KEY_SET_K | KEY_SET_J);
}

/* A three-operation transaction is written only at its commit, so every flash operation of the
 * commit is cut. The store holds key k before the transaction, and keys b and l after it. */
static void test_clean_cut_at_each_operation_of_a_transaction_leaves_before_or_after(void)
{
    expect_clean_cut_at_each_operation(transaction_without_k, 4U, KEY_SET_K, KEY_SET_B | KEY_SET_L);
}

/* A close writes only the seal, and the seal does not change the keys. A cut at the seal leaves
 * key k in either case. */
static void test_clean_cut_at_each_operation_of_a_close_leaves_the_same_keys(void)
{
    expect_clean_cut_at_each_operation(close_store, 1U, KEY_SET_K, KEY_SET_K);
}

/* Puts key j with a torn program of its commit. The commit is the second program operation after
 * the populated store. Choice 15 completes the first 15 bytes, and the 8 eligible bits of the last
 * byte take the value 1, programmed, so the commit reads valid. */
static void test_torn_commit_that_reads_valid_is_acknowledged(void)
{
    struct fkv_store store;
    struct fkv_store reopened;
    struct choice_driver *choices = NULL;
    uint32_t values[COMMIT_VALUE_COUNT] = {15U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
    uint64_t base = 0U;

    test_device = fixture_create_device();
    populate_store(test_device, &store);
    base = device_operation_count(test_device);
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
    uint32_t values[COMMIT_VALUE_COUNT] = {15U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    uint64_t base = 0U;

    test_device = fixture_create_device();
    populate_store(test_device, &store);
    base = device_operation_count(test_device);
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
    uint32_t values[COMMIT_VALUE_COUNT] = {5U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    uint64_t base = 0U;

    test_device = fixture_create_device();
    populate_store(test_device, &store);
    base = device_operation_count(test_device);
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(values, COMMIT_VALUE_COUNT, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_program(test_device, base + 1U, choices));
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, put_key_j(&store));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    expect_key_set(&reopened, KEY_SET_K);
}

/* A new snapshot is written into a free sector that still holds an older valid header, a
 * sequence-1 sector with key j. Its erase is torn with every bit unchanged, so the old header and
 * its record stay readable. Recovery must not read the old sector, so key j stays absent. */
static void test_torn_erase_of_a_fresh_sector_keeps_the_old_header_readable(void)
{
    static uint32_t unchanged_erase_values[FIXTURE_SECTOR_SIZE_BYTES * 8U];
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
    fixture_program_sector(test_device, 0U, &image);
    image_begin(&image, 1U, false);
    image_put(&image, 1U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&image, 1U, 1U);
    fixture_program_sector(test_device, 1U, &image);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    base = device_operation_count(test_device);

    for (size_t index = 0U; index < FIXTURE_SECTOR_SIZE_BYTES * 8U; ++index) {
        unchanged_erase_values[index] = 1U;
    }
    TEST_ASSERT_EQUAL(
        CHOICE_STATUS_OK,
        choice_create_replay(unchanged_erase_values, FIXTURE_SECTOR_SIZE_BYTES * 8U, &choices));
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

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_cut_at_each_erase_leaves_the_old_state_or_the_empty_store);
    RUN_TEST(test_clean_cut_at_each_operation_of_a_put_leaves_before_or_after);
    RUN_TEST(test_clean_cut_at_each_operation_of_a_transaction_leaves_before_or_after);
    RUN_TEST(test_clean_cut_at_each_operation_of_a_close_leaves_the_same_keys);
    RUN_TEST(test_torn_commit_that_reads_valid_is_acknowledged);
    RUN_TEST(test_torn_commit_that_reads_torn_is_not_acknowledged);
    RUN_TEST(test_torn_put_record_leaves_the_transaction_unacknowledged);
    RUN_TEST(test_torn_erase_of_a_fresh_sector_keeps_the_old_header_readable);
    return UNITY_END();
}
