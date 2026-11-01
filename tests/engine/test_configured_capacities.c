#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <flashsim/flashsim.h>
#include <unity.h>

#include "failing_port.h"
#include "format.h"
#include "sector_allocation.h"

/* The engine built with capacities other than its defaults, as the library flashkv_small_capacities
 * of tests/CMakeLists.txt: 8 keys of up to 8 bytes, values of up to 16 bytes, transactions of up to
 * 2 operations and a chain of at most 2 sectors. The adapters are built with the default
 * capacities, so this test reaches flashsim through a port of its own.
 *
 * With a program unit of 1, a sector header slot takes 16 bytes, a commit 16 and a seal 12. A full
 * snapshot is four operations records of two entries, 4 * 12 + 8 * 28 = 272 bytes, and its commit:
 * 288 bytes. The largest transaction is one operations record of two entries, 12 + 2 * 28 = 68
 * bytes, and its commit: 84 bytes. 16 + 288 + 84 = 388 bytes fit in a sector of 512 bytes, so the
 * reserve is 1 on both geometries of this file. */

#if FKV_MAX_KEYS != 8U || FKV_MAX_KEY_BYTES != 8U || FKV_MAX_VALUE_BYTES != 16U ||                 \
    FKV_MAX_TRANSACTION_OPERATIONS != 2U || FKV_MAX_CHAIN_SECTORS != 2U
#error "test_configured_capacities needs the capacities of flashkv_small_capacities"
#endif

static struct fsim_device *test_device;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

static enum fkv_port_status device_read(void *context, size_t address_bytes, uint8_t *buffer,
                                        size_t length_bytes)
{
    return fsim_read(context, address_bytes, buffer, length_bytes) == FSIM_STATUS_OK
               ? FKV_PORT_OK
               : FKV_PORT_ERROR;
}

static enum fkv_port_status device_program(void *context, size_t address_bytes,
                                           const uint8_t *buffer, size_t length_bytes)
{
    return fsim_program(context, address_bytes, buffer, length_bytes) == FSIM_STATUS_OK
               ? FKV_PORT_OK
               : FKV_PORT_ERROR;
}

static enum fkv_port_status device_erase(void *context, size_t sector_index)
{
    return fsim_erase_sector(context, sector_index) == FSIM_STATUS_OK ? FKV_PORT_OK
                                                                      : FKV_PORT_ERROR;
}

/* Returns a port over test_device with sector_count sectors of sector_size_bytes. */
static struct fkv_flash_port device_port(size_t sector_size_bytes, size_t sector_count)
{
    const struct fkv_flash_port port = {.context = test_device,
                                        .sector_size_bytes = sector_size_bytes,
                                        .sector_count = sector_count,
                                        .program_unit_bytes = 1U,
                                        .read = device_read,
                                        .program = device_program,
                                        .erase = device_erase};
    return port;
}

/* Creates test_device with sector_count sectors of sector_size_bytes, programmed one byte at a
 * time, and returns a counting port over it whose counts live in state. */
static struct fkv_flash_port create_port(struct failing_port_state *state, size_t sector_size_bytes,
                                         size_t sector_count)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = sector_size_bytes,
                                           .sector_count = sector_count,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    const struct fkv_flash_port inner = device_port(sector_size_bytes, sector_count);
    return failing_port_wrap(state, &inner);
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

/* Expects the header of sector to hold sequence and the snapshot flag. */
static void expect_sector_header(size_t sector_size_bytes, size_t sector, uint32_t sequence,
                                 bool snapshot)
{
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header header = {0U, false};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, sector * sector_size_bytes, bytes, sizeof(bytes)));
    TEST_ASSERT_EQUAL_INT(FKV_SECTOR_VALID, fkv_sector_header_parse(bytes, &header));
    TEST_ASSERT_EQUAL_UINT32(sequence, header.sequence);
    TEST_ASSERT_EQUAL(snapshot, header.snapshot);
}

/* Fills key with 8 bytes of 0x41 + index. */
static void make_key(size_t index, uint8_t *key)
{
    memset(key, (int)(0x41U + index), FKV_MAX_KEY_BYTES);
}

static void put_key(struct fkv_store *store, size_t index, uint8_t fill)
{
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[FKV_MAX_VALUE_BYTES];

    make_key(index, key);
    memset(value, fill, sizeof(value));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, key, sizeof(key), value, sizeof(value)));
}

