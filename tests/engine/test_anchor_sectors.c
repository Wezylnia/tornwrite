#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/flashsim.h>
#include <unity.h>

#include "anchor.h"
#include "anchor_log.h"
#include "engine_fixture.h"
#include "format.h"

/* Format v2 keeps the last two sectors of the device as anchor sectors. They hold no sector header:
 * each holds anchor records of 12 bytes, one after another from offset 0. On the 16-sector fixture
 * the anchor sectors are 14 and 15, and the data sectors are 0 to 13. */

#define ANCHOR_SECTOR_FIRST  14U
#define ANCHOR_SECTOR_SECOND 15U
#define ANCHOR_RECORD_BYTES  12U
/* The smallest device whose data pool, the sectors that are not anchor sectors, is larger than
 * twice the chain limit of the default capacities, which is 4. */
#define SMALLEST_DEVICE_SECTORS  11U
#define TOO_SMALL_DEVICE_SECTORS 10U

static struct fsim_device *test_device;

void setUp(void)
{
    test_device = NULL;
}

void tearDown(void)
{
    if (test_device != NULL) {
        fsim_device_destroy(test_device);
        test_device = NULL;
    }
}

/* Formats a device of sector_count sectors and returns the status of the format. */
static enum fkv_status format_device(size_t sector_count, struct fkv_store *store)
{
    struct fkv_flash_port port = {0};

    test_device = fixture_create_sized_device(FIXTURE_SECTOR_SIZE_BYTES, sector_count);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    return fkv_format(store, &port);
}

static void test_format_writes_the_initial_anchor_to_the_first_anchor_sector(void)
{
    struct fkv_store store;
    /* The initial anchor names sequence 0 and data sector 0; its checksum is 0x8C28B28A. */
    const uint8_t initial_anchor[ANCHOR_RECORD_BYTES] = {0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
                                                         0x00U, 0x00U, 0x8AU, 0xB2U, 0x28U, 0x8CU};

    TEST_ASSERT_EQUAL(FKV_OK, format_device(FIXTURE_SECTOR_COUNT, &store));
    fixture_expect_flash(test_device, (size_t)ANCHOR_SECTOR_FIRST * FIXTURE_SECTOR_SIZE_BYTES,
                         initial_anchor, sizeof(initial_anchor));
}

static void test_format_leaves_the_second_anchor_sector_erased(void)
{
    struct fkv_store store;
    const uint8_t erased[ANCHOR_RECORD_BYTES] = {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
                                                 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};

    TEST_ASSERT_EQUAL(FKV_OK, format_device(FIXTURE_SECTOR_COUNT, &store));
    fixture_expect_flash(test_device, (size_t)ANCHOR_SECTOR_SECOND * FIXTURE_SECTOR_SIZE_BYTES,
                         erased, sizeof(erased));
}

static void test_first_snapshot_is_anchored_after_its_commit(void)
{
    struct fkv_store store;
    const uint8_t key[1] = {0x6BU};
    const uint8_t value[3] = {0x61U, 0x62U, 0x63U};
    /* The first snapshot is sequence 1 in data sector 0. Its anchor is the second record of the
     * first anchor sector, with checksum 0xC514CFAD. */
    const uint8_t snapshot_anchor[ANCHOR_RECORD_BYTES] = {0x01U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
                                                          0x00U, 0x00U, 0xADU, 0xCFU, 0x14U, 0xC5U};

    TEST_ASSERT_EQUAL(FKV_OK, format_device(FIXTURE_SECTOR_COUNT, &store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key, sizeof(key), value, sizeof(value)));
    fixture_expect_flash(test_device,
                         ((size_t)ANCHOR_SECTOR_FIRST * FIXTURE_SECTOR_SIZE_BYTES) +
                             ANCHOR_RECORD_BYTES,
                         snapshot_anchor, sizeof(snapshot_anchor));
}

static void test_geometry_refuses_a_data_pool_of_eight_sectors(void)
{
    struct fkv_store store;

    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, format_device(TOO_SMALL_DEVICE_SECTORS, &store));
}

