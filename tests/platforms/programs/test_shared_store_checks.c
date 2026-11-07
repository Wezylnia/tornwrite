#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <shared_store_checks.h>
#include <unity.h>

#include "engine_fixture.h"
#include "failing_port.h"
#include "inexact_assertions.h"

/* The shared-store checks on the host, on a flashsim device of 16 sectors of 4096 bytes. The store
 * is written as the writer writes it: record i under key i mod 8, and the settings committed as
 * version 0 when the store is formatted and as version n after record 4n - 1. The progress counters
 * are set by each test. The boundary of each check is pinned on both sides: the value at which it
 * passes, and the value one step beyond it at which it fails.
 *
 * The steps "snapshot", "setting read from a snapshot" and "iteration of a snapshot" are not
 * reached by any input here. A snapshot is held in RAM, so no flash call reaches it, and its
 * operations succeed for the arguments that the checks pass. The other steps are reached as the
 * tests state. */

#define MESSAGE_BYTES    64U
#define STORE_RECORDS    8U
#define STORE_VERSION    2U
#define RECORD_KEY_INDEX 5U
#define RECORD_SEQUENCE  5U

/* A port that forwards every call to the inner port, and fails the read numbered fail_read_number,
 * counted from 1 since the last reset. Programs and erases are forwarded without a failure. */
struct read_failing_state {
    struct fkv_flash_port inner;
    size_t reads;
    size_t fail_read_number;
};

static struct fsim_device *test_device;
static struct fkv_flash_port test_port;
static struct fkv_store test_store;
static struct fkv_store test_reopened;
static struct fkv_snapshot test_snapshot;
static struct read_failing_state test_read_state;
static struct fkv_flash_port test_read_port;
static struct failing_port_state test_port_state;

static enum fkv_port_status read_failing_read(void *context, size_t address_bytes, uint8_t *buffer,
                                              size_t length_bytes)
{
    struct read_failing_state *state = context;

    state->reads += 1U;
    if (state->reads == state->fail_read_number) {
        return FKV_PORT_ERROR;
    }
    return state->inner.read(state->inner.context, address_bytes, buffer, length_bytes);
}

static enum fkv_port_status read_failing_program(void *context, size_t address_bytes,
                                                 const uint8_t *buffer, size_t length_bytes)
{
    struct read_failing_state *state = context;

    return state->inner.program(state->inner.context, address_bytes, buffer, length_bytes);
}

static enum fkv_port_status read_failing_erase(void *context, size_t sector_index)
{
    struct read_failing_state *state = context;

    return state->inner.erase(state->inner.context, sector_index);
}

/* Stores a copy of inner in state, clears the read count and the failure, and returns a port that
 * forwards to it. */
static struct fkv_flash_port read_failing_wrap(struct read_failing_state *state,
                                               const struct fkv_flash_port *inner)
{
    state->inner = *inner;
    state->reads = 0U;
    state->fail_read_number = 0U;
    return (struct fkv_flash_port){.context = state,
                                   .sector_size_bytes = inner->sector_size_bytes,
                                   .sector_count = inner->sector_count,
                                   .program_unit_bytes = inner->program_unit_bytes,
                                   .read = read_failing_read,
                                   .program = read_failing_program,
                                   .erase = read_failing_erase};
}

void setUp(void)
{
    test_device = fixture_create_device();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &test_port));
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Commits both settings to version, as one transaction. */
static void commit_version(struct fkv_store *store, uint32_t version)
{
    uint8_t value[SHARED_STORE_SETTING_VALUE_BYTES];

    shared_store_setting_value(version, value);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_begin(store));
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_transaction_put(store, (const uint8_t *)SHARED_STORE_SETTING_A_KEY,
                                          SHARED_STORE_SETTING_KEY_BYTES, value, sizeof(value)));
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_transaction_put(store, (const uint8_t *)SHARED_STORE_SETTING_B_KEY,
                                          SHARED_STORE_SETTING_KEY_BYTES, value, sizeof(value)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_transaction_commit(store));
}

/* Formats store on port and writes records 0 to STORE_RECORDS - 1 as the writer does, except the
 * record skipped_sequence, which is left out. The store is left open. */
