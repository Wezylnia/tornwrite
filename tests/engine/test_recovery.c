#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashsim/trace.h>

#include "engine_fixture.h"

static struct fsim_device *test_device;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Key "a", "b", "j", "k" and "l", one byte each. */
static const uint8_t key_a[1] = {0x61U};
static const uint8_t key_b[1] = {0x62U};
static const uint8_t key_j[1] = {0x6AU};
static const uint8_t key_k[1] = {0x6BU};
static const uint8_t key_l[1] = {0x6CU};
static const uint8_t value_abc[3] = {0x61U, 0x62U, 0x63U};
static const uint8_t value_xyz[3] = {0x78U, 0x79U, 0x7AU};

static void create_test_device(void)
{
    test_device = fixture_create_device();
}

static void program_sector(size_t sector_index, const struct sector_image *image)
{
    fixture_program_sector(test_device, sector_index, image);
}

static enum fkv_status open_store(struct fkv_store *store)
{
    return fixture_open(test_device, store);
}

static void test_open_applies_an_acknowledged_put_of_the_snapshot(void)
{
    struct sector_image image;
    struct fkv_store store;

    create_test_device();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    program_sector(0U, &image);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
}

static void test_open_applies_a_delete_from_a_later_sector(void)
{
    struct sector_image snapshot;
    struct sector_image later;
    struct fkv_store store;

    create_test_device();
    image_begin(&snapshot, 1U, true);
    image_put(&snapshot, 1U, key_a, sizeof(key_a), value_abc, sizeof(value_abc));
    image_commit(&snapshot, 1U, 1U);
    program_sector(0U, &snapshot);
    image_begin(&later, 2U, false);
    image_delete(&later, 2U, key_a, sizeof(key_a));
    image_commit(&later, 2U, 1U);
    program_sector(1U, &later);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_absent(&store, key_a, sizeof(key_a));
}

/* The sectors are programmed in index order that differs from their sequence order. The records
 * apply in sequence order, so the delete of sequence 3 comes last and the key is absent. */
static void test_open_applies_sectors_in_sequence_order_not_sector_order(void)
{
    struct sector_image snapshot;
    struct sector_image newest;
    struct sector_image middle;
    struct fkv_store store;

    create_test_device();
    image_begin(&snapshot, 1U, true);
    image_put(&snapshot, 1U, key_a, sizeof(key_a), value_abc, sizeof(value_abc));
    image_commit(&snapshot, 1U, 1U);
    program_sector(0U, &snapshot);
    image_begin(&newest, 3U, false);
    image_delete(&newest, 3U, key_a, sizeof(key_a));
    image_commit(&newest, 3U, 1U);
    program_sector(1U, &newest);
    image_begin(&middle, 2U, false);
    image_put(&middle, 2U, key_a, sizeof(key_a), value_xyz, sizeof(value_xyz));
    image_commit(&middle, 2U, 1U);
    program_sector(2U, &middle);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_absent(&store, key_a, sizeof(key_a));
}

static void test_open_ignores_a_snapshot_whose_commit_is_damaged(void)
{
    struct sector_image image;
    struct fkv_store store;
    size_t commit_start = 0U;

    create_test_device();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    commit_start = image.length;
    image_commit(&image, 1U, 1U);
    image_damage_record(&image, commit_start);
    program_sector(0U, &image);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_absent(&store, key_k, sizeof(key_k));
}

/* Reading stops at the first torn record. The transaction after it is valid, but it is not read. */
static void test_open_stops_reading_a_sector_at_the_first_torn_record(void)
{
    struct sector_image image;
    struct fkv_store store;
    size_t torn_start = 0U;

    create_test_device();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    torn_start = image.length;
    image_put(&image, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_damage_record(&image, torn_start);
    image_put(&image, 3U, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz));
    image_commit(&image, 3U, 1U);
    program_sector(0U, &image);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
    fixture_expect_absent(&store, key_l, sizeof(key_l));
}

static void test_open_discards_puts_without_a_commit(void)
{
    struct sector_image image;
    struct fkv_store store;

    create_test_device();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    image_put(&image, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    program_sector(0U, &image);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
}

static void test_open_discards_puts_when_a_later_transaction_starts(void)
{
    struct sector_image image;
    struct fkv_store store;

    create_test_device();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    image_put(&image, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_put(&image, 3U, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz));
    image_commit(&image, 3U, 1U);
    program_sector(0U, &image);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
    fixture_expect_value(&store, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz));
}