static void
test_geometry_accepts_the_smallest_device_with_a_data_pool_above_twice_the_chain_limit(void)
{
    struct fkv_store store;

    TEST_ASSERT_EQUAL(FKV_OK, format_device(SMALLEST_DEVICE_SECTORS, &store));
}

/* The newest anchor may name a sector that a power cut left erased: the cut came after the anchor's
 * program and before the erase and header of that sector. The open then takes the previous anchor,
 * which names the snapshot of the put, and finds the value. The newest anchor is programmed by hand
 * in slot 2 of the first anchor sector, with sequence 99 and data sector 5, which stays erased. The
 * open numbers from the newest anchor: its own snapshot takes 99 + 10 + 1 = 110 for a span of 10,
 * so the next sequence number after the open is 111. */
static void test_open_falls_back_to_the_previous_anchor_when_the_newest_names_an_erased_sector(void)
{
    const struct fkv_anchor newest = {.sequence = 99U, .sector_index = 5U};
    const uint8_t key[1] = {0x6BU};
    const uint8_t value[3] = {0x61U, 0x62U, 0x63U};
    uint8_t slot[ANCHOR_RECORD_BYTES];
    struct fkv_store store;
    struct fkv_store reopened;
    const size_t slot_address = ((size_t)ANCHOR_SECTOR_FIRST * FIXTURE_SECTOR_SIZE_BYTES) +
                                (2U * (size_t)ANCHOR_RECORD_BYTES);

    TEST_ASSERT_EQUAL(FKV_OK, format_device(FIXTURE_SECTOR_COUNT, &store));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key, sizeof(key), value, sizeof(value)));
    fkv_anchor_encode(&newest, slot);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_program(test_device, slot_address, slot, sizeof(slot)));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key, sizeof(key), value, sizeof(value));
    TEST_ASSERT_EQUAL_UINT(111U, reopened.next_sequence);
}

/* Anchor records that one anchor sector of 4096 bytes holds: 4096 / 12, rounded down. */
#define ANCHOR_SLOTS_PER_SECTOR 341U

/* A port that forwards every call to the simulated device. The program call number fail_call_number
 * returns FKV_PORT_ERROR without programming, and the program call number drop_call_number returns
 * OK without programming, so the slot it names stays erased and does not read back as written. */
struct dropping_port {
    struct fkv_flash_port inner;
    size_t program_calls;
    size_t fail_call_number;
    size_t drop_call_number;
};

static enum fkv_port_status dropping_port_read(void *context, size_t address_bytes, uint8_t *buffer,
                                               size_t length_bytes)
{
    const struct dropping_port *state = context;

    return state->inner.read(state->inner.context, address_bytes, buffer, length_bytes);
}

static enum fkv_port_status dropping_port_program(void *context, size_t address_bytes,
                                                  const uint8_t *buffer, size_t length_bytes)
{
    struct dropping_port *state = context;

    state->program_calls += 1U;
    if (state->program_calls == state->fail_call_number) {
        return FKV_PORT_ERROR;
    }
    if (state->program_calls == state->drop_call_number) {
        return FKV_PORT_OK;
    }
    return state->inner.program(state->inner.context, address_bytes, buffer, length_bytes);
}

static enum fkv_port_status dropping_port_erase(void *context, size_t sector_index)
{
    const struct dropping_port *state = context;

    return state->inner.erase(state->inner.context, sector_index);
}

/* Builds a port over the device in state->inner that fails or drops no program call yet. */
static void dropping_port_build(struct dropping_port *state, struct fkv_flash_port *port)
{
    state->program_calls = 0U;
    state->fail_call_number = 0U;
    state->drop_call_number = 0U;
    *port = state->inner;
    port->context = state;
    port->read = dropping_port_read;
    port->program = dropping_port_program;
    port->erase = dropping_port_erase;
}

/* Checks that slot of anchor sector anchor_sector, the ordinal of the anchor sectors, holds
 * expected. */
