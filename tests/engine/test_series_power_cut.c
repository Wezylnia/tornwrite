#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <choice/choice.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <unity.h>

#include "flashkv/series.h"
#include "inexact_assertions.h"

/* The power-cut sweep of the time-series store. A workload appends 50 records of 3 bytes in five
 * groups, and each group opens the series again. The sweep counts the operations of the workload
 * once without a fault, and checks the recovery of that uncut run too. Then it cuts power at every
 * operation in four ways: a clean cut that leaves the operation unstarted, a clean cut that
 * completes it, a torn program, and a torn erase. After each cut the series is opened, read, opened
 * again and read again.
 *
 * The ring keeps the records of its newest sectors. A sector epoch counts the sectors that the
 * programs of the flash have moved to, so an append in the newest epoch lies in the active sector.
 * After the recovery, every acknowledged record of the newest SWEEP_RETAINED_SECTORS epochs must be
 * read back, in sequence order, together with at most the record that was in flight. Both reads
 * must agree.
 *
 * A slot is the largest record, 18 + 64 = 82 bytes at a program unit of 1 byte, so a sector of 512
 * bytes holds (512 - 16) / 82 = 6 slots.
 *
 * The uncut workload has 170 operations. Each of its five opens reads the six sector headers, three
 * in the repair and three in the scan, and each valid sector that an open finds reads its six
 * slots. The first open finds no valid sector, the second finds two, and the other three find three
 * each: 5 * 6 + (2 * 6 + 3 * 6 * 3) = 96 reads. The writes are 74. The 50 appends program one slot
 * each. The ten sector starts erase their sector and program its header, which is 20 writes. The
 * four opens after the first append each copy their last record, which is four programs. So there
 * are 64 programs and 10 erases. Each operation is cut cleanly twice, completed or not: 2 * 170 =
 * 340 cases. Each of the 74 programs and erases is torn with three seeds: 3 * 74 = 222 cases, which
 * makes 562. */

#define SWEEP_SECTOR_BYTES        512U
#define SWEEP_SECTOR_COUNT        3U
#define SWEEP_RETAINED_SECTORS    (SWEEP_SECTOR_COUNT - 1U)
#define SWEEP_DATA_BYTES          3U
#define SWEEP_DATA_MARK           0x5AU
#define SWEEP_GROUPS              5U
#define SWEEP_APPENDS_PER_GROUP   10U
#define SWEEP_MAX_ATTEMPTS        64U
#define SWEEP_MAX_RECORDS         128U
#define SWEEP_MAX_OPERATIONS      4096U
#define SWEEP_TIME_BASE_MS        UINT64_C(1000)
#define SWEEP_RECOVERY_SEED       UINT64_C(0x5EED00)
#define SWEEP_VIOLATION_BYTES     192U
#define SWEEP_WORKLOAD_OPERATIONS 170U
#define SWEEP_WORKLOAD_READS      96U
#define SWEEP_WORKLOAD_PROGRAMS   64U
#define SWEEP_WORKLOAD_ERASES     10U

/* The seeds of the random choices of a torn program or erase. */
static const uint64_t torn_seeds[] = {UINT64_C(0x11), UINT64_C(0x2B), UINT64_C(0x3C)};
#define TORN_SEED_COUNT (sizeof(torn_seeds) / sizeof(torn_seeds[0]))

enum sweep_model {
    SWEEP_CLEAN_NOT_STARTED,
    SWEEP_CLEAN_COMPLETED,
    SWEEP_TORN_PROGRAM,
    SWEEP_TORN_ERASE,
    SWEEP_MODEL_COUNT
};

