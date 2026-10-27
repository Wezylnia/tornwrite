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
 * is a sector header, a snapshot and a seal; an open writes a sector header, a snapshot and its
 * anchor. An open that finds a valid anchor reads every anchor slot and two walks of at most
 * span + 1 sectors; an open on any flash content reads, besides, every data sector once. A sector
 * is read from its header to its end, each record slot with at most two calls.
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
                              const struct fkv_operation_cost *open,
                              const struct fkv_operation_cost *open_any_content)
{
    struct fkv_worst_case cost;

    memset(&cost, 0xA5, sizeof(cost));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_worst_case_cost(port, &cost));
    expect_cost(write, &cost.write, "write");
    expect_cost(close, &cost.close, "close");
    expect_cost(open, &cost.open, "open");
    expect_cost(open_any_content, &cost.open_any_content, "open on any content");
}

/* The reserve is 1, since 16 + 2960 + 752 = 3728 bytes fit in a sector. A write erases one sector
 * and programs 1 + 33 + 9 = 43 slots of 3728 bytes, and the anchor of its snapshot adds 1 program
 * of 12 bytes and one switch erase of an anchor sector: 2 erases, 44 programs, 3740 bytes. A close
 * programs 1 + 33 + 1 = 35 slots and the anchor: 2 erases, 36 programs, 2988 + 12 = 3000 bytes. An
 * open erases its snapshot sector, the anchor switch and the switch after an anchor that does not
 * read back, and programs 34 slots and the anchor of its snapshot twice: 3 erases, 36 programs,
 * 2976 + 24 = 3000 bytes. A sector is read in 1 header call and 2 * 340 record slot calls, 681
 * calls of 4096 bytes. The open reads the 2 * 341 anchor slots of 12 bytes, 682 calls and 8184
 * bytes, then two walks of at most span + 1 = 11 sectors, the span being min(2 * 4 + 2, 13) = 10:
 * 22 * 681 = 14982 calls and 22 * 4096 = 90112 bytes. Each anchor program is read back by one call
 * of 12 bytes: the write and the close read 1 call and 12 bytes for their anchor, and the open 682
 * + 14982 + 2 = 15666 calls and 8184 + 90112 + 24 = 98320 bytes for its two programs. An open on
 * any content also reads the 14 data sectors, 14 * 681 = 9534 calls and 57344 bytes: 25200 calls
 * and 155664 bytes. */
static void test_worst_case_cost_of_the_comparison_geometry(void)
{
    const struct fkv_flash_port port = geometry_port(4096U, 16U, 1U);
    const struct fkv_operation_cost write = {2U, 44U, 3740U, 1U, 12U};
    const struct fkv_operation_cost close = {2U, 36U, 3000U, 1U, 12U};
    const struct fkv_operation_cost open = {3U, 36U, 3000U, 15666U, 98320U};
    const struct fkv_operation_cost open_any_content = {3U, 36U, 3000U, 25200U, 155664U};

    expect_worst_case(&port, &write, &close, &open, &open_any_content);
}

/* With a program unit of 32, a header slot takes 32 bytes, a put 96, a commit 32 and a seal 32. A
 * full snapshot takes 32 * 96 + 32 = 3104 bytes and the largest transaction 8 * 96 + 32 = 800, and
 * 32 + 3104 + 800 = 3936 bytes fit in a sector, so the reserve is 1. An anchor takes one slot of 32
 * bytes, so a write programs 3936 + 32 = 3968 bytes in 44 programs and a close 3168 + 32 = 3200
 * bytes in 36, each with its anchor and two erases, and an open 3136 + 64 = 3200 bytes in 36, with
 * its anchor programmed twice and three erases. A sector of 4064 / 32 = 127 record slots is read in
 * 1 + 254 = 255 calls of 16 + 4064 = 4080 bytes. The open reads the anchor sectors of
 * 4096 / 32 = 128 slots each, 256 calls and 8192 bytes, and two walks of 11 sectors, the span being
 * 10: 22 * 255 = 5610 calls and 22 * 4080 = 89760 bytes. The read-back of each anchor program is
 * one call of 32 bytes, the program unit: the write and the close read 1 call and 32 bytes, and
 * the open 256 + 5610 + 2 = 5868 calls and 8192 + 89760 + 64 = 98016 bytes. An open on any content
 * also reads the 14 data sectors, 14 * 255 = 3570 calls and 14 * 4080 = 57120 bytes: 9438 calls and
 * 155136 bytes. */
