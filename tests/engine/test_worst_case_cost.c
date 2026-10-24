#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <unity.h>

#include "engine_fixture.h"
#include "failing_port.h"

/* The worst-case flash work of the engine's calls, with the default capacities: 32 keys, keys of up
 * to 16 bytes, values of up to 64 bytes and transactions of up to 8 operations.
 *
 * With a program unit of 1, a sector header slot takes 16 bytes, the largest put 12 + 16 + 64 = 92,
 * a commit 16 and a seal 12. A full snapshot takes 32 * 92 + 16 = 2960 bytes and the largest
 * transaction 8 * 92 + 16 = 752. A write is a sector header, a snapshot and a transaction; a close
 * is a sector header, a snapshot and a seal; an open writes a sector header and a snapshot, and
 * reads every header and at most every sector once, from its first record slot to its end, each
 * slot with at most two calls.
 *
 * The measured costs come from a full store on 16 sectors of 4096 bytes: 32 keys of 16 bytes with
 * 64-byte values, and a live chain of four sectors, the chain limit, whose last sector is full. */

static struct fsim_device *test_device;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

static enum fkv_port_status unexpected_read(void *context, size_t address_bytes, uint8_t *buffer,
                                            size_t length_bytes)
{
    (void)context;
    (void)address_bytes;
    memset(buffer, 0xFF, length_bytes);
    TEST_FAIL_MESSAGE("fkv_worst_case_cost read the flash");
    return FKV_PORT_ERROR;
}

static enum fkv_port_status unexpected_program(void *context, size_t address_bytes,
                                               const uint8_t *buffer, size_t length_bytes)
{
    (void)context;
    (void)address_bytes;
    (void)buffer;
    (void)length_bytes;
    TEST_FAIL_MESSAGE("fkv_worst_case_cost programmed the flash");
    return FKV_PORT_ERROR;
}

static enum fkv_port_status unexpected_erase(void *context, size_t sector_index)
{
    (void)context;
    (void)sector_index;
    TEST_FAIL_MESSAGE("fkv_worst_case_cost erased the flash");
    return FKV_PORT_ERROR;
}

/* A port of the given geometry whose functions fail the test when called. */
static struct fkv_flash_port geometry_port(size_t sector_size_bytes, size_t sector_count,
                                           size_t program_unit_bytes)
{
    const struct fkv_flash_port port = {.context = NULL,
                                        .sector_size_bytes = sector_size_bytes,
                                        .sector_count = sector_count,
                                        .program_unit_bytes = program_unit_bytes,
                                        .read = unexpected_read,
                                        .program = unexpected_program,
                                        .erase = unexpected_erase};
    return port;
}

static void expect_cost(const struct fkv_operation_cost *expected,
                        const struct fkv_operation_cost *actual, const char *name)
{
    TEST_ASSERT_EQUAL_UINT_MESSAGE(expected->erase_count, actual->erase_count, name);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(expected->program_count, actual->program_count, name);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(expected->program_bytes, actual->program_bytes, name);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(expected->read_count, actual->read_count, name);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(expected->read_bytes, actual->read_bytes, name);
}

static void expect_worst_case(const struct fkv_flash_port *port,
                              const struct fkv_operation_cost *write,
                              const struct fkv_operation_cost *close,
                              const struct fkv_operation_cost *open)
{
    struct fkv_worst_case cost;

    memset(&cost, 0xA5, sizeof(cost));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_worst_case_cost(port, &cost));
    expect_cost(write, &cost.write, "write");
    expect_cost(close, &cost.close, "close");
    expect_cost(open, &cost.open, "open");
}

/* The reserve is 1, since 16 + 2960 + 752 = 3728 bytes fit in a sector. A write erases one sector
 * and programs 1 + 33 + 9 = 43 slots of 3728 bytes; a close programs 1 + 33 + 1 = 35 slots of
 * 16 + 2960 + 12 = 2988 bytes; an open programs 34 slots of 2976 bytes. The open reads 16 headers
 * and 16 sectors of ceil(4080 / 12) = 340 slots: 16 + 16 * 680 = 10896 calls and
 * 16 * 16 + 16 * 4080 = 65536 bytes. */
