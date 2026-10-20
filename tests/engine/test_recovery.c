#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <unity.h>

#include "codec.h"
#include "format.h"

#define TEST_SECTOR_SIZE_BYTES 4096U
#define TEST_SECTOR_COUNT      16U
/* Offset of the record checksum inside a record header. */
#define TEST_RECORD_CHECKSUM_OFFSET 8U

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
    const struct fsim_geometry geometry = {.sector_size_bytes = TEST_SECTOR_SIZE_BYTES,
                                           .sector_count = TEST_SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
}

/* The bytes of one sector, built in RAM and programmed in one call. Records are encoded by the
 * engine's encoder, whose byte layout test_format checks. The bytes after length stay erased. */
struct sector_image {
    uint8_t bytes[1024];
    size_t length;
};

static void image_begin(struct sector_image *image, uint32_t sequence, bool snapshot)
{
    struct fkv_sector_header header = {sequence, snapshot};

    memset(image->bytes, 0xFF, sizeof(image->bytes));
    fkv_sector_header_encode(&header, image->bytes);
    image->length = FKV_SECTOR_HEADER_BYTES;
}

static void image_append(struct sector_image *image, const struct fkv_record *record)
{
    TEST_ASSERT_EQUAL(FKV_OK, fkv_record_encode(record, image->bytes + image->length));
    image->length += fkv_record_size_bytes(record->key_length, record->value_length);
}

static void image_put(struct sector_image *image, uint32_t transaction, const uint8_t *key,
                      size_t key_length, const uint8_t *value, size_t value_length)
{
    struct fkv_record record = {.key = key,
                                .value = value,
                                .transaction = transaction,
                                .value_length = (uint16_t)value_length,
                                .type = FKV_RECORD_PUT,
                                .key_length = (uint8_t)key_length};

    image_append(image, &record);
}

static void image_delete(struct sector_image *image, uint32_t transaction, const uint8_t *key,
                         size_t key_length)
{
    struct fkv_record record = {.key = key,
                                .transaction = transaction,
                                .type = FKV_RECORD_DELETE,
                                .key_length = (uint8_t)key_length};

    image_append(image, &record);
}

static void image_commit(struct sector_image *image, uint32_t transaction, uint32_t operation_count)
{
    uint8_t count[FKV_COMMIT_VALUE_BYTES];
    struct fkv_record record = {.value = count,
                                .transaction = transaction,
                                .value_length = FKV_COMMIT_VALUE_BYTES,
                                .type = FKV_RECORD_COMMIT};

    fkv_store_u32(count, operation_count);
    image_append(image, &record);
}

/* Changes one checksum bit of the record at record_start, so that the record is torn. */
static void image_damage_record(struct sector_image *image, size_t record_start)
{
    image->bytes[record_start + TEST_RECORD_CHECKSUM_OFFSET] ^= 0x01U;
}

static void program_sector(size_t sector_index, const struct sector_image *image)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_program(test_device, sector_index * TEST_SECTOR_SIZE_BYTES,
                                       image->bytes, image->length));
}

static enum fkv_status open_store(struct fkv_store *store)
{
    struct fkv_flash_port port = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    return fkv_open(store, &port);
}

static void expect_value(struct fkv_store *store, const uint8_t *key, size_t key_length,
                         const uint8_t *expected, size_t expected_length)
{
    uint8_t value[FKV_MAX_VALUE_BYTES] = {0U};
    size_t length = 0U;

    TEST_ASSERT_EQUAL(FKV_OK, fkv_get(store, key, key_length, value, sizeof(value), &length));
    TEST_ASSERT_EQUAL(expected_length, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, value, expected_length);
}

static void expect_absent(struct fkv_store *store, const uint8_t *key, size_t key_length)
{
    uint8_t value[1] = {0U};
    size_t length = 0U;

    TEST_ASSERT_EQUAL(FKV_NOT_FOUND,
                      fkv_get(store, key, key_length, value, sizeof(value), &length));
}

