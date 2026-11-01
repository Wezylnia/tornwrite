#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <unity.h>

#include "engine_fixture.h"
#include "failing_port.h"

/* Failing sectors. A sector whose erase or program fails is marked failed for the rest of the
 * session and skipped by allocation, and the write is redone in another sector, after a compaction
 * when a record failed. When no sector is left, or when the failed sectors use up the sequence span
 * of the newest anchor, the write returns FLASH_ERROR and closes the store.
 *
 * Sectors hold 4096 bytes and are programmed one byte at a time. A put of the one-byte key "k" with
 * a 64-byte value takes an operations record of 12 + 4 + 1 + 64 = 81 bytes and a 16-byte COMMIT, 97
 * bytes in all; with a 3-byte value, 20 and 16, 36 bytes.
 */

static struct fsim_device *test_device;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

static const uint8_t key_k[1] = {0x6BU};
static const uint8_t value_abc[3] = {0x61U, 0x62U, 0x63U};
static const uint8_t value_def[3] = {0x64U, 0x65U, 0x66U};
static const uint8_t value_xyz[3] = {0x78U, 0x79U, 0x7AU};

/* Formats sector_count sectors, puts key k with value and closes the store, so that sector 0 holds
 * a sealed session; then opens the store through state, which fails no call. The open writes its
 * snapshot of key k into sector 1, 16 + 20 + 16 = 52 bytes, and anchors it in slot 3 of the first
 * anchor sector: slots 0 and 1 hold the initial anchor and the anchor of the first session's
 * snapshot, and the open skips slot 2. The count of state starts from zero after the open. */
static void open_sealed_store(size_t sector_count, const uint8_t *value, size_t value_length,
                              struct failing_port_state *state, struct fkv_store *store)
{
    struct fkv_flash_port normal = {0};

    test_device = fixture_create_formatted_device(sector_count, store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, key_k, sizeof(key_k), value, value_length));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(store));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &normal));
    const struct fkv_flash_port port = failing_port_wrap(state, &normal);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(store, &port));
    state->calls = 0U;
}

/* Puts key k count times with a 64-byte value of fill, and checks each status. */
static void put_fill(struct fkv_store *store, size_t count, uint8_t fill)
{
    uint8_t value[FKV_MAX_VALUE_BYTES];

    memset(value, fill, sizeof(value));
    for (size_t index = 0U; index < count; ++index) {
        TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, key_k, sizeof(key_k), value, sizeof(value)));
    }
}

/* On five sectors there are three data sectors and the chain limit is 1, so the span is min(4, 2)
 * = 2. Sector 0 holds the sealed session, and the open's snapshot takes sector 1 with sequence
 * 1 + 2 + 1 = 4, 52 bytes. Then every erase and program of sector 2 fails. 41 puts of 97 bytes fill
 * sector 1 to byte 52 + 41 * 97 = 4029, and put 42 compacts. Its snapshot tries sector 2, the next
 * in cyclic order, whose erase fails (call 1), and then takes sector 0 with sequence 5: the erase,
 * the header, the snapshot's operations record and COMMIT, its anchor and the anchor's read-back,
 * and the put's operations record and COMMIT, nine calls in all. Sector 0 then holds 16 + 97 + 97 =
 * 210 bytes, and 40 more puts fill it to byte 4090. The next compaction takes sector 1, the next
 * after sector 0, with sequence 6, in eight calls. The one after it comes to sector 2 next, skips
 * it, since it failed in this session, and takes sector 0 with sequence 7, again in eight calls: no
 * erase of sector 2 is tried. Sector 2 keeps the one erase of the format. */
static void test_failed_sector_is_skipped_for_the_rest_of_the_session(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    uint8_t expected[FKV_MAX_VALUE_BYTES];
    uint64_t sector_two_erases = 0U;

    open_sealed_store(5U, value_abc, sizeof(value_abc), &state, &store);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 1U, 4U, true);
    state.failing_sector = 2U;
    put_fill(&store, 41U, 0x41U);
    state.calls = 0U;
    put_fill(&store, 1U, 0x42U);
    TEST_ASSERT_EQUAL_UINT(9U, state.calls);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 0U, 5U, true);
    put_fill(&store, 40U, 0x42U);
    state.calls = 0U;
    put_fill(&store, 1U, 0x43U);
    TEST_ASSERT_EQUAL_UINT(8U, state.calls);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 1U, 6U, true);
    put_fill(&store, 40U, 0x43U);
    state.calls = 0U;
    put_fill(&store, 1U, 0x44U);
    TEST_ASSERT_EQUAL_UINT(8U, state.calls);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 0U, 7U, true);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_get_erase_count(test_device, 2U, &sector_two_erases));
    TEST_ASSERT_EQUAL_UINT64(1U, sector_two_erases);
    memset(expected, 0x44, sizeof(expected));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), expected, sizeof(expected));
}

