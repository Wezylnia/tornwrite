#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashdb_kv/flashdb_kv.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <unity.h>

/* Each test replays a recorded choice sequence on a FlashDB store whose sectors are all worn from
 * their first erase, so each program makes an end-of-life choice: 0 completes it and 1 fails it.
 * The per-bit draws of a program into a weak sector answer "programmed". Pick numbers count the
 * other draws in order, and the picks after a sequence answer 0. The store holds one live key, put
 * first, then fillers until a sector erase is observed; the live key is then read back. */

#define GEOMETRY_SECTOR_BYTES     4096U
#define GEOMETRY_SECTOR_COUNT     16U
#define SCENARIO_ENDURANCE_ERASES 1U
#define LIVE_KEY_BYTES            1U
#define LIVE_VALUE_BYTES          16U
#define FILLER_VALUE_BYTES        3000U
#define FILLER_LIMIT              40U
/* The per-bit draw of a program into a weak sector: 0 unchanged, 1 programmed, 2 unstable. */
#define WEAK_BIT_BOUND      3U
#define WEAK_BIT_PROGRAMMED 1U

struct scenario_result {
    const struct fsim_device *device;
    size_t failed_operation_count;
    uint64_t first_failed_index;
    uint64_t first_failed_address_bytes;
    uint64_t first_failed_length_bytes;
    enum fsim_trace_operation first_failed_kind;
    uint64_t last_failed_index;
    uint64_t last_failed_address_bytes;
    uint64_t last_failed_length_bytes;
    enum fsim_trace_operation last_failed_kind;
    enum kv_status live_put_status;
    enum kv_status live_get_status;
    bool live_value_matches;
    bool filler_phase;
    bool collection_seen;
    bool status_unavailable;
};

static const uint8_t live_key[LIVE_KEY_BYTES] = {0x15U};
static const uint8_t live_value[LIVE_VALUE_BYTES] = {0x41U, 0x42U, 0x43U, 0x44U, 0x45U, 0x46U,
                                                     0x47U, 0x48U, 0x49U, 0x4AU, 0x4BU, 0x4CU,
                                                     0x4DU, 0x4EU, 0x4FU, 0x50U};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Counts the failed operations of the device and stores the first and the last one with its
 * address and length. An erase during the filler phase marks a collection. */
static void record_operation(void *context, uint64_t operation_index,
                             enum fsim_trace_operation operation, uint64_t address_bytes,
                             uint64_t length_bytes)
{
    struct scenario_result *result = context;
    enum fsim_status status = FSIM_STATUS_OK;

    if (fsim_device_get_last_operation_status(result->device, &status) != FSIM_STATUS_OK) {
        result->status_unavailable = true;
    }
    if (operation == FSIM_TRACE_OPERATION_ERASE && result->filler_phase) {
        result->collection_seen = true;
    }
    if (status == FSIM_STATUS_OPERATION_FAILED) {
        if (result->failed_operation_count == 0U) {
            result->first_failed_index = operation_index;
            result->first_failed_address_bytes = address_bytes;
            result->first_failed_length_bytes = length_bytes;
            result->first_failed_kind = operation;
        }
        result->last_failed_index = operation_index;
        result->last_failed_address_bytes = address_bytes;
        result->last_failed_length_bytes = length_bytes;
        result->last_failed_kind = operation;
        result->failed_operation_count++;
    }
}

/* Puts fillers, and deletes the first one, until a collection is observed or the filler limit is
 * reached. A filler put may fail under the choices; only the live key is read back. */
static void put_fillers_until_collection(const struct kv_store *store,
                                         struct scenario_result *result)
{
    uint8_t filler_key = 0x80U;
    uint8_t filler_value[FILLER_VALUE_BYTES];

    memset(filler_value, 0x5AU, sizeof(filler_value));
    result->filler_phase = true;
    for (size_t filler = 0U; filler < FILLER_LIMIT && !result->collection_seen; ++filler) {
        (void)store->put(store->context, &filler_key, sizeof(filler_key), filler_value,
                         sizeof(filler_value));
        if (filler == 0U) {
            (void)store->remove(store->context, &filler_key, sizeof(filler_key));
        }
        filler_key++;
    }
}

/* Runs the scenario with the picks of `choices` (`choice_count` of them, the rest 0), and stores
 * what the live key saw. Returns false when the device, the adapter or the choice driver could not
 * be set up. */
static bool run_scenario(const uint32_t *choices, size_t choice_count,
                         struct scenario_result *result)
{
    struct fsim_profile profile = fsim_profile_generic_nor;
    struct fsim_geometry geometry = {GEOMETRY_SECTOR_BYTES, GEOMETRY_SECTOR_COUNT, 1U, 1U};
    struct fsim_device *device = NULL;
    struct choice_driver *driver = NULL;
    struct flashdb_kv *adapter = NULL;
    bool created = false;