static uint64_t flash_operation_count(void)
{
    struct fsim_stats stats;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    return stats.operation_count;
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
    expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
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
    expect_absent(&store, key_a, sizeof(key_a));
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
    expect_absent(&store, key_a, sizeof(key_a));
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
    expect_absent(&store, key_k, sizeof(key_k));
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
    expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    expect_absent(&store, key_j, sizeof(key_j));
    expect_absent(&store, key_l, sizeof(key_l));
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
    expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    expect_absent(&store, key_j, sizeof(key_j));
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
    expect_absent(&store, key_j, sizeof(key_j));
    expect_value(&store, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz));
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
    expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    expect_absent(&store, key_j, sizeof(key_j));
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
    expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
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
    expect_absent(&store, key_j, sizeof(key_j));
    expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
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
    expect_absent(&store, key_k, sizeof(key_k));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_OK, open_store(&reopened));
    expect_value(&reopened, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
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
    expect_value(&reopened, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    expect_value(&reopened, key_b, sizeof(key_b), value_abc, sizeof(value_abc));
    expect_absent(&reopened, key_j, sizeof(key_j));
}

/* The first write after open is a snapshot. It takes the first sector outside the live chain, with
 * the next sequence number, and the recovered records stay readable after it. */
static void test_first_write_after_open_takes_the_next_sector_and_sequence(void)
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
    program_sector(1U, &later);

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_b, sizeof(key_b), value_abc, sizeof(value_abc)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(test_device, 2U * TEST_SECTOR_SIZE_BYTES,
                                                    header_bytes, sizeof(header_bytes)));
    TEST_ASSERT_EQUAL(FKV_SECTOR_VALID, fkv_sector_header_parse(header_bytes, &header));
    TEST_ASSERT_EQUAL_UINT32(3U, header.sequence);
    TEST_ASSERT_TRUE(header.snapshot);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));

    TEST_ASSERT_EQUAL(FKV_OK, open_store(&reopened));
    expect_value(&reopened, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    expect_value(&reopened, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    expect_value(&reopened, key_b, sizeof(key_b), value_abc, sizeof(value_abc));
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

    operations_before = flash_operation_count();
    expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    expect_absent(&store, key_a, sizeof(key_a));
    TEST_ASSERT_TRUE(operations_before == flash_operation_count());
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
    struct limited_port limited = {.reads_allowed = TEST_SECTOR_COUNT};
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
    expect_absent(&store, key_j, sizeof(key_j));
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
    expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    expect_value(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    expect_absent(&store, key_l, sizeof(key_l));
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
    expect_value(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    expect_absent(&store, key_l, sizeof(key_l));
    expect_absent(&store, key_b, sizeof(key_b));
}

/* Programs a snapshot sector at index 0 with the given sequence number that puts key k in the
 * given transaction, opens the store and checks key k. */
static void open_snapshot_with_numbers(struct fkv_store *store, uint32_t sequence,
                                       uint32_t transaction)
{
    struct sector_image image;

    create_test_device();
    image_begin(&image, sequence, true);
    image_put(&image, transaction, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, transaction, 1U);
    program_sector(0U, &image);
    TEST_ASSERT_EQUAL(FKV_OK, open_store(store));
    expect_value(store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
}

/* After a sector with the largest sequence number, no sector can be numbered: a put returns
 * NO_SPACE before any flash operation, and the store stays open with its keys. */
static void test_put_after_the_largest_sequence_number_is_refused_without_writing(void)
{
    struct fkv_store store;
    uint64_t before = 0U;

    open_snapshot_with_numbers(&store, UINT32_MAX, 5U);
    before = flash_operation_count();
    TEST_ASSERT_EQUAL(FKV_NO_SPACE,
                      fkv_put(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL_UINT64(before, flash_operation_count());
    expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
}

/* After a transaction with the largest transaction number, a put returns NO_SPACE before any flash
 * operation. */
static void test_put_after_the_largest_transaction_number_is_refused_without_writing(void)
{
    struct fkv_store store;
    uint64_t before = 0U;

    open_snapshot_with_numbers(&store, 1U, UINT32_MAX);
    before = flash_operation_count();
    TEST_ASSERT_EQUAL(FKV_NO_SPACE,
                      fkv_put(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL_UINT64(before, flash_operation_count());
}

/* The first write of a session needs two transaction numbers, one for its snapshot and one for the
 * put. With one number left the put returns NO_SPACE before any flash operation. */
static void test_first_write_with_one_transaction_number_left_is_refused_without_writing(void)
{
    struct fkv_store store;
    uint64_t before = 0U;

    open_snapshot_with_numbers(&store, 1U, UINT32_MAX - 1U);
    before = flash_operation_count();
    TEST_ASSERT_EQUAL(FKV_NO_SPACE,
                      fkv_put(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL_UINT64(before, flash_operation_count());
}

/* With two transaction numbers left, the first write of the session takes them both: its snapshot
 * is transaction UINT32_MAX - 1 and its put UINT32_MAX. The next put is refused, and an open reads
 * the last transaction back. */
static void test_the_last_two_transaction_numbers_are_used_before_writes_stop(void)
{
    struct fkv_store store;
    struct fkv_store reopened;

    open_snapshot_with_numbers(&store, 1U, UINT32_MAX - 2U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL(FKV_NO_SPACE,
                      fkv_put(&store, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL(FKV_OK, open_store(&reopened));
    expect_value(&reopened, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    expect_value(&reopened, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    expect_absent(&reopened, key_l, sizeof(key_l));
}

/* A sector header with sequence 0 is garbage, so a snapshot behind it is never read. */
static void test_open_ignores_a_sector_with_sequence_zero(void)
{
    struct sector_image image;
    struct fkv_store store;

    create_test_device();
    image_begin(&image, 0U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    program_sector(0U, &image);
    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    expect_absent(&store, key_k, sizeof(key_k));
}

/* Counts the bytes that a run reads, and the bytes that a second read of the run reads again. */
struct read_counter {
    uint64_t bytes;
    uint64_t overlapping_bytes;
    uint8_t marked[TEST_SECTOR_COUNT * TEST_SECTOR_SIZE_BYTES];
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
 * Sector 0 holds a snapshot with one put and its commit; sector 1 holds the next transaction. The
 * literal is 16 headers of 16 bytes, 2 records of 16 bytes per sector, and 2 probes of 12 bytes:
 * 256
 * + 2 * 32 + 2 * 12 = 344 bytes. */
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
    TEST_ASSERT_EQUAL(FKV_OK, open_store(&store));
    TEST_ASSERT_EQUAL_UINT64(344U, test_read_counter.bytes);
    TEST_ASSERT_EQUAL_UINT64(0U, test_read_counter.overlapping_bytes);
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
    RUN_TEST(test_open_refuses_a_commit_whose_count_does_not_match);
    RUN_TEST(test_open_takes_the_newest_acknowledged_snapshot);
    RUN_TEST(test_open_ignores_sectors_older_than_the_newest_acknowledged_snapshot);
    RUN_TEST(test_open_treats_a_damaged_sector_header_as_free_space);
    RUN_TEST(test_round_trip_through_close_and_open);
    RUN_TEST(test_first_write_after_open_takes_the_next_sector_and_sequence);
    RUN_TEST(test_get_after_open_reads_no_flash);
    RUN_TEST(test_open_refuses_a_transaction_with_more_records_than_it_can_hold);
    RUN_TEST(test_open_refuses_recovered_state_beyond_the_key_limit);
    RUN_TEST(test_open_reports_a_read_failure_and_stays_closed);
    RUN_TEST(test_open_reads_each_record_once_and_each_header_once);
    RUN_TEST(test_open_without_an_acknowledged_snapshot_opens_empty);
    RUN_TEST(test_chain_stops_at_a_gap_in_sequence_numbers);
    RUN_TEST(test_chain_stops_after_a_sector_that_ends_torn);
    RUN_TEST(test_put_after_the_largest_sequence_number_is_refused_without_writing);
    RUN_TEST(test_put_after_the_largest_transaction_number_is_refused_without_writing);
    RUN_TEST(test_first_write_with_one_transaction_number_left_is_refused_without_writing);
    RUN_TEST(test_the_last_two_transaction_numbers_are_used_before_writes_stop);
    RUN_TEST(test_open_ignores_a_sector_with_sequence_zero);
    return UNITY_END();
}