/* Appends one operations record of transaction that holds the entries, in order. */
static void image_operations_record(struct sector_image *image, uint32_t transaction,
                                    const struct fkv_entry_ref *entries,
                                    const size_t *expected_bytes, size_t entry_count)
{
    uint8_t payload[FKV_OPERATIONS_MAX_PAYLOAD_BYTES];
    size_t payload_bytes = 0U;
    struct fkv_record record = {.transaction = transaction, .type = FKV_RECORD_OPERATIONS};

    for (size_t index = 0U; index < entry_count; ++index) {
        const size_t entry_bytes = fkv_entry_encode(&entries[index], &payload[payload_bytes]);

        TEST_ASSERT_EQUAL_size_t(expected_bytes[index], entry_bytes);
        payload_bytes += entry_bytes;
    }
    record.value = payload;
    record.value_length = (uint16_t)payload_bytes;
    image_append(image, &record);
}

/* A starting sector that is not a snapshot: its one operations record holds a put of key a, a
 * delete of key a and a put of key b, and its commit counts that one record. The delete ends the
 * candidate, so the sector is not accepted. The put of key a goes with the candidate, and the put
 * of key b is never applied, so the open recovers no key. */
static void test_open_refuses_a_starting_sector_whose_record_holds_a_delete(void)
{
    const struct fkv_entry_ref entries[3] = {
        {.key = key_a,
         .key_length = (uint8_t)sizeof(key_a),
         .value = value_abc,
         .value_length = (uint16_t)sizeof(value_abc),
         .is_delete = false},
        {.key = key_a, .key_length = (uint8_t)sizeof(key_a), .is_delete = true},
        {.key = key_b,
         .key_length = (uint8_t)sizeof(key_b),
         .value = value_xyz,
         .value_length = (uint16_t)sizeof(value_xyz),
         .is_delete = false},
    };
    /* The encoded entries: a put of key a and value abc is 4 + 1 + 3 bytes, a delete of key a is
     * 4 + 1 bytes, and a put of key b and value xyz is 4 + 1 + 3 bytes. */
    const size_t entry_sizes[3] = {8U, 5U, 8U};
    struct sector_image image;
    struct fkv_store store;

    create_test_device();
    image_begin(&image, 1U, true);
    image_operations_record(&image, 1U, entries, entry_sizes, 3U);
    image_commit(&image, 1U, 1U);
    program_sector(0U, &image);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_absent(&store, key_a, sizeof(key_a));
    fixture_expect_absent(&store, key_b, sizeof(key_b));
}

/* A transaction lies in one sector. Sector 0 ends after a put of key j in transaction 2 without its
 * commit, and sector 1, the next sector of the chain, starts with a commit of transaction 2 for one
 * operation. The end of sector 0 discards the put, so that commit counts no operation and key j
 * stays absent. The engine never splits a transaction, so these bytes are programmed by hand. */
