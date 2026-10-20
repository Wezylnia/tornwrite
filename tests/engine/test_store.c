#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/flashsim.h>
#include <unity.h>

#include "format.h"

static struct fsim_device *test_device;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Key "a" and key "b", one byte each. */
static const uint8_t key_a[1] = {0x61U};
static const uint8_t key_b[1] = {0x62U};
static const uint8_t key_j[1] = {0x6AU};
static const uint8_t key_k[1] = {0x6BU};
static const uint8_t value_abc[3] = {0x61U, 0x62U, 0x63U};
static const uint8_t value_xyz[3] = {0x78U, 0x79U, 0x7AU};
static const uint8_t erased_byte[1] = {0xFFU};

/* Bytes that the first put writes to an empty store: the snapshot sector's header, a commit of no
 * keys in transaction 1, the put of "k" in transaction 2 and its commit. The CRC bytes were
 * computed outside the engine. */
static const uint8_t first_put_sector[64] = {
    0x46U, 0x4BU, 0x56U, 0x31U, 0x01U, 0x01U, 0x00U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U, 0x56U,
    0xABU, 0xC2U, 0x1CU, 0x03U, 0x00U, 0x04U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U, 0xADU, 0xC1U,
    0xA3U, 0x12U, 0x00U, 0x00U, 0x00U, 0x00U, 0x01U, 0x01U, 0x03U, 0x00U, 0x02U, 0x00U, 0x00U,
    0x00U, 0x82U, 0xABU, 0xC4U, 0xF9U, 0x6BU, 0x61U, 0x62U, 0x63U, 0x03U, 0x00U, 0x04U, 0x00U,
    0x02U, 0x00U, 0x00U, 0x00U, 0x7CU, 0xECU, 0xA2U, 0x14U, 0x01U, 0x00U, 0x00U, 0x00U};

/* The second put of the session writes no snapshot: its put and commit in transaction 3. */
static const uint8_t second_put_records[32] = {
    0x01U, 0x01U, 0x03U, 0x00U, 0x03U, 0x00U, 0x00U, 0x00U, 0x97U, 0x81U, 0x90U,
    0xA3U, 0x6BU, 0x78U, 0x79U, 0x7AU, 0x03U, 0x00U, 0x04U, 0x00U, 0x03U, 0x00U,
    0x00U, 0x00U, 0x5BU, 0x91U, 0x9EU, 0x5DU, 0x01U, 0x00U, 0x00U, 0x00U};

/* The delete of "k" in transaction 4: the delete record and its commit. */
static const uint8_t delete_records[29] = {0x02U, 0x01U, 0x00U, 0x00U, 0x04U, 0x00U, 0x00U, 0x00U,
                                           0x0CU, 0x49U, 0x42U, 0x07U, 0x6BU, 0x03U, 0x00U, 0x04U,
                                           0x00U, 0x04U, 0x00U, 0x00U, 0x00U, 0x5FU, 0x94U, 0xC7U,
                                           0xA7U, 0x01U, 0x00U, 0x00U, 0x00U};

/* The comparison geometry, 16 sectors of 4096 bytes, programmed one byte at a time. */
static void create_test_device(size_t sector_count)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = sector_count,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
}

/* A port whose reads return erased bytes and whose writes succeed, for geometry checks. */
static enum fkv_port_status dummy_read(void *context, size_t address_bytes, uint8_t *buffer,
                                       size_t length_bytes)
{
    (void)context;
    (void)address_bytes;
    memset(buffer, 0xFF, length_bytes);
    return FKV_PORT_OK;
}

static enum fkv_port_status dummy_program(void *context, size_t address_bytes,
                                          const uint8_t *buffer, size_t length_bytes)
{
    (void)context;
    (void)address_bytes;
    (void)buffer;
    (void)length_bytes;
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

    create_test_device(16U);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(test_device, 4096U * 5U + 9U, marker, 1U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, 4096U * 5U + 9U, byte_in_sector, 1U));
    TEST_ASSERT_EQUAL_UINT8(0xFFU, byte_in_sector[0]);
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_get(&store, key_a, 1U, byte_in_sector, 1U, &length));
}

