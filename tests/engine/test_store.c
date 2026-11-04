#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>

#include "engine_fixture.h"
#include "sector_allocation.h"

static struct fsim_device *test_device;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Keys "a", "b" and "k", one byte each. */
static const uint8_t key_a[1] = {0x61U};
static const uint8_t key_b[1] = {0x62U};
static const uint8_t key_k[1] = {0x6BU};
static const uint8_t value_abc[3] = {0x61U, 0x62U, 0x63U};
static const uint8_t value_xyz[3] = {0x78U, 0x79U, 0x7AU};
static const uint8_t erased_byte[1] = {0xFFU};

/* Bytes that the first put writes to an empty store: the snapshot sector's header, a commit of no
 * keys in transaction 1, the operation "put k abc" in transaction 2 in an operations record, and
 * its commit. The CRC bytes were computed outside the engine. */
static const uint8_t first_put_sector[68] = {
    0x46U, 0x4BU, 0x56U, 0x31U, 0x03U, 0x01U, 0x00U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U,
    0x18U, 0x51U, 0xBAU, 0x8EU, 0x03U, 0x00U, 0x04U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U,
    0xADU, 0xC1U, 0xA3U, 0x12U, 0x00U, 0x00U, 0x00U, 0x00U, 0x05U, 0x00U, 0x08U, 0x00U,
    0x02U, 0x00U, 0x00U, 0x00U, 0x06U, 0x73U, 0x30U, 0x14U, 0x01U, 0x01U, 0x03U, 0x00U,
    0x6BU, 0x61U, 0x62U, 0x63U, 0x03U, 0x00U, 0x04U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U,
    0x7CU, 0xECU, 0xA2U, 0x14U, 0x01U, 0x00U, 0x00U, 0x00U};

/* The second put of the session writes no snapshot: its operations record and its commit in
 * transaction 3. */
static const uint8_t second_put_records[36] = {
    0x05U, 0x00U, 0x08U, 0x00U, 0x03U, 0x00U, 0x00U, 0x00U, 0x04U, 0xF0U, 0x29U, 0x36U,
    0x01U, 0x01U, 0x03U, 0x00U, 0x6BU, 0x78U, 0x79U, 0x7AU, 0x03U, 0x00U, 0x04U, 0x00U,
    0x03U, 0x00U, 0x00U, 0x00U, 0x5BU, 0x91U, 0x9EU, 0x5DU, 0x01U, 0x00U, 0x00U, 0x00U};

/* The delete of "k" in transaction 4: its operations record and its commit. */
static const uint8_t delete_records[33] = {
    0x05U, 0x00U, 0x05U, 0x00U, 0x04U, 0x00U, 0x00U, 0x00U, 0xB8U, 0x36U, 0x48U,
    0x05U, 0x02U, 0x01U, 0x00U, 0x00U, 0x6BU, 0x03U, 0x00U, 0x04U, 0x00U, 0x04U,
    0x00U, 0x00U, 0x00U, 0x5FU, 0x94U, 0xC7U, 0xA7U, 0x01U, 0x00U, 0x00U, 0x00U};

/* The bytes of the last program of the dummy port, kept up to the capacity. A read of the same
 * address and length returns them, so a read-back of a program succeeds; every other read returns
 * erased bytes. */
#define DUMMY_PROGRAM_CAPACITY_BYTES 32U

static struct {
    size_t address_bytes;
    size_t length_bytes;
    uint8_t bytes[DUMMY_PROGRAM_CAPACITY_BYTES];
} dummy_last_program;

/* A port whose reads return the last program and whose writes succeed, for geometry checks. */
static enum fkv_port_status dummy_read(void *context, size_t address_bytes, uint8_t *buffer,
                                       size_t length_bytes)
{
    (void)context;
    memset(buffer, 0xFF, length_bytes);
    if (address_bytes == dummy_last_program.address_bytes &&
        length_bytes == dummy_last_program.length_bytes) {
        memcpy(buffer, dummy_last_program.bytes, length_bytes);
    }
    return FKV_PORT_OK;
}