/* On sixteen sectors the span is min(2 * 4 + 2, 14 - 1) = 10, so the open's snapshot takes sector 1
 * with sequence 1 + 10 + 1 = 12 and transaction 3, after transactions 1 and 2 of the first session.
 * The put of "def" appends its operations record and COMMIT there with transaction 4, two calls.
 * Then every program of sector 1 fails. The next put's operations record fails there, its
 * transaction 5 is used up, and the put compacts into sector 2 with sequence 13: the erase, the
 * header, the snapshot's operations record of "def" with transaction 6 at byte 16 and its COMMIT,
 * the snapshot's anchor and its read-back, then the operations record of "xyz" with transaction 7
 * at byte 52 and its COMMIT, eight calls after the failed one. */
static void test_record_failing_in_the_active_sector_compacts_and_redoes_the_write(void)
{
    static const uint8_t snapshot_put[8] = {0x05U, 0x00U, 0x08U, 0x00U, 0x06U, 0x00U, 0x00U, 0x00U};
    static const uint8_t put_record[8] = {0x05U, 0x00U, 0x08U, 0x00U, 0x07U, 0x00U, 0x00U, 0x00U};
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;

    open_sealed_store(FIXTURE_SECTOR_COUNT, value_abc, sizeof(value_abc), &state, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value_def, sizeof(value_def)));
    TEST_ASSERT_EQUAL_UINT(2U, state.calls);
    state.failing_sector = 1U;
    state.calls = 0U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL_UINT(9U, state.calls);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 2U, 13U, true);
    fixture_expect_flash(test_device, (2U * FIXTURE_SECTOR_SIZE_BYTES) + 16U, snapshot_put,
                         sizeof(snapshot_put));
    fixture_expect_flash(test_device, (2U * FIXTURE_SECTOR_SIZE_BYTES) + 52U, put_record,
                         sizeof(put_record));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_xyz, sizeof(value_xyz));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), value_xyz, sizeof(value_xyz));
}

/* When every call fails from the first call after the open, the put's operations record in sector 1
 * fails (call 1) and marks sector 1 failed. The redo's snapshot tries each other data sector once,
 * in cyclic order from sector 2: the erases of sectors 2 to 13 and then of sector 0, thirteen
 * calls. No sector is left, so the put returns FLASH_ERROR and closes the store, and the flash
 * still holds "abc" in the open's snapshot. */
static void test_flash_failing_at_every_call_closes_the_store_after_each_sector_once(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    uint8_t out[sizeof(value_abc)] = {0U};
    size_t length = 0U;

    open_sealed_store(FIXTURE_SECTOR_COUNT, value_abc, sizeof(value_abc), &state, &store);
    state.fail_from_call_number = 1U;
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR,
                      fkv_put(&store, key_k, sizeof(key_k), value_def, sizeof(value_def)));
    TEST_ASSERT_EQUAL_UINT(14U, state.calls);
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN,
                      fkv_get(&store, key_k, sizeof(key_k), out, sizeof(out), &length));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
}

/* On sixteen sectors the open's snapshot takes sector 1 with sequence 12, 52 bytes, and 41 puts
 * fill it to byte 52 + 41 * 97 = 4029. Put 42 opens chain sector 2 with sequence 13: its erase,
 * call 1, succeeds and its header, call 2, fails, which uses up sequence 13. The redo compacts
 * instead of opening a chain sector: sector 3 takes a snapshot with sequence 14, the erase, the
 * header, the snapshot's operations record and COMMIT, its anchor and the anchor's read-back, and
 * the put's operations record and COMMIT, eight calls after the two of sector 2. A reopen finds the
 * put. */