static void write_store(struct fkv_store *store, const struct fkv_flash_port *port,
                        uint32_t skipped_sequence)
{
    uint8_t key[SHARED_STORE_RECORD_KEY_BYTES];
    uint8_t value[SHARED_STORE_RECORD_VALUE_BYTES];

    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(store, port));
    commit_version(store, 0U);
    for (uint32_t sequence = 0U; sequence < STORE_RECORDS; ++sequence) {
        if (sequence != skipped_sequence) {
            shared_store_record_key(sequence, key);
            shared_store_record_value(sequence, value);
            TEST_ASSERT_EQUAL(FKV_OK, fkv_put(store, key, sizeof(key), value, sizeof(value)));
        }
        if ((sequence + 1U) % SHARED_STORE_RECORDS_PER_VERSION == 0U) {
            commit_version(store, (sequence + 1U) / SHARED_STORE_RECORDS_PER_VERSION);
        }
    }
}

/* A progress in which all eight records and both versions are acknowledged and started. */
static const struct shared_store_progress settled_progress = {.records_started = STORE_RECORDS,
                                                              .records_acknowledged = STORE_RECORDS,
                                                              .versions_started = STORE_VERSION,
                                                              .versions_acknowledged =
                                                                  STORE_VERSION};

static void test_shared_store_version_after_counts_the_commit_at_a_commit_boundary(void)
{
    /* Record 3 is the last of the first version: before its commit that version is 0, and after it
     * the version is 1. */
    TEST_ASSERT_EQUAL_UINT32(0U, shared_store_version_after(3U, false));
    TEST_ASSERT_EQUAL_UINT32(1U, shared_store_version_after(3U, true));
    /* Record 2 is inside the first version, so its commit does not change the version. */
    TEST_ASSERT_EQUAL_UINT32(0U, shared_store_version_after(2U, false));
    TEST_ASSERT_EQUAL_UINT32(0U, shared_store_version_after(2U, true));
    /* Record 4 begins the second version, and the version is 1 either side of a commit. */
    TEST_ASSERT_EQUAL_UINT32(1U, shared_store_version_after(4U, false));
    TEST_ASSERT_EQUAL_UINT32(1U, shared_store_version_after(4U, true));
    /* The last record of the writer's run is 5999: its commit completes version 1500. */
    TEST_ASSERT_EQUAL_UINT32(1499U, shared_store_version_after(5999U, false));
    TEST_ASSERT_EQUAL_UINT32(1500U, shared_store_version_after(5999U, true));
}

static void test_shared_store_last_record_of_key_is_the_last_record_under_every_key(void)
{
    /* With the newest record 5999, the eight keys end at 5992 to 5999, one for each key. */
    TEST_ASSERT_EQUAL_UINT32(5992U, shared_store_last_record_of_key(5999U, 0U));
    TEST_ASSERT_EQUAL_UINT32(5993U, shared_store_last_record_of_key(5999U, 1U));
    TEST_ASSERT_EQUAL_UINT32(5994U, shared_store_last_record_of_key(5999U, 2U));
    TEST_ASSERT_EQUAL_UINT32(5995U, shared_store_last_record_of_key(5999U, 3U));
    TEST_ASSERT_EQUAL_UINT32(5996U, shared_store_last_record_of_key(5999U, 4U));
    TEST_ASSERT_EQUAL_UINT32(5997U, shared_store_last_record_of_key(5999U, 5U));
    TEST_ASSERT_EQUAL_UINT32(5998U, shared_store_last_record_of_key(5999U, 6U));
    TEST_ASSERT_EQUAL_UINT32(5999U, shared_store_last_record_of_key(5999U, 7U));
    /* With the newest record 9, key 1 ends at 9 and key 0 at 8, and the keys 2 to 7 end at their
     * own records. A key whose index is the newest record ends at that record. */
    TEST_ASSERT_EQUAL_UINT32(8U, shared_store_last_record_of_key(9U, 0U));
    TEST_ASSERT_EQUAL_UINT32(9U, shared_store_last_record_of_key(9U, 1U));
    TEST_ASSERT_EQUAL_UINT32(2U, shared_store_last_record_of_key(9U, 2U));
    TEST_ASSERT_EQUAL_UINT32(7U, shared_store_last_record_of_key(9U, 7U));
    TEST_ASSERT_EQUAL_UINT32(3U, shared_store_last_record_of_key(3U, 3U));
}

/* Record 5 is valid under key 5 from its oldest bound up to just below its started bound. */
static void test_shared_store_record_is_valid_accepts_a_record_between_its_bounds(void)
{
    uint8_t value[SHARED_STORE_RECORD_VALUE_BYTES];

    shared_store_record_value(RECORD_SEQUENCE, value);
    TEST_ASSERT_TRUE(shared_store_record_is_valid(value, sizeof(value), RECORD_KEY_INDEX,
                                                  RECORD_SEQUENCE, RECORD_SEQUENCE + 1U));
}

