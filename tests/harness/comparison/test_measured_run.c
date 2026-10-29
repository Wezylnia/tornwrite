/* The measured run of the comparison, on the flashkv adapter. One step per workload operation and
 * one restart step per restart interval; the work of the steps adds up to the run totals; the
 * wear equals the erases of the steps. The kinds of the steps come from wl_generate, which is the
 * generator of the workload module. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <comparison/comparison.h>
#include <flashkv_kv/scan_target.h>
#include <flashsim/board.h>
#include <session.h>
#include <workload/workload.h>

#include "inexact_assertions.h"
#include "unity.h"

/* The first seed of the standard workload and the shape of the comparison workload. */
#define TEST_SEED             UINT64_C(0x4D2A7C91)
#define TEST_KEY_COUNT        24U
#define TEST_SECTOR_BYTES     4096U
#define TEST_SECTOR_COUNT     16U
#define TEST_OPERATION_COUNT  60U
#define TEST_RESTART_INTERVAL 50U

static struct comparison_config config;
static struct comparison_library library;
static struct comparison_run run;

void setUp(void)
{
    const struct fsim_board *board = fsim_board_find("esp32-spi-nor");

    memset(&config, 0, sizeof(config));
    memset(&run, 0, sizeof(run));
    config.geometry = (struct fsim_geometry){.sector_size_bytes = TEST_SECTOR_BYTES,
                                             .sector_count = TEST_SECTOR_COUNT,
                                             .read_unit_bytes = 1U,
                                             .program_unit_bytes = 1U};
    config.profile = fsim_profile_generic_nor;
    config.profile.program_page_bytes = 0U;
    config.profile.endurance_erases = board->profile.endurance_erases;
    config.timing = board->timing;
    config.workload_seed = TEST_SEED;
    config.key_count = TEST_KEY_COUNT;
    config.operation_count = TEST_OPERATION_COUNT;
    config.restart_interval = TEST_RESTART_INTERVAL;
    library.target = flashkv_scan_target();
    library.key_limit = 32U;
}

void tearDown(void)
{
    comparison_run_destroy(&run);
}

static void measure_sixty_operations(void)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_measure_run(&config, &library, &run));
}

static enum comparison_step_kind expected_step_kind(enum wl_operation_kind kind)
{
    switch (kind) {
    case WL_OPERATION_GET:
        return COMPARISON_STEP_GET;
    case WL_OPERATION_DELETE:
        return COMPARISON_STEP_DELETE;
    case WL_OPERATION_PUT:
    default:
        return COMPARISON_STEP_PUT;
    }
}

void test_sixty_operations_with_interval_fifty_give_sixty_one_steps_and_one_restart(void)
{
    measure_sixty_operations();
    TEST_ASSERT_EQUAL_UINT64(61U, run.step_count);
    TEST_ASSERT_EQUAL_UINT64(1U, run.restart_count);
}

void test_restart_follows_operation_forty_nine_and_precedes_operation_fifty(void)
{
    measure_sixty_operations();
    TEST_ASSERT_EQUAL(COMPARISON_STEP_RESTART, run.steps[50].kind);
    TEST_ASSERT_EQUAL_UINT64(49U, run.steps[50].operation_index);
    TEST_ASSERT_EQUAL_UINT64(50U, run.steps[51].operation_index);
}

void test_step_kinds_follow_the_generated_operations(void)
{
    struct wl_operation operations[TEST_OPERATION_COUNT];
    size_t operation_steps = 0U;

    TEST_ASSERT_EQUAL(WL_STATUS_OK,
                      wl_generate(TEST_SEED, TEST_KEY_COUNT, operations, TEST_OPERATION_COUNT));
    measure_sixty_operations();
    for (size_t step = 0U; step < run.step_count; ++step) {
        if (run.steps[step].kind == COMPARISON_STEP_RESTART) {
            continue;
        }
        TEST_ASSERT_EQUAL_UINT64(operation_steps, run.steps[step].operation_index);
        TEST_ASSERT_EQUAL(expected_step_kind(operations[operation_steps].kind),
                          run.steps[step].kind);
        ++operation_steps;
    }
    TEST_ASSERT_EQUAL_UINT64(TEST_OPERATION_COUNT, operation_steps);
}

