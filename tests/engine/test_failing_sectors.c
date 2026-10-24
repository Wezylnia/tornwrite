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

    open_sealed_store(3U, value_old, sizeof(value_old), &state, &store);
    state.failing_sector = 1U;
    put_fill(&store, 1U, 0x41U);
    TEST_ASSERT_EQUAL_UINT(7U, state.calls);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 2U, 2U, true);
    put_fill(&store, 42U, 0x41U);
    put_fill(&store, 1U, 0x42U);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 0U, 3U, true);
    put_fill(&store, 41U, 0x42U);
    state.calls = 0U;
    put_fill(&store, 1U, 0x43U);
    TEST_ASSERT_EQUAL_UINT(6U, state.calls);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 2U, 4U, true);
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
    TEST_ASSERT_EQUAL_UINT(6U, state.calls);
    state.failing_sector = 1U;
    state.calls = 0U;
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&store, key_k, sizeof(key_k), value_xyz, sizeof(value_xyz)));
    TEST_ASSERT_EQUAL_UINT(7U, state.calls);
    fixture_expect_sector_header(test_device, FIXTURE_SECTOR_SIZE_BYTES, 2U, 3U, true);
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
    state.fail_from_call_number = 1U;
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR,
                      fkv_put(&store, key_k, sizeof(key_k), value_new, sizeof(value_new)));
    TEST_ASSERT_EQUAL_UINT(15U, state.calls);
    TEST_ASSERT_EQUAL(FKV_NOT_OPEN,
                      fkv_get(&store, key_k, sizeof(key_k), out, sizeof(out), &length));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &reopened));
    fixture_expect_value(&reopened, key_k, sizeof(key_k), value_old, sizeof(value_old));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_failed_sector_is_skipped_for_the_rest_of_the_session);
    RUN_TEST(test_record_failing_in_the_active_sector_compacts_and_redoes_the_write);
    RUN_TEST(test_flash_failing_at_every_call_closes_the_store_after_each_sector_once);
    return UNITY_END();
}
