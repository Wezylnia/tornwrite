#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/flashsim.h>
#include <unity.h>

#include "engine_fixture.h"
#include "format.h"

/* The packing of operations into records, measured through the program calls of the port. Every
 * expected count and byte total is derived by hand from docs/disk-format.md. */

void setUp(void)
{
}

void tearDown(void)
{
}

/* A port that counts the program calls and the bytes they program, and forwards every call to the
 * port it wraps. */
struct counting_port {
    struct fkv_flash_port inner;
    size_t programs;
    size_t program_bytes;
};

static enum fkv_port_status counting_read(void *context, size_t address_bytes, uint8_t *buffer,
                                          size_t length_bytes)
{
    const struct counting_port *counting = context;

    return counting->inner.read(counting->inner.context, address_bytes, buffer, length_bytes);
}

static enum fkv_port_status counting_program(void *context, size_t address_bytes,
                                             const uint8_t *buffer, size_t length_bytes)
{
    struct counting_port *counting = context;

    counting->programs += 1U;
    counting->program_bytes += length_bytes;
    return counting->inner.program(counting->inner.context, address_bytes, buffer, length_bytes);
}

static enum fkv_port_status counting_erase(void *context, size_t sector_index)
{
    const struct counting_port *counting = context;

    return counting->inner.erase(counting->inner.context, sector_index);
}

/* Returns a port that counts through counting, starting from zero counts. */
static struct fkv_flash_port counting_port_wrap(struct counting_port *counting,
                                                const struct fkv_flash_port *inner)
{
    struct fkv_flash_port port = {0};

    counting->inner = *inner;
    counting->programs = 0U;
    counting->program_bytes = 0U;
    port.context = counting;
    port.sector_size_bytes = inner->sector_size_bytes;
    port.sector_count = inner->sector_count;
    port.program_unit_bytes = inner->program_unit_bytes;
    port.read = counting_read;
    port.program = counting_program;
    port.erase = counting_erase;
    return port;
}

static struct fsim_device *create_device(size_t sector_size_bytes, size_t sector_count,
                                         size_t program_unit_bytes)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = sector_size_bytes,
                                           .sector_count = sector_count,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = program_unit_bytes};
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &device));
    return device;
}

/* The sixteen-byte key of entry index, and the sixty-four-byte value of it. */
static void largest_key(uint8_t index, uint8_t key[FKV_MAX_KEY_BYTES])
{
    memset(key, 'k', FKV_MAX_KEY_BYTES);
    key[FKV_MAX_KEY_BYTES - 1U] = index;
}

static void largest_value(uint8_t index, uint8_t value[FKV_MAX_VALUE_BYTES])
{
    memset(value, 'v', FKV_MAX_VALUE_BYTES);
    value[FKV_MAX_VALUE_BYTES - 1U] = index;
}

/* Eight puts of an eight-byte key and a four-byte value, written as one transaction at a 16-byte
 * program unit: each entry is 4 + 8 + 4 = 16 bytes, so the eight entries are one operations record
 * of 12 + 128 = 140 bytes, programmed as 144, and the commit of 16 bytes. That is 160 bytes in 2
 * program calls. A session has started before the transaction, so no snapshot is written. */
static void test_eight_small_puts_are_two_program_calls_of_160_bytes_at_a_16_byte_unit(void)
{
    struct fsim_device *device =
        create_device(FIXTURE_SECTOR_SIZE_BYTES, FIXTURE_SECTOR_COUNT, 16U);
    struct fkv_flash_port plain = {0};
    struct counting_port counting;
    struct fkv_flash_port port = {0};
    struct fkv_store store = {0};
    const uint8_t warm_key[1] = {0x77U};
    const uint8_t warm_value[1] = {0x78U};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &plain));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &plain));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, warm_key, 1U, warm_value, 1U));
    port = counting_port_wrap(&counting, &plain);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&store, &port));
    counting.programs = 0U;
    counting.program_bytes = 0U;

    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    for (uint8_t index = 0U; index < FKV_MAX_TRANSACTION_OPERATIONS; ++index) {
        const uint8_t key[8] = {'s', 'e', 't', 't', 'i', 'n', 'g', (uint8_t)('0' + index)};
        const uint8_t value[4] = {'v', 'a', 'l', (uint8_t)('0' + index)};

        TEST_ASSERT_EQUAL(FKV_OK,
                          fkv_transaction_put(&store, key, sizeof(key), value, sizeof(value)));
    }
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL_size_t(2U, counting.programs);
    TEST_ASSERT_EQUAL_size_t(160U, counting.program_bytes);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    fsim_device_destroy(device);
}

/* A full snapshot of thirty-two entries of the largest size is four operations records of eight
 * entries each, 12 + 672 = 684 bytes, then a commit of 16 bytes. The open that reads the store back
 * writes that snapshot: its sector header (16 bytes), the four records, its commit and its anchor
 * (12 bytes), 7 program calls and 16 + 4 × 684 + 16 + 12 = 2780 bytes. The reopened store then
 * holds every key, so the snapshot's four records and its commit were acknowledged. */