static void test_open_on_blank_flash_opens_an_empty_store(void)
{
    struct fkv_store store;
    struct fkv_flash_port port = {0};
    uint8_t value[1] = {0U};
    size_t length = 0U;

    create_test_device(16U);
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
    const uint8_t plain_sector_header[16] = {0x46U, 0x4BU, 0x56U, 0x31U, 0x01U, 0x00U,
                                             0x00U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U,
                                             0x9EU, 0x87U, 0xC1U, 0x74U};
    uint8_t value[1] = {0U};
    size_t length = 0U;

    create_test_device(16U);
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

static void test_geometry_outside_the_engine_limits_is_refused(void)
{
    struct fkv_store store;
    struct fkv_flash_port port;

    port = dummy_port(4096U, 16U, 3U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(4095U, 16U, 2U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(4096U, 1U, 1U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(4096U, 65U, 1U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(256U, 16U, 1U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_open(&store, &port));
    port = dummy_port(4096U, 16U, 1U);
    port.erase = NULL;
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_format(&store, &port));
}

static void test_geometry_within_the_engine_limits_opens(void)
{
    struct fkv_store store;
    struct fkv_flash_port port = dummy_port(4096U, 16U, 32U);

    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&store, &port));
    port = dummy_port(4096U, 16U, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&store, &port));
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

    create_test_device(16U);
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
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_get(&store, key_a, 17U, out, 1U, &length));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_get(&store, key_a, 1U, out, 1U, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &after));
    TEST_ASSERT_EQUAL_UINT64(before.operation_count, after.operation_count);
}

static void format_test_store(struct fkv_store *store, size_t sector_count)
{
    struct fkv_flash_port port = {0};

    create_test_device(sector_count);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(store, &port));
}

static void expect_flash(size_t address_bytes, const uint8_t *expected, size_t length_bytes)
{
    uint8_t actual[FKV_SECTOR_HEADER_BYTES * 8U];

    TEST_ASSERT_TRUE(length_bytes <= sizeof(actual));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, address_bytes, actual, length_bytes));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, actual, length_bytes);
}

static uint64_t current_operation_count(void)
{
    struct fsim_stats stats;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    return stats.operation_count;
}

static void test_first_put_writes_the_snapshot_then_the_transaction(void)
{
    struct fkv_store store;

    format_test_store(&store, 16U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_abc, 3U));
    expect_flash(0U, first_put_sector, sizeof(first_put_sector));
    expect_flash(64U, erased_byte, 1U);
}

static void test_second_put_in_a_session_writes_no_snapshot(void)
{
    struct fkv_store store;
    uint8_t value[3] = {0U};
    size_t length = 0U;

    format_test_store(&store, 16U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_xyz, 3U));
    expect_flash(64U, second_put_records, sizeof(second_put_records));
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

    format_test_store(&store, 16U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_xyz, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_delete(&store, key_k, 1U));
    expect_flash(96U, delete_records, sizeof(delete_records));
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_get(&store, key_k, 1U, value, sizeof(value), &length));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &before));
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_delete(&store, key_k, 1U));
    TEST_ASSERT_EQUAL_UINT64(before.operation_count, current_operation_count());
}

static void test_get_returns_the_stored_value_and_its_length(void)
{
    struct fkv_store store;
    uint8_t value[16] = {0U};
    size_t length = 0U;

    format_test_store(&store, 16U);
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

    format_test_store(&store, 16U);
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

    format_test_store(&store, 16U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_abc, 3U));
    view = &store;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_get(view, key_k, 1U, value, sizeof(value), &length));
    TEST_ASSERT_EQUAL_UINT(3U, length);
}

/* With 64-byte values a sector holds 43 transactions after its snapshot, so the 44th put must move
 * to the next sector. That sector's header has the next sequence number and no snapshot flag. */