static void test_chain_sector_whose_header_fails_moves_the_write_into_a_snapshot(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    uint8_t expected[FKV_MAX_VALUE_BYTES];

    open_sealed_store(FIXTURE_SECTOR_COUNT, value_abc, sizeof(value_abc), &state, &store);
    put_fill(&store, 41U, 0x41U);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 1U, 12U, true);
    failing_port_clear_counts(&state);
    state.fail_call_number = 2U;
    put_fill(&store, 1U, 0x42U);
    TEST_ASSERT_EQUAL_UINT(10U, state.calls);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 3U, 14U, true);
    memset(expected, 0x42, sizeof(expected));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), expected, sizeof(expected));
}

/* As above, sector 1 is filled to byte 4029 by 41 puts, and a put with a 34-byte value, 33 + 34 =
 * 67 bytes, fills it to its end. The close needs a chain sector for its seal, and the header
 * program of sector 2 fails, which uses up sequence 13, so the close compacts into sector 3 with
 * sequence 14 and seals there. After the header, the snapshot's operations record of 51 bytes, 12 +
 * 39, and its COMMIT of 16 bytes, the SEAL starts at byte 16 + 51 + 16 = 83. It carries transaction
 * 46, the snapshot's: the first session took 1 and 2, the open's snapshot 3, the 42 puts 4 to 45,
 * and the close's snapshot 46. */
static void test_chain_sector_whose_header_fails_moves_the_seal_after_a_snapshot(void)
{
    static const uint8_t seal_record[8] = {0x04U, 0x00U, 0x00U, 0x00U, 0x2EU, 0x00U, 0x00U, 0x00U};
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    uint8_t value_thirty_four[34];

    memset(value_thirty_four, 0x14, sizeof(value_thirty_four));
    open_sealed_store(FIXTURE_SECTOR_COUNT, value_abc, sizeof(value_abc), &state, &store);
    put_fill(&store, 41U, 0x41U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value_thirty_four,
                                      sizeof(value_thirty_four)));
    failing_port_clear_counts(&state);
    state.fail_call_number = 2U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 3U, 14U, true);
    fixture_expect_flash(test_device, (3U * FIXTURE_SECTOR_SIZE_BYTES) + 83U, seal_record,
                         sizeof(seal_record));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), value_thirty_four,
                         sizeof(value_thirty_four));
}

/* A snapshot redo whose anchor fails is not acknowledged. Sector 1 holds 41 puts, and the 42nd put
 * needs a chain sector: the erase of sector 2 fails, call 1, so no call reaches its header. The
 * redo takes sector 3 as a snapshot: its erase and header are calls 2 and 3, its operations record
 * and COMMIT calls 4 and 5, and its anchor call 6. The anchor fails, so the write returns
 * FLASH_ERROR and closes the store. A reopen finds the value of the last acknowledged put, 0x41 in
 * all 64 bytes. */
static void test_redo_snapshot_whose_anchor_fails_after_a_failed_sector_is_not_acknowledged(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    uint8_t acknowledged[FKV_MAX_VALUE_BYTES];
    uint8_t value[FKV_MAX_VALUE_BYTES];

    memset(acknowledged, 0x41, sizeof(acknowledged));
    memset(value, 0x42, sizeof(value));
    open_sealed_store(FIXTURE_SECTOR_COUNT, value_abc, sizeof(value_abc), &state, &store);
    put_fill(&store, 41U, 0x41U);
    failing_port_clear_counts(&state);
    state.failing_sector = 2U;
    state.fail_call_number = 6U;
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_put(&store, key_k, sizeof(key_k), value, sizeof(value)));
    TEST_ASSERT_EQUAL_UINT(6U, state.calls);
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), acknowledged, sizeof(acknowledged));
}

/* The newest snapshot of a session whose anchor fails is not acknowledged: the put that compacts
 * into it returns FLASH_ERROR and closes the store, and the reopened store holds the last
 * acknowledged put. The layout: sector 1 holds the open's snapshot and 41 puts, which fill it to
 * byte 4029, and sectors 2 to 4 hold 42 puts each, to byte 16 + 42 * 97 = 4090, so the chain has
 * its limit of 4 sectors. The 168th put compacts into sector 5 with sequence 16: a snapshot of the
 * one 64-byte value, 16 + 81 + 16 = 113 bytes. The put stops before its own record at byte 113,
 * since the snapshot's anchor is not written. Slot 4 of the first anchor sector, after the open's
 * anchor in slot 3, is the anchor of sector 5: every erase and program of the first anchor sector
 * fails during the 168th put, so that slot stays erased. */