static enum fkv_port_status dummy_program(void *context, size_t address_bytes,
                                          const uint8_t *buffer, size_t length_bytes)
{
    const size_t kept_bytes = length_bytes <= DUMMY_PROGRAM_CAPACITY_BYTES ? length_bytes : 0U;

    (void)context;
    dummy_last_program.address_bytes = address_bytes;
    dummy_last_program.length_bytes = kept_bytes;
    memcpy(dummy_last_program.bytes, buffer, kept_bytes);
    return FKV_PORT_OK;
}

static enum fkv_port_status dummy_erase(void *context, size_t sector_index)
{
    (void)context;
    (void)sector_index;
    return FKV_PORT_OK;
}

static struct fkv_flash_port dummy_port(size_t sector_size_bytes, size_t sector_count,
                                        size_t program_unit_bytes)
{
    struct fkv_flash_port port = {.context = NULL,
                                  .sector_size_bytes = sector_size_bytes,
                                  .sector_count = sector_count,
                                  .program_unit_bytes = program_unit_bytes,
                                  .read = dummy_read,
                                  .program = dummy_program,
                                  .erase = dummy_erase};
    return port;
}

static void test_format_erases_every_sector_and_opens_an_empty_store(void)
{
    struct fkv_store store;
    struct fkv_flash_port port = {0};
    const uint8_t marker[1] = {0x00U};
    uint8_t byte_in_sector[1] = {0U};
    size_t length = 0U;

    test_device = fixture_create_device();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_program(test_device, ((size_t)4096U * 5U) + 9U, marker, 1U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, ((size_t)4096U * 5U) + 9U, byte_in_sector, 1U));
    TEST_ASSERT_EQUAL_UINT8(0xFFU, byte_in_sector[0]);
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_get(&store, key_a, 1U, byte_in_sector, 1U, &length));
}

static void test_open_on_blank_flash_opens_an_empty_store(void)
{
    struct fkv_store store;
    struct fkv_flash_port port = {0};
    uint8_t value[1] = {0U};
    size_t length = 0U;

    test_device = fixture_create_device();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&store, &port));
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_get(&store, key_a, 1U, value, 1U, &length));
}

/* A valid sector header without records holds no acknowledged transaction, so the store opens
 * empty. */
static void test_open_of_a_valid_header_without_records_opens_empty(void)
{
    struct fkv_store store;
    struct fkv_flash_port port = {0};
    const uint8_t plain_sector_header[16] = {0x46U, 0x4BU, 0x56U, 0x31U, 0x02U, 0x00U,
                                             0x00U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U,
                                             0xF7U, 0x00U, 0x85U, 0xAFU};
    uint8_t value[1] = {0U};
    size_t length = 0U;

    test_device = fixture_create_device();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(test_device, 0U, plain_sector_header, 16U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&store, &port));
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_get(&store, key_a, 1U, value, 1U, &length));
}

static void test_store_that_was_never_opened_refuses_every_call(void)
{
    struct fkv_store store;
    uint8_t value[1] = {0U};
    size_t length = 0U;

    memset(&store, 0, sizeof(store));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_get(&store, key_a, 1U, value, 1U, &length));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_put(&store, key_a, 1U, value, 1U));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_delete(&store, key_a, 1U));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_transaction_put(&store, key_a, 1U, value, 1U));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_transaction_delete(&store, key_a, 1U));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_transaction_abort(&store));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_close(&store));
}

/* Each refused geometry breaks one limit: a program unit of 3 or 0 bytes, a program unit of 64
 * bytes even in 8192-byte sectors that would hold its slots, a sector size that is not a multiple
 * of the unit, 2, 1, 0 or 65 sectors, 4 sectors of 2768 bytes, and sectors of 0, 256 or 2767
 * bytes. A sector must hold a full snapshot: its 16-byte header, the operations records of 32
 * largest entries (4 records of 12 + 672 bytes), and a 16-byte COMMIT, 2768 bytes. The two last
 * sectors are the anchor sectors, so the data pool is the sector count less 2. The chain limit, the
 * data pool less 1 less the reserve, must not be below the reserve: 4096-byte sectors hold a full
 * snapshot and the largest transaction together, a reserve of 1, so 2 and 4 sectors are too few;
 * 2768-byte sectors do not, a reserve of 2, so 4 and 6 sectors are too few. */