static void test_open_discards_puts_without_a_commit_at_the_end_of_their_sector(void)
{
    struct sector_image first;
    struct sector_image second;
    struct fkv_store store;

    create_test_device();
    image_begin(&first, 1U, true);
    image_put(&first, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&first, 1U, 1U);
    image_put(&first, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    program_sector(0U, &first);
    image_begin(&second, 2U, false);
    image_commit(&second, 2U, 1U);
    program_sector(1U, &second);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
}

static void test_open_refuses_a_commit_whose_count_does_not_match(void)
{
    struct sector_image image;
    struct fkv_store store;

    create_test_device();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    image_put(&image, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&image, 2U, 2U);
    program_sector(0U, &image);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
}

/* The newer snapshot has no commit, so it is not acknowledged; the older one is the start. */
static void test_open_takes_the_newest_acknowledged_snapshot(void)
{
    struct sector_image older;
    struct sector_image newer;
    struct fkv_store store;

    create_test_device();
    image_begin(&older, 1U, true);
    image_put(&older, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&older, 1U, 1U);
    program_sector(0U, &older);
    image_begin(&newer, 2U, true);
    image_put(&newer, 2U, key_k, sizeof(key_k), value_xyz, sizeof(value_xyz));
    program_sector(1U, &newer);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
}

/* Sector 0 is older than the acknowledged snapshot in sector 1, so its records are not read. */
static void test_open_ignores_sectors_older_than_the_newest_acknowledged_snapshot(void)
{
    struct sector_image older;
    struct sector_image snapshot;
    struct fkv_store store;

    create_test_device();
    image_begin(&older, 1U, false);
    image_put(&older, 1U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&older, 1U, 1U);
    program_sector(0U, &older);
    image_begin(&snapshot, 2U, true);
    image_put(&snapshot, 2U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&snapshot, 2U, 1U);
    program_sector(1U, &snapshot);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
}

/* A header with a damaged checksum is garbage: the sector is free, and the next write erases it. */
static void test_open_treats_a_damaged_sector_header_as_free_space(void)
{
    struct sector_image image;
    struct fkv_store store;
    struct fkv_store reopened;

    create_test_device();
    image_begin(&image, 1U, true);
    image.bytes[FKV_SECTOR_HEADER_BYTES - 4U] ^= 0x01U;
    program_sector(0U, &image);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_absent(&store, key_k, sizeof(key_k));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_OK, open_store(&reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
}

static void test_round_trip_through_close_and_open(void)
{
    struct fkv_store store;
    struct fkv_store reopened;

    create_test_device();
    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(
        FKV_OK, fkv_transaction_put(&store, key_b, sizeof(key_b), value_abc, sizeof(value_abc)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_delete(&store, key_j, sizeof(key_j)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_value(&reopened, key_b, sizeof(key_b), value_abc, sizeof(value_abc));
    fixture_expect_absent(&reopened, key_j, sizeof(key_j));
}

/* The device has no anchor, so the open scans every data sector and numbers its own snapshot after
 * the largest sequence it read, 2. The snapshot takes the first sector outside the live chain,
 * sector 2, with sequence 3, and a put after the open appends to it. The recovered records stay
 * readable after it. */
static void test_open_snapshot_takes_the_next_sector_and_sequence(void)
{
    struct sector_image snapshot;
    struct sector_image later;
    struct fkv_store store;
    struct fkv_store reopened;
    uint8_t header_bytes[FKV_SECTOR_HEADER_BYTES] = {0U};
    struct fkv_sector_header header = {0U, false};

    create_test_device();
    image_begin(&snapshot, 1U, true);
    image_put(&snapshot, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&snapshot, 1U, 1U);
    program_sector(0U, &snapshot);
    image_begin(&later, 2U, false);
    image_put(&later, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&later, 2U, 1U);
    image_seal(&later, 2U);
    program_sector(1U, &later);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_b, sizeof(key_b), value_abc, sizeof(value_abc)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, (size_t)2U * FIXTURE_SECTOR_SIZE_BYTES,
                                    header_bytes, sizeof(header_bytes)));
    TEST_ASSERT_EQUAL(FKV_SECTOR_VALID, fkv_sector_header_parse(header_bytes, &header));
    TEST_ASSERT_EQUAL_UINT32(3U, header.sequence);
    TEST_ASSERT_TRUE(header.snapshot);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_value(&reopened, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    fixture_expect_value(&reopened, key_b, sizeof(key_b), value_abc, sizeof(value_abc));
}

/* The reads of a get do not reach flash: the operation count of the device does not change. */
static void test_get_after_open_reads_no_flash(void)
{
    struct sector_image image;
    struct fkv_store store;
    uint64_t operations_before = 0U;

    create_test_device();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    program_sector(0U, &image);
    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));

    operations_before = fixture_operation_count(test_device);
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_absent(&store, key_a, sizeof(key_a));
    TEST_ASSERT_EQUAL_UINT64(operations_before, fixture_operation_count(test_device));
}

/* A transaction with 33 puts holds more operations than the queue of an open transaction. */
static void test_open_refuses_a_transaction_with_more_records_than_it_can_hold(void)
{
    struct sector_image image;
    struct fkv_store store;
    static const uint8_t value[1] = {0x01U};
    uint8_t key = 0U;

    create_test_device();
    image_begin(&image, 1U, true);
    for (key = 0U; key < 33U; ++key) {
        image_put(&image, 1U, &key, 1U, value, 1U);
    }
    image_commit(&image, 1U, 33U);
    program_sector(0U, &image);

    TEST_ASSERT_EQUAL(FKV_CAPACITY, open_store(&store));
}

/* Two transactions of 20 new keys each would hold 40 keys; the 33rd key is refused on apply. */
static void test_open_refuses_recovered_state_beyond_the_key_limit(void)
{
    struct sector_image image;
    struct fkv_store store;
    static const uint8_t value[1] = {0x01U};
    uint8_t key = 0U;

    create_test_device();
    image_begin(&image, 1U, true);
    for (key = 0U; key < 20U; ++key) {
        image_put(&image, 1U, &key, 1U, value, 1U);
    }
    image_commit(&image, 1U, 20U);
    for (key = 20U; key < 40U; ++key) {
        image_put(&image, 2U, &key, 1U, value, 1U);
    }
    image_commit(&image, 2U, 20U);
    program_sector(0U, &image);

    TEST_ASSERT_EQUAL(FKV_CAPACITY, open_store(&store));
}

/* A port that fails every read after reads_allowed reads, and passes the others to the device. */
struct limited_port {
    struct fkv_flash_port inner;
    size_t reads_allowed;
    size_t reads_made;
};

static enum fkv_port_status read_up_to_limit(void *context, size_t address_bytes, uint8_t *buffer,
                                             size_t length_bytes)
{
    struct limited_port *limited = context;

    if (limited->reads_made == limited->reads_allowed) {
        return FKV_PORT_ERROR;
    }
    limited->reads_made += 1U;
    return limited->inner.read(limited->inner.context, address_bytes, buffer, length_bytes);
}

/* The first read of every sector header succeeds, and the first record read fails. */
static void test_open_reports_a_read_failure_and_stays_closed(void)
{
    struct sector_image image;
    struct fkv_store store;
    struct limited_port limited = {.reads_allowed = FIXTURE_SECTOR_COUNT};
    struct fkv_flash_port port = {0};
    uint8_t value[1] = {0U};
    size_t length = 0U;

    create_test_device();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    program_sector(0U, &image);

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &limited.inner));
    port = limited.inner;
    port.context = &limited;
    port.read = read_up_to_limit;
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_open(&store, &port));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN,
                      fkv_get(&store, key_k, sizeof(key_k), value, sizeof(value), &length));
}