static void
test_snapshot_whose_anchor_fails_closes_the_store_and_keeps_the_last_acknowledged_put(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    uint8_t erased[12];
    uint8_t last[FKV_MAX_VALUE_BYTES];
    uint8_t rejected[FKV_MAX_VALUE_BYTES];

    memset(erased, 0xFF, sizeof(erased));
    memset(last, 0x44, sizeof(last));
    memset(rejected, 0x45, sizeof(rejected));
    open_sealed_store(FIXTURE_SECTOR_COUNT, value_abc, sizeof(value_abc), &state, &store);
    put_fill(&store, 41U, 0x41U);
    put_fill(&store, 42U, 0x42U);
    put_fill(&store, 42U, 0x43U);
    put_fill(&store, 42U, 0x44U);
    state.failing_sector = FIXTURE_SECTOR_COUNT - 2U;
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR,
                      fkv_put(&store, key_k, sizeof(key_k), rejected, sizeof(rejected)));
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_close(&store));
    fixture_expect_flash(test_device,
                         ((size_t)(FIXTURE_SECTOR_COUNT - 2U) * FIXTURE_SECTOR_SIZE_BYTES) +
                             (size_t)(4U * 12U),
                         erased, sizeof(erased));
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 5U, 16U, true);
    fixture_expect_flash(test_device, (5U * FIXTURE_SECTOR_SIZE_BYTES) + 113U, erased,
                         sizeof(erased));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), last, sizeof(last));
}

/* The 12 bytes of an anchor slot, which starts at byte 12 * slot of the first anchor sector. */
static void expect_first_anchor_sector_slot(size_t slot, const uint8_t *expected)
{
    fixture_expect_flash(test_device,
                         ((size_t)(FIXTURE_SECTOR_COUNT - 2U) * FIXTURE_SECTOR_SIZE_BYTES) +
                             (12U * slot),
                         expected, 12U);
}

/* On sixteen sectors the span is 10, and the open's snapshot takes sector 1 with sequence 12 and
 * anchors it in slot 3 of the first anchor sector: sequence 12, sector 1, CRC32C 0x324B9E85. Then
 * every program of the fourteen data sectors fails, while erases, reads and the programs of the
 * anchor sectors succeed. The put's operations record in sector 1 fails (call 1) and marks sector 1
 * failed. The redo's snapshot erases sectors 2 to 11 and fails at each header, calls 2 to 21, which
 * uses up sequences 13 to 22. Sequence 23 lies 11 above the anchored 12, more than the span, so the
 * next allocation makes no flash call: the put returns FLASH_ERROR and closes the store, slot 4
 * stays erased, and a reopen finds "abc". */
static void test_write_whose_failed_headers_use_up_the_span_closes_the_store_without_an_anchor(void)
{
    static const uint8_t open_anchor[12] = {0x0CU, 0x00U, 0x00U, 0x00U, 0x01U, 0x00U,
                                            0x00U, 0x00U, 0x85U, 0x9EU, 0x4BU, 0x32U};
    static const uint8_t erased[12] = {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
                                       0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;

    open_sealed_store(FIXTURE_SECTOR_COUNT, value_abc, sizeof(value_abc), &state, &store);
    state.programs_fail_below_sector = FIXTURE_SECTOR_COUNT - 2U;
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR,
                      fkv_put(&store, key_k, sizeof(key_k), value_def, sizeof(value_def)));
    TEST_ASSERT_EQUAL_UINT(21U, state.calls);
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_close(&store));
    expect_first_anchor_sector_slot(3U, open_anchor);
    expect_first_anchor_sector_slot(4U, erased);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_failed_sector_is_skipped_for_the_rest_of_the_session);
    RUN_TEST(test_record_failing_in_the_active_sector_compacts_and_redoes_the_write);
    RUN_TEST(test_flash_failing_at_every_call_closes_the_store_after_each_sector_once);
    RUN_TEST(test_chain_sector_whose_header_fails_moves_the_write_into_a_snapshot);
    RUN_TEST(test_chain_sector_whose_header_fails_moves_the_seal_after_a_snapshot);
    RUN_TEST(test_redo_snapshot_whose_anchor_fails_after_a_failed_sector_is_not_acknowledged);
    RUN_TEST(test_snapshot_whose_anchor_fails_closes_the_store_and_keeps_the_last_acknowledged_put);
    RUN_TEST(test_write_whose_failed_headers_use_up_the_span_closes_the_store_without_an_anchor);
    return UNITY_END();
}
