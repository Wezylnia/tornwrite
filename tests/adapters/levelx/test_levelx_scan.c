/* Tests of the LevelX scan target: its layouts, the key mapping of its store, the campaign on two
 * layouts, and the preload that reaches an erase and a collection.
 *
 * Statuses that no test returns: DEVICE_ERROR from create and from mount of the target, which need
 * a library failure that the layouts do not produce. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <levelx_kv/scan_target.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "scan_internal.h"
#include "stream_checks.h"

#define CAMPAIGN_SEED UINT64_C(0x20261018)

void setUp(void)
{
}

void tearDown(void)
{
}

static struct fsim_geometry layout(size_t sector_size, size_t sector_count, size_t read_unit,
                                   size_t program_unit)
{
    return (struct fsim_geometry){.sector_size_bytes = sector_size,
                                  .sector_count = sector_count,
                                  .read_unit_bytes = read_unit,
                                  .program_unit_bytes = program_unit};
}

static void test_scan_target_is_named_levelx(void)
{
    TEST_ASSERT_EQUAL_STRING("levelx", levelx_scan_target()->name);
}

/* The target takes the four layouts of its document and refuses their neighbours: the 8 sectors of
 * 256 bytes (a block below three logical sectors), another sector count, a program unit that no
 * layout has, and a read unit of four bytes. */
static void test_scan_target_supports_only_its_four_layouts(void)
{
    const struct scan_target *target = levelx_scan_target();
    const struct fsim_geometry accepted[] = {layout(4096U, 16U, 1U, 1U), layout(4096U, 16U, 1U, 4U),
                                             layout(16384U, 4U, 1U, 1U),
                                             layout(131072U, 7U, 1U, 1U)};
    const struct fsim_geometry refused[] = {layout(256U, 8U, 16U, 16U), layout(256U, 8U, 1U, 1U),
                                            layout(4096U, 8U, 1U, 1U),  layout(4096U, 16U, 1U, 16U),
                                            layout(4096U, 16U, 4U, 4U), layout(16384U, 4U, 1U, 4U)};
    for (size_t index = 0U; index < sizeof(accepted) / sizeof(accepted[0]); ++index) {
        TEST_ASSERT_TRUE(target->supports_geometry(&accepted[index]));
    }
    for (size_t index = 0U; index < sizeof(refused) / sizeof(refused[0]); ++index) {
        TEST_ASSERT_FALSE(target->supports_geometry(&refused[index]));
    }
}

/* The store of the target keeps the low 29 bits of a key: a key with the top three bits of its last
 * byte set names the same sector as the key without them, and the key whose low 29 bits are all
 * ones is the reserved sector number, which the adapter refuses. A key of another length is
 * refused. */
