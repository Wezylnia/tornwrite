#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashdb_kv/scan_target.h>
#include <maintenance/sample.h>
#include <unity.h>
#include <workload/workload.h>

/* One clean power cut of the FlashDB store during a collection, replayed on 16 sectors of 4096
 * bytes with program units of 1 byte. The maintenance workload has seed 0x4D2A7C91, 2490 keys, 1245
 * keys put in order before the operations, and 29 operations. The choice draws are 4904943, which
 * cuts at flash operation 4904944, and 0, which makes the cut clean.
 *
 * The cut interrupts step 1270 of the measured run: the 1245 preload puts, then workload operation
 * 25. It falls between two writes of the collection that FlashDB's garbage collection (do_gc) runs
 * on a nearly full store. The store then holds neither the state before the operation nor the
 * state after it, so the run reports cut_partial_value. */

#define WORKLOAD_SEED       UINT64_C(0x4D2A7C91)
#define KEY_COUNT           2490U
#define OPERATION_COUNT     29U
#define PRELOAD_KEY_COUNT   1245U
#define SECTOR_SIZE_BYTES   4096U
#define SECTOR_COUNT        16U
#define CUT_OPERATION_INDEX 4904944U
#define INTERRUPTED_STEP    1270U
#define PARTIAL_VALUE_RULE  "cut_partial_value"
#define PARTIAL_VALUE_DETAILS                                                                      \
    "recovered state is neither the state before nor the state after the interrupted operation"

_Static_assert(WL_OPERATION_KIND_COUNT == 9U, "the mix weights below name nine operation kinds");

static const struct maintenance_config config = {
    .geometry = {.sector_size_bytes = SECTOR_SIZE_BYTES,
                 .sector_count = SECTOR_COUNT,
                 .read_unit_bytes = 1U,
                 .program_unit_bytes = 1U},
    .workload_seed = WORKLOAD_SEED,
    .key_count = KEY_COUNT,
    .operation_count = OPERATION_COUNT,
    .mix = {.weights = {6U, 6U, 3U, 2U, 2U, 3U, 4U, 3U, 1U}},
    .preload_key_count = PRELOAD_KEY_COUNT};

/* The cut draw of the sample, which cuts at its value plus one, and the phase draw that makes the
 * cut clean. */
static const uint32_t choices[] = {4904943U, 0U};

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_collection_cut_leaves_partial_value_at_operation_4904944(void)
{
    struct choice_driver *driver = NULL;
    struct maintenance_sample_outcome outcome = {0};

    TEST_ASSERT_EQUAL_INT(
        CHOICE_STATUS_OK,
        choice_create_replay(choices, sizeof(choices) / sizeof(choices[0]), &driver));
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_STATUS_OK,
                          maintenance_run_sample(flashdb_scan_target(), &config, driver, &outcome));
    choice_driver_destroy(driver);
    TEST_ASSERT_EQUAL_UINT64(CUT_OPERATION_INDEX, outcome.cut_operation_index);
    TEST_ASSERT_EQUAL_UINT64(INTERRUPTED_STEP, outcome.interrupted_operation);
    TEST_ASSERT_EQUAL_STRING(PARTIAL_VALUE_RULE, outcome.rule);
    TEST_ASSERT_EQUAL_STRING(PARTIAL_VALUE_DETAILS, outcome.details);
    maintenance_sample_outcome_destroy(&outcome);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_collection_cut_leaves_partial_value_at_operation_4904944);
    return UNITY_END();
}