static void test_geometry_outside_the_engine_limits_is_refused(void)
{
    struct fkv_store store;
    struct fkv_flash_port port;

    port = dummy_port(4096U, 16U, 3U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(4096U, 16U, 0U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(8192U, 16U, 64U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(4096U, 0U, 1U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(0U, 16U, 1U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(2767U, 16U, 1U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(4095U, 16U, 2U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(4096U, 2U, 1U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(4096U, 1U, 1U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(2768U, 4U, 1U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(4096U, 4U, 1U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(2768U, 6U, 1U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(4096U, 65U, 1U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(256U, 16U, 1U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(4096U, 16U, 1U);
    port.erase = NULL;
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_format(&store, &port));
}

/* The device size, the sector count times the sector size, must fit in size_t. At the largest
 * sector count the store accepts, the largest sector size that still fits is accepted, and one byte
 * more is refused. */
static void test_device_size_must_fit_in_size_t(void)
{
    struct fkv_store store;
    struct fkv_flash_port port;
    const size_t largest_fitting_sector = SIZE_MAX / FKV_MAX_SECTORS;

    port = dummy_port(largest_fitting_sector + 1U, FKV_MAX_SECTORS, 1U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_format(&store, &port));
    port = dummy_port(largest_fitting_sector, FKV_MAX_SECTORS, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
}

/* The limits themselves are accepted: program units of 32 and 1 bytes, 5 sectors of 4096 bytes and
 * 7 of 2976 bytes, the fewest whose chain limit equals the reserve, and sectors of 2976 bytes, the
 * size of a full snapshot. */
static void test_geometry_within_the_engine_limits_opens(void)
{
    struct fkv_store store;
    struct fkv_flash_port port = dummy_port(4096U, 16U, 32U);

    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&store, &port));
    port = dummy_port(4096U, 16U, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&store, &port));
    port = dummy_port(4096U, 5U, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&store, &port));
    port = dummy_port(2976U, 7U, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&store, &port));
    port = dummy_port(2976U, 16U, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&store, &port));
}

/* Checks that a port of the given geometry, with a program unit of 1, is accepted, and that its
 * chain limit and sequence span are the given values. */
static void expect_chain_limit_and_span(size_t sector_size_bytes, size_t sector_count,
                                        size_t chain_limit, size_t span)
{
    const struct fkv_flash_port port = dummy_port(sector_size_bytes, sector_count, 1U);
    struct fkv_worst_case cost;

    TEST_ASSERT_EQUAL(FKV_OK, fkv_worst_case_cost(&port, &cost));
    TEST_ASSERT_EQUAL_UINT(chain_limit, sector_allocation_chain_limit(&port));
    TEST_ASSERT_EQUAL_UINT(span, sector_allocation_sequence_span(&port));
}

/* The chain limit L is the least of FKV_MAX_CHAIN_SECTORS, the data pool D less 1 less the reserve
 * r, and ceil(D / 2) less 1, which keeps D above 2L. The span is min(2L + 2, D - 1). The reserve is
 * 1 for 4096-byte sectors and 2 for 2976-byte sectors. The rows follow from the formula: 6 sectors
 * of 4096 bytes have D = 4, so L = min(4, 2, 1) = 1 and the span is min(4, 3) = 3; 10 sectors of
 * 2976 bytes have D = 8 and r = 2, so L = min(4, 5, 3) = 3 and the span is min(8, 7) = 7. */
static void test_geometry_gives_each_data_pool_its_chain_limit_and_span(void)
{
    expect_chain_limit_and_span(4096U, 5U, 1U, 2U);
    expect_chain_limit_and_span(4096U, 6U, 1U, 3U);
    expect_chain_limit_and_span(4096U, 7U, 2U, 4U);
    expect_chain_limit_and_span(4096U, 8U, 2U, 5U);
    expect_chain_limit_and_span(4096U, 9U, 3U, 6U);
    expect_chain_limit_and_span(4096U, 10U, 3U, 7U);
    expect_chain_limit_and_span(4096U, 11U, 4U, 8U);
    expect_chain_limit_and_span(2976U, 7U, 2U, 4U);
    expect_chain_limit_and_span(2976U, 8U, 2U, 5U);
    expect_chain_limit_and_span(2976U, 9U, 3U, 6U);
    expect_chain_limit_and_span(2976U, 10U, 3U, 7U);
    expect_chain_limit_and_span(2976U, 11U, 4U, 8U);
}

/* The smallest sector count that the engine accepts at 16,384-byte sectors, the layout of the
 * STM32F407 board, is 5. The reserve is 1: the header, the largest full snapshot and the largest
 * transaction fit in one sector. With 4 sectors, the 2 anchor sectors leave 2 data sectors, the
 * chain limit is 0, below the reserve, and format refuses the port. With 5 sectors, the 3 data
 * sectors give a chain limit of 1, and format accepts the port. */
static void test_smallest_accepted_sector_count_at_16k_sectors_is_five(void)
{
    struct fkv_store store;
    struct fkv_flash_port four = dummy_port(16384U, 4U, 1U);
    struct fkv_flash_port five = dummy_port(16384U, 5U, 1U);

    TEST_ASSERT_EQUAL_UINT(1U, sector_allocation_reserve(&four));
    TEST_ASSERT_EQUAL_UINT(0U, sector_allocation_chain_limit(&four));
    TEST_ASSERT_EQUAL_UINT(1U, sector_allocation_chain_limit(&five));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_format(&store, &four));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &five));
}

/* A store of 8 sectors of 4096 bytes has 6 data sectors and the chain limit 2. It formats, takes
 * 300 puts that cycle through the keys 'a' to 'd' and so fill and compact the chain several times,
 * closes, and opens again. Put j writes the key 'a' + j % 4 with 64 bytes of the value j mod 256,
 * so the last put of each key is one of the puts 296 to 299, whose values are 0x28 to 0x2B. */
static void test_store_on_eight_sectors_round_trips_through_compactions(void)
{
    static const uint8_t keys[4] = {0x61U, 0x62U, 0x63U, 0x64U};
    static const uint8_t last_values[4] = {0x28U, 0x29U, 0x2AU, 0x2BU};
    uint8_t value[64];
    struct fkv_flash_port port = {0};
    struct fkv_store store;
    struct fkv_store reopened;

    test_device = fixture_create_sized_device(FIXTURE_SECTOR_SIZE_BYTES, 8U);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    for (size_t put = 0U; put < 300U; ++put) {
        const uint8_t key = keys[put % 4U];

        memset(value, (int)(put & 0xFFU), sizeof(value));
        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, &key, sizeof(key), value, sizeof(value)));
    }
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&reopened, &port));
    for (size_t index = 0U; index < 4U; ++index) {
        memset(value, last_values[index], sizeof(value));
        fixture_expect_value(&reopened, &keys[index], sizeof(keys[index]), value, sizeof(value));
    }
}

static void test_invalid_arguments_are_refused_before_any_write(void)
{
    struct fkv_store store;
    struct fkv_flash_port port = {0};
    const uint8_t value[65] = {0U};
    uint8_t out[1] = {0U};
    size_t length = 0U;
    struct fsim_stats before;
    struct fsim_stats after;

    test_device = fixture_create_device();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &before));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_put(&store, key_a, 0U, value, 1U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_put(&store, key_a, 17U, value, 1U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_put(&store, key_a, 1U, value, 65U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_put(&store, NULL, 1U, value, 1U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_put(NULL, key_a, 1U, value, 1U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_put(&store, key_a, 1U, NULL, 1U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_delete(&store, key_a, 0U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_delete(&store, key_a, 17U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_delete(&store, NULL, 1U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_delete(NULL, key_a, 1U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_get(&store, key_a, 0U, out, 1U, &length));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_get(&store, key_a, 17U, out, 1U, &length));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_get(&store, NULL, 1U, out, 1U, &length));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_get(NULL, key_a, 1U, out, 1U, &length));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_get(&store, key_a, 1U, out, 1U, NULL));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_format(NULL, &port));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_format(&store, NULL));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, NULL));
    TEST_ASSERT_EQUAL_UINT64(0U, length);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &after));
    TEST_ASSERT_EQUAL_UINT64(before.operation_count, after.operation_count);
}