/* The rule that a recovery breaks. SWEEP_RULE_NONE is the rule of a recovery that holds. */
enum sweep_rule {
    SWEEP_RULE_NONE,
    SWEEP_RULE_CUT_NOT_REACHED,
    SWEEP_RULE_FIRST_OPEN_FAILED,
    SWEEP_RULE_FIRST_READ_FAILED,
    SWEEP_RULE_SECOND_OPEN_FAILED,
    SWEEP_RULE_SECOND_READ_FAILED,
    SWEEP_RULE_OPENS_DIFFER,
    SWEEP_RULE_NO_RECORD,
    SWEEP_RULE_TIME_NOT_AN_APPEND,
    SWEEP_RULE_DATA_DIFFERS,
    SWEEP_RULE_ORDER,
    SWEEP_RULE_NOT_CONTIGUOUS,
    SWEEP_RULE_ACKNOWLEDGED_MISSING,
    SWEEP_RULE_LAST_RECORD,
    SWEEP_RULE_COUNT
};

static const char *const sweep_rule_names[SWEEP_RULE_COUNT] = {
    "none",
    "the power cut did not stop the workload",
    "the first open failed",
    "the first read failed",
    "the second open failed",
    "the second read failed",
    "the two opens read different records",
    "no record is read back",
    "a record time is not the time of an append",
    "a record has other data than its append wrote",
    "sequence numbers or times are out of order",
    "records are not contiguous",
    "an acknowledged record is missing",
    "the last record is neither the newest acknowledged record nor the one in flight",
};

/* The kind and the sector of each operation, indexed by the one-based index minus one, and the
 * number of operations. */
struct operation_log {
    enum fsim_trace_operation kinds[SWEEP_MAX_OPERATIONS];
    size_t sectors[SWEEP_MAX_OPERATIONS];
    uint64_t count;
};

/* The appends of a run. Attempt i has the timestamp SWEEP_TIME_BASE_MS + i. The run stops at its
 * first failed append, which may or may not have reached flash. For an acknowledged attempt,
 * operation_end is the count of operations after the append, and epoch is the sector epoch of the
 * record that it wrote. */
struct workload {
    size_t attempts;
    bool acknowledged[SWEEP_MAX_ATTEMPTS];
    uint64_t operation_end[SWEEP_MAX_ATTEMPTS];
    uint32_t epoch[SWEEP_MAX_ATTEMPTS];
    bool stopped;
    bool in_flight;
};

struct record_view {
    uint32_t sequence;
    uint64_t timestamp_ms;
    size_t data_length;
    uint8_t data[SWEEP_DATA_BYTES];
};

struct records {
    struct record_view items[SWEEP_MAX_RECORDS];
    size_t count;
};

struct sweep_result {
    size_t cases;
    size_t violations;
    size_t violations_by_rule[SWEEP_RULE_COUNT];
    size_t cases_per_model[SWEEP_MODEL_COUNT];
    size_t torn_program_unstable_recoveries;
    char first_violation[SWEEP_VIOLATION_BYTES];
};

static struct fsim_device *create_sweep_device(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = SWEEP_SECTOR_BYTES,
                                           .sector_count = SWEEP_SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &device));
    return device;
}

static enum fkv_status sweep_clock(void *context, uint64_t *time_ms_out)
{
    *time_ms_out = *(uint64_t *)context;
    return FKV_OK;
}

static void log_operation(void *context, uint64_t operation_index,
                          enum fsim_trace_operation operation, uint64_t address_bytes,
                          uint64_t length_bytes)
{
    struct operation_log *log = context;

    (void)length_bytes;
    if (operation_index >= 1U && operation_index <= SWEEP_MAX_OPERATIONS) {
        const size_t index = (size_t)(operation_index - 1U);

        log->kinds[index] = operation;
        log->sectors[index] = (size_t)(address_bytes / SWEEP_SECTOR_BYTES);
    }
    if (operation_index > log->count) {
        log->count = operation_index;
    }
}

/* Returns the sector epoch after the first operation_index operations: the number of times that a
 * program moved to another sector than the program before it. A new sector is always started by a
 * program of its header, so the epoch grows by one for each sector that the ring starts. */
