#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <choice/choice.h>
#include <flashkv_kv/scan_target.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <littlefs_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/replay.h>
#include <scan/sample.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <zephyr_nvs_kv/scan_target.h>
#include <zms_kv/scan_target.h>

#include "scan_internal.h"
#include "stream_checks.h"

/* Statuses that no test returns: NO_MEMORY, which comes only from an allocation that the tests
 * reach through no hook. A preload whose plan is not reached is not tested: no geometry of the
 * repository's tests is known to make an update without an erase within the cap, so that branch
 * is measured in the comparison runs instead. */

/* LittleFS in 8 sectors of 256 bytes with 16-byte read and program units. Its update erases a
 * sector, so the preload of this geometry needs no filler put. */
static const struct scan_config littlefs_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
};

/* The geometry 16x4096-prog1 with the plain preload and the seed of the campaigns. For each store
 * the plan search of scan_plan_preload finds the smallest count of filler puts whose uninterrupted
 * update erases a sector; these counts are the table of docs/scan-campaign.md. */
static const struct scan_config preloaded_16x4096_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .preload_before_update = true,
};

/* The flash operations that the observer of a device has received: their number, the index of the
 * last one, how many arrived out of sequence, and how many of each kind. A non-zero `limit_index`
 * leaves the operations after it uncounted. */
struct operation_tally {
    uint64_t count;
    uint64_t last_index;
    uint64_t out_of_sequence_count;
    uint64_t erase_count;
    uint64_t program_count;
    uint64_t read_count;
    uint64_t limit_index;
};

/* Counts one operation into the tally that `context` points to. */
static void tally_operation(void *context, uint64_t operation_index,
                            enum fsim_trace_operation operation, uint64_t address_bytes,
                            uint64_t length_bytes)
{
    struct operation_tally *tally = context;
    (void)address_bytes;
    (void)length_bytes;
    if (tally->limit_index != 0U && operation_index > tally->limit_index) {
        return;
    }
    if (operation_index != tally->last_index + 1U) {
        ++tally->out_of_sequence_count;
    }
    tally->last_index = operation_index;
    ++tally->count;
    if (operation == FSIM_TRACE_OPERATION_ERASE) {
        ++tally->erase_count;
    } else if (operation == FSIM_TRACE_OPERATION_PROGRAM) {
        ++tally->program_count;
    } else {
        ++tally->read_count;
    }
}

/* The watch form of tally_operation: a deferred run also passes the device and the instance. */
static void tally_watched_operation(void *context, const struct fsim_device *device,
                                    uint64_t operation_index, enum fsim_trace_operation operation,
                                    uint64_t address_bytes, uint64_t length_bytes,
                                    uint32_t instance)
{
    (void)device;
    (void)instance;
    tally_operation(context, operation_index, operation, address_bytes, length_bytes);
}

/* The tally that the observer of the ZMS instance of the test below counts into. */
static struct operation_tally observed_operations;

/* Accepts the continuation of a deferred run at its checkpoint. */
static bool accept_checkpoint(void *context, uint64_t flash_digest, uint64_t first_values_digest,
                              const uint8_t *value, size_t value_length, bool present)
{
    (void)context;
    (void)flash_digest;
    (void)first_values_digest;
    (void)value;
    (void)value_length;
    (void)present;
    return true;
}

/* Creates the ZMS instance and attaches observed_operations to its device as the observer, as a
 * trace does when it wraps a target. The create function of a target receives no context, so the
 * tally is named by the file. */