/* A write programs 1 + 4 + 1 + 2 + 1 = 9 slots: its header, the snapshot's four records and their
 * commit, the transaction's record and commit, and its anchor. With the switch erase of an anchor
 * sector it makes 2 erases, 9 programs and 16 + 288 + 84 + 12 = 400 bytes. A close programs 1 + 4 +
 * 1 + 1 + 1 = 8 slots of 16 + 288 + 12 + 12 = 328 bytes, with its anchor: 2 erases, 8 programs and
 * 328 bytes. An open erases its snapshot sector, the anchor switch and the switch after an anchor
 * that does not read back, and programs its header, its snapshot, its anchor and the read-back of
 * the anchor: 3 erases, 8 programs and 328 bytes. With a chain limit of 2 the span is
 * min(2 * 2 + 2, D - 1): 6 on 14 data sectors of 4096 bytes and 5 on 6 data sectors of 512 bytes.
 * On 4096-byte sectors the open reads the 2 * 341 anchor slots of 12 bytes, 682 calls and 8184
 * bytes, and two walks of 7 sectors of 681 calls and 4096 bytes, 9534 calls and 57344 bytes; on any
 * content it also reads the 14 data sectors, 9534 calls and 57344 bytes. On 512-byte sectors it
 * reads the 2 * 42 anchor slots, 84 calls and 1008 bytes, and two walks of 6 sectors of 85 calls
 * and 512 bytes, 1020 calls and 6144 bytes; on any content also the 6 data sectors, 510 calls and
 * 3072 bytes. */
static void test_worst_case_cost_follows_the_configured_capacities(void)
{
    struct failing_port_state state = {0};
    const struct fkv_flash_port port = create_port(&state, 4096U, 16U);
    struct fkv_flash_port small_sectors = port;
    struct fkv_worst_case cost;
    /* The write and the close append one anchor each, and read it back by a call of 12 bytes, so
     * they read 1 call and 12 bytes. The read-backs of the open's two anchor programs add 2 calls
     * and 24 bytes to the reads above: 682 + 9534 + 2 = 10218 calls and 8184 + 57344 + 24 = 65552
     * bytes, or 19752 calls and 122896 bytes on any content; on 512-byte sectors 84 + 1020 + 2 =
     * 1106 calls and 1008 + 6144 + 24 = 7176 bytes, or 1616 calls and 10248 bytes on any content.
     */
    const struct fkv_operation_cost write = {2U, 9U, 400U, 1U, 12U};
    const struct fkv_operation_cost close = {2U, 8U, 328U, 1U, 12U};
    const struct fkv_operation_cost open = {3U, 8U, 328U, 10218U, 65552U};
    const struct fkv_operation_cost open_any_content = {3U, 8U, 328U, 19752U, 122896U};
    const struct fkv_operation_cost small_open = {3U, 8U, 328U, 1106U, 7176U};
    const struct fkv_operation_cost small_open_any_content = {3U, 8U, 328U, 1616U, 10248U};

    TEST_ASSERT_EQUAL(FKV_OK, fkv_worst_case_cost(&port, &cost));
    expect_cost(&write, &cost.write, "write");
    expect_cost(&close, &cost.close, "close");
    expect_cost(&open, &cost.open, "open");
    expect_cost(&open_any_content, &cost.open_any_content, "open on any content");
    small_sectors.sector_size_bytes = 512U;
    small_sectors.sector_count = 8U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_worst_case_cost(&small_sectors, &cost));
    expect_cost(&write, &cost.write, "write on 512-byte sectors");
    expect_cost(&close, &cost.close, "close on 512-byte sectors");
    expect_cost(&small_open, &cost.open, "open on 512-byte sectors");
    expect_cost(&small_open_any_content, &cost.open_any_content,
                "open on any content on 512-byte sectors");
    TEST_ASSERT_EQUAL_UINT(0U, state.calls);
}

/* Formats 8 sectors of 512 bytes and puts keys 0 to 7 twice, with 16-byte values of 0x61. A put
 * takes an operations record of 12 + 4 + 8 + 16 = 40 bytes and a commit of 16, 56 bytes. The first
 * put writes an empty snapshot, 16 + 16 bytes, into sector 0, and 8 puts fill it to byte
 * 32 + 8 * 56 = 480; the 9th put opens chain sector 1 with sequence 2, which 8 puts fill to byte
 * 16 + 8 * 56 = 464. The chain then has 2 sectors, its limit, and 48 bytes are left in its last
 * one. */
static void create_store_at_the_chain_limit(struct failing_port_state *state,
                                            struct fkv_store *store)
{
    const struct fkv_flash_port port = create_port(state, 512U, 8U);

    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(store, &port));
    for (size_t put = 0U; put < 16U; ++put) {
        put_key(store, put % 8U, 0x61U);
    }
    expect_sector_header(512U, 1U, 2U, false);
    failing_port_clear_counts(state);
}