static void test_worst_case_cost_of_the_comparison_geometry(void)
{
    const struct fkv_flash_port port = geometry_port(4096U, 16U, 1U);
    const struct fkv_operation_cost write = {1U, 43U, 3728U, 0U, 0U};
    const struct fkv_operation_cost close = {1U, 35U, 2988U, 0U, 0U};
    const struct fkv_operation_cost open = {1U, 34U, 2976U, 10896U, 65536U};

    expect_worst_case(&port, &write, &close, &open);
}

/* With a program unit of 32, a header slot takes 32 bytes, a put 96, a commit 32 and a seal 32. A
 * full snapshot takes 32 * 96 + 32 = 3104 bytes and the largest transaction 8 * 96 + 32 = 800, and
 * 32 + 3104 + 800 = 3936 bytes fit in a sector, so the reserve is 1. A write programs 3936 bytes, a
 * close 32 + 3104 + 32 = 3168 and an open 32 + 3104 = 3136. The open reads 16 sectors of
 * 4064 / 32 = 127 slots: 16 + 16 * 254 = 4080 calls and 16 * 16 + 16 * 4064 = 65280 bytes. */
static void test_worst_case_cost_rounds_every_slot_to_the_program_unit(void)
{
    const struct fkv_flash_port port = geometry_port(4096U, 16U, 32U);
    const struct fkv_operation_cost write = {1U, 43U, 3936U, 0U, 0U};
    const struct fkv_operation_cost close = {1U, 35U, 3168U, 0U, 0U};
    const struct fkv_operation_cost open = {1U, 34U, 3136U, 4080U, 65280U};

    expect_worst_case(&port, &write, &close, &open);
}

/* A sector of 2976 bytes holds a full snapshot with its header, 16 + 2960, but not the largest
 * transaction beside it, so the reserve is 2. A write erases two sectors and programs
 * 2 + 33 + 9 = 44 slots of 32 + 2960 + 752 = 3744 bytes; a close programs 2 + 33 + 1 = 36 slots of
 * 32 + 2960 + 12 = 3004 bytes. The open reads 5 headers and 5 sectors of ceil(2960 / 12) = 247
 * slots: 5 + 5 * 494 = 2475 calls and 5 * 16 + 5 * 2960 = 14880 bytes. */
static void test_worst_case_cost_counts_two_sectors_when_the_reserve_is_two(void)
{
    const struct fkv_flash_port port = geometry_port(2976U, 5U, 1U);
    const struct fkv_operation_cost write = {2U, 44U, 3744U, 0U, 0U};
    const struct fkv_operation_cost close = {2U, 36U, 3004U, 0U, 0U};
    const struct fkv_operation_cost open = {1U, 34U, 2976U, 2475U, 14880U};

    expect_worst_case(&port, &write, &close, &open);
}

/* The sector count changes only the open's reads: 3 sectors, the fewest that 4096-byte sectors
 * accept, read 3 + 3 * 680 = 2043 calls and 3 * 4096 = 12288 bytes; 64 sectors, the most, read
 * 64 + 64 * 680 = 43584 calls and 64 * 4096 = 262144 bytes. */
static void test_worst_case_cost_of_the_fewest_and_the_most_sectors(void)
{
    const struct fkv_flash_port fewest = geometry_port(4096U, 3U, 1U);
    const struct fkv_flash_port most = geometry_port(4096U, 64U, 1U);
    const struct fkv_operation_cost write = {1U, 43U, 3728U, 0U, 0U};
    const struct fkv_operation_cost close = {1U, 35U, 2988U, 0U, 0U};
    const struct fkv_operation_cost fewest_open = {1U, 34U, 2976U, 2043U, 12288U};
    const struct fkv_operation_cost most_open = {1U, 34U, 2976U, 43584U, 262144U};

    expect_worst_case(&fewest, &write, &close, &fewest_open);
    expect_worst_case(&most, &write, &close, &most_open);
}

static void test_worst_case_cost_refuses_a_null_argument_and_leaves_the_output(void)
{
    const struct fkv_flash_port port = geometry_port(4096U, 16U, 1U);
    struct fkv_worst_case cost;
    struct fkv_worst_case untouched;

    memset(&cost, 0xA5, sizeof(cost));
    memset(&untouched, 0xA5, sizeof(untouched));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_worst_case_cost(NULL, &cost));
    TEST_ASSERT_EQUAL_MEMORY(&untouched, &cost, sizeof(cost));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_worst_case_cost(&port, NULL));
}