static void test_put_moves_to_the_next_sector_when_the_active_sector_is_full(void)
{
    struct fkv_store store;
    uint8_t full_value[FKV_MAX_VALUE_BYTES];
    uint8_t sector_header[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header header = {0U, false};

    format_test_store(&store, 16U);
    memset(full_value, 0x58, sizeof(full_value));
    for (size_t index = 0U; index < 50U; ++index) {
        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, full_value, sizeof(full_value)));
    }
    expect_flash(0U, first_put_sector, FKV_SECTOR_HEADER_BYTES);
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

    format_test_store(&store, 16U);
    for (size_t index = 0U; index < FKV_MAX_KEYS; ++index) {
        key[1] = (uint8_t)index;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key, sizeof(key), value, sizeof(value)));
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &before));
    key[0] = 0x02U;
    key[1] = 0x00U;
    TEST_ASSERT_EQUAL(FKV_CAPACITY, fkv_put(&store, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_UINT64(before.operation_count, current_operation_count());
    key[0] = 0x01U;
    key[1] = 0x05U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key, sizeof(key), value, sizeof(value)));
}

static void test_get_into_a_too_small_buffer_reports_the_length_and_copies_nothing(void)
{
    struct fkv_store store;
    uint8_t out[10];
    size_t length = 0U;

    format_test_store(&store, 16U);
    memset(out, 0xA5, sizeof(out));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_BUFFER_TOO_SMALL, fkv_get(&store, key_k, 1U, out, 2U, &length));
    TEST_ASSERT_EQUAL_UINT(3U, length);
    for (size_t index = 0U; index < sizeof(out); ++index) {
        TEST_ASSERT_EQUAL_HEX8(0xA5U, out[index]);
    }
}

/* Two sectors hold 86 transactions of 64-byte values: the first sector takes 43 after its
 * snapshot, the second takes 43. The 87th put has no free sector and must report NO_SPACE while the
 * store stays open. */
static void test_put_reports_no_space_when_every_sector_is_in_use_and_stays_open(void)
{
    struct fkv_store store;
    uint8_t full_value[FKV_MAX_VALUE_BYTES];
    uint8_t out[FKV_MAX_VALUE_BYTES];
    size_t length = 0U;
    enum fkv_status status = FKV_OK;

    format_test_store(&store, 2U);
    memset(full_value, 0x58, sizeof(full_value));
    for (size_t writes = 0U; writes < 200U && status == FKV_OK; ++writes) {
        status = fkv_put(&store, key_k, 1U, full_value, sizeof(full_value));
    }
    TEST_ASSERT_EQUAL(FKV_NO_SPACE, status);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_get(&store, key_k, 1U, out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_UINT(FKV_MAX_VALUE_BYTES, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(full_value, out, sizeof(out));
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

    create_test_device(16U);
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

    create_test_device(16U);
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

    format_test_store(&store, 16U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, long_key, sizeof(long_key), value_xyz, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, short_key, sizeof(short_key), value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_get(&store, short_key, sizeof(short_key), out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value_abc, out, 3U);
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_get(&store, long_key, sizeof(long_key), out, sizeof(out), &length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value_xyz, out, 3U);
}

/* The bytes after the first 48 of a transaction that puts "k", puts "j", deletes "k" and commits
 * three operations in transaction 2. The CRC bytes were computed outside the engine. */
static const uint8_t transaction_tail[45] = {
    0x01U, 0x01U, 0x03U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x08U, 0x56U, 0xE9U, 0x37U,
    0x6AU, 0x78U, 0x79U, 0x7AU, 0x02U, 0x01U, 0x00U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U,
    0xE4U, 0x28U, 0x25U, 0x97U, 0x6BU, 0x03U, 0x00U, 0x04U, 0x00U, 0x02U, 0x00U, 0x00U,
    0x00U, 0xFDU, 0xCFU, 0xC5U, 0xABU, 0x03U, 0x00U, 0x00U, 0x00U};

/* The seal that close writes after transaction 2. */
static const uint8_t seal_after_transaction_two[12] = {0x04U, 0x00U, 0x00U, 0x00U, 0x02U, 0x00U,
                                                       0x00U, 0x00U, 0x66U, 0x13U, 0x52U, 0x12U};

static const uint8_t record_put_type[1] = {0x01U};
static const uint8_t record_commit_type[1] = {0x03U};

static void test_transaction_calls_out_of_order_are_refused(void)
{
    struct fkv_store store;

    format_test_store(&store, 16U);
    TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_transaction_abort(&store));
    TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_transaction_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_delete(&store, key_k, 1U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_transaction_commit(&store));
}

static void test_transaction_writes_its_operations_and_one_commit(void)
{
    struct fkv_store store;
    uint8_t value[3] = {0U};
    size_t length = 0U;

    format_test_store(&store, 16U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, key_j, 1U, value_xyz, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_delete(&store, key_k, 1U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    expect_flash(0U, first_put_sector, 48U);
    expect_flash(48U, transaction_tail, sizeof(transaction_tail));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_get(&store, key_j, 1U, value, sizeof(value), &length));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value_xyz, value, 3U);
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_get(&store, key_k, 1U, value, sizeof(value), &length));
}

static void test_transaction_abort_discards_its_operations(void)
{
    struct fkv_store store;
    uint8_t value[3] = {0U};
    size_t length = 0U;
    uint64_t before;

    format_test_store(&store, 16U);
    before = current_operation_count();
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_abort(&store));
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_get(&store, key_k, 1U, value, sizeof(value), &length));
    TEST_ASSERT_EQUAL_UINT64(before, current_operation_count());
}