static void test_shared_store_record_is_valid_rejects_a_record_older_than_its_oldest_bound(void)
{
    uint8_t value[SHARED_STORE_RECORD_VALUE_BYTES];

    shared_store_record_value(RECORD_SEQUENCE, value);
    TEST_ASSERT_FALSE(shared_store_record_is_valid(value, sizeof(value), RECORD_KEY_INDEX,
                                                   RECORD_SEQUENCE + 1U, RECORD_SEQUENCE + 2U));
}

static void test_shared_store_record_is_valid_rejects_a_record_at_its_started_bound(void)
{
    uint8_t value[SHARED_STORE_RECORD_VALUE_BYTES];

    shared_store_record_value(RECORD_SEQUENCE, value);
    TEST_ASSERT_FALSE(shared_store_record_is_valid(value, sizeof(value), RECORD_KEY_INDEX,
                                                   RECORD_SEQUENCE, RECORD_SEQUENCE));
}

/* A value of one byte less or more than the record size is not a record. */
static void test_shared_store_record_is_valid_rejects_a_value_of_the_wrong_length(void)
{
    uint8_t value[SHARED_STORE_RECORD_VALUE_BYTES];

    shared_store_record_value(RECORD_SEQUENCE, value);
    TEST_ASSERT_FALSE(shared_store_record_is_valid(value, sizeof(value) - 1U, RECORD_KEY_INDEX,
                                                   RECORD_SEQUENCE, RECORD_SEQUENCE + 1U));
    TEST_ASSERT_FALSE(shared_store_record_is_valid(value, sizeof(value) + 1U, RECORD_KEY_INDEX,
                                                   RECORD_SEQUENCE, RECORD_SEQUENCE + 1U));
}

static void test_shared_store_record_is_valid_rejects_a_record_under_another_key(void)
{
    uint8_t value[SHARED_STORE_RECORD_VALUE_BYTES];

    shared_store_record_value(RECORD_SEQUENCE, value);
    TEST_ASSERT_FALSE(shared_store_record_is_valid(value, sizeof(value), RECORD_KEY_INDEX + 1U,
                                                   RECORD_SEQUENCE, RECORD_SEQUENCE + 1U));
}

static void test_shared_store_record_is_valid_rejects_a_record_with_a_wrong_check_word(void)
{
    uint8_t value[SHARED_STORE_RECORD_VALUE_BYTES];

    shared_store_record_value(RECORD_SEQUENCE, value);
    value[sizeof(uint32_t)] = (uint8_t)(value[sizeof(uint32_t)] ^ 0x01U);
    TEST_ASSERT_FALSE(shared_store_record_is_valid(value, sizeof(value), RECORD_KEY_INDEX,
                                                   RECORD_SEQUENCE, RECORD_SEQUENCE + 1U));
}

static void test_shared_store_read_newest_record_accepts_the_acknowledged_record(void)
{
    write_store(&test_store, &test_port, STORE_RECORDS);
    TEST_ASSERT_NULL(
        shared_store_read_newest_record(&test_store, STORE_RECORDS - 1U, &settled_progress));
}

static void test_shared_store_read_newest_record_fails_when_the_record_is_not_started(void)
{
    const struct shared_store_progress unstarted = {.records_started = STORE_RECORDS - 1U,
                                                    .records_acknowledged = STORE_RECORDS - 1U,
                                                    .versions_started = STORE_VERSION,
                                                    .versions_acknowledged = STORE_VERSION};

    write_store(&test_store, &test_port, STORE_RECORDS);
    TEST_ASSERT_EQUAL_STRING("record read", shared_store_read_newest_record(
                                                &test_store, STORE_RECORDS - 1U, &unstarted));
}

static void test_shared_store_read_snapshot_accepts_the_newest_record_acknowledged(void)
{
    write_store(&test_store, &test_port, STORE_RECORDS);
    TEST_ASSERT_NULL(shared_store_read_snapshot(&test_store, &test_snapshot, &settled_progress));
}

/* The snapshot holds record 7 as its newest, and the progress acknowledges record 8, which is one
 * record above the newest of the snapshot, so the snapshot is older than the acknowledged one. */