static void test_snapshot_of_thirty_two_largest_entries_is_four_records_and_reopens_whole(void)
{
    struct fsim_device *device = create_device(FIXTURE_SECTOR_SIZE_BYTES, FIXTURE_SECTOR_COUNT, 1U);
    struct fkv_flash_port plain = {0};
    struct counting_port counting;
    struct fkv_flash_port port = {0};
    struct fkv_store store = {0};
    struct fkv_store reopened = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &plain));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &plain));
    for (uint8_t index = 0U; index < FKV_MAX_KEYS; ++index) {
        uint8_t key[FKV_MAX_KEY_BYTES];
        uint8_t value[FKV_MAX_VALUE_BYTES];

        largest_key(index, key);
        largest_value(index, value);
        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key, sizeof(key), value, sizeof(value)));
    }
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    port = counting_port_wrap(&counting, &plain);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&reopened, &port));
    TEST_ASSERT_EQUAL_size_t(7U, counting.programs);
    TEST_ASSERT_EQUAL_size_t(2780U, counting.program_bytes);
    for (uint8_t index = 0U; index < FKV_MAX_KEYS; ++index) {
        uint8_t key[FKV_MAX_KEY_BYTES];
        uint8_t value[FKV_MAX_VALUE_BYTES];

        largest_key(index, key);
        largest_value(index, value);
        fixture_expect_value(&reopened, key, sizeof(key), value, sizeof(value));
    }
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&reopened));
    fsim_device_destroy(device);
}

/* A snapshot of nine entries of the largest size is two operations records. The first takes eight
 * entries, 12 + 672 = 684 bytes, and the ninth starts the second record, 12 + 84 = 96 bytes. The
 * open that reads the store back writes it with its sector header, its commit and its anchor: 5
 * program calls and 16 + 684 + 96 + 16 + 12 = 824 bytes. Its commit counts the two records, so the
 * reopened store holds all nine keys. */
static void test_snapshot_of_nine_largest_entries_starts_a_second_record_at_the_ninth(void)
{
    struct fsim_device *device = create_device(FIXTURE_SECTOR_SIZE_BYTES, FIXTURE_SECTOR_COUNT, 1U);
    struct fkv_flash_port plain = {0};
    struct counting_port counting;
    struct fkv_flash_port port = {0};
    struct fkv_store store = {0};
    struct fkv_store reopened = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &plain));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &plain));
    for (uint8_t index = 0U; index < 9U; ++index) {
        uint8_t key[FKV_MAX_KEY_BYTES];
        uint8_t value[FKV_MAX_VALUE_BYTES];

        largest_key(index, key);
        largest_value(index, value);
        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key, sizeof(key), value, sizeof(value)));
    }
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    port = counting_port_wrap(&counting, &plain);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&reopened, &port));
    TEST_ASSERT_EQUAL_size_t(5U, counting.programs);
    TEST_ASSERT_EQUAL_size_t(824U, counting.program_bytes);
    for (uint8_t index = 0U; index < 9U; ++index) {
        uint8_t key[FKV_MAX_KEY_BYTES];
        uint8_t value[FKV_MAX_VALUE_BYTES];

        largest_key(index, key);
        largest_value(index, value);
        fixture_expect_value(&reopened, key, sizeof(key), value, sizeof(value));
    }
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&reopened));
    fsim_device_destroy(device);
}

/* Nine entries whose payloads total the payload cap: the five largest are 4 + 16 + 64 = 84 bytes
 * each, and the other four are 4 + 1 + 58 = 63, 4 + 6 + 60 = 70, 4 + 3 + 52 = 59 and 4 + 12 + 44 =
 * 60 bytes. Their total is 5 × 84 + 252 = 672 bytes, and entry index i has the key filled with 'a'
 * + i and the value filled with 'A' + i. extra_value_bytes grows the first of the four smaller
 * entries, so the total is 672 + extra_value_bytes. */
static const size_t boundary_key_lengths[9] = {16U, 16U, 16U, 16U, 16U, 1U, 6U, 3U, 12U};
static const size_t boundary_value_lengths[9] = {64U, 64U, 64U, 64U, 64U, 58U, 60U, 52U, 44U};

static void put_boundary_entries(struct fkv_store *store, size_t extra_value_bytes)
{
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[FKV_MAX_VALUE_BYTES];

    for (size_t index = 0U; index < 9U; ++index) {
        const size_t value_length =
            boundary_value_lengths[index] + (index == 5U ? extra_value_bytes : 0U);

        memset(key, (int)('a' + index), boundary_key_lengths[index]);
        memset(value, (int)('A' + index), value_length);
        TEST_ASSERT_EQUAL(FKV_OK,
                          fkv_put(store, key, boundary_key_lengths[index], value, value_length));
    }
}

static void expect_boundary_entries(const struct fkv_store *store, size_t extra_value_bytes)
{
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[FKV_MAX_VALUE_BYTES];

    for (size_t index = 0U; index < 9U; ++index) {
        const size_t value_length =
            boundary_value_lengths[index] + (index == 5U ? extra_value_bytes : 0U);

        memset(key, (int)('a' + index), boundary_key_lengths[index]);
        memset(value, (int)('A' + index), value_length);
        fixture_expect_value(store, key, boundary_key_lengths[index], value, value_length);
    }
}