static void test_worst_case_cost_rounds_every_slot_to_the_program_unit(void)
{
    const struct fkv_flash_port port = geometry_port(4096U, 16U, 32U);
    const struct fkv_operation_cost write = {2U, 44U, 3968U, 1U, 32U};
    const struct fkv_operation_cost close = {2U, 36U, 3200U, 1U, 32U};
    const struct fkv_operation_cost open = {3U, 36U, 3200U, 5868U, 98016U};
    const struct fkv_operation_cost open_any_content = {3U, 36U, 3200U, 9438U, 155136U};

    expect_worst_case(&port, &write, &close, &open, &open_any_content);
}

/* A sector of 2976 bytes holds a full snapshot with its header, 16 + 2960, but not the largest
 * transaction beside it, so the reserve is 2. The seven sectors are five data sectors and the two
 * anchor sectors, the fewest that a reserve of 2 accepts. A write erases two sectors and the anchor
 * switch, and programs 2 + 33 + 9 + 1 anchor = 45 slots of 32 + 2960 + 752 + 12 = 3756 bytes; a
 * close programs 2 + 33 + 1 + 1 = 37 slots of 32 + 2960 + 12 + 12 = 3016 bytes, with three erases.
 * An open erases its snapshot sector, the anchor switch and the switch after an anchor that does
 * not read back, and programs 1 + 33 + 2 = 36 slots of 16 + 2960 + 24 = 3000 bytes. A sector of
 * ceil(2960 / 12) = 247 record slots is read in
 * 1 + 494 = 495 calls of 2976 bytes. The open reads 2 * 248 anchor slots of 12 bytes, 496 calls and
 * 5952 bytes, and two walks of 5 sectors: the chain limit is min(5 - 1 - 2, 4) = 2 and the span
 * min(2 * 2 + 2, 5 - 1) = 4, so 10 * 495 = 4950 calls and 10 * 2976 = 29760 bytes. The read-back of
 * each anchor program is one call of 12 bytes: 1 call and 12 bytes for the write and the close,
 * and 496 + 4950 + 2 = 5448 calls and 5952 + 29760 + 24 = 35736 bytes for the open. An open on any
 * content also reads the 5 data sectors, 2475 calls and 14880 bytes: 7923 calls and 50616 bytes. */
static void test_worst_case_cost_counts_two_sectors_when_the_reserve_is_two(void)
{
    const struct fkv_flash_port port = geometry_port(2976U, 7U, 1U);
    const struct fkv_operation_cost write = {3U, 45U, 3756U, 1U, 12U};
    const struct fkv_operation_cost close = {3U, 37U, 3016U, 1U, 12U};
    const struct fkv_operation_cost open = {3U, 36U, 3000U, 5448U, 35736U};
    const struct fkv_operation_cost open_any_content = {3U, 36U, 3000U, 7923U, 50616U};

    expect_worst_case(&port, &write, &close, &open, &open_any_content);
}

/* The sector count changes only the open's reads. 5 sectors, the fewest that 4096-byte sectors
 * accept, have 3 data sectors, a chain limit of 1 and a span of min(4, 2) = 2: the open reads the
 * 682 anchor slots of 8184 bytes, two walks of 3 sectors, 6 * 681 = 4086 calls and 24576 bytes, and
 * the read-backs of its two anchor programs, 4770 calls and 32784 bytes; on any content it reads
 * the 3 data sectors too, 2043 calls and 12288 bytes, 6813 calls and 45072 bytes. 64 sectors, the
 * most, have 62 data sectors, a chain limit of 4 and a span of 10, as 16 sectors have: the open
 * reads 15666 calls and 98320 bytes, the same as on 16 sectors, and on any content 62 * 681 = 42222
 * calls and 253952 bytes more, 57888 calls and 352272 bytes. The open makes 3 erases and 36
 * programs of 3000 bytes on every 4096-byte geometry. The write and the close read back their
 * anchor, 1 call and 12 bytes. */