/* A 16-byte key, the longest, with a 64-byte value, the longest, is stored, read back, queued in a
 * transaction and deleted. */
static void test_longest_key_and_value_are_stored_read_and_deleted(void)
{
    struct fkv_store store;
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[FKV_MAX_VALUE_BYTES];
    uint8_t out[FKV_MAX_VALUE_BYTES] = {0U};
    size_t length = 0U;

    memset(key, 0x6B, sizeof(key));
    memset(value, 0x76, sizeof(value));
    test_device = fixture_create_formatted_device(16U, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_get(&store, key, sizeof(key), out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_UINT(64U, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, out, sizeof(out));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_delete(&store, key, sizeof(key)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_get(&store, key, sizeof(key), out, sizeof(out), &length));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key, sizeof(key), value, 1U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_delete(&store, key, sizeof(key)));
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_get(&store, key, sizeof(key), out, sizeof(out), &length));
}

/* An empty value may come from a NULL buffer, and is read back into a NULL buffer of capacity 0. A
 * three-byte value does not fit a capacity of 0 or 1: the length is reported and nothing is
 * copied. */
static void test_empty_value_is_stored_and_read_with_a_null_buffer(void)
{
    struct fkv_store store;
    uint8_t out[1] = {0xA5U};
    size_t length = 77U;

    test_device = fixture_create_formatted_device(16U, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_a, 1U, NULL, 0U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_get(&store, key_a, 1U, NULL, 0U, &length));
    TEST_ASSERT_EQUAL_UINT(0U, length);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_b, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_BUFFER_TOO_SMALL, fkv_get(&store, key_b, 1U, NULL, 0U, &length));
    TEST_ASSERT_EQUAL_UINT(3U, length);
    length = 77U;
    TEST_ASSERT_EQUAL(FKV_BUFFER_TOO_SMALL, fkv_get(&store, key_b, 1U, out, 1U, &length));
    TEST_ASSERT_EQUAL_UINT(3U, length);
    TEST_ASSERT_EQUAL_HEX8(0xA5U, out[0]);
}