static uint32_t sector_epoch_at(const struct operation_log *log, uint64_t operation_index)
{
    uint32_t epoch = 0U;
    bool has_sector = false;
    size_t current_sector = 0U;

    for (uint64_t operation = 1U; operation <= operation_index && operation <= log->count;
         ++operation) {
        const size_t index = (size_t)(operation - 1U);

        if (log->kinds[index] != FSIM_TRACE_OPERATION_PROGRAM) {
            continue;
        }
        if (has_sector && log->sectors[index] != current_sector) {
            epoch += 1U;
        }
        has_sector = true;
        current_sector = log->sectors[index];
    }
    return epoch;
}

/* Returns the number of operations of the log that have the given kind. */
static uint64_t count_operations(const struct operation_log *log, enum fsim_trace_operation kind)
{
    uint64_t count = 0U;

    for (uint64_t operation = 0U; operation < log->count; ++operation) {
        if (log->kinds[(size_t)operation] == kind) {
            count += 1U;
        }
    }
    return count;
}

/* The data of the record at a timestamp: its low two bytes, then a fixed mark. */
static void sweep_record_data(uint64_t timestamp_ms, uint8_t data[SWEEP_DATA_BYTES])
{
    data[0] = (uint8_t)(timestamp_ms & 0xFFU);
    data[1] = (uint8_t)((timestamp_ms >> 8U) & 0xFFU);
    data[2] = SWEEP_DATA_MARK;
}

static void run_append(struct fkv_series *series, uint64_t *now_ms, struct workload *load,
                       const struct operation_log *log)
{
    const size_t attempt = load->attempts;
    uint8_t data[SWEEP_DATA_BYTES];
    enum fkv_status status = FKV_OK;

    *now_ms = SWEEP_TIME_BASE_MS + (uint64_t)attempt;
    sweep_record_data(*now_ms, data);
    status = fkv_series_append(series, data, sizeof(data));
    load->attempts += 1U;
    if (status == FKV_OK) {
        load->acknowledged[attempt] = true;
        load->operation_end[attempt] = log->count;
    } else {
        load->stopped = true;
        load->in_flight = true;
    }
}

/* Runs the workload on device until it completes or an operation fails. The log holds the
 * operations of device, which the caller observes. */
static void run_workload(struct fsim_device *device, struct workload *load,
                         const struct operation_log *log)
{
    struct fkv_series series;
    struct fkv_flash_port port = {0};
    uint64_t now_ms = 0U;
    const struct fkv_time_port time = {&now_ms, sweep_clock};

    memset(load, 0, sizeof(*load));
    for (size_t group = 0U; group < SWEEP_GROUPS && !load->stopped; ++group) {
        TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &port));
        if (fkv_series_open(&series, &port, &time) != FKV_OK) {
            load->stopped = true;
            break;
        }
        for (size_t index = 0U; index < SWEEP_APPENDS_PER_GROUP && !load->stopped; ++index) {
            run_append(&series, &now_ms, load, log);
        }
    }
    for (size_t attempt = 0U; attempt < load->attempts; ++attempt) {
        if (load->acknowledged[attempt]) {
            load->epoch[attempt] = sector_epoch_at(log, load->operation_end[attempt]);
        }
    }
}

/* Reads every record after the start of the series, in sequence order. */
static enum fkv_status read_all_records(const struct fkv_series *series, struct records *out)
{
    struct fkv_series_cursor cursor = {0U, 0U, 0U, false};
    struct fkv_series_entry entry = {0U, 0U, 0U};
    uint8_t data[64] = {0U};

    out->count = 0U;
    for (;;) {
        const enum fkv_status status =
            fkv_series_read_next(series, &cursor, 0U, &entry, data, sizeof(data));
        if (status == FKV_NOT_FOUND) {
            return FKV_OK;
        }
        if (status != FKV_OK) {
            return status;
        }
        if (out->count == SWEEP_MAX_RECORDS) {
            return FKV_INVALID_ARGUMENT;
        }
        out->items[out->count].sequence = entry.sequence;
        out->items[out->count].timestamp_ms = entry.timestamp_ms;
        out->items[out->count].data_length = entry.data_length;
        memcpy(out->items[out->count].data, data, SWEEP_DATA_BYTES);
        out->count += 1U;
    }
}