static void test_worst_case_cost_of_the_fewest_and_the_most_sectors(void)
{
    const struct fkv_flash_port fewest = geometry_port(4096U, 5U, 1U);
    const struct fkv_flash_port most = geometry_port(4096U, 64U, 1U);
    const struct fkv_operation_cost write = {2U, 44U, 3740U, 1U, 12U};
    const struct fkv_operation_cost close = {2U, 36U, 3000U, 1U, 12U};
    const struct fkv_operation_cost fewest_open = {3U, 36U, 3000U, 4770U, 32784U};
    const struct fkv_operation_cost fewest_open_any_content = {3U, 36U, 3000U, 6813U, 45072U};
    const struct fkv_operation_cost most_open = {3U, 36U, 3000U, 15666U, 98320U};
    const struct fkv_operation_cost most_open_any_content = {3U, 36U, 3000U, 57888U, 352272U};

    expect_worst_case(&fewest, &write, &close, &fewest_open, &fewest_open_any_content);
    expect_worst_case(&most, &write, &close, &most_open, &most_open_any_content);
}

/* The 8-sector geometry of 4096-byte sectors has 6 data sectors, a chain limit of min(4, 4, 2) = 2
 * and a span of min(2 * 2 + 2, 5) = 5. A write programs 44 slots of 3740 bytes in 2 erases, a close
 * 36 slots of 3000 bytes in 2 erases, and an open 36 slots of 3000 bytes in 3 erases, as on every
 * 4096-byte geometry. The open reads the 2 * 341 anchor slots of 12 bytes, 682 calls and 8184
 * bytes, then two walks of W + 1 = 6 sectors, each of 1 + 2 * 340 = 681 calls and 4096 bytes: 2 * 6
 * * 681 = 8172 calls and 49152 bytes. The read-back of each of its two anchor programs is one call
 * of 12 bytes, so the open reads 682 + 8172 + 2 = 8856 calls and 8184 + 49152 + 24 = 57360 bytes.
 * An open on any content also reads the 6 data sectors, 6 * 681 = 4086 calls and 6 * 4096 = 24576
 * bytes: 12942 calls and 81936 bytes. */