static void test_first_put_writes_the_snapshot_then_the_transaction(void)
{
    struct fkv_store store;

    test_device = fixture_create_formatted_device(16U, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_abc, 3U));
    fixture_expect_flash(test_device, 0U, first_put_sector, sizeof(first_put_sector));
    fixture_expect_flash(test_device, 68U, erased_byte, 1U);
}

static void test_second_put_in_a_session_writes_no_snapshot(void)
{
    struct fkv_store store;
    uint8_t value[3] = {0U};
    size_t length = 0U;

    test_device = fixture_create_formatted_device(16U, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_xyz, 3U));
    fixture_expect_flash(test_device, 68U, second_put_records, sizeof(second_put_records));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_get(&store, key_k, 1U, value, sizeof(value), &length));
    TEST_ASSERT_EQUAL_UINT(3U, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value_xyz, value, 3U);
}

static void test_delete_writes_a_delete_record_and_then_the_key_is_absent(void)
{
    struct fkv_store store;
    uint8_t value[3] = {0U};
    size_t length = 0U;
    struct fsim_stats before;

    test_device = fixture_create_formatted_device(16U, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_xyz, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_delete(&store, key_k, 1U));
    fixture_expect_flash(test_device, 104U, delete_records, sizeof(delete_records));
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_get(&store, key_k, 1U, value, sizeof(value), &length));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &before));
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_delete(&store, key_k, 1U));
    TEST_ASSERT_EQUAL_UINT64(before.operation_count, fixture_operation_count(test_device));
}

static void test_get_returns_the_stored_value_and_its_length(void)
{
    struct fkv_store store;
    uint8_t value[16] = {0U};
    size_t length = 0U;

    test_device = fixture_create_formatted_device(16U, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_get(&store, key_k, 1U, value, sizeof(value), &length));
    TEST_ASSERT_EQUAL_UINT(3U, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value_abc, value, 3U);
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_get(&store, key_b, 1U, value, sizeof(value), &length));
}

/* A null value buffer with a nonzero capacity is an invalid argument, and nothing is copied. */
static void test_get_refuses_a_null_value_buffer_with_a_capacity(void)
{
    struct fkv_store store;
    size_t length = 0U;

    test_device = fixture_create_formatted_device(16U, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_get(&store, key_k, 1U, NULL, 3U, &length));
}