static void test_transaction_refuses_more_operations_than_its_limit(void)
{
    struct fkv_store store;
    uint8_t key[2] = {0x01U, 0x00U};
    const uint8_t value[1] = {0x02U};

    format_test_store(&store, 16U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    for (size_t index = 0U; index < FKV_MAX_TRANSACTION_OPERATIONS; ++index) {
        key[1] = (uint8_t)index;
        TEST_ASSERT_EQUAL(FKV_OK,
                          fkv_transaction_put(&store, key, sizeof(key), value, sizeof(value)));
    }
    key[1] = 0x20U;
    TEST_ASSERT_EQUAL(FKV_CAPACITY,
                      fkv_transaction_put(&store, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_abort(&store));
}

/* A delete inside a transaction must name a key that is present at that point of the transaction,
 * counting the earlier operations of the same transaction. */
static void test_transaction_delete_needs_the_key_at_that_point(void)
{
    struct fkv_store store;
    uint8_t value[3] = {0U};
    size_t length = 0U;

    format_test_store(&store, 16U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_transaction_delete(&store, key_k, 1U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_delete(&store, key_k, 1U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_get(&store, key_k, 1U, value, sizeof(value), &length));
}

/* Counting the operations in order, an intermediate state above the key limit is refused even when
 * the final state fits; the same keys in the order that fits are accepted. */
static void test_transaction_exceeding_the_key_limit_is_refused_without_writing(void)
{
    struct fkv_store store;
    uint8_t key[2] = {0x01U, 0x00U};
    const uint8_t existing[2] = {0x01U, 0x00U};
    const uint8_t fresh[2] = {0x02U, 0x00U};
    const uint8_t value[1] = {0x02U};
    uint64_t before;

    format_test_store(&store, 16U);
    for (size_t index = 0U; index < FKV_MAX_KEYS; ++index) {
        key[1] = (uint8_t)index;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key, sizeof(key), value, sizeof(value)));
    }
    before = current_operation_count();
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, fresh, sizeof(fresh), value, 1U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_delete(&store, existing, sizeof(existing)));
    TEST_ASSERT_EQUAL(FKV_CAPACITY, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL_UINT64(before, current_operation_count());
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_abort(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_delete(&store, existing, sizeof(existing)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, fresh, sizeof(fresh), value, 1U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
}

/* A transaction that does not fit in the rest of the active sector starts a new sector, whose
 * header has the next sequence number and no snapshot flag. */
static void test_transaction_moves_to_the_next_sector_when_the_active_sector_has_no_room(void)
{
    struct fkv_store store;
    uint8_t full_value[FKV_MAX_VALUE_BYTES];
    uint8_t sector_header[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header header = {0U, false};
    uint8_t key[2] = {0x01U, 0x00U};

    format_test_store(&store, 16U);
    memset(full_value, 0x58, sizeof(full_value));
    for (size_t index = 0U; index < 37U; ++index) {
        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, full_value, sizeof(full_value)));
    }
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    for (size_t index = 0U; index < 8U; ++index) {
        key[1] = (uint8_t)index;
        TEST_ASSERT_EQUAL(
            FKV_OK, fkv_transaction_put(&store, key, sizeof(key), full_value, sizeof(full_value)));
    }
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, 4096U, sector_header, sizeof(sector_header)));
    TEST_ASSERT_EQUAL(FKV_SECTOR_VALID, fkv_sector_header_parse(sector_header, &header));
    TEST_ASSERT_EQUAL_UINT32(2U, header.sequence);
    TEST_ASSERT_FALSE(header.snapshot);
    expect_flash(4096U + FKV_SECTOR_HEADER_BYTES, record_put_type, 1U);
    expect_flash(4096U + FKV_SECTOR_HEADER_BYTES + (8U * 78U), record_commit_type, 1U);
}

/* Reads the header of the sector at sector_index and checks its sequence number and snapshot flag.
 */
static void expect_sector_header(size_t sector_size_bytes, size_t sector_index, uint32_t sequence,
                                 bool snapshot)
{
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header header = {0U, false};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(test_device, sector_index * sector_size_bytes,
                                                    bytes, sizeof(bytes)));
    TEST_ASSERT_EQUAL(FKV_SECTOR_VALID, fkv_sector_header_parse(bytes, &header));
    TEST_ASSERT_EQUAL_UINT32(sequence, header.sequence);
    TEST_ASSERT_EQUAL(snapshot, header.snapshot);
}