static void test_shared_store_read_snapshot_fails_one_record_below_the_acknowledged_one(void)
{
    struct shared_store_progress one_below = settled_progress;

    write_store(&test_store, &test_port, STORE_RECORDS);
    one_below.records_acknowledged = STORE_RECORDS + 1U;
    TEST_ASSERT_EQUAL_STRING("record of a snapshot older than the acknowledged one",
                             shared_store_read_snapshot(&test_store, &test_snapshot, &one_below));
}

static void test_shared_store_read_snapshot_fails_when_the_version_is_below_the_acknowledged(void)
{
    struct shared_store_progress behind = settled_progress;

    write_store(&test_store, &test_port, STORE_RECORDS);
    behind.versions_acknowledged = STORE_VERSION + 1U;
    TEST_ASSERT_EQUAL_STRING("settings of a snapshot",
                             shared_store_read_snapshot(&test_store, &test_snapshot, &behind));
}

static void test_shared_store_read_snapshot_fails_when_the_version_is_above_the_started(void)
{
    struct shared_store_progress ahead = settled_progress;

    write_store(&test_store, &test_port, STORE_RECORDS);
    ahead.versions_started = STORE_VERSION - 1U;
    ahead.versions_acknowledged = STORE_VERSION - 1U;
    TEST_ASSERT_EQUAL_STRING("settings of a snapshot",
                             shared_store_read_snapshot(&test_store, &test_snapshot, &ahead));
}

static void test_shared_store_read_snapshot_fails_when_a_record_is_missing(void)
{
    write_store(&test_store, &test_port, 4U);
    TEST_ASSERT_EQUAL_STRING(
        "records of a snapshot",
        shared_store_read_snapshot(&test_store, &test_snapshot, &settled_progress));
}

static void test_shared_store_read_snapshot_fails_when_the_version_matches_no_record(void)
{
    struct shared_store_progress unmatched = settled_progress;

    write_store(&test_store, &test_port, STORE_RECORDS);
    commit_version(&test_store, 9U);
    unmatched.versions_started = 9U;
    unmatched.versions_acknowledged = 9U;
    TEST_ASSERT_EQUAL_STRING("version of a snapshot",
                             shared_store_read_snapshot(&test_store, &test_snapshot, &unmatched));
}

static void test_shared_store_read_snapshot_fails_when_a_record_has_a_wrong_check_word(void)
{
    uint8_t key[SHARED_STORE_RECORD_KEY_BYTES];
    uint8_t value[SHARED_STORE_RECORD_VALUE_BYTES];

    write_store(&test_store, &test_port, STORE_RECORDS);
    shared_store_record_key(STORE_RECORDS - 1U, key);
    shared_store_record_value(STORE_RECORDS - 1U, value);
    value[sizeof(uint32_t)] = (uint8_t)(value[sizeof(uint32_t)] ^ 0x01U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_put(&test_store, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_STRING(
        "record read from a snapshot",
        shared_store_read_snapshot(&test_store, &test_snapshot, &settled_progress));
}

static void test_shared_store_check_reopened_accepts_the_store_the_writer_closed(void)
{
    write_store(&test_store, &test_port, STORE_RECORDS);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&test_store));
    TEST_ASSERT_NULL(shared_store_check_reopened(&test_reopened, &test_port, STORE_RECORDS));
}

/* With twelve records expected, key 0 must end at record 8, which the writer did not write. */
static void test_shared_store_check_reopened_fails_when_a_record_is_past_the_store(void)
{
    write_store(&test_store, &test_port, STORE_RECORDS);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&test_store));
    TEST_ASSERT_EQUAL_STRING("record after reopen",
                             shared_store_check_reopened(&test_reopened, &test_port, 12U));
}

/* Every read of a passing reopen check, failed in turn on a new store, fails the check. */
static void test_shared_store_check_reopened_fails_when_any_read_fails(void)
{
    size_t read_count = 0U;
    char message[MESSAGE_BYTES];

    write_store(&test_store, &test_port, STORE_RECORDS);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&test_store));
    test_read_port = read_failing_wrap(&test_read_state, &test_port);
    TEST_ASSERT_NULL(shared_store_check_reopened(&test_reopened, &test_read_port, STORE_RECORDS));
    read_count = test_read_state.reads;
    ASSERT_CLASS_REACHED(read_count);
    for (size_t read_number = 1U; read_number <= read_count; ++read_number) {
        fsim_device_destroy(test_device);
        test_device = fixture_create_device();
        TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                              flashkv_port_from_device(test_device, &test_port));
        write_store(&test_store, &test_port, STORE_RECORDS);
        TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&test_store));
        test_read_port = read_failing_wrap(&test_read_state, &test_port);
        test_read_state.fail_read_number = read_number;
        (void)snprintf(message, sizeof(message), "read %zu did not fail the reopen check",
                       read_number);
        ASSERT_INVARIANT(
            shared_store_check_reopened(&test_reopened, &test_read_port, STORE_RECORDS) != NULL,
            message);
    }
}