/* Each geometry that fkv_format refuses: 0, 1 and 2 sectors of 4096 bytes, whose chain limit is
 * below the reserve; 65 sectors, above FKV_MAX_SECTORS; 4 sectors of 2976 bytes, whose chain limit
 * of 1 is below their reserve of 2; 2975-byte sectors, which do not hold a full snapshot; and the
 * program units 3 and 64. */
static void test_worst_case_cost_refuses_the_geometries_that_format_refuses(void)
{
    static const size_t refused[8][3] = {{4096U, 0U, 1U},  {4096U, 1U, 1U},  {4096U, 2U, 1U},
                                         {4096U, 65U, 1U}, {2976U, 4U, 1U},  {2975U, 5U, 1U},
                                         {4096U, 16U, 3U}, {4096U, 16U, 64U}};
    struct fkv_worst_case untouched;

    memset(&untouched, 0xA5, sizeof(untouched));
    for (size_t index = 0U; index < 8U; ++index) {
        const struct fkv_flash_port port =
            geometry_port(refused[index][0], refused[index][1], refused[index][2]);
        struct fkv_worst_case cost;
        char message[32];

        (void)snprintf(message, sizeof(message), "geometry %zu", index);
        memset(&cost, 0xA5, sizeof(cost));
        TEST_ASSERT_EQUAL_MESSAGE(FKV_INVALID_ARGUMENT, fkv_worst_case_cost(&port, &cost), message);
        TEST_ASSERT_EQUAL_MEMORY_MESSAGE(&untouched, &cost, sizeof(cost), message);
    }
}

/* Fills key with 16 bytes of 0x41 + index. */
static void make_key(size_t index, uint8_t *key)
{
    memset(key, (int)(0x41U + index), FKV_MAX_KEY_BYTES);
}

static void put_key(struct fkv_store *store, size_t index, uint8_t fill, size_t value_length)
{
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[FKV_MAX_VALUE_BYTES];

    make_key(index, key);
    memset(value, fill, sizeof(value));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, key, sizeof(key), value, value_length));
}

/* Formats 16 sectors through state and fills the store. A put of a 16-byte key and a 64-byte value
 * takes 92 + 16 = 108 bytes. The first put of the session writes an empty snapshot, 16 + 16 bytes,
 * into sector 0, and 37 puts fill it to byte 4028; sectors 1 and 2 take 37 puts each, to byte
 * 16 + 37 * 108 = 4012. Sector 3 takes 36 puts, to byte 3904, then a put of key 0 with a 40-byte
 * value, 84 bytes, and one with a 64-byte value, which ends at byte 4096. The chain then holds
 * sectors 0 to 3 with sequence numbers 1 to 4, and every key holds a 64-byte value of 0x61. */
static void create_full_store(struct failing_port_state *state, struct fkv_store *store)
{
    struct fkv_flash_port inner = {0};

    test_device = fixture_create_device();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &inner));
    const struct fkv_flash_port port = failing_port_wrap(state, &inner);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(store, &port));
    for (size_t put = 0U; put < 147U; ++put) {
        put_key(store, put % 32U, 0x61U, FKV_MAX_VALUE_BYTES);
    }
    put_key(store, 0U, 0x62U, 40U);
    put_key(store, 0U, 0x61U, FKV_MAX_VALUE_BYTES);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 3U, 4U, false);
    failing_port_clear_counts(state);
}

/* Opens the largest transaction: puts of keys 0 to 7 with 64-byte values of 0x77. */
static void begin_largest_transaction(struct fkv_store *store)
{
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[FKV_MAX_VALUE_BYTES];

    memset(value, 0x77, sizeof(value));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(store));
    for (size_t index = 0U; index < 8U; ++index) {
        make_key(index, key);
        TEST_ASSERT_EQUAL(FKV_OK,
                          fkv_transaction_put(store, key, sizeof(key), value, sizeof(value)));
    }
}

/* The transaction needs 752 bytes and the chain is at its limit with a full last sector, so the
 * commit compacts: it erases sector 4 and writes its header with sequence 5, the 32 entries and
 * their commit, then the 8 puts and their commit: 1 erase, 1 + 33 + 9 = 43 programs and
 * 16 + 2960 + 752 = 3728 bytes, the write cost of the comparison geometry. */