static enum scan_status create_tallied_instance(struct fsim_device *device, void **adapter_out)
{
    struct fsim_stats stats = {0};
    if (fsim_device_get_stats(device, &stats) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    if (stats.operation_count == 0U) {
        observed_operations = (struct operation_tally){0};
    }
    const enum scan_status status = zms_scan_target()->create(device, adapter_out);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    return fsim_device_set_operation_observer(device, tally_operation, &observed_operations) ==
                   FSIM_STATUS_OK
               ? SCAN_STATUS_OK
               : SCAN_STATUS_DEVICE_ERROR;
}

/* The placements of resident keys are flash operations of the filler puts before the cut, and the
 * observer that the target attaches to the device of a ZMS case with resident keys counts every one
 * of them. The reference is the trace of the same case, written by replay_scan with the words
 * preload and resident-keys and the clean cut 11065 applied: it holds 54348 operations, numbered 1
 * to 54348, of which 33 are erases, 3850 programs and 50465 reads. */
static void test_resident_case_observer_receives_every_operation_of_the_case(void)
{
    static const uint32_t applied_choice[1] = {1U};
    static const uint64_t cut_operation_index = 11065U;
    struct scan_config config = preloaded_16x4096_config;
    struct scan_target observed = *zms_scan_target();
    struct scan_replay_result result = {0};

    config.resident_keys = true;
    observed.create = create_tallied_instance;
    observed_operations = (struct operation_tally){0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case(&observed, &config, SCAN_FAULT_CLEAN_CUT,
                                           cut_operation_index, applied_choice, 1U, &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_EQUAL_UINT64(54348U, observed_operations.count);
    TEST_ASSERT_EQUAL_UINT64(54348U, observed_operations.last_index);
    TEST_ASSERT_EQUAL_UINT64(0U, observed_operations.out_of_sequence_count);
    TEST_ASSERT_EQUAL_UINT64(33U, observed_operations.erase_count);
    TEST_ASSERT_EQUAL_UINT64(3850U, observed_operations.program_count);
    TEST_ASSERT_EQUAL_UINT64(50465U, observed_operations.read_count);
}

/* A watch of a deferred run of the resident ZMS case sees every operation up to its cut. The run
 * measures the update of the resident case, and its cut is operation 6300 of the trace of that
 * case, a program. The trace holds 32 erases, 3840 programs and 2428 reads among operations 1 to
 * 6300, and the watch counts exactly those. */
static void test_watch_of_a_resident_case_sees_every_operation_up_to_the_cut(void)
{
    static const uint64_t cut_operation_index = 6300U;
    struct scan_config config = preloaded_16x4096_config;
    struct scan_preload_plan plan = {false, 0U};
    struct operation_tally tally = {.limit_index = cut_operation_index};
    const struct scan_operation_watch watch = {.operation = tally_watched_operation,
                                               .context = &tally};
    const struct scan_checkpoint checkpoint = {.continue_case = accept_checkpoint, .context = NULL};
    struct choice_driver *choices = NULL;
    struct scan_deferred_result result = {0};

    config.resident_keys = true;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(zms_scan_target(), &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case_watched(zms_scan_target(), &config, &plan,
                                                         cut_operation_index, 0U, choices,
                                                         &checkpoint, &watch, &result));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_UINT64(6300U, tally.count);
    TEST_ASSERT_EQUAL_UINT64(6300U, tally.last_index);
    TEST_ASSERT_EQUAL_UINT64(0U, tally.out_of_sequence_count);
    TEST_ASSERT_EQUAL_UINT64(32U, tally.erase_count);
    TEST_ASSERT_EQUAL_UINT64(3840U, tally.program_count);
    TEST_ASSERT_EQUAL_UINT64(2428U, tally.read_count);
}

/* LittleFS in 8 sectors of 256 bytes with 16-byte units, with the pre-programming switch. The
 * replay of the pre-programming torn erase at operation 105 uses this configuration. */
static const struct scan_config pre_erase_littlefs_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .erase_starts_with_pre_program = true,
    .workload_seed = UINT64_C(0x20261018),
};

/* A sample of a torn program of a resident configuration runs in the campaign that places the
 * resident keys. Operation 6300 is a program of the update of the resident case, as the watch test
 * above states, so the per-bit sample accepts the cut and its one sample is run. Without the copy
 * of the resident-keys switch the cut is not a program of the measured update and is refused. */
static void test_sample_of_a_resident_torn_program_runs_in_the_resident_campaign(void)
{
    struct scan_config config = preloaded_16x4096_config;
    struct scan_sample_result result = {0};

    config.resident_keys = true;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_sample_cut(zms_scan_target(), &config, 6300U,
                                                          SCAN_SAMPLE_PER_BIT, 0U, 1U, &result));
    TEST_ASSERT_EQUAL_UINT64(1U, result.sample_count);
    scan_sample_result_destroy(&result);
}

/* A deferred erase run of a pre-programming configuration is refused with DEVICE_ERROR. The
 * pre-programming profile makes the flash refuse the erase resolution at first access, which the
 * deferred erase run sets, with UNSUPPORTED_PROFILE (harness/flashsim/src/resolution.c:42), and the
 * run reports that as a device error. The refusal shows that the profile reaches the device of the
 * deferred run: under the generic profile the cut at operation 105 is measured differently and the
 * run returns INVALID_ARGUMENT. */
static void
test_deferred_erase_of_a_pre_programming_configuration_is_refused_as_a_device_error(void)
{
    static const uint32_t choice_values[1] = {2U};
    const struct scan_preload_plan plan = {true, 0U};
    struct choice_driver *choices = NULL;
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(choice_values, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_DEVICE_ERROR,
        scan_run_deferred_erase_case_watched(littlefs_scan_target(), &pre_erase_littlefs_config,
                                             &plan, 105U, 0U, choices, NULL, NULL, &result));
    choice_driver_destroy(choices);
}

void setUp(void)
{
}

void tearDown(void)
{
}

/* The start of every record of a preloaded campaign, and of a preloaded retry campaign, up to the
 * library name. */
#define PRELOAD_RECORD_PREFIX "{\"schema_version\":1,\"record_type\":\"scan_preload_result\","
#define PRELOAD_RETRY_RECORD_PREFIX                                                                \
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\","

/* Runs the LittleFS campaign of `config` into a new stream, which the caller closes. */
static FILE *run_campaign_into_stream(const struct scan_config *config,
                                      struct scan_summary *summary_out)
{
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_campaign(littlefs_scan_target(), config, stream, summary_out));
    return stream;
}