/* The largest transaction, puts of keys 0 and 1 with values of 0x77, needs 84 bytes, and the chain
 * is at its limit of 2 sectors, so the commit compacts: it erases sector 2 and writes its header
 * with sequence 3, the 8 entries as four operations records and their commit, then the 2 puts as
 * one operations record and its commit. The compaction appends the anchor of its snapshot, so it
 * programs 1 + 5 + 2 + 1 = 9 slots: its cost is 1 erase, 9 programs and 16 + 288 + 84 + 12 = 400
 * bytes, the configured write cost but for the erase of an anchor sector switch, which this write
 * does not make. A reopen finds the transaction. */
static void test_write_at_the_configured_chain_limit_compacts_and_costs_one_erase(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[FKV_MAX_VALUE_BYTES];
    uint8_t read_back[FKV_MAX_VALUE_BYTES];
    size_t read_length = 0U;
    /* 9 slots of the compaction and the anchor of its snapshot: one erase, no anchor switch, 9
     * programs and 400 bytes. The anchor is read back by one call of 12 bytes. */
    const struct fkv_operation_cost expected = {1U, 9U, 400U, 1U, 12U};

    create_store_at_the_chain_limit(&state, &store);
    memset(value, 0x77, sizeof(value));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    for (size_t index = 0U; index < 2U; ++index) {
        make_key(index, key);
        TEST_ASSERT_EQUAL(FKV_OK,
                          fkv_transaction_put(&store, key, sizeof(key), value, sizeof(value)));
    }
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    expect_cost(&expected, &state.cost, "write");
    expect_sector_header(512U, 2U, 3U, true);
    const struct fkv_flash_port port = device_port(512U, 8U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&reopened, &port));
    TEST_ASSERT_EQUAL(
        FKV_OK, fkv_get(&reopened, key, sizeof(key), read_back, sizeof(read_back), &read_length));
    TEST_ASSERT_EQUAL_UINT(16U, read_length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, read_back, sizeof(value));
}

/* Each capacity accepts its largest value and refuses one past it, writing nothing: a 9th key, a
 * 9-byte key and a 17-byte value of a put, and a 3rd operation of a transaction. */
static void test_store_refuses_one_past_each_configured_capacity(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    uint8_t new_key[FKV_MAX_KEY_BYTES + 1U];
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t other_key[FKV_MAX_KEY_BYTES];
    uint8_t value[FKV_MAX_VALUE_BYTES + 1U];

    create_store_at_the_chain_limit(&state, &store);
    memset(new_key, 0x51, sizeof(new_key));
    memset(value, 0x62, sizeof(value));
    make_key(0U, key);
    make_key(1U, other_key);
    TEST_ASSERT_EQUAL(FKV_CAPACITY, fkv_put(&store, new_key, 8U, value, 16U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_put(&store, new_key, 9U, value, 16U));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_put(&store, key, 8U, value, 17U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, key, 8U, value, 16U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_put(&store, other_key, 8U, value, 16U));
    TEST_ASSERT_EQUAL(FKV_CAPACITY, fkv_transaction_put(&store, key, 8U, value, 16U));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_abort(&store));
    TEST_ASSERT_EQUAL_UINT(0U, state.calls);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key, 8U, value, 16U));
}

/* The sequence span is 2L + 2, capped at the data sector count minus one. With a reserve of 1, the
 * chain limit is min(D - 2, 2, ceil(D / 2) - 1) for D data sectors, so a 5-sector device with 3
 * data sectors has L = 1 and span min(4, 2) = 2; an 8-sector device with 6 data sectors has L = 2
 * and span min(6, 5) = 5; a 16-sector device with 14 data sectors has L = 2 and span min(6, 13)
 * = 6. */
static void test_sequence_span_is_capped_at_the_data_sector_count_minus_one(void)
{
    struct fkv_flash_port port = {
        .sector_size_bytes = 512U, .sector_count = 5U, .program_unit_bytes = 1U};

    TEST_ASSERT_EQUAL_UINT(2U, sector_allocation_sequence_span(&port));
    port.sector_count = 8U;
    TEST_ASSERT_EQUAL_UINT(5U, sector_allocation_sequence_span(&port));
    port.sector_count = 16U;
    TEST_ASSERT_EQUAL_UINT(6U, sector_allocation_sequence_span(&port));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sequence_span_is_capped_at_the_data_sector_count_minus_one);
    RUN_TEST(test_worst_case_cost_follows_the_configured_capacities);
    RUN_TEST(test_write_at_the_configured_chain_limit_compacts_and_costs_one_erase);
    RUN_TEST(test_store_refuses_one_past_each_configured_capacity);
    return UNITY_END();
}