/* A get only reads the store, so it takes a const store. */
static void test_get_takes_a_const_store(void)
{
    struct fkv_store store;
    const struct fkv_store *view = NULL;
    uint8_t value[16] = {0U};
    size_t length = 0U;

    test_device = fixture_create_formatted_device(16U, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_abc, 3U));
    view = &store;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_get(view, key_k, 1U, value, sizeof(value), &length));
    TEST_ASSERT_EQUAL_UINT(3U, length);
}

/* With 64-byte values a sector holds 41 transactions after its snapshot, each of an operations
 * record of 81 bytes and a commit of 16 bytes, so the 42nd put must move to the next sector. That
 * sector's header has the next sequence number and no snapshot flag. */
static void test_put_moves_to_the_next_sector_when_the_active_sector_is_full(void)
{
    struct fkv_store store;
    uint8_t full_value[FKV_MAX_VALUE_BYTES];
    uint8_t sector_header[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header header = {0U, false};

    test_device = fixture_create_formatted_device(16U, &store);
    memset(full_value, 0x58, sizeof(full_value));
    for (size_t index = 0U; index < 50U; ++index) {
        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, full_value, sizeof(full_value)));
    }
    fixture_expect_flash(test_device, 0U, first_put_sector, FKV_SECTOR_HEADER_BYTES);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, 4096U, sector_header, sizeof(sector_header)));
    TEST_ASSERT_EQUAL(FKV_SECTOR_VALID, fkv_sector_header_parse(sector_header, &header));
    TEST_ASSERT_EQUAL_UINT32(2U, header.sequence);
    TEST_ASSERT_FALSE(header.snapshot);
}

static void test_put_refuses_a_new_key_beyond_the_key_limit_without_writing(void)
{
    struct fkv_store store;
    uint8_t key[2] = {0x01U, 0x00U};
    const uint8_t value[1] = {0x02U};
    struct fsim_stats before;

    test_device = fixture_create_formatted_device(16U, &store);
    for (size_t index = 0U; index < FKV_MAX_KEYS; ++index) {
        key[1] = (uint8_t)index;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key, sizeof(key), value, sizeof(value)));
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &before));
    key[0] = 0x02U;
    key[1] = 0x00U;
    TEST_ASSERT_EQUAL(FKV_CAPACITY, fkv_put(&store, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_UINT64(before.operation_count, fixture_operation_count(test_device));
    key[0] = 0x01U;
    key[1] = 0x05U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key, sizeof(key), value, sizeof(value)));
}

static void test_get_into_a_too_small_buffer_reports_the_length_and_copies_nothing(void)
{
    struct fkv_store store;
    uint8_t out[10];
    size_t length = 0U;

    test_device = fixture_create_formatted_device(16U, &store);
    memset(out, 0xA5, sizeof(out));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_BUFFER_TOO_SMALL, fkv_get(&store, key_k, 1U, out, 2U, &length));
    TEST_ASSERT_EQUAL_UINT(3U, length);
    for (size_t index = 0U; index < sizeof(out); ++index) {
        TEST_ASSERT_EQUAL_HEX8(0xA5U, out[index]);
    }
}

/* A clean cut at the first operation of a write makes the write fail; the store is then closed
 * until it is opened again, and no call may reach the flash. */
static void test_port_error_during_a_write_closes_the_store(void)
{
    struct fkv_store store;
    struct fkv_flash_port port = {0};
    struct choice_driver *driver = NULL;
    const uint32_t decisions[1] = {0U};
    struct fsim_stats stats;
    uint8_t out[1] = {0U};
    size_t length = 0U;

    test_device = fixture_create_device();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(decisions, 1U, &driver));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_arm_clean_cut(test_device, stats.operation_count + 1U, driver));
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_get(&store, key_k, 1U, out, sizeof(out), &length));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_delete(&store, key_k, 1U));
    choice_driver_destroy(driver);
}