    memset(result, 0, sizeof(*result));
    profile.endurance_erases = SCENARIO_ENDURANCE_ERASES;
    if (fsim_device_create(&geometry, &profile, &device) == FSIM_STATUS_OK) {
        result->device = device;
    }
    if (result->device != NULL &&
        choice_create_prefix_with_answer_for_bound(choices, choice_count, WEAK_BIT_BOUND,
                                                   WEAK_BIT_PROGRAMMED,
                                                   &driver) == CHOICE_STATUS_OK &&
        fsim_device_set_choice_driver(device, driver) == FSIM_STATUS_OK &&
        fsim_device_set_operation_observer(device, record_operation, result) == FSIM_STATUS_OK &&
        flashdb_kv_create(device, &adapter) == FLASHDB_KV_STATUS_OK &&
        flashdb_kv_format(adapter) == FLASHDB_KV_STATUS_OK) {
        created = true;
    }
    if (created) {
        const struct kv_store store = flashdb_kv_as_store(adapter);
        uint8_t output[LIVE_VALUE_BYTES] = {0U};
        size_t output_length = 0U;

        result->live_put_status =
            store.put(store.context, live_key, sizeof(live_key), live_value, sizeof(live_value));
        put_fillers_until_collection(&store, result);
        result->live_get_status = store.get(store.context, live_key, sizeof(live_key), output,
                                            sizeof(output), &output_length);
        result->live_value_matches = result->live_get_status == KV_STATUS_OK &&
                                     output_length == sizeof(live_value) &&
                                     memcmp(output, live_value, sizeof(live_value)) == 0;
    }
    flashdb_kv_destroy(adapter);
    fsim_device_destroy(device);
    choice_driver_destroy(driver);
    return created;
}

static void test_record_survives_a_collection_without_a_failed_program(void)
{
    struct scenario_result result;

    TEST_ASSERT_TRUE(run_scenario(NULL, 0U, &result));
    TEST_ASSERT_FALSE(result.status_unavailable);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, result.live_put_status);
    TEST_ASSERT_TRUE(result.collection_seen);
    TEST_ASSERT_EQUAL_UINT(0U, result.failed_operation_count);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, result.live_get_status);
    TEST_ASSERT_TRUE(result.live_value_matches);
}

/* Pick 163 fails operation 16405, the 1-byte PRE_WRITE status program of the copy at address 7138.
 * The copy's later programs land, so the key stays readable. This is the neighbour of pick 164: a
 * failed status program does not lose the key. */
static void test_record_readable_after_one_failed_copy_status_program(void)
{
    static const uint32_t choices[164] = {[163] = 1U};
    struct scenario_result result;

    TEST_ASSERT_TRUE(run_scenario(choices, 164U, &result));
    TEST_ASSERT_FALSE(result.status_unavailable);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, result.live_put_status);
    TEST_ASSERT_TRUE(result.collection_seen);
    TEST_ASSERT_EQUAL_UINT(1U, result.failed_operation_count);
    TEST_ASSERT_EQUAL_UINT64(16405U, result.first_failed_index);
    TEST_ASSERT_EQUAL_INT((int)FSIM_TRACE_OPERATION_PROGRAM, (int)result.first_failed_kind);
    TEST_ASSERT_EQUAL_UINT64(7138U, result.first_failed_address_bytes);
    TEST_ASSERT_EQUAL_UINT64(1U, result.first_failed_length_bytes);
    TEST_ASSERT_EQUAL_UINT64(16405U, result.last_failed_index);
    TEST_ASSERT_EQUAL_INT((int)FSIM_TRACE_OPERATION_PROGRAM, (int)result.last_failed_kind);
    TEST_ASSERT_EQUAL_UINT64(7138U, result.last_failed_address_bytes);
    TEST_ASSERT_EQUAL_UINT64(1U, result.last_failed_length_bytes);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, result.live_get_status);
    TEST_ASSERT_TRUE(result.live_value_matches);
}

/* The shortest sequence with one failed pick: pick 164 fails operation 16407, the 32-byte data
 * program of the copy at address 7142. The failure leaves only the first byte of the chunk
 * programmed (0x4B). Operation 16409 (6 bytes at 7174), operation 16410 (WRITE status at 7138) and
 * operation 16411 (the source delete at address 16) report OK, so the source is gone and the copy's
 * bytes do not match its CRC. No shorter sequence with one failed pick loses the key. */
static void test_record_not_found_after_one_failed_copy_data_program(void)
{
    static const uint32_t choices[165] = {[164] = 1U};
    struct scenario_result result;

    TEST_ASSERT_TRUE(run_scenario(choices, 165U, &result));
    TEST_ASSERT_FALSE(result.status_unavailable);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, result.live_put_status);
    TEST_ASSERT_TRUE(result.collection_seen);
    TEST_ASSERT_EQUAL_UINT(1U, result.failed_operation_count);
    TEST_ASSERT_EQUAL_UINT64(16407U, result.first_failed_index);
    TEST_ASSERT_EQUAL_INT((int)FSIM_TRACE_OPERATION_PROGRAM, (int)result.first_failed_kind);
    TEST_ASSERT_EQUAL_UINT64(7142U, result.first_failed_address_bytes);
    TEST_ASSERT_EQUAL_UINT64(32U, result.first_failed_length_bytes);
    TEST_ASSERT_EQUAL_UINT64(16407U, result.last_failed_index);
    TEST_ASSERT_EQUAL_INT((int)FSIM_TRACE_OPERATION_PROGRAM, (int)result.last_failed_kind);
    TEST_ASSERT_EQUAL_UINT64(7142U, result.last_failed_address_bytes);
    TEST_ASSERT_EQUAL_UINT64(32U, result.last_failed_length_bytes);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, result.live_get_status);
    TEST_ASSERT_FALSE(result.live_value_matches);
}