/* In 3072-byte sectors a full snapshot and the largest transaction each fit, but not together. The
 * first session fills sector 0 with 32 keys of two bytes and 64-byte values: 32 bytes of snapshot,
 * 32 puts of 94 bytes and a 12-byte seal, 3052 bytes. The first write of the next session writes
 * its snapshot, 2528 bytes with sequence 2, into sector 1. Its transaction of eight puts, 640
 * bytes, does not fit after the snapshot, so it goes into sector 0, which the committed snapshot
 * has freed, with sequence 3. */
static void test_first_write_moves_a_transaction_that_does_not_fit_after_its_snapshot(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 3072U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    struct fkv_store store;
    struct fkv_flash_port port = {0};
    uint8_t key[2] = {0x01U, 0x00U};
    uint8_t first_value[FKV_MAX_VALUE_BYTES];
    uint8_t second_value[FKV_MAX_VALUE_BYTES];

    memset(first_value, 0x58, sizeof(first_value));
    memset(second_value, 0x59, sizeof(second_value));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    for (size_t index = 0U; index < FKV_MAX_KEYS; ++index) {
        key[1] = (uint8_t)index;
        TEST_ASSERT_EQUAL(FKV_OK,
                          fkv_put(&store, key, sizeof(key), first_value, sizeof(first_value)));
    }
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&store, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    for (size_t index = 0U; index < FKV_MAX_TRANSACTION_OPERATIONS; ++index) {
        key[1] = (uint8_t)index;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, key, sizeof(key), second_value,
                                                      sizeof(second_value)));
    }
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));

    expect_sector_header(3072U, 1U, 2U, true);
    expect_sector_header(3072U, 0U, 3U, false);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&store, &port));
    for (size_t index = 0U; index < FKV_MAX_KEYS; ++index) {
        uint8_t out[FKV_MAX_VALUE_BYTES] = {0U};
        size_t length = 0U;

        key[1] = (uint8_t)index;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_get(&store, key, sizeof(key), out, sizeof(out), &length));
        TEST_ASSERT_EQUAL_HEX8_ARRAY(
            index < FKV_MAX_TRANSACTION_OPERATIONS ? second_value : first_value, out, sizeof(out));
    }
}