/* At exactly the payload cap the nine entries are one operations record, 12 + 672 = 684 bytes, even
 * though they are more than the eight entries of a transaction, so a cap applied by count would
 * split them. The open that reads the store back writes the snapshot: its sector header (16 bytes),
 * the record, its commit (16 bytes) and its anchor (12 bytes): 4 program calls and 16 + 684 + 16 +
 * 12 = 728 bytes. The reopened store holds all nine entries. */
static void test_snapshot_of_nine_entries_at_exactly_the_payload_cap_is_one_record(void)
{
    struct fsim_device *device = create_device(FIXTURE_SECTOR_SIZE_BYTES, FIXTURE_SECTOR_COUNT, 1U);
    struct fkv_flash_port plain = {0};
    struct counting_port counting;
    struct fkv_flash_port port = {0};
    struct fkv_store store = {0};
    struct fkv_store reopened = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &plain));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &plain));
    put_boundary_entries(&store, 0U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    port = counting_port_wrap(&counting, &plain);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&reopened, &port));
    TEST_ASSERT_EQUAL_size_t(4U, counting.programs);
    TEST_ASSERT_EQUAL_size_t(728U, counting.program_bytes);
    expect_boundary_entries(&reopened, 0U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&reopened));
    fsim_device_destroy(device);
}

/* One byte more than the cap: the same nine entries, 673 bytes of payload, are two records, the
 * first of at most 672 bytes and the second with the rest, since the first entry that does not fit
 * starts it. The open writes the snapshot with 5 program calls and 16 + (2 × 12 + 673) + 16 + 12 =
 * 741 bytes, and the reopened store holds all nine entries. */
static void test_snapshot_of_nine_entries_one_byte_over_the_payload_cap_is_two_records(void)
{
    struct fsim_device *device = create_device(FIXTURE_SECTOR_SIZE_BYTES, FIXTURE_SECTOR_COUNT, 1U);
    struct fkv_flash_port plain = {0};
    struct counting_port counting;
    struct fkv_flash_port port = {0};
    struct fkv_store store = {0};
    struct fkv_store reopened = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &plain));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &plain));
    put_boundary_entries(&store, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    port = counting_port_wrap(&counting, &plain);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&reopened, &port));
    TEST_ASSERT_EQUAL_size_t(5U, counting.programs);
    TEST_ASSERT_EQUAL_size_t(741U, counting.program_bytes);
    expect_boundary_entries(&reopened, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&reopened));
    fsim_device_destroy(device);
}

/* With the default capacities a full snapshot of 32 entries takes 2768 bytes with its sector header
 * and its commit (docs/disk-format.md, geometry validation). A sector of 2767 bytes is refused, one
 * of 2768 bytes is accepted. */
static void test_format_refuses_a_sector_one_byte_below_the_full_snapshot(void)
{
    struct fsim_device *device = create_device(2767U, 7U, 1U);
    struct fkv_flash_port port = {0};
    struct fkv_store store = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &port));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_format(&store, &port));
    fsim_device_destroy(device);
}

static void test_format_accepts_a_sector_of_exactly_the_full_snapshot_size(void)
{
    struct fsim_device *device = create_device(2768U, 7U, 1U);
    struct fkv_flash_port port = {0};
    struct fkv_store store = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    fsim_device_destroy(device);
}

/* A chain of 2768-byte sectors needs a reserve of 2, so six sectors leave a chain limit of one,
 * below the reserve, and are refused; seven sectors are accepted. */
static void test_format_refuses_six_sectors_of_the_full_snapshot_size_and_accepts_seven(void)
{
    struct fsim_device *six = create_device(2768U, 6U, 1U);
    struct fsim_device *seven = create_device(2768U, 7U, 1U);
    struct fkv_flash_port port = {0};
    struct fkv_store store = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(six, &port));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_format(&store, &port));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(seven, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    fsim_device_destroy(six);
    fsim_device_destroy(seven);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_eight_small_puts_are_two_program_calls_of_160_bytes_at_a_16_byte_unit);
    RUN_TEST(test_snapshot_of_thirty_two_largest_entries_is_four_records_and_reopens_whole);
    RUN_TEST(test_snapshot_of_nine_largest_entries_starts_a_second_record_at_the_ninth);
    RUN_TEST(test_snapshot_of_nine_entries_at_exactly_the_payload_cap_is_one_record);
    RUN_TEST(test_snapshot_of_nine_entries_one_byte_over_the_payload_cap_is_two_records);
    RUN_TEST(test_format_refuses_a_sector_one_byte_below_the_full_snapshot);
    RUN_TEST(test_format_accepts_a_sector_of_exactly_the_full_snapshot_size);
    RUN_TEST(test_format_refuses_six_sectors_of_the_full_snapshot_size_and_accepts_seven);
    return UNITY_END();
}