static bool same_records(const struct records *first, const struct records *second)
{
    if (first->count != second->count) {
        return false;
    }
    for (size_t index = 0U; index < first->count; ++index) {
        const struct record_view *a = &first->items[index];
        const struct record_view *b = &second->items[index];

        if (a->sequence != b->sequence || a->timestamp_ms != b->timestamp_ms ||
            a->data_length != b->data_length || memcmp(a->data, b->data, SWEEP_DATA_BYTES) != 0) {
            return false;
        }
    }
    return true;
}

/* Returns the attempt of the oldest acknowledged append that the ring must still hold: the first
 * acknowledged attempt whose epoch is among the newest SWEEP_RETAINED_SECTORS epochs at the time of
 * retained_epoch. With none, the result is the number of attempts. */
static size_t oldest_required_attempt(const struct workload *load, uint32_t retained_epoch)
{
    const uint32_t oldest_epoch = retained_epoch >= SWEEP_RETAINED_SECTORS - 1U
                                      ? retained_epoch - (SWEEP_RETAINED_SECTORS - 1U)
                                      : 0U;

    for (size_t attempt = 0U; attempt < load->attempts; ++attempt) {
        if (load->acknowledged[attempt] && load->epoch[attempt] >= oldest_epoch) {
            return attempt;
        }
    }
    return load->attempts;
}

/* Returns the attempt of the newest acknowledged append, or the number of attempts when none is
 * acknowledged. */
static size_t last_acknowledged_attempt(const struct workload *load)
{
    size_t attempt = load->attempts;

    while (attempt > 0U) {
        attempt -= 1U;
        if (load->acknowledged[attempt]) {
            return attempt;
        }
    }
    return load->attempts;
}

/* Returns the rule that two neighbouring records break: sequence numbers and times must grow, and
 * the times must be those of consecutive appends. */
static enum sweep_rule check_record_pair(const struct record_view *previous,
                                         const struct record_view *record)
{
    if (record->sequence <= previous->sequence || record->timestamp_ms < previous->timestamp_ms) {
        return SWEEP_RULE_ORDER;
    }
    if (record->timestamp_ms != previous->timestamp_ms + 1U) {
        return SWEEP_RULE_NOT_CONTIGUOUS;
    }
    return SWEEP_RULE_NONE;
}

/* Returns the rule that a record breaks on its own: its time must be the time of an attempt, and
 * its data must be the data that the attempt wrote. */
static enum sweep_rule check_record_contents(const struct workload *load,
                                             const struct record_view *record)
{
    uint8_t expected[SWEEP_DATA_BYTES];

    if (record->timestamp_ms < SWEEP_TIME_BASE_MS ||
        record->timestamp_ms >= SWEEP_TIME_BASE_MS + (uint64_t)load->attempts) {
        return SWEEP_RULE_TIME_NOT_AN_APPEND;
    }
    sweep_record_data(record->timestamp_ms, expected);
    if (record->data_length != SWEEP_DATA_BYTES ||
        memcmp(record->data, expected, SWEEP_DATA_BYTES) != 0) {
        return SWEEP_RULE_DATA_DIFFERS;
    }
    return SWEEP_RULE_NONE;
}

/* Returns the rule that the records read break, with each record and each pair of neighbours
 * checked in turn. */
static enum sweep_rule check_record_sequence(const struct workload *load,
                                             const struct records *view)
{
    for (size_t index = 0U; index < view->count; ++index) {
        enum sweep_rule rule = check_record_contents(load, &view->items[index]);

        if (rule == SWEEP_RULE_NONE && index > 0U) {
            rule = check_record_pair(&view->items[index - 1U], &view->items[index]);
        }
        if (rule != SWEEP_RULE_NONE) {
            return rule;
        }
    }
    return SWEEP_RULE_NONE;
}

/* Returns the rule that the first and the last records break. The first record may be no newer than
 * the oldest acknowledged record that the ring must still hold. The last record must be the newest
 * acknowledged record, or the record in flight. */