static void test_close_writes_a_seal_and_refuses_later_calls(void)
{
    struct fkv_store store;
    uint8_t value[3] = {0U};
    size_t length = 0U;

    format_test_store(&store, 16U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    expect_flash(64U, seal_after_transaction_two, sizeof(seal_after_transaction_two));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_get(&store, key_k, 1U, value, sizeof(value), &length));
}

static void test_close_without_a_session_writes_nothing(void)
{
    struct fkv_store store;
    uint64_t before;

    format_test_store(&store, 16U);
    before = current_operation_count();
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL_UINT64(before, current_operation_count());
}

static void test_close_is_refused_while_a_transaction_is_open(void)
{
    struct fkv_store store;

    format_test_store(&store, 16U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_abort(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_erases_every_sector_and_opens_an_empty_store);
    RUN_TEST(test_open_on_blank_flash_opens_an_empty_store);
    RUN_TEST(test_open_of_a_valid_header_without_records_opens_empty);
    RUN_TEST(test_store_that_was_never_opened_refuses_every_call);
    RUN_TEST(test_geometry_outside_the_engine_limits_is_refused);
    RUN_TEST(test_geometry_within_the_engine_limits_opens);
    RUN_TEST(test_invalid_arguments_are_refused_before_any_write);
    RUN_TEST(test_first_put_writes_the_snapshot_then_the_transaction);
    RUN_TEST(test_second_put_in_a_session_writes_no_snapshot);
    RUN_TEST(test_delete_writes_a_delete_record_and_then_the_key_is_absent);
    RUN_TEST(test_get_returns_the_stored_value_and_its_length);
    RUN_TEST(test_get_refuses_a_null_value_buffer_with_a_capacity);
    RUN_TEST(test_get_takes_a_const_store);
    RUN_TEST(test_put_moves_to_the_next_sector_when_the_active_sector_is_full);
    RUN_TEST(test_put_refuses_a_new_key_beyond_the_key_limit_without_writing);
    RUN_TEST(test_get_into_a_too_small_buffer_reports_the_length_and_copies_nothing);
    RUN_TEST(test_put_reports_no_space_when_every_sector_is_in_use_and_stays_open);
    RUN_TEST(test_port_error_during_a_write_closes_the_store);
    RUN_TEST(test_port_error_on_a_sector_header_closes_the_store);
    RUN_TEST(test_open_stops_when_a_sector_header_cannot_be_read);
    RUN_TEST(test_keys_that_are_prefixes_of_each_other_stay_distinct);
    RUN_TEST(test_transaction_calls_out_of_order_are_refused);
    RUN_TEST(test_transaction_writes_its_operations_and_one_commit);
    RUN_TEST(test_transaction_abort_discards_its_operations);
    RUN_TEST(test_transaction_refuses_more_operations_than_its_limit);
    RUN_TEST(test_transaction_delete_needs_the_key_at_that_point);
    RUN_TEST(test_transaction_exceeding_the_key_limit_is_refused_without_writing);
    RUN_TEST(test_transaction_moves_to_the_next_sector_when_the_active_sector_has_no_room);
    RUN_TEST(test_first_write_moves_a_transaction_that_does_not_fit_after_its_snapshot);
    RUN_TEST(test_close_writes_a_seal_and_refuses_later_calls);
    RUN_TEST(test_close_without_a_session_writes_nothing);
    RUN_TEST(test_close_is_refused_while_a_transaction_is_open);
    return UNITY_END();
}
