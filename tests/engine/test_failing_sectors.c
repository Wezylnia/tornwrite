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
 * when a record failed. When no sector is left, the write returns FLASH_ERROR and closes the store.
 *
 * Sectors hold 4096 bytes and are programmed one byte at a time. A put of the one-byte key "k" with
 * a 64-byte value takes 77 bytes of PUT and 16 of COMMIT, 93 bytes; with a 3-byte value, 16 and 16.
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
static const uint8_t value_old[3] = {0x6FU, 0x6CU, 0x64U};
static const uint8_t value_new[3] = {0x6EU, 0x65U, 0x77U};
static const uint8_t value_xyz[3] = {0x78U, 0x79U, 0x7AU};

/* Formats sector_count sectors, puts key k with value and closes the store, so that sector 0 holds
 * a sealed session; then opens the store through state, which counts from zero and fails no call.
 */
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

/* On three sectors the chain limit is 1. Sector 0 holds the sealed session with a 3-byte value, and
 * every erase and program of sector 1 fails. The first put of the session allocates after sector 0:
 * the erase of sector 1 fails, so its snapshot goes to sector 2 with sequence 2, seven calls in
 * all. Sector 2 then holds the snapshot of the 3-byte value and the put, 16 + 32 + 93 = 141 bytes,
 * and 42 more puts fill it to byte 4047. Put 44 compacts into sector 0 with sequence 3: its
 * snapshot of a 64-byte value and the put take 202 bytes, and 41 more puts fill it to byte 4015.
 * Put 86 compacts again: allocation after sector 0 skips sector 1 without a call and takes sector 2
 * with sequence 4, six calls. Sector 1 keeps the one erase of the format. */
static void test_failed_sector_is_skipped_for_the_rest_of_the_session(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    uint8_t expected[FKV_MAX_VALUE_BYTES];
    uint64_t sector_one_erases = 0U;

    open_sealed_store(5U, value_old, sizeof(value_old), &state, &store);
    state.failing_sector = 1U;
    put_fill(&store, 1U, 0x41U);
    TEST_ASSERT_EQUAL_UINT(9U, state.calls);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 2U, 6U, true);
    put_fill(&store, 42U, 0x41U);
    put_fill(&store, 1U, 0x42U);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 0U, 7U, true);
    put_fill(&store, 41U, 0x42U);
    state.calls = 0U;
    put_fill(&store, 1U, 0x43U);
    TEST_ASSERT_EQUAL_UINT(7U, state.calls);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 2U, 8U, true);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_get_erase_count(test_device, 1U, &sector_one_erases));
    TEST_ASSERT_EQUAL_UINT64(1U, sector_one_erases);
    memset(expected, 0x43, sizeof(expected));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), expected, sizeof(expected));
}

/* On sixteen sectors the first put of the session writes its snapshot and the new value into sector
 * 1. Then every program of sector 1 fails. The next put's PUT fails there, its transaction 5 is
 * used up, and the put compacts into sector 2 with sequence 3: the erase, the header, the
 * snapshot's PUT of the new value with transaction 6 at byte 16 and its COMMIT, then the PUT of
 * "xyz" with transaction 7 at byte 48 and its COMMIT, seven calls in all. */
static void test_record_failing_in_the_active_sector_compacts_and_redoes_the_write(void)
{
    static const uint8_t snapshot_put[8] = {0x01U, 0x01U, 0x03U, 0x00U, 0x06U, 0x00U, 0x00U, 0x00U};
    static const uint8_t put_record[8] = {0x01U, 0x01U, 0x03U, 0x00U, 0x07U, 0x00U, 0x00U, 0x00U};
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;

    open_sealed_store(FIXTURE_SECTOR_COUNT, value_old, sizeof(value_old), &state, &store);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL_UINT(8U, state.calls);
    state.failing_sector = 1U;
    state.calls = 0U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL_UINT(8U, state.calls);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 2U, 13U, true);
    fixture_expect_flash(test_device, (2U * FIXTURE_SECTOR_SIZE_BYTES) + 16U, snapshot_put,
                         sizeof(snapshot_put));
    fixture_expect_flash(test_device, (2U * FIXTURE_SECTOR_SIZE_BYTES) + 48U, put_record,
                         sizeof(put_record));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_xyz, sizeof(value_xyz));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), value_xyz, sizeof(value_xyz));
}