static enum sweep_rule check_record_ends(const struct workload *load, const struct records *view,
                                         size_t last_acknowledged, uint32_t retained_epoch)
{
    const bool has_acknowledged = last_acknowledged < load->attempts;
    const uint64_t last_time = view->items[view->count - 1U].timestamp_ms;
    const bool is_last_acknowledged =
        has_acknowledged && last_time == SWEEP_TIME_BASE_MS + (uint64_t)last_acknowledged;
    const bool is_in_flight =
        load->in_flight && last_time == SWEEP_TIME_BASE_MS + (uint64_t)(load->attempts - 1U);

    if (view->items[0].timestamp_ms - SWEEP_TIME_BASE_MS >
        oldest_required_attempt(load, retained_epoch)) {
        return SWEEP_RULE_ACKNOWLEDGED_MISSING;
    }
    if (!is_last_acknowledged && !is_in_flight) {
        return SWEEP_RULE_LAST_RECORD;
    }
    return SWEEP_RULE_NONE;
}

/* Returns the rule that the records read after a recovery break, or SWEEP_RULE_NONE when they all
 * hold. retained_epoch is the sector epoch of the ring after the recovery. */
static enum sweep_rule check_records(const struct workload *load, const struct records *view,
                                     uint32_t retained_epoch)
{
    const size_t last_acknowledged = last_acknowledged_attempt(load);
    enum sweep_rule rule = SWEEP_RULE_NONE;

    if (view->count == 0U) {
        return last_acknowledged < load->attempts ? SWEEP_RULE_NO_RECORD : SWEEP_RULE_NONE;
    }
    rule = check_record_sequence(load, view);
    if (rule == SWEEP_RULE_NONE) {
        rule = check_record_ends(load, view, last_acknowledged, retained_epoch);
    }
    return rule;
}

/* Recovers the device after the workload: reopens it when power was cut, attaches a random source
 * for the unstable bits, opens and reads, opens and reads again, and checks both reads. Returns the
 * rule that the recovery breaks, or SWEEP_RULE_NONE. The recovery writes no torn operation, so
 * every draw of its random source is a read of an unstable bit; unstable_reads_out receives their
 * count. */
static enum sweep_rule recover_and_check(struct fsim_device *device, const struct workload *load,
                                         const struct operation_log *log, uint64_t recovery_seed,
                                         size_t *unstable_reads_out)
{
    struct fkv_series series;
    struct fkv_flash_port port = {0};
    uint64_t now_ms = 0U;
    const struct fkv_time_port time = {&now_ms, sweep_clock};
    struct records first;
    struct records second;
    struct choice_driver *choices = NULL;
    const uint32_t *draws = NULL;
    size_t draw_count = 0U;
    bool interrupted = false;
    enum sweep_rule violation = SWEEP_RULE_NONE;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(device, &interrupted));
    if (interrupted) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    }
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_random(recovery_seed, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &port));
    if (fkv_series_open(&series, &port, &time) != FKV_OK) {
        violation = SWEEP_RULE_FIRST_OPEN_FAILED;
    } else if (read_all_records(&series, &first) != FKV_OK) {
        violation = SWEEP_RULE_FIRST_READ_FAILED;
    } else if (fkv_series_open(&series, &port, &time) != FKV_OK) {
        violation = SWEEP_RULE_SECOND_OPEN_FAILED;
    } else if (read_all_records(&series, &second) != FKV_OK) {
        violation = SWEEP_RULE_SECOND_READ_FAILED;
    } else if (!same_records(&first, &second)) {
        violation = SWEEP_RULE_OPENS_DIFFER;
    } else {
        violation = check_records(load, &first, sector_epoch_at(log, log->count));
    }
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_get_recorded(choices, &draws, &draw_count));
    *unstable_reads_out = draw_count;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    choice_driver_destroy(choices);
    return violation;
}

/* Arms the fault of model at operation_index. The choice driver is created here and returned to
 * the caller, which keeps it until the operation has run. */