/* The flashkv holds the 24 keys, so every put is acknowledged. A get answers OK exactly for a key
 * that an earlier put wrote and no later delete removed, which a model of the stream in this test
 * gives; a delete answers OK for the same keys and NOT_FOUND for the others. */
void test_gets_and_deletes_answer_by_the_keys_that_the_stream_wrote(void)
{
    struct wl_operation operations[TEST_OPERATION_COUNT];
    bool present[TEST_KEY_COUNT] = {false};
    uint64_t found = 0U;
    uint64_t absent = 0U;

    TEST_ASSERT_EQUAL(WL_STATUS_OK,
                      wl_generate(TEST_SEED, TEST_KEY_COUNT, operations, TEST_OPERATION_COUNT));
    measure_sixty_operations();
    for (size_t step = 0U; step < run.step_count; ++step) {
        const struct comparison_step *current = &run.steps[step];
        const struct wl_operation *operation = &operations[current->operation_index];
        const enum kv_status expected =
            present[operation->key_id] ? KV_STATUS_OK : KV_STATUS_NOT_FOUND;

        if (current->kind == COMPARISON_STEP_RESTART) {
            continue;
        }
        if (current->kind == COMPARISON_STEP_PUT) {
            TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, current->status);
            present[operation->key_id] = true;
            continue;
        }
        TEST_ASSERT_EQUAL_INT(expected, current->status);
        found += expected == KV_STATUS_OK ? 1U : 0U;
        absent += expected == KV_STATUS_NOT_FOUND ? 1U : 0U;
        if (current->kind == COMPARISON_STEP_DELETE) {
            present[operation->key_id] = false;
        }
    }
    ASSERT_CLASS_REACHED(found);
    ASSERT_CLASS_REACHED(absent);
}

/* The workload accepts OK for every kind, NOT_FOUND for a get and a delete, and NO_SPACE for a put;
 * every other status, and the refusal of another kind, is unexpected. */
void test_the_workload_accepts_ok_and_the_refusal_of_each_kind(void)
{
    static const struct {
        enum wl_operation_kind kind;
        enum kv_status status;
        bool expected;
    } cases[] = {
        {WL_OPERATION_GET, KV_STATUS_OK, true},
        {WL_OPERATION_GET, KV_STATUS_NOT_FOUND, true},
        {WL_OPERATION_GET, KV_STATUS_NO_SPACE, false},
        {WL_OPERATION_GET, KV_STATUS_IO_ERROR, false},
        {WL_OPERATION_PUT, KV_STATUS_OK, true},
        {WL_OPERATION_PUT, KV_STATUS_NO_SPACE, true},
        {WL_OPERATION_PUT, KV_STATUS_NOT_FOUND, false},
        {WL_OPERATION_PUT, KV_STATUS_IO_ERROR, false},
        {WL_OPERATION_DELETE, KV_STATUS_OK, true},
        {WL_OPERATION_DELETE, KV_STATUS_NOT_FOUND, true},
        {WL_OPERATION_DELETE, KV_STATUS_NO_SPACE, false},
        {WL_OPERATION_DELETE, KV_STATUS_IO_ERROR, false},
    };

    for (size_t index = 0U; index < sizeof(cases) / sizeof(cases[0]); ++index) {
        TEST_ASSERT_EQUAL_INT(
            (int)cases[index].expected,
            (int)comparison_status_expected(cases[index].kind, cases[index].status));
    }
}

void test_steps_start_where_the_previous_step_ended(void)
{
    uint64_t expected_first = 0U;

    measure_sixty_operations();
    for (size_t step = 0U; step < run.step_count; ++step) {
        TEST_ASSERT_EQUAL_UINT64(expected_first, run.steps[step].first_operation);
        expected_first += run.steps[step].work.operation_count;
    }
    TEST_ASSERT_EQUAL_UINT64(run.total.operation_count, expected_first);
}

