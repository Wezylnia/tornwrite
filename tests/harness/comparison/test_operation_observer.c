/* The observer of a comparison library, on the flashkv adapter. Each measure passes every flash
 * operation of the devices that it creates, after counting it, to the library's observer; the
 * operations of a device start at index 1 and follow each other, every one ends with the OK
 * status, because the measures' cuts stop an operation before it starts, and the observer leaves
 * the measures' outcomes unchanged. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <comparison/comparison.h>
#include <flashkv_kv/scan_target.h>
#include <flashsim/board.h>
#include <flashsim/trace.h>
#include <scan/scan.h>

#include "unity.h"

/* The first seed of the standard workload and the shape of the comparison workload. */
#define TEST_SEED             UINT64_C(0x4D2A7C91)
#define TEST_KEY_COUNT        24U
#define TEST_SECTOR_BYTES     4096U
#define TEST_SECTOR_COUNT     16U
#define TEST_OPERATION_COUNT  60U
#define TEST_RESTART_INTERVAL 50U
/* The operations of the last observed device that the log keeps. */
#define TEST_LOG_CAPACITY 65536U

/* One flash operation of the last observed device. */
struct logged_operation {
    enum fsim_trace_operation operation;
    uint64_t length_bytes;
};

/* What the observer saw: the devices, each starting at operation index 1, the operations whose
 * index does not follow the one before or whose status is not OK, and the operations of the last
 * device. */
struct operation_log {
    uint32_t device_count;
    uint32_t out_of_order_count;
    uint32_t failed_count;
    uint64_t operation_count;
    struct logged_operation operations[TEST_LOG_CAPACITY];
};

static struct comparison_config config;
static struct comparison_library library;
static struct comparison_library observed_library;
static struct comparison_run run;
static struct operation_log operation_log;

static void log_operation(void *context, uint64_t operation_index,
                          enum fsim_trace_operation operation, uint64_t address_bytes,
                          uint64_t length_bytes, enum fsim_status status)
{
    struct operation_log *log = context;

    (void)address_bytes;
    if (operation_index == 1U) {
        ++log->device_count;
        log->operation_count = 0U;
    }
    if (operation_index != log->operation_count + 1U) {
        ++log->out_of_order_count;
    }
    if (status != FSIM_STATUS_OK) {
        ++log->failed_count;
    }
    if (log->operation_count < TEST_LOG_CAPACITY) {
        log->operations[log->operation_count] =
            (struct logged_operation){.operation = operation, .length_bytes = length_bytes};
    }
    log->operation_count = operation_index;
}

void setUp(void)
{
    const struct fsim_board *board = fsim_board_find("esp32-spi-nor");

    memset(&config, 0, sizeof(config));
    memset(&run, 0, sizeof(run));
    memset(&operation_log, 0, sizeof(operation_log));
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
    library = (struct comparison_library){.target = flashkv_scan_target(), .key_limit = 32U};
    observed_library = library;
    observed_library.observer = log_operation;
    observed_library.observer_context = &operation_log;
}

void tearDown(void)
{
    comparison_run_destroy(&run);
}

/* Returns the flash work of the logged operations from `first` to the one before `end`. */
static struct comparison_flash_work logged_work(uint64_t first, uint64_t end)
{
    struct comparison_flash_work work = {0};

    if (end > TEST_LOG_CAPACITY) {
        TEST_FAIL_MESSAGE("the log holds too few operations");
    }
    for (uint64_t index = first; index < end; ++index) {
        const struct logged_operation *logged = &operation_log.operations[index];

        if (logged->operation == FSIM_TRACE_OPERATION_READ) {
            ++work.read_count;
            work.read_bytes += logged->length_bytes;
        } else if (logged->operation == FSIM_TRACE_OPERATION_PROGRAM) {
            ++work.program_count;
            work.program_bytes += logged->length_bytes;
        } else {
            ++work.erase_count;
        }
    }
    return work;
}