/* Without the switch the plan is reached with no filler puts, and the plan does not measure. */
static void test_plan_without_the_preload_is_reached_with_no_filler_puts(void)
{
    struct scan_preload_plan plan = {false, 1U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(littlefs_scan_target(), &littlefs_config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(0U, plan.filler_put_count);
}

/* The LittleFS update already erases a sector in this geometry, so the smallest count is zero. */
static void test_plan_of_littlefs_needs_no_filler_puts_because_its_update_erases(void)
{
    struct scan_config config = littlefs_config;
    struct scan_preload_plan plan = {false, 1U};
    config.preload_before_update = true;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(littlefs_scan_target(), &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(0U, plan.filler_put_count);
}

/* Resident keys exist only in a preloaded campaign, so a plan that asks for them without the
 * preload is refused. */
static void test_plan_refuses_resident_keys_without_the_preload(void)
{
    struct scan_config config = littlefs_config;
    struct scan_preload_plan plan = {false, 0U};
    config.resident_keys = true;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_plan_preload(littlefs_scan_target(), &config, &plan));
}

/* The plan refuses null arguments and writes nothing for them. */
static void test_plan_refuses_null_arguments(void)
{
    struct scan_preload_plan plan = {false, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_plan_preload(NULL, &littlefs_config, &plan));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_plan_preload(littlefs_scan_target(), NULL, &plan));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_plan_preload(littlefs_scan_target(), &littlefs_config, NULL));
}

/* A known plan that names another workload seed is not used: the plan comes from the search of the
 * config's seed, which reaches the update with zero filler puts for LittleFS. */
static const struct scan_known_preload other_seed_known_preload = {
    .workload_seed = UINT64_C(0x20261019),
    .filler_put_count = 7U,
};

static void test_known_plan_of_another_seed_is_not_returned(void)
{
    struct scan_target target = *littlefs_scan_target();
    struct scan_config config = littlefs_config;
    struct scan_preload_plan plan = {false, 1U};

    target.known_preload = &other_seed_known_preload;
    config.preload_before_update = true;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(&target, &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(0U, plan.filler_put_count);
}

/* With resident keys the known plan is not used, so the plan of a target that names one equals the
 * plan of the search exactly. */
static const struct scan_known_preload same_seed_known_preload = {
    .workload_seed = UINT64_C(0x20261018),
    .filler_put_count = 4000U,
};

static void test_known_plan_is_not_used_with_resident_keys(void)
{
    struct scan_target target = *littlefs_scan_target();
    struct scan_config config = littlefs_config;
    struct scan_preload_plan known_plan_result = {false, 0U};
    struct scan_preload_plan searched_plan = {false, 0U};

    target.known_preload = &same_seed_known_preload;
    config.preload_before_update = true;
    config.resident_keys = true;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(&target, &config, &known_plan_result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(littlefs_scan_target(), &config, &searched_plan));
    TEST_ASSERT_EQUAL_INT(searched_plan.reached, known_plan_result.reached);
    TEST_ASSERT_EQUAL_UINT32(searched_plan.filler_put_count, known_plan_result.filler_put_count);
}

/* With the preload on, a geometry the target rejects is refused, since the plan measures it. */
static void test_plan_refuses_a_geometry_the_target_rejects_when_preloaded(void)
{
    struct scan_config config = littlefs_config;
    struct scan_preload_plan plan = {false, 0U};
    config.preload_before_update = true;
    config.flash_geometry.sector_count = 1U;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_plan_preload(littlefs_scan_target(), &config, &plan));
}