static void arm_fault(struct fsim_device *device, enum sweep_model model, uint64_t operation_index,
                      size_t sector, uint64_t seed, struct choice_driver **choices_out)
{
    uint32_t completed = (model == SWEEP_CLEAN_COMPLETED) ? 1U : 0U;

    if (model == SWEEP_CLEAN_NOT_STARTED || model == SWEEP_CLEAN_COMPLETED) {
        TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(&completed, 1U, choices_out));
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                              fsim_device_arm_clean_cut(device, operation_index, *choices_out));
    } else if (model == SWEEP_TORN_PROGRAM) {
        TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_random(seed, choices_out));
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                              fsim_device_arm_torn_program(device, operation_index, *choices_out));
    } else {
        TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_random(seed, choices_out));
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_erase(device, operation_index,
                                                                         sector, *choices_out));
    }
}

/* Counts a violation of rule. The first violation is kept with its model, operation and seed; the
 * operation of the uncut run is 0. */
static void record_violation(struct sweep_result *result, enum sweep_model model,
                             uint64_t operation_index, uint64_t seed, enum sweep_rule rule)
{
    result->violations += 1U;
    result->violations_by_rule[rule] += 1U;
    if (result->first_violation[0] == '\0') {
        (void)snprintf(result->first_violation, sizeof(result->first_violation),
                       "model %d, operation %llu, seed %llu: %s", (int)model,
                       (unsigned long long)operation_index, (unsigned long long)seed,
                       sweep_rule_names[rule]);
    }
}

/* Runs one case: the workload with the fault armed, then the recovery and its checks. */
static void run_sweep_case(enum sweep_model model, uint64_t operation_index, size_t sector,
                           uint64_t seed, struct sweep_result *result)
{
    static struct operation_log log;
    struct fsim_device *device = create_sweep_device();
    struct choice_driver *fault_choices = NULL;
    struct workload load;
    enum sweep_rule rule = SWEEP_RULE_NONE;
    size_t unstable_reads = 0U;

    memset(&log, 0, sizeof(log));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_operation_observer(device, log_operation, &log));
    arm_fault(device, model, operation_index, sector, seed, &fault_choices);
    run_workload(device, &load, &log);
    choice_driver_destroy(fault_choices);
    result->cases += 1U;
    result->cases_per_model[model] += 1U;
    if (!load.stopped) {
        rule = SWEEP_RULE_CUT_NOT_REACHED;
    } else {
        rule = recover_and_check(device, &load, &log, SWEEP_RECOVERY_SEED + operation_index,
                                 &unstable_reads);
    }
    if (model == SWEEP_TORN_PROGRAM && unstable_reads > 0U) {
        result->torn_program_unstable_recoveries += 1U;
    }
    if (rule != SWEEP_RULE_NONE) {
        record_violation(result, model, operation_index, seed, rule);
    }
    fsim_device_destroy(device);
}

/* Asserts the operation counts of the uncut workload, which the comment at the top of this file
 * derives from its appends, opens and sector starts. */
static void expect_workload_counts(const struct operation_log *log)
{
    TEST_ASSERT_EQUAL_UINT64(SWEEP_WORKLOAD_OPERATIONS, log->count);
    TEST_ASSERT_EQUAL_UINT64(SWEEP_WORKLOAD_READS,
                             count_operations(log, FSIM_TRACE_OPERATION_READ));
    TEST_ASSERT_EQUAL_UINT64(SWEEP_WORKLOAD_PROGRAMS,
                             count_operations(log, FSIM_TRACE_OPERATION_PROGRAM));
    TEST_ASSERT_EQUAL_UINT64(SWEEP_WORKLOAD_ERASES,
                             count_operations(log, FSIM_TRACE_OPERATION_ERASE));
}

/* Asserts the case counts of the sweep and that its unstable-read and torn-erase classes are
 * reached. Each operation has two clean cuts, and each program and erase has three torn cuts. */