/* The read callback of fkv_port takes a non-const buffer, so this parameter cannot be const. */
/* NOLINTNEXTLINE(readability-non-const-parameter) */
static enum fkv_port_status failing_read(void *context, size_t address_bytes, uint8_t *buffer,
                                         size_t length_bytes)
{
    (void)context;
    (void)address_bytes;
    (void)buffer;
    (void)length_bytes;
    return FKV_PORT_ERROR;
}

static void test_open_stops_when_a_sector_header_cannot_be_read(void)
{
    struct fkv_store store;
    struct fkv_flash_port port = dummy_port(4096U, 16U, 1U);

    port.read = failing_read;
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_open(&store, &port));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(NULL, &port));
}

/* The write of a sector header is the second operation of the first put: the erase comes first.
 * A clean cut there leaves the erased sector without its header, and the store must close. */
static void test_port_error_on_a_sector_header_closes_the_store(void)
{
    struct fkv_store store;
    struct fkv_flash_port port = {0};
    struct choice_driver *driver = NULL;
    const uint32_t decisions[1] = {0U};
    struct fsim_stats stats;
    uint8_t out[1] = {0U};
    size_t length = 0U;

    test_device = fixture_create_device();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(decisions, 1U, &driver));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_arm_clean_cut(test_device, stats.operation_count + 2U, driver));
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_get(&store, key_k, 1U, out, sizeof(out), &length));
    choice_driver_destroy(driver);
}

/* A key that is a prefix of another is a different key, found by its full bytes. */
static void test_keys_that_are_prefixes_of_each_other_stay_distinct(void)
{
    struct fkv_store store;
    const uint8_t short_key[1] = {0x61U};
    const uint8_t long_key[2] = {0x61U, 0x62U};
    uint8_t out[3] = {0U};
    size_t length = 0U;

    test_device = fixture_create_formatted_device(16U, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, long_key, sizeof(long_key), value_xyz, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, short_key, sizeof(short_key), value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_get(&store, short_key, sizeof(short_key), out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value_abc, out, 3U);
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_get(&store, long_key, sizeof(long_key), out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value_xyz, out, 3U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_erases_every_sector_and_opens_an_empty_store);
    RUN_TEST(test_open_on_blank_flash_opens_an_empty_store);
    RUN_TEST(test_open_of_a_valid_header_without_records_opens_empty);
    RUN_TEST(test_store_that_was_never_opened_refuses_every_call);
    RUN_TEST(test_geometry_outside_the_engine_limits_is_refused);
    RUN_TEST(test_device_size_must_fit_in_size_t);
    RUN_TEST(test_geometry_within_the_engine_limits_opens);
    RUN_TEST(test_geometry_gives_each_data_pool_its_chain_limit_and_span);
    RUN_TEST(test_smallest_accepted_sector_count_at_16k_sectors_is_five);
    RUN_TEST(test_store_on_eight_sectors_round_trips_through_compactions);
    RUN_TEST(test_invalid_arguments_are_refused_before_any_write);
    RUN_TEST(test_longest_key_and_value_are_stored_read_and_deleted);
    RUN_TEST(test_empty_value_is_stored_and_read_with_a_null_buffer);
    RUN_TEST(test_first_put_writes_the_snapshot_then_the_transaction);
    RUN_TEST(test_second_put_in_a_session_writes_no_snapshot);
    RUN_TEST(test_delete_writes_a_delete_record_and_then_the_key_is_absent);
    RUN_TEST(test_get_returns_the_stored_value_and_its_length);
    RUN_TEST(test_get_refuses_a_null_value_buffer_with_a_capacity);
    RUN_TEST(test_get_takes_a_const_store);
    RUN_TEST(test_put_moves_to_the_next_sector_when_the_active_sector_is_full);
    RUN_TEST(test_put_refuses_a_new_key_beyond_the_key_limit_without_writing);
    RUN_TEST(test_get_into_a_too_small_buffer_reports_the_length_and_copies_nothing);
    RUN_TEST(test_port_error_during_a_write_closes_the_store);
    RUN_TEST(test_port_error_on_a_sector_header_closes_the_store);
    RUN_TEST(test_open_stops_when_a_sector_header_cannot_be_read);
    RUN_TEST(test_keys_that_are_prefixes_of_each_other_stay_distinct);
    return UNITY_END();
}