/* Checks the counts of a LittleFS campaign of this layout without the retry. Its update makes 188
 * flash operations, 3 of them programs and 1 an erase. Each operation is cut cleanly before and
 * after it, 376 cases; each program and the erase gets a torn case; a weak-sector case and a nested
 * recovery case follow: 376 + 3 + 1 + 1 + 1 = 382 records, none of them a violation. */
static void assert_campaign_counts(const struct scan_summary *summary)
{
    TEST_ASSERT_EQUAL_UINT64(382U, summary->record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary->violation_count);
    TEST_ASSERT_EQUAL_UINT64(188U, summary->flash_operations_per_update);
    TEST_ASSERT_EQUAL_UINT64(376U, summary->clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(3U, summary->torn_program_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary->torn_erase_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary->weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary->nested_recovery_cases);
}

/* LittleFS in this layout erases a sector in its update with no filler put, so the plan has none,
 * and the preloaded campaign runs the cases of the plain campaign. Every line of the preloaded
 * campaign is a scan_preload_result record. */
static void test_preload_without_filler_puts_runs_the_same_cases(void)
{
    struct scan_config preloaded = littlefs_config;
    preloaded.preload_before_update = true;
    struct scan_summary plain_summary = {0};
    struct scan_summary preload_summary = {0};
    FILE *plain = run_campaign_into_stream(&littlefs_config, &plain_summary);
    FILE *preload = run_campaign_into_stream(&preloaded, &preload_summary);

    TEST_ASSERT_FALSE(preload_summary.preload_not_reached);
    assert_campaign_counts(&plain_summary);
    assert_campaign_counts(&preload_summary);
    TEST_ASSERT_EQUAL_UINT64(382U, stream_count_lines(preload));
    TEST_ASSERT_EQUAL_UINT64(382U, stream_count_lines_with_prefix(preload, PRELOAD_RECORD_PREFIX));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(plain));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(preload));
}

/* A preloaded retry campaign writes scan_preload_retry_result records. Like a retry campaign, it
 * runs no weak-sector and no nested recovery case, so it has the 376 clean cuts, the 3 torn
 * programs and the torn erase: 380 records. */
static void test_preloaded_retry_campaign_writes_its_own_record_type(void)
{
    struct scan_config config = littlefs_config;
    struct scan_summary summary = {0};
    config.retry_interrupted_update = true;
    config.preload_before_update = true;
    FILE *stream = run_campaign_into_stream(&config, &summary);

    TEST_ASSERT_EQUAL_UINT64(380U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.nested_recovery_cases);
    TEST_ASSERT_EQUAL_UINT64(380U, stream_count_lines(stream));
    TEST_ASSERT_EQUAL_UINT64(380U,
                             stream_count_lines_with_prefix(stream, PRELOAD_RETRY_RECORD_PREFIX));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A clean cut before the first operation of the update, after three filler puts. The recovered
 * store holds the old value and the filler key's third generation, as the models expect, and the
 * second cold mount holds the same two keys, so the case records no violation. */
static void test_clean_cut_after_filler_puts_passes_the_mount_comparison(void)
{
    const struct scan_campaign campaign = {.target = littlefs_scan_target(),
                                           .geometry = littlefs_config.flash_geometry,
                                           .filler_put_count = 3U,
                                           .preload_before_update = true};
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_clean_target(&campaign, stream, littlefs_config.workload_seed, 1U, 0U, &summary));
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    /* Pinned record of seed 0x20261018: a clean cut at operation 634 with choice 0, which recovers
     * to a state that matches a complete update, so no violation is recorded. */
    expect_stream_text(stream,
                       "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":"
                       "\"littlefs\",\"workload_seed\":539365400,\"cut_operation_index\":634,"
                       "\"fault_model\":\"clean_cut\",\"choice_sequence\":[0],\"violation_rule\":"
                       "null,\"details\":\"recovered state matches a complete update state\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* Measures the uninterrupted update of `target` after `count` filler puts, with the plain preload
 * and the workload seed. The caller frees the operations of the returned trace. */
static struct scan_update_trace measure_update_at(const struct scan_target *target, uint32_t count)
{
    const struct scan_campaign campaign = {
        .target = target,
        .geometry = preloaded_16x4096_config.flash_geometry,
        .erase_starts_with_pre_program = false,
        .retry_interrupted_update = false,
        .filler_put_count = count,
        .preload_before_update = true,
        .resident_keys = false,
    };
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U, false};
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_measure_update(&campaign, preloaded_16x4096_config.workload_seed, &trace));
    return trace;
}