void test_step_work_adds_up_to_the_run_totals(void)
{
    struct comparison_work sum = {0};

    measure_sixty_operations();
    for (size_t step = 0U; step < run.step_count; ++step) {
        sum.flash.erase_count += run.steps[step].work.flash.erase_count;
        sum.flash.program_count += run.steps[step].work.flash.program_count;
        sum.flash.program_bytes += run.steps[step].work.flash.program_bytes;
        sum.flash.read_count += run.steps[step].work.flash.read_count;
        sum.flash.read_bytes += run.steps[step].work.flash.read_bytes;
        sum.operation_count += run.steps[step].work.operation_count;
        sum.simulated_time_ns += run.steps[step].work.simulated_time_ns;
    }
    TEST_ASSERT_EQUAL_UINT64(run.total.flash.erase_count, sum.flash.erase_count);
    TEST_ASSERT_EQUAL_UINT64(run.total.flash.program_count, sum.flash.program_count);
    TEST_ASSERT_EQUAL_UINT64(run.total.flash.program_bytes, sum.flash.program_bytes);
    TEST_ASSERT_EQUAL_UINT64(run.total.flash.read_count, sum.flash.read_count);
    TEST_ASSERT_EQUAL_UINT64(run.total.flash.read_bytes, sum.flash.read_bytes);
    TEST_ASSERT_EQUAL_UINT64(run.total.operation_count, sum.operation_count);
    TEST_ASSERT_EQUAL_UINT64(run.total.simulated_time_ns, sum.simulated_time_ns);
}

void test_wear_total_equals_the_erases_of_the_steps(void)
{
    uint64_t erases = 0U;

    measure_sixty_operations();
    for (size_t step = 0U; step < run.step_count; ++step) {
        erases += run.steps[step].work.flash.erase_count;
    }
    TEST_ASSERT_EQUAL_UINT64(erases, run.wear.total_erase_count);
    TEST_ASSERT_EQUAL_UINT64(TEST_SECTOR_COUNT, run.wear.sector_count);
    TEST_ASSERT_EQUAL_UINT64(100000U, run.wear.endurance_erases);
}

void test_payload_is_key_and_value_bytes_of_each_put_that_succeeded(void)
{
    uint64_t successful_puts = 0U;
    uint64_t refused_puts = 0U;

    measure_sixty_operations();
    for (size_t step = 0U; step < run.step_count; ++step) {
        if (run.steps[step].kind != COMPARISON_STEP_PUT) {
            continue;
        }
        successful_puts += run.steps[step].status == KV_STATUS_OK ? 1U : 0U;
        refused_puts += run.steps[step].status == KV_STATUS_NO_SPACE ? 1U : 0U;
    }
    TEST_ASSERT_EQUAL_UINT64(successful_puts * (WL_KEY_BYTES + WL_VALUE_BYTES), run.payload_bytes);
    TEST_ASSERT_EQUAL_UINT64(refused_puts, run.refused_put_count);
}

void test_latency_of_each_kind_counts_the_steps_of_that_kind(void)
{
    uint64_t counts[COMPARISON_STEP_KIND_COUNT] = {0};

    measure_sixty_operations();
    for (size_t step = 0U; step < run.step_count; ++step) {
        ++counts[run.steps[step].kind];
    }
    for (size_t kind = 0U; kind < COMPARISON_STEP_KIND_COUNT; ++kind) {
        TEST_ASSERT_EQUAL_UINT64(counts[kind], run.latency[kind].count);
    }
}

void test_largest_put_work_is_the_field_maximum_over_the_puts(void)
{
    struct comparison_flash_work largest = {0};

    measure_sixty_operations();
    for (size_t step = 0U; step < run.step_count; ++step) {
        const struct comparison_flash_work *work = &run.steps[step].work.flash;

        if (run.steps[step].kind != COMPARISON_STEP_PUT) {
            continue;
        }
        if (work->erase_count > largest.erase_count) {
            largest.erase_count = work->erase_count;
        }
        if (work->program_bytes > largest.program_bytes) {
            largest.program_bytes = work->program_bytes;
        }
        if (work->read_bytes > largest.read_bytes) {
            largest.read_bytes = work->read_bytes;
        }
    }
    TEST_ASSERT_EQUAL_UINT64(largest.erase_count, run.largest_put_work.erase_count);
    TEST_ASSERT_EQUAL_UINT64(largest.program_bytes, run.largest_put_work.program_bytes);
    TEST_ASSERT_EQUAL_UINT64(largest.read_bytes, run.largest_put_work.read_bytes);
}