/* An open leaves the undecided put of key j in the queue of the open, which is kept in the store's
 * transaction buffer. A transaction that begins after the open writes its own entries there, so its
 * commit holds exactly the key l, and key j stays absent. */
static void test_a_transaction_after_an_open_with_undecided_puts_commits_only_its_entries(void)
{
    struct sector_image image;
    struct fkv_store store;

    create_test_device();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    image_put(&image, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    program_sector(0U, &image);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(
        FKV_OK, fkv_transaction_put(&store, key_l, sizeof(key_l), value_abc, sizeof(value_abc)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_value(&store, key_l, sizeof(key_l), value_abc, sizeof(value_abc));
}

/* A store that an open over one device left with undecided puts in its transaction buffer, once
 * closed, opens the next device to the state of that device alone. */
static void test_an_open_over_the_next_device_ignores_the_buffer_of_the_previous_open(void)
{
    struct sector_image image;
    struct fkv_store store;

    create_test_device();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    image_put(&image, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    program_sector(0U, &image);
    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));

    fsim_device_destroy(test_device);
    test_device = NULL;
    create_test_device();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz));
    image_commit(&image, 1U, 1U);
    program_sector(0U, &image);
    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
    fixture_expect_absent(&store, key_k, sizeof(key_k));
    fixture_expect_value(&store, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz));
}

/* With no acknowledged snapshot the store opens empty: a sector without a snapshot is no base for
 * the transactions after it. */
static void test_open_without_an_acknowledged_snapshot_opens_empty(void)
{
    struct sector_image image;
    struct fkv_store store;

    create_test_device();
    image_begin(&image, 1U, false);
    image_put(&image, 1U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&image, 1U, 1U);
    program_sector(0U, &image);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
}

/* The chain stops at the first missing sequence number. Sequence 3 is absent, so the sector with
 * sequence 4 is not applied. */
static void test_chain_stops_at_a_gap_in_sequence_numbers(void)
{
    struct sector_image snapshot;
    struct sector_image middle;
    struct sector_image after_gap;
    struct fkv_store store;

    create_test_device();
    image_begin(&snapshot, 1U, true);
    image_put(&snapshot, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&snapshot, 1U, 1U);
    program_sector(0U, &snapshot);
    image_begin(&middle, 2U, false);
    image_put(&middle, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&middle, 2U, 1U);
    program_sector(1U, &middle);
    image_begin(&after_gap, 4U, false);
    image_put(&after_gap, 4U, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz));
    image_commit(&after_gap, 4U, 1U);
    program_sector(2U, &after_gap);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_value(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    fixture_expect_absent(&store, key_l, sizeof(key_l));
}

