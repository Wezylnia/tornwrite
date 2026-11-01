#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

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

/* Key "j" and key "k", one byte each. */
static const uint8_t key_j[1] = {0x6AU};
static const uint8_t key_k[1] = {0x6BU};
static const uint8_t value_abc[3] = {0x61U, 0x62U, 0x63U};
static const uint8_t value_xyz[3] = {0x78U, 0x79U, 0x7AU};

/* The bytes that a transaction writes to an empty store: the snapshot sector's header, a commit of
 * no keys in transaction 1, then one operations record of the put of "k", the put of "j" and the
 * delete of "k" in transaction 2, and the commit that counts that one record. The CRC bytes were
 * computed outside the engine. */
static const uint8_t transaction_sector[81] = {
    0x46U, 0x4BU, 0x56U, 0x31U, 0x03U, 0x01U, 0x00U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U,
    0x18U, 0x51U, 0xBAU, 0x8EU, 0x03U, 0x00U, 0x04U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U,
    0xADU, 0xC1U, 0xA3U, 0x12U, 0x00U, 0x00U, 0x00U, 0x00U, 0x05U, 0x00U, 0x15U, 0x00U,
    0x02U, 0x00U, 0x00U, 0x00U, 0x95U, 0x45U, 0x41U, 0x38U, 0x01U, 0x01U, 0x03U, 0x00U,
    0x6BU, 0x61U, 0x62U, 0x63U, 0x01U, 0x01U, 0x03U, 0x00U, 0x6AU, 0x78U, 0x79U, 0x7AU,
    0x02U, 0x01U, 0x00U, 0x00U, 0x6BU, 0x03U, 0x00U, 0x04U, 0x00U, 0x02U, 0x00U, 0x00U,
    0x00U, 0x7CU, 0xECU, 0xA2U, 0x14U, 0x01U, 0x00U, 0x00U, 0x00U};

/* The seal that close writes after transaction 2. */
static const uint8_t seal_after_transaction_two[12] = {0x04U, 0x00U, 0x00U, 0x00U, 0x02U, 0x00U,
                                                       0x00U, 0x00U, 0x66U, 0x13U, 0x52U, 0x12U};

static const uint8_t record_operations_type[1] = {0x05U};
static const uint8_t record_commit_type[1] = {0x03U};

static void test_transaction_calls_out_of_order_are_refused(void)
{
    struct fkv_store store;

    test_device = fixture_create_formatted_device(16U, &store);
    TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_transaction_abort(&store));
    TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_transaction_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_transaction_delete(&store, key_k, 1U));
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

    test_device = fixture_create_formatted_device(16U, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, key_j, 1U, value_xyz, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_delete(&store, key_k, 1U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    fixture_expect_flash(test_device, 0U, transaction_sector, sizeof(transaction_sector));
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

    test_device = fixture_create_formatted_device(16U, &store);
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_abort(&store));
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, fkv_get(&store, key_k, 1U, value, sizeof(value), &length));
    TEST_ASSERT_EQUAL_UINT64(before, fixture_operation_count(test_device));
}

/* Eight operations, the limit, are queued. A ninth put or delete is refused, and the commit applies
 * the eight puts alone. */