/* Returns the number of erases in `trace`. */
static size_t count_erases(const struct scan_update_trace *trace)
{
    size_t count = 0U;
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].kind == FSIM_TRACE_OPERATION_ERASE) {
            ++count;
        }
    }
    return count;
}

/* Returns the number of erases in `trace` that are collections. */
static size_t count_collections(const struct scan_update_trace *trace)
{
    size_t count = 0U;
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].erases_programmed_sector) {
            ++count;
        }
    }
    return count;
}

/* Asserts that operation `number` of `trace`, counted from 1, is a collection that erases `sector`.
 */
static void expect_collection_erase(const struct scan_update_trace *trace, size_t number,
                                    size_t sector)
{
    if (number > trace->count) {
        TEST_FAIL_MESSAGE("operation number past the update");
    }
    const struct scan_update_operation *operation = &trace->operations[number - 1U];
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_ERASE, operation->kind);
    TEST_ASSERT_EQUAL_UINT64((uint64_t)sector *
                                 preloaded_16x4096_config.flash_geometry.sector_size_bytes,
                             operation->address_bytes);
    TEST_ASSERT_TRUE(operation->erases_programmed_sector);
}

/* Asserts that operation `number` of `trace`, counted from 1, erases `sector`, and that the erase
 * is a collection exactly when `collection` is true. */
static void expect_erase_operation(const struct scan_update_trace *trace, size_t number,
                                   size_t sector, bool collection)
{
    if (number > trace->count) {
        TEST_FAIL_MESSAGE("operation number past the update");
    }
    const struct scan_update_operation *operation = &trace->operations[number - 1U];
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_ERASE, operation->kind);
    TEST_ASSERT_EQUAL_UINT64((uint64_t)sector *
                                 preloaded_16x4096_config.flash_geometry.sector_size_bytes,
                             operation->address_bytes);
    TEST_ASSERT_EQUAL_INT(collection ? 1 : 0, operation->erases_programmed_sector ? 1 : 0);
}

/* The plan of flashkv is reached at 77 filler puts, and no smaller count reaches an erase. With 76
 * filler puts the update makes no erase. With 77 its four operations include one erase, operation
 * 1, which erases sector 1; the preload left that sector blank
 * (tests/harness/scan/test_scan_programmed_erases.c, the flashkv test of a blank sector). */