void test_repeated_run_gives_identical_steps_and_totals(void)
{
    struct comparison_run second;

    measure_sixty_operations();
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_measure_run(&config, &library, &second));
    TEST_ASSERT_EQUAL_UINT64(run.step_count, second.step_count);
    TEST_ASSERT_EQUAL_MEMORY(run.steps, second.steps, run.step_count * sizeof(*run.steps));
    TEST_ASSERT_EQUAL_MEMORY(&run.total, &second.total, sizeof(run.total));
    comparison_run_destroy(&second);
}

void test_restart_is_due_after_each_full_interval_but_not_after_the_last_operation(void)
{
    struct comparison_config restart_config = config;

    restart_config.operation_count = 100U;
    TEST_ASSERT_FALSE(comparison_restart_due(&restart_config, 48U));
    TEST_ASSERT_TRUE(comparison_restart_due(&restart_config, 49U));
    TEST_ASSERT_FALSE(comparison_restart_due(&restart_config, 50U));
    TEST_ASSERT_FALSE(comparison_restart_due(&restart_config, 99U));
    restart_config.restart_interval = 0U;
    TEST_ASSERT_FALSE(comparison_restart_due(&restart_config, 49U));
}

/* With an endurance of 1 erase, formatting leaves every sector worn, so each erase that the first
 * put makes draws the end-of-life choice, and a failed erase draws the state of every bit of the
 * sector as well. The flashkv tries sectors 0 to 5 in turn and every erase fails: `run_endurance
 * flashkv 0x4D2A7C91 overwrite 1 1`, whose first operation is this put, reports 6 failed flash
 * operations and the erase counts 2 for sectors 0 to 5. The session's driver keeps none of these
 * draws: a recorded driver holds one entry for each of them, which grows with the run without
 * bound. */
void test_the_session_driver_keeps_no_record_of_its_end_of_life_draws(void)
{
    struct comparison_session session = {0};
    const struct wl_operation put = {.kind = WL_OPERATION_PUT, .key_id = 0U, .generation = 1U};
    enum kv_status status = KV_STATUS_OK;
    const uint32_t *values = NULL;
    size_t value_count = 9U;
    uint64_t erases_after_format = 0U;

    config.profile.endurance_erases = 1U;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_session_create(&config, &library, &session));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_session_format(&session));
    erases_after_format = session.counter.flash.erase_count;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_session_apply(&session, &put, &status));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, status);
    TEST_ASSERT_EQUAL_UINT64(6U, session.counter.flash.erase_count - erases_after_format);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(session.choices, &values, &value_count));
    TEST_ASSERT_EQUAL_UINT(0U, value_count);
    comparison_session_destroy(&session);
}

void test_null_or_empty_configuration_is_rejected(void)
{
    struct comparison_config empty = config;

    empty.operation_count = 0U;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_run(NULL, &library, &run));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_run(&config, NULL, &run));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_run(&config, &library, NULL));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_measure_run(&empty, &library, &run));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sixty_operations_with_interval_fifty_give_sixty_one_steps_and_one_restart);
    RUN_TEST(test_restart_follows_operation_forty_nine_and_precedes_operation_fifty);
    RUN_TEST(test_step_kinds_follow_the_generated_operations);
    RUN_TEST(test_gets_and_deletes_answer_by_the_keys_that_the_stream_wrote);
    RUN_TEST(test_the_workload_accepts_ok_and_the_refusal_of_each_kind);
    RUN_TEST(test_steps_start_where_the_previous_step_ended);
    RUN_TEST(test_step_work_adds_up_to_the_run_totals);
    RUN_TEST(test_wear_total_equals_the_erases_of_the_steps);
    RUN_TEST(test_payload_is_key_and_value_bytes_of_each_put_that_succeeded);
    RUN_TEST(test_latency_of_each_kind_counts_the_steps_of_that_kind);
    RUN_TEST(test_largest_put_work_is_the_field_maximum_over_the_puts);
    RUN_TEST(test_repeated_run_gives_identical_steps_and_totals);
    RUN_TEST(test_restart_is_due_after_each_full_interval_but_not_after_the_last_operation);
    RUN_TEST(test_the_session_driver_keeps_no_record_of_its_end_of_life_draws);
    RUN_TEST(test_null_or_empty_configuration_is_rejected);
    return UNITY_END();
}