static void test_transaction_refuses_more_operations_than_its_limit(void)
{
    struct fkv_store store;
    uint8_t key[2] = {0x01U, 0x00U};
    const uint8_t value[1] = {0x02U};

    test_device = fixture_create_formatted_device(16U, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    for (size_t index = 0U; index < FKV_MAX_TRANSACTION_OPERATIONS; ++index) {
        key[1] = (uint8_t)index;
        TEST_ASSERT_EQUAL(FKV_OK,
                          fkv_transaction_put(&store, key, sizeof(key), value, sizeof(value)));
    }
    key[1] = 0x20U;
    TEST_ASSERT_EQUAL(FKV_CAPACITY,
                      fkv_transaction_put(&store, key, sizeof(key), value, sizeof(value)));
    key[1] = 0x00U;
    TEST_ASSERT_EQUAL(FKV_CAPACITY, fkv_transaction_delete(&store, key, sizeof(key)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    for (size_t index = 0U; index < FKV_MAX_TRANSACTION_OPERATIONS; ++index) {
        key[1] = (uint8_t)index;
        fixture_expect_value(&store, key, sizeof(key), value, sizeof(value));
    }
    key[1] = 0x20U;
    fixture_expect_absent(&store, key, sizeof(key));
}

/* Each argument that fkv_put or fkv_delete refuses is refused by the queueing calls too, and a NULL
 * store by every transaction call. Nothing is queued: the commit that follows writes nothing. */
static void test_transaction_calls_refuse_invalid_arguments_and_queue_nothing(void)
{
    struct fkv_store store;
    const uint8_t value[FKV_MAX_VALUE_BYTES + 1U] = {0U};
    uint64_t before;

    test_device = fixture_create_formatted_device(16U, &store);
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_transaction_begin(NULL));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_transaction_put(NULL, key_k, 1U, value, 1U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_transaction_put(&store, NULL, 1U, value, 1U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_transaction_put(&store, key_k, 0U, value, 1U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_transaction_put(&store, key_k, 17U, value, 1U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_transaction_put(&store, key_k, 1U, value, 65U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_transaction_put(&store, key_k, 1U, NULL, 1U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_transaction_delete(NULL, key_k, 1U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_transaction_delete(&store, NULL, 1U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_transaction_delete(&store, key_k, 0U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_transaction_delete(&store, key_k, 17U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_transaction_commit(NULL));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_transaction_abort(NULL));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL_UINT64(before, fixture_operation_count(test_device));
    fixture_expect_absent(&store, key_k, sizeof(key_k));
}

/* A delete inside a transaction must name a key that is present at that point of the transaction,
 * counting the earlier operations of the same transaction. */
static void test_transaction_delete_needs_the_key_at_that_point(void)
{
    struct fkv_store store;
    uint8_t value[3] = {0U};
    size_t length = 0U;

    test_device = fixture_create_formatted_device(16U, &store);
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

    test_device = fixture_create_formatted_device(16U, &store);
    for (size_t index = 0U; index < FKV_MAX_KEYS; ++index) {
        key[1] = (uint8_t)index;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key, sizeof(key), value, sizeof(value)));
    }
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, fresh, sizeof(fresh), value, 1U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_delete(&store, existing, sizeof(existing)));
    TEST_ASSERT_EQUAL(FKV_CAPACITY, fkv_transaction_commit(&store));
    TEST_ASSERT_EQUAL_UINT64(before, fixture_operation_count(test_device));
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

    test_device = fixture_create_formatted_device(16U, &store);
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
    /* The eight puts are one operations record of 12 + 8 × 70 = 572 bytes, then the commit. */
    fixture_expect_flash(test_device, 4096U + FKV_SECTOR_HEADER_BYTES, record_operations_type, 1U);
    fixture_expect_flash(test_device, 4096U + FKV_SECTOR_HEADER_BYTES + 572U, record_commit_type,
                         1U);
}

/* In 2800-byte sectors a full snapshot and the largest transaction each fit, but not together. The
 * first session puts 32 keys of two bytes with 64-byte values, each put an operations record of 82
 * bytes and a commit of 16: 28 puts fill sector 0 after its 32 bytes of header and snapshot commit,
 * and the other four go to sector 1 with sequence 2. The open of the next session writes its
 * snapshot into sector 2 with sequence 1 + 10 + 1 = 12: 32 entries of 70 bytes in four operations
 * records of 9, 9, 9 and 5 entries, 2320 bytes with the header and the commit, which leaves 480
 * bytes. A transaction of eight puts, one record of 572 bytes and a commit of 16, does not fit
 * there, so it goes into sector 3, the next in cyclic order, with sequence 13. */
static void test_transaction_that_does_not_fit_after_the_open_snapshot_takes_the_next_sector(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 2800U,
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

    fixture_expect_sector_header(test_device, 2800U, 1U, 2U, false);
    fixture_expect_sector_header(test_device, 2800U, 2U, 12U, true);
    fixture_expect_sector_header(test_device, 2800U, 3U, 13U, false);
    fixture_expect_sector_header(test_device, 2800U, 0U, 1U, true);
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

    test_device = fixture_create_formatted_device(16U, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    fixture_expect_flash(test_device, 68U, seal_after_transaction_two,
                         sizeof(seal_after_transaction_two));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_put(&store, key_k, 1U, value_abc, 3U));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_get(&store, key_k, 1U, value, sizeof(value), &length));
}

static void test_close_without_a_session_writes_nothing(void)
{
    struct fkv_store store;
    uint64_t before;

    test_device = fixture_create_formatted_device(16U, &store);
    before = fixture_operation_count(test_device);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL_UINT64(before, fixture_operation_count(test_device));
}

static void test_close_is_refused_while_a_transaction_is_open(void)
{
    struct fkv_store store;

    test_device = fixture_create_formatted_device(16U, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_TRANSACTION_STATE, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_abort(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_transaction_calls_out_of_order_are_refused);
    RUN_TEST(test_transaction_writes_its_operations_and_one_commit);
    RUN_TEST(test_transaction_abort_discards_its_operations);
    RUN_TEST(test_transaction_refuses_more_operations_than_its_limit);
    RUN_TEST(test_transaction_calls_refuse_invalid_arguments_and_queue_nothing);
    RUN_TEST(test_transaction_delete_needs_the_key_at_that_point);
    RUN_TEST(test_transaction_exceeding_the_key_limit_is_refused_without_writing);
    RUN_TEST(test_transaction_moves_to_the_next_sector_when_the_active_sector_has_no_room);
    RUN_TEST(test_transaction_that_does_not_fit_after_the_open_snapshot_takes_the_next_sector);
    RUN_TEST(test_close_writes_a_seal_and_refuses_later_calls);
    RUN_TEST(test_close_without_a_session_writes_nothing);
    RUN_TEST(test_close_is_refused_while_a_transaction_is_open);
    return UNITY_END();
}