static void test_worst_case_cost_of_the_eight_sector_geometry(void)
{
    const struct fkv_flash_port port = geometry_port(4096U, 8U, 1U);
    const struct fkv_operation_cost write = {2U, 44U, 3740U, 1U, 12U};
    const struct fkv_operation_cost close = {2U, 36U, 3000U, 1U, 12U};
    const struct fkv_operation_cost open = {3U, 36U, 3000U, 8856U, 57360U};
    const struct fkv_operation_cost open_any_content = {3U, 36U, 3000U, 12942U, 81936U};

    expect_worst_case(&port, &write, &close, &open, &open_any_content);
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
 * below the reserve; 4 sectors of 4096 bytes, whose chain limit of 0 is below the reserve of 1; 65
 * sectors, above FKV_MAX_SECTORS; 4 and 6 sectors of 2976 bytes, whose chain limits of 0 and 1 are
 * below their reserve of 2; 2975-byte sectors, which do not hold a full snapshot; and the program
 * units 3 and 64. */
static void test_worst_case_cost_refuses_the_geometries_that_format_refuses(void)
{
    static const size_t refused[10][3] = {
        {4096U, 0U, 1U}, {4096U, 1U, 1U}, {4096U, 2U, 1U}, {4096U, 4U, 1U},  {4096U, 65U, 1U},
        {2976U, 4U, 1U}, {2976U, 6U, 1U}, {2975U, 5U, 1U}, {4096U, 16U, 3U}, {4096U, 16U, 64U}};
    struct fkv_worst_case untouched;

    memset(&untouched, 0xA5, sizeof(untouched));
    for (size_t index = 0U; index < 10U; ++index) {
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

/* Formats sector_count sectors through state and fills the store. A put of a 16-byte key and a
 * 64-byte value takes 92 + 16 = 108 bytes. The first put after the format writes an empty
 * snapshot, 16 + 16 bytes, into sector 0, and 37 puts fill it to byte 4028; sectors 1 and 2 take
 * 37 puts each, to byte 16 + 37 * 108 = 4012. Sector 3 takes 36 puts, to byte 3904, then a put of
 * key 0 with a 40-byte value, 84 bytes, and one with a 64-byte value, which ends at byte 4096. The
 * chain then holds sectors 0 to 3 with sequence numbers 1 to 4, and every key holds a 64-byte value
 * of 0x61. */
static void create_full_store(struct failing_port_state *state, struct fkv_store *store,
                              size_t sector_count)
{
    struct fkv_flash_port inner = {0};

    test_device = fixture_create_sized_device(FIXTURE_SECTOR_SIZE_BYTES, sector_count);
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
 * 16 + 2960 + 752 = 3728 bytes, and the anchor of its snapshot. That is the write cost of the
 * comparison geometry but for the erase of an anchor sector switch, which this write does not
 * make. */
static void test_write_that_compacts_a_full_store_writes_its_snapshot_and_anchor(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    /* 43 slots of the compaction and the anchor of its snapshot: 44 programs, 12 bytes more. The
     * anchor is read back by one call of 12 bytes. */
    const struct fkv_operation_cost expected = {1U, 44U, 3740U, 1U, 12U};

    create_full_store(&state, &store, FIXTURE_SECTOR_COUNT);
    begin_largest_transaction(&store);
    failing_port_clear_counts(&state);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(&store));
    expect_cost(&expected, &state.cost, "write");
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 4U, 5U, true);
}

/* The seal does not fit in the full last sector and the chain is at its limit, so the close
 * compacts into sector 4 with sequence 5 and seals there: 1 erase, 1 + 33 + 1 = 35 programs and
 * 16 + 2960 + 12 = 2988 bytes, and the anchor of its snapshot. That is the close cost of the
 * comparison geometry but for the erase of an anchor sector switch, which this close does not
 * make. */
static void test_close_that_compacts_a_full_store_writes_its_snapshot_and_anchor(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    /* 35 slots of the compaction and its anchor: 36 programs, 12 bytes more. The anchor is read
     * back by one call of 12 bytes. */
    const struct fkv_operation_cost expected = {1U, 36U, 3000U, 1U, 12U};

    create_full_store(&state, &store, FIXTURE_SECTOR_COUNT);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    expect_cost(&expected, &state.cost, "close");
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 4U, 5U, true);
}

/* The open walks from the anchor of the snapshot in sector 0, sequence 1, and writes its own
 * snapshot into sector 4 with sequence 1 + 10 + 1 = 12: the anchored sequence, the span of 16
 * sectors, min(2 * 4 + 2, 14 - 1) = 10, and one. That is 1 erase, 34 programs and 2976 bytes, and
 * the anchor of the snapshot, 12 bytes. Before the walk it reads every slot of the two anchor
 * sectors. The walk reads the headers of sectors 0 to 4, where sector 4 is erased, then the four
 * sectors of the chain, each record with a call for its 12-byte header and one for the rest:
 * - sector 0: the empty snapshot's commit, 37 puts with their commits and an empty slot, 2 + 148 +
 * 1 = 151 calls of 16 + 3996 + 12 = 4024 bytes;
 * - sectors 1 and 2: 37 puts and an empty slot, 149 calls of 3996 + 12 = 4008 bytes each;
 * - sector 3: 38 puts and no empty slot, 152 calls of 4080 bytes.
 * In all, the records take 151 + 149 + 149 + 152 = 601 calls. */
static void test_open_of_a_full_unsealed_store_writes_and_anchors_its_snapshot(void)
{
    struct failing_port_state state = {0};
    struct failing_port_state reopen_state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    struct fkv_flash_port inner = {0};
    /* 34 slots and the anchor of the snapshot: 35 programs. The open reads the anchor slots, 682
     * calls of 12 bytes, and the 5 headers and 601 record slots of the walk: 682 + 5 + 601 = 1288
     * calls of 8184 + 80 + 4024 + 4008 + 4008 + 4080 = 24384 bytes. The anchor is read back by one
     * call of 12 bytes: 1289 calls and 24396 bytes. */
    const struct fkv_operation_cost expected = {1U, 35U, 2988U, 1289U, 24396U};

    create_full_store(&state, &store, FIXTURE_SECTOR_COUNT);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &inner));
    const struct fkv_flash_port port = failing_port_wrap(&reopen_state, &inner);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&reopened, &port));
    expect_cost(&expected, &reopen_state.cost, "open");
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 4U, 12U, true);
}