static void expect_same_flash_work(const struct comparison_flash_work *expected,
                                   const struct comparison_flash_work *actual)
{
    TEST_ASSERT_EQUAL_UINT64(expected->erase_count, actual->erase_count);
    TEST_ASSERT_EQUAL_UINT64(expected->program_count, actual->program_count);
    TEST_ASSERT_EQUAL_UINT64(expected->program_bytes, actual->program_bytes);
    TEST_ASSERT_EQUAL_UINT64(expected->read_count, actual->read_count);
    TEST_ASSERT_EQUAL_UINT64(expected->read_bytes, actual->read_bytes);
}

void test_observer_sees_each_operation_of_the_measured_run(void)
{
    struct comparison_flash_work observed = {0};

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_run(&config, &observed_library, &run));
    TEST_ASSERT_EQUAL_UINT32(1U, operation_log.device_count);
    TEST_ASSERT_EQUAL_UINT32(0U, operation_log.out_of_order_count);
    TEST_ASSERT_EQUAL_UINT32(0U, operation_log.failed_count);
    /* The run's totals are counted from the end of formatting; the device's formatting comes before
     * them. */
    observed = logged_work(operation_log.operation_count - run.total.operation_count,
                           operation_log.operation_count);
    expect_same_flash_work(&run.total.flash, &observed);
}

void test_observer_sees_the_interrupted_and_the_final_recoveries_on_the_second_replay(void)
{
    struct comparison_recovery_progress progress;
    struct comparison_flash_work observed = {0};

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_measure_run(&config, &library, &run));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_recovery_progress(&config, &observed_library, &run, 1U, 4U,
                                                           2U, &progress));
    /* The reference replay and the replay of the interrupted recoveries. */
    TEST_ASSERT_EQUAL_UINT32(2U, operation_log.device_count);
    TEST_ASSERT_EQUAL_UINT32(0U, operation_log.out_of_order_count);
    TEST_ASSERT_EQUAL_UINT32(0U, operation_log.failed_count);
    const uint64_t final_first =
        operation_log.operation_count - progress.final_work.operation_count;
    const uint64_t interrupted_first = final_first - progress.interrupted_work.operation_count;
    TEST_ASSERT_EQUAL_UINT64(4U * progress.budget_operation_count,
                             progress.interrupted_work.operation_count);
    observed = logged_work(final_first, operation_log.operation_count);
    expect_same_flash_work(&progress.final_work.flash, &observed);
    observed = logged_work(interrupted_first, final_first);
    expect_same_flash_work(&progress.interrupted_work.flash, &observed);
}

void test_observer_sees_the_device_of_the_capacity_measure(void)
{
    struct comparison_capacity capacity;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_capacity(&config, &observed_library, &capacity));
    TEST_ASSERT_EQUAL_UINT32(1U, operation_log.device_count);
    TEST_ASSERT_EQUAL_UINT32(0U, operation_log.out_of_order_count);
    TEST_ASSERT_EQUAL_UINT32(0U, operation_log.failed_count);
}

void test_observer_leaves_the_progress_outcome_unchanged(void)
{
    struct comparison_recovery_progress plain;
    struct comparison_recovery_progress observed;

    memset(&plain, 0, sizeof(plain));
    memset(&observed, 0, sizeof(observed));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_measure_run(&config, &library, &run));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_measure_recovery_progress(
                                                &config, &library, &run, 1U, 4U, 2U, &plain));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_measure_recovery_progress(&config, &observed_library, &run, 1U, 4U,
                                                           2U, &observed));
    TEST_ASSERT_EQUAL_MEMORY(&plain, &observed, sizeof(plain));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_observer_sees_each_operation_of_the_measured_run);
    RUN_TEST(test_observer_sees_the_interrupted_and_the_final_recoveries_on_the_second_replay);
    RUN_TEST(test_observer_sees_the_device_of_the_capacity_measure);
    RUN_TEST(test_observer_leaves_the_progress_outcome_unchanged);
    return UNITY_END();
}
