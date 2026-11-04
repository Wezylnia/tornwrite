#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashkv_kv/scan_target.h>
#include <maintenance/maintenance.h>
#include <maintenance/sample.h>
#include <unity.h>

/* The flashkv sample of the 48-key maintenance set,
 * seed 0x4D2A7C91 (1294630033), on the 16x4096-prog1 flash, 300 operations, the weights 6, 6, 3, 2,
 * 2, 3, 4, 3, 1. Its recorded choices 13332 and 1 cut before flash operation 13333, a clean cut,
 * which the sample names as workload operation 280.
 *
 * Before the cut the workload's live keys reach 32, the key limit of flashkv (FKV_MAX_KEYS), at its
 * put of step 277. No put of the uncut run is refused, because the workload never tries a 33rd key.
 * The recovered store holds the 32 keys, and the write probe's new key is refused with NO_SPACE.
 * The refusal is the store's own key limit, so the probe must not report RECOVERY_NOT_WRITABLE. */

static const struct maintenance_config config = {
    .geometry = {.sector_size_bytes = 4096U,
                 .sector_count = 16U,
                 .read_unit_bytes = 1U,
                 .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x4D2A7C91),
    .key_count = 48U,
    .operation_count = 300U,
    .mix = {.weights = {[WL_OPERATION_GET] = 6U,
                        [WL_OPERATION_PUT] = 6U,
                        [WL_OPERATION_DELETE] = 3U,
                        [WL_OPERATION_RESTART] = 2U,
                        [WL_OPERATION_COLLECT] = 2U,
                        [WL_OPERATION_SNAPSHOT_CHECK] = 3U,
                        [WL_OPERATION_TRANSACTION_BEGIN] = 4U,
                        [WL_OPERATION_TRANSACTION_COMMIT] = 3U,
                        [WL_OPERATION_TRANSACTION_ABORT] = 1U}}};

static const uint32_t recorded_choices[] = {13332U, 1U};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Replays the recorded sample and checks that the probe's refusal by the key limit is no violation.
 */
static void test_a_probe_refused_by_the_key_limit_of_a_full_store_is_not_a_violation(void)
{
    struct choice_driver *choices = NULL;
    struct maintenance_sample_outcome outcome;

    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_prefix(recorded_choices, 2U, &choices));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run_sample(flashkv_scan_target(), &config, choices, &outcome));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_UINT64(13333U, outcome.cut_operation_index);
    TEST_ASSERT_EQUAL_UINT64(280U, outcome.interrupted_operation);
    TEST_ASSERT_NULL(outcome.rule);
    maintenance_sample_outcome_destroy(&outcome);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_probe_refused_by_the_key_limit_of_a_full_store_is_not_a_violation);
    return UNITY_END();
}