static void test_scan_store_keeps_the_low_29_bits_of_a_key(void)
{
    static const uint8_t value[] = {0xA1U, 0xB2U};
    static const uint8_t high_key[4] = {0x05U, 0x00U, 0x00U, 0xE0U};
    static const uint8_t low_key[4] = {0x05U, 0x00U, 0x00U, 0x00U};
    static const uint8_t reserved_key[4] = {0xFFU, 0xFFU, 0xFFU, 0x1FU};
    uint8_t output[2] = {0U};
    size_t length = 0U;
    struct fsim_device *device = NULL;
    void *adapter = NULL;
    const struct scan_target *target = levelx_scan_target();
    const struct fsim_geometry geometry = layout(4096U, 16U, 1U, 1U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->create(device, &adapter));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->format_and_mount(adapter));
    const struct kv_store store = target->as_store(adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, high_key, sizeof(high_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, low_key, sizeof(low_key), output,
                                                  sizeof(output), &length));
    TEST_ASSERT_EQUAL_UINT(2U, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value, output, 2U);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, reserved_key, sizeof(reserved_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, reserved_key, sizeof(reserved_key), output,
                                    sizeof(output), &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.remove(store.context, reserved_key, sizeof(reserved_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, low_key, 3U, value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.get(store.context, NULL, 4U, output, sizeof(output), &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.remove(store.context, low_key, 5U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.remove(store.context, high_key, sizeof(high_key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, low_key, sizeof(low_key),
                                                         output, sizeof(output), &length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.sync(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_NOT_NULL(store.maintenance);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.maintenance->collect(store.context));
    target->destroy(adapter);
    fsim_device_destroy(device);
}

/* Counts the occurrences of `needle` in `text`. */
static size_t count_occurrences(const char *text, const char *needle)
{
    size_t count = 0U;
    const size_t needle_length = strlen(needle);
    for (const char *found = strstr(text, needle); found != NULL;
         found = strstr(found + needle_length, needle)) {
        ++count;
    }
    return count;
}

/* The rule and the details of the weak-sector record: a read of the weak sector fails, so the
 * oracle cannot compare the result, and the failed read is the rule store_error_during_check. */
#define WEAK_SECTOR_RULE_AND_DETAILS                                                               \
    "\"violation_rule\":\"store_error_during_check\","                                             \
    "\"details\":\"oracle could not compare weak-sector result\""

/* Runs the plain campaign of the target on `geometry` and checks its summary against the literals
 * of the caller, and the records against the violations of the caller. The update is the
 * replacement of the workload key: 9 flash operations (two reads and one write of the free-sector
 * word, the write of the sector, the read of the old mapping word, and four writes of mapping
 * words), of which 6 are programs. So the campaign has 18 clean cuts (before and after each
 * operation), 6 torn programs, 1 weak-sector case and 1 nested-recovery case. */
static void run_plain_campaign(const struct fsim_geometry *geometry, uint64_t expected_violations,
                               const char *expected_violation_text,
                               const char *second_violation_text)
{
    struct scan_config config = {.flash_geometry = *geometry, .workload_seed = CAMPAIGN_SEED};
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_campaign(levelx_scan_target(), &config, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(26U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(18U, summary.clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(6U, summary.torn_program_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.torn_erase_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.nested_recovery_cases);
    TEST_ASSERT_EQUAL_UINT64(9U, summary.flash_operations_per_update);
    TEST_ASSERT_EQUAL_UINT64(expected_violations, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(26U, stream_count_lines(stream));
    char *text = stream_copy(stream);
    TEST_ASSERT_EQUAL_UINT64(26U - expected_violations,
                             count_occurrences(text, "\"violation_rule\":null"));
    TEST_ASSERT_EQUAL_UINT64(1U, count_occurrences(text, expected_violation_text));
    TEST_ASSERT_EQUAL_UINT64(1U, count_occurrences(text, WEAK_SECTOR_RULE_AND_DETAILS));
    if (second_violation_text != NULL) {
        TEST_ASSERT_EQUAL_UINT64(1U, count_occurrences(text, second_violation_text));
    }
    free(text);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* The weak-sector case marks every sector weak at once, a state that one power cut does not
 * produce; the oracle cannot compare its result, and the record is the one violation of the
 * campaign on byte-programmed flash. It is recorded at cut 247 (operation 71 is the update's
 * first). */
#define WEAK_SECTOR_VIOLATION "\"cut_operation_index\":247,\"fault_model\":\"weak_sector\""

static void test_plain_campaign_on_byte_programmed_flash_has_the_weak_sector_violation_only(void)
{
    const struct fsim_geometry geometry = layout(4096U, 16U, 1U, 1U);
    run_plain_campaign(&geometry, 1U, WEAK_SECTOR_VIOLATION, NULL);
}

/* On 4-byte program units the campaign has a second violation: the torn program of the last
 * operation of the update (operation 79), the write that clears the valid bit of the old mapping
 * word, leaves unstable bits in a word, and the two cold mounts read it differently. The record
 * is rule `mount_divergence`. */
static void test_plain_campaign_on_word_programmed_flash_adds_a_mount_divergence(void)
{
    const struct fsim_geometry geometry = layout(4096U, 16U, 1U, 4U);
    run_plain_campaign(
        &geometry, 2U, WEAK_SECTOR_VIOLATION,
        "\"cut_operation_index\":79,\"fault_model\":\"torn_program\","
        "\"choice_sequence\":[0,2,0,0,1,1,1],\"violation_rule\":\"mount_divergence\","
        "\"details\":\"second cold mount differs from the first\"");
}

/* Measures the uninterrupted update of the target on `geometry` after `filler_put_count` filler
 * puts. The caller frees the operations of the returned trace. */
static struct scan_update_trace measure_update_after(struct fsim_geometry geometry,
                                                     uint32_t filler_put_count)
{
    const struct scan_campaign campaign = {
        .target = levelx_scan_target(),
        .geometry = geometry,
        .erase_starts_with_pre_program = false,
        .retry_interrupted_update = false,
        .filler_put_count = filler_put_count,
        .preload_before_update = true,
        .resident_keys = false,
    };
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U, false};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_measure_update(&campaign, CAMPAIGN_SEED, &trace));
    return trace;
}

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

/* The flash holds 16 blocks of 7 logical sectors, 112. The workload key's put takes one, and each
 * filler put another (the filler key is replaced each time). LevelX reclaims a block at the start
 * of a put when 7 or fewer sectors are free (lx_nor_flash_sector_write). The update's own put
 * therefore reclaims from 112 - 1 - k <= 7, so k = 104 is the smallest filler count whose update
 * erases. At 103 the update erases nothing: it has 18 operations in block 14, where the free-sector
 * word is read twice and written, seven mapping words are read to find the free entry, the two
 * logical-sector bounds of the block header are written, and the put follows (the sector, the
 * read of the old mapping word, four mapping writes). */
static void test_the_update_after_103_filler_puts_does_not_erase(void)
{
    struct scan_update_trace trace = measure_update_after(layout(4096U, 16U, 1U, 1U), 103U);
    TEST_ASSERT_EQUAL_UINT64(18U, trace.count);
    TEST_ASSERT_EQUAL_UINT64(0U, count_erases(&trace));
    free(trace.operations);
}

/* After 104 filler puts the update reclaims block 1, which holds only obsolete sectors: its
 * operation 22 erases the sector at byte 4096, and that sector held programmed bytes, so the erase
 * is a collection. The update has 34 operations: 20 reads of the erase count, the bounds and the
 * mapping words of blocks 0 and 1 that choose the block to reclaim, the 5 operations of the reclaim
 * (erase-started word, erase, free-sector mask word, erase count with the erased flag, final erase
 * count), and the 9 operations of the put. */
static void test_the_update_after_104_filler_puts_erases_a_programmed_block(void)
{
    struct scan_update_trace trace = measure_update_after(layout(4096U, 16U, 1U, 1U), 104U);
    TEST_ASSERT_EQUAL_UINT64(34U, trace.count);
    TEST_ASSERT_EQUAL_UINT64(1U, count_erases(&trace));
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_ERASE, trace.operations[21].kind);
    TEST_ASSERT_EQUAL_UINT64(4096U, trace.operations[21].address_bytes);
    TEST_ASSERT_TRUE(trace.operations[21].erases_programmed_sector);
    free(trace.operations);
}

/* The erase plan and the collection plan of a layout: the smallest filler count whose update erases
 * a block, which is also the smallest whose update erases a block that held programmed bytes. A
 * block holds 4096 / 512 - 1 = 7 logical sectors on 4096-byte sectors and 16384 / 512 - 1 = 31 on
 * 16384-byte sectors. The flash holds 112 and 124, and the plan is its logical sectors, less the
 * workload key's own sector, less one block's worth: 112 - 1 - 7 = 104 and 124 - 1 - 31 = 92. */
static void expect_plans(const struct fsim_geometry *geometry, size_t expected_filler_puts)
{
    struct scan_config config = {
        .flash_geometry = *geometry, .workload_seed = CAMPAIGN_SEED, .preload_before_update = true};
    struct scan_preload_plan plan = {false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(levelx_scan_target(), &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT64(expected_filler_puts, plan.filler_put_count);
    plan = (struct scan_preload_plan){false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_collection(levelx_scan_target(), &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT64(expected_filler_puts, plan.filler_put_count);
}

static void test_preload_plans_follow_the_logical_sectors_of_the_layout(void)
{
    const struct fsim_geometry byte_programmed = layout(4096U, 16U, 1U, 1U);
    const struct fsim_geometry word_programmed = layout(4096U, 16U, 1U, 4U);
    const struct fsim_geometry large_blocks = layout(16384U, 4U, 1U, 1U);
    expect_plans(&byte_programmed, 104U);
    expect_plans(&word_programmed, 104U);
    expect_plans(&large_blocks, 92U);
}

/* Counts the erases of the trace whose sector held a programmed byte. */
static size_t count_programmed_erases(const struct scan_update_trace *trace)
{
    size_t count = 0U;
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].kind == FSIM_TRACE_OPERATION_ERASE &&
            trace->operations[index].erases_programmed_sector) {
            ++count;
        }
    }
    return count;
}

/* On 7 sectors of 131072 bytes a block holds 253 logical sectors: its header takes three 512-byte
 * sectors, because its sector map and free-sector mask exceed one. The flash holds 7 * 253 = 1771,
 * and the first update that erases comes after 1771 - 1 - 253 = 1517 filler puts. After 1516 the
 * update does not erase; after 1517 it erases once, a block that held programmed bytes. */
static void test_the_first_erase_on_the_largest_blocks_follows_1517_filler_puts(void)
{
    const struct fsim_geometry geometry = layout(131072U, 7U, 1U, 1U);
    struct scan_update_trace before = measure_update_after(geometry, 1516U);
    TEST_ASSERT_EQUAL_UINT64(0U, count_erases(&before));
    free(before.operations);
    struct scan_update_trace after = measure_update_after(geometry, 1517U);
    TEST_ASSERT_EQUAL_UINT64(1U, count_erases(&after));
    TEST_ASSERT_EQUAL_UINT64(1U, count_programmed_erases(&after));
    free(after.operations);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_scan_target_is_named_levelx);
    RUN_TEST(test_scan_target_supports_only_its_four_layouts);
    RUN_TEST(test_scan_store_keeps_the_low_29_bits_of_a_key);
    RUN_TEST(test_plain_campaign_on_byte_programmed_flash_has_the_weak_sector_violation_only);
    RUN_TEST(test_plain_campaign_on_word_programmed_flash_adds_a_mount_divergence);
    RUN_TEST(test_the_update_after_103_filler_puts_does_not_erase);
    RUN_TEST(test_the_update_after_104_filler_puts_erases_a_programmed_block);
    RUN_TEST(test_preload_plans_follow_the_logical_sectors_of_the_layout);
    RUN_TEST(test_the_first_erase_on_the_largest_blocks_follows_1517_filler_puts);
    return UNITY_END();
}