static void expect_anchor_slot(size_t anchor_sector, size_t slot, const struct fkv_anchor *expected)
{
    uint8_t expected_bytes[ANCHOR_RECORD_BYTES];
    const size_t address_bytes =
        (((size_t)ANCHOR_SECTOR_FIRST + anchor_sector) * FIXTURE_SECTOR_SIZE_BYTES) +
        (slot * ANCHOR_RECORD_BYTES);

    fkv_anchor_encode(expected, expected_bytes);
    fixture_expect_flash(test_device, address_bytes, expected_bytes, sizeof(expected_bytes));
}

/* An appended anchor counts only when its slot reads back as the anchor just written. A program
 * that returns OK and leaves the slot erased fails the append and leaves the anchored sequence
 * unchanged. The next append then takes the slot after it. */
static void test_anchor_append_whose_slot_does_not_read_back_keeps_the_anchored_sequence(void)
{
    struct dropping_port state = {0};
    struct fkv_flash_port port = {0};
    struct fkv_store store;
    const struct fkv_anchor second = {.sequence = 2U, .sector_index = 0U};
    const uint8_t erased[ANCHOR_RECORD_BYTES] = {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
                                                 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};

    test_device = fixture_create_sized_device(FIXTURE_SECTOR_SIZE_BYTES, FIXTURE_SECTOR_COUNT);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &state.inner));
    dropping_port_build(&state, &port);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    state.drop_call_number = state.program_calls + 1U;
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, anchor_log_append(&store, 1U, 0U));
    TEST_ASSERT_EQUAL_UINT(0U, store.anchored_sequence);
    TEST_ASSERT_EQUAL(FKV_OK, anchor_log_append(&store, 2U, 0U));
    TEST_ASSERT_EQUAL_UINT(2U, store.anchored_sequence);
    fixture_expect_flash(test_device,
                         ((size_t)ANCHOR_SECTOR_FIRST * FIXTURE_SECTOR_SIZE_BYTES) +
                             ANCHOR_RECORD_BYTES,
                         erased, sizeof(erased));
    expect_anchor_slot(0U, 2U, &second);
}

/* A switch erases the active anchor sector in place when that sector holds no newest valid anchor.
 * Here the second sector is the active one after a failed append, so the newest valid anchor is the
 * initial anchor in the first sector. The switch that follows erases the second sector only, and
 * the initial anchor stays. */
static void test_switch_erases_the_active_sector_in_place_when_it_holds_no_newest_anchor(void)
{
    struct dropping_port state = {0};
    struct fkv_flash_port port = {0};
    struct fkv_store store;
    const struct fkv_anchor initial = {.sequence = 0U, .sector_index = 0U};
    const struct fkv_anchor third = {.sequence = 2U, .sector_index = 1U};

    test_device = fixture_create_sized_device(FIXTURE_SECTOR_SIZE_BYTES, FIXTURE_SECTOR_COUNT);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &state.inner));
    dropping_port_build(&state, &port);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));

    store.anchor_slots_used = ANCHOR_SLOTS_PER_SECTOR;
    state.fail_call_number = state.program_calls + 1U;
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, anchor_log_append(&store, 1U, 0U));

    store.anchor_slots_used = ANCHOR_SLOTS_PER_SECTOR;
    TEST_ASSERT_EQUAL(FKV_OK, anchor_log_append(&store, 2U, 1U));
    expect_anchor_slot(0U, 0U, &initial);
    expect_anchor_slot(1U, 0U, &third);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_writes_the_initial_anchor_to_the_first_anchor_sector);
    RUN_TEST(test_format_leaves_the_second_anchor_sector_erased);
    RUN_TEST(test_first_snapshot_is_anchored_after_its_commit);
    RUN_TEST(test_geometry_refuses_a_data_pool_of_eight_sectors);
    RUN_TEST(
        test_geometry_accepts_the_smallest_device_with_a_data_pool_above_twice_the_chain_limit);
    RUN_TEST(test_open_falls_back_to_the_previous_anchor_when_the_newest_names_an_erased_sector);
    RUN_TEST(test_anchor_append_whose_slot_does_not_read_back_keeps_the_anchored_sequence);
    RUN_TEST(test_switch_erases_the_active_sector_in_place_when_it_holds_no_newest_anchor);
    return UNITY_END();
}