/* Pick 33 fails operation 66, the 16-byte program at address 0 after the erase of sector 0 at
 * operation 65. Pick 128 fails operation 13628, the 1-byte PRE_WRITE status program of the copy at
 * address 11234, in sector 2. The later copy programs land, so the key stays readable. This is the
 * neighbour of the pair below: the same first failure with the copy's status instead of its data.
 */
static void test_record_readable_after_failed_copy_status_with_an_earlier_failure(void)
{
    static const uint32_t choices[129] = {[33] = 1U, [128] = 1U};
    struct scenario_result result;

    TEST_ASSERT_TRUE(run_scenario(choices, 129U, &result));
    TEST_ASSERT_FALSE(result.status_unavailable);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, result.live_put_status);
    TEST_ASSERT_TRUE(result.collection_seen);
    TEST_ASSERT_EQUAL_UINT(2U, result.failed_operation_count);
    TEST_ASSERT_EQUAL_UINT64(66U, result.first_failed_index);
    TEST_ASSERT_EQUAL_INT((int)FSIM_TRACE_OPERATION_PROGRAM, (int)result.first_failed_kind);
    TEST_ASSERT_EQUAL_UINT64(0U, result.first_failed_address_bytes);
    TEST_ASSERT_EQUAL_UINT64(16U, result.first_failed_length_bytes);
    TEST_ASSERT_EQUAL_UINT64(13628U, result.last_failed_index);
    TEST_ASSERT_EQUAL_INT((int)FSIM_TRACE_OPERATION_PROGRAM, (int)result.last_failed_kind);
    TEST_ASSERT_EQUAL_UINT64(11234U, result.last_failed_address_bytes);
    TEST_ASSERT_EQUAL_UINT64(1U, result.last_failed_length_bytes);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, result.live_get_status);
    TEST_ASSERT_TRUE(result.live_value_matches);
}

/* The shortest sequence with at most two failed picks, found by an exhaustive search over every
 * pair of picks below 164. Pick 33 fails operation 66 (see above). Pick 129 fails operation 13630,
 * the 32-byte data program of the copy at address 11238, in sector 2. The copy's status is at
 * 11234 (operation 13628, OK) and its later chunk (operation 13632) and WRITE status (operation
 * 13633) report OK. The source at address 4112 is deleted at operation 13634, so the copy fails the
 * CRC check and the read returns NOT_FOUND. */
static void test_record_not_found_after_failed_copy_data_program_with_an_earlier_failure(void)
{
    static const uint32_t choices[130] = {[33] = 1U, [129] = 1U};
    struct scenario_result result;

    TEST_ASSERT_TRUE(run_scenario(choices, 130U, &result));
    TEST_ASSERT_FALSE(result.status_unavailable);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, result.live_put_status);
    TEST_ASSERT_TRUE(result.collection_seen);
    TEST_ASSERT_EQUAL_UINT(2U, result.failed_operation_count);
    TEST_ASSERT_EQUAL_UINT64(66U, result.first_failed_index);
    TEST_ASSERT_EQUAL_INT((int)FSIM_TRACE_OPERATION_PROGRAM, (int)result.first_failed_kind);
    TEST_ASSERT_EQUAL_UINT64(0U, result.first_failed_address_bytes);
    TEST_ASSERT_EQUAL_UINT64(16U, result.first_failed_length_bytes);
    TEST_ASSERT_EQUAL_UINT64(13630U, result.last_failed_index);
    TEST_ASSERT_EQUAL_INT((int)FSIM_TRACE_OPERATION_PROGRAM, (int)result.last_failed_kind);
    TEST_ASSERT_EQUAL_UINT64(11238U, result.last_failed_address_bytes);
    TEST_ASSERT_EQUAL_UINT64(32U, result.last_failed_length_bytes);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, result.live_get_status);
    TEST_ASSERT_FALSE(result.live_value_matches);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_record_survives_a_collection_without_a_failed_program);
    RUN_TEST(test_record_readable_after_one_failed_copy_status_program);
    RUN_TEST(test_record_not_found_after_one_failed_copy_data_program);
    RUN_TEST(test_record_readable_after_failed_copy_status_with_an_earlier_failure);
    RUN_TEST(test_record_not_found_after_failed_copy_data_program_with_an_earlier_failure);
    return UNITY_END();
}