static void test_flashkv_preload_plan_is_reached_at_77_filler_puts(void)
{
    struct scan_preload_plan plan = {false, 1U};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, scan_plan_preload(flashkv_scan_target(), &preloaded_16x4096_config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(77U, plan.filler_put_count);

    struct scan_update_trace before = measure_update_at(flashkv_scan_target(), 76U);
    TEST_ASSERT_EQUAL_UINT64(0U, count_erases(&before));
    free(before.operations);

    struct scan_update_trace planned = measure_update_at(flashkv_scan_target(), 77U);
    TEST_ASSERT_EQUAL_UINT64(4U, planned.count);
    TEST_ASSERT_EQUAL_UINT64(1U, count_erases(&planned));
    expect_erase_operation(&planned, 1U, 1U, false);
    free(planned.operations);
}

/* The plan of ZMS is reached at 125 filler puts, and no smaller count reaches an erase. With 124
 * filler puts the update makes no erase. With 125 its 274 operations include two erases: operation
 * 5 erases sector 1 and operation 141 erases sector 2, and the preload left both blank
 * (tests/harness/scan/test_scan_programmed_erases.c, the ZMS test of blank sectors). */
static void test_zms_preload_plan_is_reached_at_125_filler_puts(void)
{
    struct scan_preload_plan plan = {false, 1U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(zms_scan_target(), &preloaded_16x4096_config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(125U, plan.filler_put_count);

    struct scan_update_trace before = measure_update_at(zms_scan_target(), 124U);
    TEST_ASSERT_EQUAL_UINT64(0U, count_erases(&before));
    free(before.operations);

    struct scan_update_trace planned = measure_update_at(zms_scan_target(), 125U);
    TEST_ASSERT_EQUAL_UINT64(274U, planned.count);
    TEST_ASSERT_EQUAL_UINT64(2U, count_erases(&planned));
    expect_erase_operation(&planned, 5U, 1U, false);
    expect_erase_operation(&planned, 141U, 2U, false);
    free(planned.operations);
}

/* The collection plan of flashkv is reached at 1088 filler puts. With 1087 filler puts the update
 * makes no erase. With 1088 its update has four operations, and its only erase is operation 1,
 * which erases sector 0: the preload programmed that sector and no operation of the update does so
 * before the erase. */
static void test_flashkv_collection_plan_is_reached_at_1088_filler_puts(void)
{
    struct scan_preload_plan plan = {false, 1U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_collection(flashkv_scan_target(),
                                                               &preloaded_16x4096_config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(1088U, plan.filler_put_count);

    struct scan_update_trace before = measure_update_at(flashkv_scan_target(), 1087U);
    TEST_ASSERT_EQUAL_UINT64(0U, count_erases(&before));
    free(before.operations);

    struct scan_update_trace planned = measure_update_at(flashkv_scan_target(), 1088U);
    TEST_ASSERT_EQUAL_UINT64(4U, planned.count);
    TEST_ASSERT_EQUAL_UINT64(1U, count_erases(&planned));
    TEST_ASSERT_EQUAL_UINT64(1U, count_collections(&planned));
    expect_collection_erase(&planned, 1U, 0U);
    free(planned.operations);
}

/* The collection plan of ZMS is reached at 1889 filler puts. With 1888 filler puts the update makes
 * no erase. With 1889 its update has 2834 operations, and its only erase is operation 2701, which
 * erases sector 0: the preload programmed that sector and no operation of the update does so before
 * the erase. */
static void test_zms_collection_plan_is_reached_at_1889_filler_puts(void)
{
    struct scan_preload_plan plan = {false, 1U};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, scan_plan_collection(zms_scan_target(), &preloaded_16x4096_config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(1889U, plan.filler_put_count);

    struct scan_update_trace before = measure_update_at(zms_scan_target(), 1888U);
    TEST_ASSERT_EQUAL_UINT64(0U, count_erases(&before));
    free(before.operations);

    struct scan_update_trace planned = measure_update_at(zms_scan_target(), 1889U);
    TEST_ASSERT_EQUAL_UINT64(2834U, planned.count);
    TEST_ASSERT_EQUAL_UINT64(1U, count_erases(&planned));
    TEST_ASSERT_EQUAL_UINT64(1U, count_collections(&planned));
    expect_collection_erase(&planned, 2701U, 0U);
    free(planned.operations);
}

/* The collection plan of Zephyr NVS is reached at 2534 filler puts. With 2533 filler puts the
 * update makes no erase. With 2534 its update has 6112 operations, and its only erase is operation
 * 5984, which erases sector 0: the preload programmed that sector and no operation of the update
 * does so before the erase. */
static void test_zephyr_nvs_collection_plan_is_reached_at_2534_filler_puts(void)
{
    struct scan_preload_plan plan = {false, 1U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_collection(zephyr_nvs_scan_target(),
                                                               &preloaded_16x4096_config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(2534U, plan.filler_put_count);

    struct scan_update_trace before = measure_update_at(zephyr_nvs_scan_target(), 2533U);
    TEST_ASSERT_EQUAL_UINT64(0U, count_erases(&before));
    free(before.operations);

    struct scan_update_trace planned = measure_update_at(zephyr_nvs_scan_target(), 2534U);
    TEST_ASSERT_EQUAL_UINT64(6112U, planned.count);
    TEST_ASSERT_EQUAL_UINT64(1U, count_erases(&planned));
    TEST_ASSERT_EQUAL_UINT64(1U, count_collections(&planned));
    expect_collection_erase(&planned, 5984U, 0U);
    free(planned.operations);
}

/* The collection plan refuses resident keys, which it does not measure, and a configuration without
 * the preload, which has no update to measure. */
static void test_collection_plan_refuses_resident_keys_and_no_preload(void)
{
    struct scan_config resident = preloaded_16x4096_config;
    struct scan_config plain = preloaded_16x4096_config;
    struct scan_preload_plan plan = {false, 0U};
    resident.resident_keys = true;
    plain.preload_before_update = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_plan_collection(flashkv_scan_target(), &resident, &plan));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_plan_collection(flashkv_scan_target(), &plain, &plan));
}

/* With the collection switch, scan_plan_preload returns the collection plan. For Zephyr NVS the
 * erase plan is reached at 168 filler puts, and the collection plan at 2534, the count that
 * test_zephyr_nvs_collection_plan_is_reached_at_2534_filler_puts pins; the switch selects the
 * second.
 */
static void test_plan_with_the_collection_switch_is_the_collection_plan(void)
{
    struct scan_config collection = preloaded_16x4096_config;
    struct scan_preload_plan erase_plan = {false, 1U};
    struct scan_preload_plan plan = {false, 1U};
    collection.preload_collection = true;

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_plan_preload(zephyr_nvs_scan_target(), &preloaded_16x4096_config, &erase_plan));
    TEST_ASSERT_TRUE(erase_plan.reached);
    TEST_ASSERT_EQUAL_UINT32(168U, erase_plan.filler_put_count);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(zephyr_nvs_scan_target(), &collection, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(2534U, plan.filler_put_count);
}

/* The collection switch refuses resident keys and a configuration without the preload, as
 * scan_plan_collection does. */
static void test_collection_switch_refuses_resident_keys_and_no_preload(void)
{
    struct scan_config resident = preloaded_16x4096_config;
    struct scan_config plain = preloaded_16x4096_config;
    struct scan_preload_plan plan = {false, 0U};
    resident.preload_collection = true;
    resident.resident_keys = true;
    plain.preload_collection = true;
    plain.preload_before_update = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_plan_preload(zephyr_nvs_scan_target(), &resident, &plan));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_plan_preload(zephyr_nvs_scan_target(), &plain, &plan));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_plan_with_the_collection_switch_is_the_collection_plan);
    RUN_TEST(test_collection_switch_refuses_resident_keys_and_no_preload);
    RUN_TEST(test_flashkv_preload_plan_is_reached_at_77_filler_puts);
    RUN_TEST(test_zms_preload_plan_is_reached_at_125_filler_puts);
    RUN_TEST(test_flashkv_collection_plan_is_reached_at_1088_filler_puts);
    RUN_TEST(test_zms_collection_plan_is_reached_at_1889_filler_puts);
    RUN_TEST(test_zephyr_nvs_collection_plan_is_reached_at_2534_filler_puts);
    RUN_TEST(test_collection_plan_refuses_resident_keys_and_no_preload);
    RUN_TEST(test_clean_cut_after_filler_puts_passes_the_mount_comparison);
    RUN_TEST(test_plan_without_the_preload_is_reached_with_no_filler_puts);
    RUN_TEST(test_plan_of_littlefs_needs_no_filler_puts_because_its_update_erases);
    RUN_TEST(test_plan_refuses_resident_keys_without_the_preload);
    RUN_TEST(test_plan_refuses_null_arguments);
    RUN_TEST(test_plan_refuses_a_geometry_the_target_rejects_when_preloaded);
    RUN_TEST(test_known_plan_of_another_seed_is_not_returned);
    RUN_TEST(test_known_plan_is_not_used_with_resident_keys);
    RUN_TEST(test_preload_without_filler_puts_runs_the_same_cases);
    RUN_TEST(test_preloaded_retry_campaign_writes_its_own_record_type);
    RUN_TEST(test_resident_case_observer_receives_every_operation_of_the_case);
    RUN_TEST(test_watch_of_a_resident_case_sees_every_operation_up_to_the_cut);
    RUN_TEST(test_deferred_erase_of_a_pre_programming_configuration_is_refused_as_a_device_error);
    RUN_TEST(test_sample_of_a_resident_torn_program_runs_in_the_resident_campaign);
    return UNITY_END();
}