static void expect_case_counts(const struct sweep_result *result)
{
    TEST_ASSERT_EQUAL_size_t(562U, result->cases);
    TEST_ASSERT_EQUAL_size_t(SWEEP_WORKLOAD_OPERATIONS,
                             result->cases_per_model[SWEEP_CLEAN_NOT_STARTED]);
    TEST_ASSERT_EQUAL_size_t(SWEEP_WORKLOAD_OPERATIONS,
                             result->cases_per_model[SWEEP_CLEAN_COMPLETED]);
    TEST_ASSERT_EQUAL_size_t(192U, result->cases_per_model[SWEEP_TORN_PROGRAM]);
    TEST_ASSERT_EQUAL_size_t(30U, result->cases_per_model[SWEEP_TORN_ERASE]);
    ASSERT_CLASS_REACHED(result->torn_program_unstable_recoveries);
    ASSERT_CLASS_REACHED(result->cases_per_model[SWEEP_TORN_ERASE]);
}

static void test_series_sweep_recovers_every_acknowledged_record_after_a_power_cut(void)
{
    static struct operation_log operations;
    struct sweep_result result = {0U, 0U, {0U}, {0U}, 0U, ""};
    struct workload baseline;
    struct fsim_device *device = create_sweep_device();
    struct fsim_stats stats = {0U, 0U};
    uint64_t workload_operations = 0U;
    enum sweep_rule baseline_rule = SWEEP_RULE_NONE;
    size_t baseline_unstable_reads = 0U;

    memset(&operations, 0, sizeof(operations));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_operation_observer(device, log_operation, &operations));
    run_workload(device, &baseline, &operations);
    TEST_ASSERT_FALSE(baseline.stopped);
    TEST_ASSERT_EQUAL_size_t(SWEEP_GROUPS * SWEEP_APPENDS_PER_GROUP, baseline.attempts);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_UINT64(stats.operation_count, operations.count);
    workload_operations = operations.count;
    expect_workload_counts(&operations);
    baseline_rule = recover_and_check(device, &baseline, &operations, SWEEP_RECOVERY_SEED,
                                      &baseline_unstable_reads);
    TEST_ASSERT_EQUAL_INT_MESSAGE(SWEEP_RULE_NONE, baseline_rule, sweep_rule_names[baseline_rule]);
    fsim_device_destroy(device);

    for (uint64_t operation = 1U; operation <= workload_operations; ++operation) {
        const size_t index = (size_t)(operation - 1U);

        run_sweep_case(SWEEP_CLEAN_NOT_STARTED, operation, 0U, 0U, &result);
        run_sweep_case(SWEEP_CLEAN_COMPLETED, operation, 0U, 0U, &result);
        if (operations.kinds[index] == FSIM_TRACE_OPERATION_PROGRAM) {
            for (size_t seed_index = 0U; seed_index < TORN_SEED_COUNT; ++seed_index) {
                run_sweep_case(SWEEP_TORN_PROGRAM, operation, 0U, torn_seeds[seed_index], &result);
            }
        } else if (operations.kinds[index] == FSIM_TRACE_OPERATION_ERASE) {
            for (size_t seed_index = 0U; seed_index < TORN_SEED_COUNT; ++seed_index) {
                run_sweep_case(SWEEP_TORN_ERASE, operation, operations.sectors[index],
                               torn_seeds[seed_index], &result);
            }
        }
    }
    expect_case_counts(&result);
    (void)printf("power-cut sweep: %llu operations, %zu cases, %zu violations\n",
                 (unsigned long long)workload_operations, result.cases, result.violations);
    for (size_t rule = 1U; rule < SWEEP_RULE_COUNT; ++rule) {
        if (result.violations_by_rule[rule] > 0U) {
            (void)printf("  %zu: %s\n", result.violations_by_rule[rule], sweep_rule_names[rule]);
        }
    }
    TEST_ASSERT_EQUAL_MESSAGE(0U, result.violations, result.first_violation);
}

void setUp(void)
{
}

void tearDown(void)
{
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_series_sweep_recovers_every_acknowledged_record_after_a_power_cut);
    return UNITY_END();
}