/* The same full store on 64 sectors, the most that FKV_MAX_SECTORS allows: its span is
 * min(2 * 4 + 2, 62 - 1) = 10, as on 16 sectors, so the open writes its snapshot into sector 4 with
 * sequence 12 and does the same work, 1 erase, 35 programs of 2988 bytes and 1289 reads of 24396
 * bytes: the 682 anchor slots, the 5 headers and the 601 record slots of the walk, and the
 * read-back of the anchor. The open reads none of the 58 data sectors after sector 4, so its work
 * does not grow with the sector count. */
static void test_open_of_a_full_store_does_the_same_work_on_sixty_four_sectors(void)
{
    struct failing_port_state state = {0};
    struct failing_port_state reopen_state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    struct fkv_flash_port inner = {0};
    const struct fkv_operation_cost expected = {1U, 35U, 2988U, 1289U, 24396U};

    create_full_store(&state, &store, 64U);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &inner));
    const struct fkv_flash_port port = failing_port_wrap(&reopen_state, &inner);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&reopened, &port));
    expect_cost(&expected, &reopen_state.cost, "open on 64 sectors");
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 4U, 12U, true);
}

/* The transaction's commit fails in sector 4, the 46th call: the erase of sector 4 and its header
 * (calls 1 and 2), the 32 puts and the commit of the snapshot (calls 3 to 35), the snapshot's
 * anchor (call 36) and its read-back (call 37), the 8 puts (calls 38 to 45), then the commit. The
 * commit marks sector 4 failed and redoes the write after a compaction into sector 5 with sequence
 * 6, at the same cost: 2 erases, 88 programs and 7480 bytes, the write cost and one more write cost
 * for the failing sector, with one read-back for each of the two anchors. A reopen finds the
 * transaction. */
static void test_write_whose_last_record_fails_does_twice_the_work_of_a_write(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[FKV_MAX_VALUE_BYTES];
    /* Each attempt programs 1 header, 33 slots of the snapshot, its anchor, 8 puts and a commit, or
     * 9 slots of the transaction: 44 programs per attempt, 88 in all. Each attempt is
     * 16 + 2960 + 12 + 752 = 3740 bytes, so the two attempts program 7480 bytes. */
    const struct fkv_operation_cost expected = {2U, 88U, 7480U, 2U, 24U};

    create_full_store(&state, &store, FIXTURE_SECTOR_COUNT);
    begin_largest_transaction(&store);
    failing_port_clear_counts(&state);
    state.fail_call_number = 46U;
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
    RUN_TEST(test_worst_case_cost_of_the_eight_sector_geometry);
    RUN_TEST(test_worst_case_cost_refuses_a_null_argument_and_leaves_the_output);
    RUN_TEST(test_worst_case_cost_refuses_the_geometries_that_format_refuses);
    RUN_TEST(test_write_that_compacts_a_full_store_writes_its_snapshot_and_anchor);
    RUN_TEST(test_close_that_compacts_a_full_store_writes_its_snapshot_and_anchor);
    RUN_TEST(test_open_of_a_full_unsealed_store_writes_and_anchors_its_snapshot);
    RUN_TEST(test_open_of_a_full_store_does_the_same_work_on_sixty_four_sectors);
    RUN_TEST(test_write_whose_last_record_fails_does_twice_the_work_of_a_write);
    return UNITY_END();
}