/* A sector that ends in a torn record is the last sector of the chain. The sector after it is not
 * applied, even though its sequence number follows on. */
static void test_chain_stops_after_a_sector_that_ends_torn(void)
{
    struct sector_image snapshot;
    struct sector_image torn;
    struct sector_image next;
    struct fkv_store store;
    size_t torn_start = 0U;

    create_test_device();
    image_begin(&snapshot, 1U, true);
    image_put(&snapshot, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&snapshot, 1U, 1U);
    program_sector(0U, &snapshot);
    image_begin(&torn, 2U, false);
    image_put(&torn, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&torn, 2U, 1U);
    torn_start = torn.length;
    image_put(&torn, 3U, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz));
    image_damage_record(&torn, torn_start);
    program_sector(1U, &torn);
    image_begin(&next, 3U, false);
    image_put(&next, 4U, key_b, sizeof(key_b), value_abc, sizeof(value_abc));
    image_commit(&next, 4U, 1U);
    program_sector(2U, &next);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_value(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    fixture_expect_absent(&store, key_l, sizeof(key_l));
    fixture_expect_absent(&store, key_b, sizeof(key_b));
}

/* Counts the bytes that a run reads, and the bytes that a second read of the run reads again. */
struct read_counter {
    uint64_t bytes;
    uint64_t overlapping_bytes;
    uint8_t marked[FIXTURE_SECTOR_COUNT * FIXTURE_SECTOR_SIZE_BYTES];
};

static struct read_counter test_read_counter;

static void count_reads(void *context, uint64_t operation_index,
                        enum fsim_trace_operation operation, uint64_t address_bytes,
                        uint64_t length_bytes)
{
    struct read_counter *counter = context;

    (void)operation_index;
    if (operation != FSIM_TRACE_OPERATION_READ) {
        return;
    }
    for (uint64_t offset = 0U; offset < length_bytes; ++offset) {
        uint64_t address = address_bytes + offset;

        if (counter->marked[address] != 0U) {
            counter->overlapping_bytes += 1U;
        }
        counter->marked[address] = 1U;
    }
    counter->bytes += length_bytes;
}

/* Opening reads each sector header once and each record once, at its exact size. The one other read
 * is the 12-byte probe at the end of each scanned sector, which finds the erased slot that ends it.
 * Sector 0 holds a snapshot with one operations record of one put and its commit; sector 1 holds
 * the next transaction in the same form. The open first reads the 682 slots of the two anchor
 * sectors, all erased on this image: 682 * 12 = 8184 bytes. The data headers are 14 of 16 bytes,
 * the records 20 and 16 bytes in each of the 2 sectors, and the probes 2 of 12 bytes: 224 + 2 * 36
 * + 2 * 12 = 320 bytes, so 8184 + 320 = 8504 bytes. */