/* When every call fails, the first put of the session tries each free sector once: the erases of
 * sectors 1 to 15, fifteen calls, since sector 0 holds the chain. No sector is left, so the put
 * returns FLASH_ERROR and closes the store, and the flash still holds the old value. */
static void test_flash_failing_at_every_call_closes_the_store_after_each_sector_once(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    uint8_t out[sizeof(value_old)] = {0U};
    size_t length = 0U;

    open_sealed_store(FIXTURE_SECTOR_COUNT, value_old, sizeof(value_old), &state, &store);
    state.fail_from_call_number = 2U;
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR,
                      fkv_put(&store, key_k, sizeof(key_k), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL_UINT(14U, state.calls);
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN,
                      fkv_get(&store, key_k, sizeof(key_k), out, sizeof(out), &length));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), value_old, sizeof(value_old));
}

/* On sixteen sectors the first put of the session writes its snapshot and the put into sector 1,
 * 16 + 32 + 93 = 141 bytes, and 42 more puts fill it to byte 4047. Put 44 needs a chain sector:
 * the erase of sector 2 succeeds and its header program, the second call, fails. A chain sector
 * after it would take sequence 4 and leave a gap after sector 1's 2, so the put compacts instead:
 * sector 3 takes a snapshot with sequence 4, the erase, the header, the snapshot's PUT and COMMIT
 * and the put's PUT and COMMIT, eight calls in all. A reopen finds the put. */
static void test_chain_sector_whose_header_fails_moves_the_write_into_a_snapshot(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    uint8_t expected[FKV_MAX_VALUE_BYTES];

    open_sealed_store(FIXTURE_SECTOR_COUNT, value_old, sizeof(value_old), &state, &store);
    put_fill(&store, 43U, 0x41U);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 1U, 12U, true);
    failing_port_clear_counts(&state);
    state.fail_call_number = 2U;
    put_fill(&store, 1U, 0x42U);
    TEST_ASSERT_EQUAL_UINT(9U, state.calls);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 3U, 14U, true);
    memset(expected, 0x42, sizeof(expected));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), expected, sizeof(expected));
}

/* As above, sector 1 is filled to byte 4047, and a put with a 20-byte value, 12 + 1 + 20 + 16 = 49
 * bytes, fills it to its end. The close needs a chain sector for its seal, and the header program
 * of sector 2 fails, so the close compacts into sector 3 with sequence 4 and seals there. A reopen
 * finds the seal at the end of the chain and writes nothing. */
static void test_chain_sector_whose_header_fails_moves_the_seal_after_a_snapshot(void)
{
    static const uint8_t value_twenty[20] = {0x14U, 0x14U, 0x14U, 0x14U, 0x14U, 0x14U, 0x14U,
                                             0x14U, 0x14U, 0x14U, 0x14U, 0x14U, 0x14U, 0x14U,
                                             0x14U, 0x14U, 0x14U, 0x14U, 0x14U, 0x14U};
    struct failing_port_state state = {0};
    struct failing_port_state reopen_state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    struct fkv_flash_port normal = {0};

    open_sealed_store(FIXTURE_SECTOR_COUNT, value_old, sizeof(value_old), &state, &store);
    put_fill(&store, 43U, 0x41U);
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_put(&store, key_k, sizeof(key_k), value_twenty, sizeof(value_twenty)));
    failing_port_clear_counts(&state);
    state.fail_call_number = 2U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&store));
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 3U, 14U, true);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &normal));
    const struct fkv_flash_port port = failing_port_wrap(&reopen_state, &normal);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_open(&reopened, &port));
    TEST_ASSERT_EQUAL_UINT(0U, reopen_state.cost.erase_count);
    TEST_ASSERT_EQUAL_UINT(0U, reopen_state.cost.program_count);
    fixture_expect_value(&reopened, key_k, sizeof(key_k), value_twenty, sizeof(value_twenty));
}