/* The first read that the open of the reopen check makes fails the open, so the check fails at its
 * reopen. */
static void test_shared_store_check_reopened_fails_at_reopen_when_the_first_read_fails(void)
{
    write_store(&test_store, &test_port, STORE_RECORDS);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&test_store));
    test_read_port = read_failing_wrap(&test_read_state, &test_port);
    test_read_state.fail_read_number = 1U;
    TEST_ASSERT_EQUAL_STRING(
        "reopen", shared_store_check_reopened(&test_reopened, &test_read_port, STORE_RECORDS));
}

/* A commit of version 9 after the last record leaves the settings at 9, and the check expects
 * record_count / 4, which is 2 for eight records. */
static void test_shared_store_check_reopened_fails_at_the_version_when_the_settings_differ(void)
{
    write_store(&test_store, &test_port, STORE_RECORDS);
    commit_version(&test_store, 9U);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&test_store));
    TEST_ASSERT_EQUAL_STRING(
        "version after reopen",
        shared_store_check_reopened(&test_reopened, &test_port, STORE_RECORDS));
}

/* The calls of the reopen check are 1 to 738 for its open, which recovers the store and writes a
 * snapshot of it, and call 739 for the seal that its close writes. Failing every call from 739 on
 * fails each attempt to write the seal, so the close fails. */
static void test_shared_store_check_reopened_fails_at_close_when_the_seal_cannot_be_written(void)
{
    struct fkv_flash_port wrapped;

    write_store(&test_store, &test_port, STORE_RECORDS);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_close(&test_store));
    wrapped = failing_port_wrap(&test_port_state, &test_port);
    test_port_state.fail_from_call_number = 739U;
    TEST_ASSERT_EQUAL_STRING("close after reopen",
                             shared_store_check_reopened(&test_reopened, &wrapped, STORE_RECORDS));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_shared_store_check_reopened_fails_at_reopen_when_the_first_read_fails);
    RUN_TEST(test_shared_store_check_reopened_fails_at_the_version_when_the_settings_differ);
    RUN_TEST(test_shared_store_check_reopened_fails_at_close_when_the_seal_cannot_be_written);
    RUN_TEST(test_shared_store_version_after_counts_the_commit_at_a_commit_boundary);
    RUN_TEST(test_shared_store_last_record_of_key_is_the_last_record_under_every_key);
    RUN_TEST(test_shared_store_record_is_valid_accepts_a_record_between_its_bounds);
    RUN_TEST(test_shared_store_record_is_valid_rejects_a_record_older_than_its_oldest_bound);
    RUN_TEST(test_shared_store_record_is_valid_rejects_a_record_at_its_started_bound);
    RUN_TEST(test_shared_store_record_is_valid_rejects_a_value_of_the_wrong_length);
    RUN_TEST(test_shared_store_record_is_valid_rejects_a_record_under_another_key);
    RUN_TEST(test_shared_store_record_is_valid_rejects_a_record_with_a_wrong_check_word);
    RUN_TEST(test_shared_store_read_newest_record_accepts_the_acknowledged_record);
    RUN_TEST(test_shared_store_read_newest_record_fails_when_the_record_is_not_started);
    RUN_TEST(test_shared_store_read_snapshot_accepts_the_newest_record_acknowledged);
    RUN_TEST(test_shared_store_read_snapshot_fails_one_record_below_the_acknowledged_one);
    RUN_TEST(test_shared_store_read_snapshot_fails_when_the_version_is_below_the_acknowledged);
    RUN_TEST(test_shared_store_read_snapshot_fails_when_the_version_is_above_the_started);
    RUN_TEST(test_shared_store_read_snapshot_fails_when_a_record_is_missing);
    RUN_TEST(test_shared_store_read_snapshot_fails_when_the_version_matches_no_record);
    RUN_TEST(test_shared_store_read_snapshot_fails_when_a_record_has_a_wrong_check_word);
    RUN_TEST(test_shared_store_check_reopened_accepts_the_store_the_writer_closed);
    RUN_TEST(test_shared_store_check_reopened_fails_when_a_record_is_past_the_store);
    RUN_TEST(test_shared_store_check_reopened_fails_when_any_read_fails);
    return UNITY_END();
}