static void test_write_that_compacts_a_full_store_does_the_worst_case_work(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    const struct fkv_operation_cost expected = {1U, 43U, 3728U, 0U, 0U};

    create_full_store(&state, &store);
    begin_largest_transaction(&store);
    failing_port_clear_counts(&state);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    expect_cost(&expected, &state.cost, "write");
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 4U, 5U, true);
}

/* The seal does not fit in the full last sector and the chain is at its limit, so the close
 * compacts into sector 4 with sequence 5 and seals there: 1 erase, 1 + 33 + 1 = 35 programs and
 * 16 + 2960 + 12 = 2988 bytes, the close cost of the comparison geometry. */
static void test_close_that_compacts_a_full_store_does_the_worst_case_work(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    const struct fkv_operation_cost expected = {1U, 35U, 2988U, 0U, 0U};

    create_full_store(&state, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    expect_cost(&expected, &state.cost, "close");
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 4U, 5U, true);
}

/* The full store was not closed, so an open writes a snapshot into sector 4 with sequence 5: 1
 * erase, 34 programs and 2976 bytes, the open's writes of the comparison geometry. It reads the 16
 * headers, 16 calls of 16 bytes, then the four sectors of the chain, each record with a call for
 * its 12-byte header and one for the rest:
 * - sector 0: the empty snapshot's commit, 37 puts with their commits and an empty slot, 2 + 148 +
 * 1 = 151 calls of 16 + 3996 + 12 = 4024 bytes;
 * - sectors 1 and 2: 37 puts and an empty slot, 149 calls of 3996 + 12 = 4008 bytes each;
 * - sector 3: 38 puts and no empty slot, 152 calls of 4080 bytes.
 * In all, 16 + 151 + 149 + 149 + 152 = 617 calls and 256 + 4024 + 4008 + 4008 + 4080 = 16376
 * bytes. */
static void test_open_of_a_full_unsealed_store_writes_the_worst_case_snapshot(void)
{
    struct failing_port_state state = {0};
    struct failing_port_state reopen_state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    struct fkv_flash_port inner = {0};
    const struct fkv_operation_cost expected = {1U, 34U, 2976U, 617U, 16376U};

    create_full_store(&state, &store);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &inner));
    const struct fkv_flash_port port = failing_port_wrap(&reopen_state, &inner);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&reopened, &port));
    expect_cost(&expected, &reopen_state.cost, "open");
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 4U, 5U, true);
}

/* The compacting commit above with its last program, the transaction's commit and the 44th call,
 * failing in sector 4. The commit marks sector 4 failed and redoes the write after a compaction
 * into sector 5 with sequence 6, at the same cost: 2 erases, 86 programs and 7456 bytes, the write
 * cost and one more write cost for the failing sector. A reopen finds the transaction. */
static void test_write_whose_last_record_fails_does_twice_the_worst_case_work(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[FKV_MAX_VALUE_BYTES];
    const struct fkv_operation_cost expected = {2U, 86U, 7456U, 0U, 0U};

    create_full_store(&state, &store);
    begin_largest_transaction(&store);
    failing_port_clear_counts(&state);
    state.fail_call_number = 44U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    expect_cost(&expected, &state.cost, "write");
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 5U, 6U, true);
    make_key(7U, key);
    memset(value, 0x77, sizeof(value));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key, sizeof(key), value, sizeof(value));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_worst_case_cost_of_the_comparison_geometry);
    RUN_TEST(test_worst_case_cost_rounds_every_slot_to_the_program_unit);
    RUN_TEST(test_worst_case_cost_counts_two_sectors_when_the_reserve_is_two);
    RUN_TEST(test_worst_case_cost_of_the_fewest_and_the_most_sectors);
    RUN_TEST(test_worst_case_cost_refuses_a_null_argument_and_leaves_the_output);
    RUN_TEST(test_worst_case_cost_refuses_the_geometries_that_format_refuses);
    RUN_TEST(test_write_that_compacts_a_full_store_does_the_worst_case_work);
    RUN_TEST(test_close_that_compacts_a_full_store_does_the_worst_case_work);
    RUN_TEST(test_open_of_a_full_unsealed_store_writes_the_worst_case_snapshot);
    RUN_TEST(test_write_whose_last_record_fails_does_twice_the_worst_case_work);
    return UNITY_END();
}