/* A snapshot redo whose anchor fails is not acknowledged. Sector 2 fails at its erase, call 1, so
 * no call reaches its header. The redo takes sector 3 as a snapshot: its erase and header are calls
 * 2 and 3, its PUT and COMMIT calls 4 and 5, and its anchor call 6. The anchor fails, and the
 * failed sector has already set the flag unanchored, so the write returns FLASH_ERROR and closes
 * the store. A reopen finds the value of the last acknowledged put, 0x41 in all 64 bytes. */
static void test_redo_snapshot_whose_anchor_fails_after_a_failed_sector_is_not_acknowledged(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    uint8_t acknowledged[FKV_MAX_VALUE_BYTES];
    uint8_t value[FKV_MAX_VALUE_BYTES];

    memset(acknowledged, 0x41, sizeof(acknowledged));
    memset(value, 0x42, sizeof(value));
    open_sealed_store(FIXTURE_SECTOR_COUNT, value_old, sizeof(value_old), &state, &store);
    put_fill(&store, 43U, 0x41U);
    failing_port_clear_counts(&state);
    state.failing_sector = 2U;
    state.fail_call_number = 6U;
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_put(&store, key_k, sizeof(key_k), value, sizeof(value)));
    TEST_ASSERT_EQUAL_UINT(6U, state.calls);
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN, fkv_close(&store));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), acknowledged, sizeof(acknowledged));
}

/* The newest snapshot of a session may have no anchor: its anchor append fails after its COMMIT,
 * and the snapshot is acknowledged, since no failure came before that COMMIT. The open then walks
 * from the older anchor through both chains, 2L = 8 sectors, and recovers the last put. The layout
 * follows the tests above: sector 1 holds the session's first snapshot and 43 puts, and sectors 2
 * to 4 hold 43 puts each, so the chain has its limit of 4 sectors. The 173rd put compacts into
 * sector 5: a snapshot of the one 64-byte value and that put, 109 + 93 = 202 bytes, then 41 more
 * puts to byte 4015. Sectors 6 to 8 hold 43 puts each. The anchor records of slots 0 to 3 are the
 * initial anchor, the reservation and the anchor of sector 1's snapshot. Slot 4 is the anchor of
 * sector 5: every erase and program of the first anchor sector fails during the 173rd put, so that
 * anchor is not written. */
static void test_open_walks_both_chains_when_the_newest_snapshot_is_unanchored(void)
{
    struct failing_port_state state = {0};
    struct fkv_store store;
    struct fkv_store reopened;
    uint8_t erased[12];
    uint8_t last[FKV_MAX_VALUE_BYTES];

    memset(erased, 0xFF, sizeof(erased));
    memset(last, 0x49, sizeof(last));
    open_sealed_store(FIXTURE_SECTOR_COUNT, value_old, sizeof(value_old), &state, &store);
    put_fill(&store, 43U, 0x41U);
    put_fill(&store, 43U, 0x42U);
    put_fill(&store, 43U, 0x43U);
    put_fill(&store, 43U, 0x44U);
    state.failing_sector = FIXTURE_SECTOR_COUNT - 2U;
    put_fill(&store, 1U, 0x45U);
    put_fill(&store, 41U, 0x46U);
    put_fill(&store, 43U, 0x47U);
    put_fill(&store, 43U, 0x48U);
    put_fill(&store, 43U, 0x49U);
    fixture_expect_flash(test_device,
                         ((size_t)(FIXTURE_SECTOR_COUNT - 2U) * FIXTURE_SECTOR_SIZE_BYTES) +
                             (size_t)(4U * 12U),
                         erased, sizeof(erased));
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 5U, 16U, true);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 8U, 19U, false);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), last, sizeof(last));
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
    RUN_TEST(test_open_walks_both_chains_when_the_newest_snapshot_is_unanchored);
    return UNITY_END();
}