static void test_open_reads_each_record_once_and_each_header_once(void)
{
    struct sector_image image;
    struct fkv_store store;

    create_test_device();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    program_sector(0U, &image);
    image_begin(&image, 2U, false);
    image_put(&image, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&image, 2U, 1U);
    program_sector(1U, &image);

    memset(&test_read_counter, 0, sizeof(test_read_counter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_operation_observer(
                                              test_device, count_reads, &test_read_counter));
    /* The open reads the two sectors and writes its own snapshot, since the chain does not end in a
     * seal. The open appends the one anchor of its snapshot, which is read back by one call of 12
     * bytes: 8504 + 12 = 8516 bytes. The open's scan read the first slot of the first anchor sector
     * as erased, and the read-back reads that slot again, so the 12 bytes of the read-back overlap
     * the scan. */
    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    TEST_ASSERT_EQUAL_UINT64(8516U, test_read_counter.bytes);
    TEST_ASSERT_EQUAL_UINT64(12U, test_read_counter.overlapping_bytes);
}

/* A newest snapshot whose commit does not match its puts is rejected: recovery takes the older
 * acknowledged snapshot, and no put of the rejected one stays in the store. */
static void
test_open_takes_the_older_snapshot_when_the_newest_is_rejected_and_keeps_none_of_its_puts(void)
{
    struct sector_image older;
    struct sector_image newer;
    struct fkv_store store;

    create_test_device();
    image_begin(&older, 1U, true);
    image_put(&older, 1U, key_a, sizeof(key_a), value_abc, sizeof(value_abc));
    image_commit(&older, 1U, 1U);
    program_sector(0U, &older);
    image_begin(&newer, 2U, true);
    image_put(&newer, 2U, key_a, sizeof(key_a), value_xyz, sizeof(value_xyz));
    image_put(&newer, 2U, key_b, sizeof(key_b), value_xyz, sizeof(value_xyz));
    image_commit(&newer, 2U, 1U);
    program_sector(1U, &newer);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_value(&store, key_a, sizeof(key_a), value_abc, sizeof(value_abc));
    fixture_expect_absent(&store, key_b, sizeof(key_b));
}

/* A newest snapshot that has no commit at all is rejected in the same way. */
static void
test_open_takes_the_older_snapshot_when_the_newest_has_no_commit_and_keeps_none_of_its_puts(void)
{
    struct sector_image older;
    struct sector_image newer;
    struct fkv_store store;

    create_test_device();
    image_begin(&older, 1U, true);
    image_put(&older, 1U, key_a, sizeof(key_a), value_abc, sizeof(value_abc));
    image_commit(&older, 1U, 1U);
    program_sector(0U, &older);
    image_begin(&newer, 2U, true);
    image_put(&newer, 2U, key_a, sizeof(key_a), value_xyz, sizeof(value_xyz));
    image_put(&newer, 2U, key_b, sizeof(key_b), value_xyz, sizeof(value_xyz));
    program_sector(1U, &newer);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    fixture_expect_value(&store, key_a, sizeof(key_a), value_abc, sizeof(value_abc));
    fixture_expect_absent(&store, key_b, sizeof(key_b));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_open_applies_an_acknowledged_put_of_the_snapshot);
    RUN_TEST(test_open_applies_a_delete_from_a_later_sector);
    RUN_TEST(test_open_applies_sectors_in_sequence_order_not_sector_order);
    RUN_TEST(test_open_ignores_a_snapshot_whose_commit_is_damaged);
    RUN_TEST(test_open_stops_reading_a_sector_at_the_first_torn_record);
    RUN_TEST(test_open_discards_puts_without_a_commit);
    RUN_TEST(test_open_discards_puts_when_a_later_transaction_starts);
    RUN_TEST(test_open_refuses_a_starting_sector_whose_record_holds_a_delete);
    RUN_TEST(test_open_discards_puts_without_a_commit_at_the_end_of_their_sector);
    RUN_TEST(test_open_refuses_a_commit_whose_count_does_not_match);
    RUN_TEST(test_open_takes_the_newest_acknowledged_snapshot);
    RUN_TEST(
        test_open_takes_the_older_snapshot_when_the_newest_is_rejected_and_keeps_none_of_its_puts);
    RUN_TEST(
        test_open_takes_the_older_snapshot_when_the_newest_has_no_commit_and_keeps_none_of_its_puts);
    RUN_TEST(test_open_ignores_sectors_older_than_the_newest_acknowledged_snapshot);
    RUN_TEST(test_open_treats_a_damaged_sector_header_as_free_space);
    RUN_TEST(test_round_trip_through_close_and_open);
    RUN_TEST(test_open_snapshot_takes_the_next_sector_and_sequence);
    RUN_TEST(test_get_after_open_reads_no_flash);
    RUN_TEST(test_open_refuses_a_transaction_with_more_records_than_it_can_hold);
    RUN_TEST(test_open_refuses_recovered_state_beyond_the_key_limit);
    RUN_TEST(test_open_reports_a_read_failure_and_stays_closed);
    RUN_TEST(test_open_reads_each_record_once_and_each_header_once);
    RUN_TEST(test_a_transaction_after_an_open_with_undecided_puts_commits_only_its_entries);
    RUN_TEST(test_an_open_over_the_next_device_ignores_the_buffer_of_the_previous_open);
    RUN_TEST(test_open_without_an_acknowledged_snapshot_opens_empty);
    RUN_TEST(test_chain_stops_at_a_gap_in_sequence_numbers);
    RUN_TEST(test_chain_stops_after_a_sector_that_ends_torn);
    return UNITY_END();
}
