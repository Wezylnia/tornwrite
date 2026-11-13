#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <kvapi/kvapi.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <zms_kv/scan_target.h>

#include "scan_internal.h"
#include "stream_checks.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* The one flash layout of the target: 16 sectors of 4096 bytes, read and programmed byte by byte.
 */
static const struct fsim_geometry zms_layout = {.sector_size_bytes = 4096U,
                                                .sector_count = 16U,
                                                .read_unit_bytes = 1U,
                                                .program_unit_bytes = 1U};

static void test_scan_target_is_named_zms(void)
{
    TEST_ASSERT_EQUAL_STRING("zms", zms_scan_target()->name);
}

static void test_scan_target_supports_only_the_flash_layout(void)
{
    const struct scan_target *target = zms_scan_target();
    const struct fsim_geometry other_sector_count = {.sector_size_bytes = 4096U,
                                                     .sector_count = 8U,
                                                     .read_unit_bytes = 1U,
                                                     .program_unit_bytes = 1U};
    const struct fsim_geometry other_sector_size = {.sector_size_bytes = 256U,
                                                    .sector_count = 16U,
                                                    .read_unit_bytes = 1U,
                                                    .program_unit_bytes = 1U};
    const struct fsim_geometry word_program = {.sector_size_bytes = 4096U,
                                               .sector_count = 16U,
                                               .read_unit_bytes = 1U,
                                               .program_unit_bytes = 16U};
    const struct fsim_geometry word_read = {.sector_size_bytes = 4096U,
                                            .sector_count = 16U,
                                            .read_unit_bytes = 16U,
                                            .program_unit_bytes = 1U};
    TEST_ASSERT_TRUE(target->supports_geometry(&zms_layout));
    TEST_ASSERT_FALSE(target->supports_geometry(&other_sector_count));
    TEST_ASSERT_FALSE(target->supports_geometry(&other_sector_size));
    TEST_ASSERT_FALSE(target->supports_geometry(&word_program));
    TEST_ASSERT_FALSE(target->supports_geometry(&word_read));
}

/* The target takes the 16 sectors of 4096 bytes with 4-byte program units, and the 8 sectors of 256
 * bytes with 16-byte program units: ZMS writes in blocks of at most ZMS_BLOCK_SIZE, 32 bytes, and
 * both program units are within that limit (subsys/kvss/zms/zms.c, zms_mount). */
static void test_scan_target_supports_the_word_program_and_the_small_sector_geometries(void)
{
    const struct scan_target *target = zms_scan_target();
    const struct fsim_geometry word_program_layout = {.sector_size_bytes = 4096U,
                                                      .sector_count = 16U,
                                                      .read_unit_bytes = 1U,
                                                      .program_unit_bytes = 4U};
    const struct fsim_geometry small_sector_layout = {.sector_size_bytes = 256U,
                                                      .sector_count = 8U,
                                                      .read_unit_bytes = 1U,
                                                      .program_unit_bytes = 16U};
    TEST_ASSERT_TRUE(target->supports_geometry(&word_program_layout));
    TEST_ASSERT_TRUE(target->supports_geometry(&small_sector_layout));
}

/* The flash driver of the adapter reads single bytes only, so the adapter refuses a device that
 * reads 16 bytes at a time, and the target reports DEVICE_ERROR with its output unchanged. */
static void test_create_refuses_a_device_that_reads_sixteen_bytes(void)
{
    const struct fsim_geometry word_read = {.sector_size_bytes = 4096U,
                                            .sector_count = 16U,
                                            .read_unit_bytes = 16U,
                                            .program_unit_bytes = 16U};
    struct fsim_device *device = NULL;
    int sentinel = 0;
    void *adapter = &sentinel;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&word_read, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_DEVICE_ERROR, zms_scan_target()->create(device, &adapter));
    TEST_ASSERT_EQUAL_PTR(&sentinel, adapter);
    fsim_device_destroy(device);
}

/* Creates the target's adapter on a fresh simulated device with the flash layout. */
static void create_target(struct fsim_device **device_out, void **adapter_out)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&zms_layout, &fsim_profile_generic_nor, device_out));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, zms_scan_target()->create(*device_out, adapter_out));
}

/* Creates and formats the target's store on a fresh simulated device with the flash layout. */
static void create_formatted_target(struct fsim_device **device_out, void **adapter_out)
{
    create_target(device_out, adapter_out);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, zms_scan_target()->format_and_mount(*adapter_out));
}

/* Arms a clean cut at `operation_index` in the phase before the operation runs (choice 0). */
static void arm_cut_before(struct fsim_device *device, uint64_t operation_index)
{
    static const uint32_t before_phase[] = {0U};
    struct choice_driver *choices = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(before_phase, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_clean_cut(device, operation_index, choices));
    choice_driver_destroy(choices);
}

/* The format erases sector 0 first (zms_kv_format), so a cut before the first operation fails the
 * format with DEVICE_ERROR. */
static void test_format_and_mount_reports_a_device_error_when_its_first_erase_is_cut(void)
{
    struct fsim_device *device = NULL;
    void *adapter = NULL;
    create_target(&device, &adapter);
    arm_cut_before(device, 1U);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_DEVICE_ERROR, zms_scan_target()->format_and_mount(adapter));
    zms_scan_target()->destroy(adapter);
    fsim_device_destroy(device);
}

/* A mount whose first flash read is cut fails with DEVICE_ERROR; after the device is reopened, a
 * mount succeeds and finds the value that was put before the cut. */
static void test_mount_reports_a_device_error_when_its_first_read_is_cut(void)
{
    static const uint8_t key[] = {0x18U, 0x10U, 0x26U, 0x20U};
    static const uint8_t value[] = {0x5AU, 0xA5U, 0x01U};
    uint8_t output[sizeof(value)] = {0U};
    size_t output_length = 0U;
    struct fsim_device *device = NULL;
    void *adapter = NULL;
    struct fsim_stats stats = {0U, 0U};
    create_formatted_target(&device, &adapter);
    struct kv_store store = zms_scan_target()->as_store(adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    arm_cut_before(device, stats.operation_count + 1U);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_DEVICE_ERROR, zms_scan_target()->mount(adapter));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, zms_scan_target()->mount(adapter));
    store = zms_scan_target()->as_store(adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
    zms_scan_target()->destroy(adapter);
    fsim_device_destroy(device);
}

/* ZMS addresses an entry by the whole 32-bit id, so keys that differ only in their two high bytes
 * name two entries. */
static void test_store_addresses_an_entry_by_all_four_bytes_of_its_key(void)
{
    static const uint8_t first_key[] = {0x18U, 0x10U, 0x00U, 0x00U};
    static const uint8_t second_key[] = {0x18U, 0x10U, 0x34U, 0x12U};
    static const uint8_t value[] = {0xA5U, 0x5AU};
    uint8_t output[sizeof(value)] = {0U};
    size_t output_length = 0U;
    struct fsim_device *device = NULL;
    void *adapter = NULL;

    create_formatted_target(&device, &adapter);
    const struct kv_store store = zms_scan_target()->as_store(adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, first_key, sizeof(first_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          store.get(store.context, second_key, sizeof(second_key), output,
                                    sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, first_key, sizeof(first_key),
                                                  output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
    zms_scan_target()->destroy(adapter);
    fsim_device_destroy(device);
}

/* ZMS reserves the id 0xFFFFFFFF for its header entries, so its key is refused; the id below it,
 * 0xFFFFFFFE, is the largest that the store accepts. */
static void test_store_refuses_the_reserved_id_and_accepts_the_id_below_it(void)
{
    static const uint8_t reserved_key[] = {0xFFU, 0xFFU, 0xFFU, 0xFFU};
    static const uint8_t largest_key[] = {0xFEU, 0xFFU, 0xFFU, 0xFFU};
    static const uint8_t value[] = {0x01U};
    uint8_t output[sizeof(value)] = {0U};
    size_t output_length = 0U;
    struct fsim_device *device = NULL;
    void *adapter = NULL;

    create_formatted_target(&device, &adapter);
    const struct kv_store store = zms_scan_target()->as_store(adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, reserved_key, sizeof(reserved_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, largest_key, sizeof(largest_key),
                                                  value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, largest_key, sizeof(largest_key),
                                                  output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
    zms_scan_target()->destroy(adapter);
    fsim_device_destroy(device);
}

/* The campaigns below run with seed 0x20261018, whose key id is 0x20261018 (scan_case_create folds
 * the two halves of the seed). Each value is 16 bytes, more than the 8 bytes that an ATE holds
 * (ZMS_DATA_IN_ATE_SIZE, zms_priv.h), so each put programs its data and then its 16-byte ATE
 * (zms_flash_write_entry, zms.c:587-595). No Kconfig option is set, so a put reads nothing first
 * (CONFIG_ZMS_NO_DOUBLE_WRITE, zms.c:1592).
 *
 * The 441 flash operations before the plain update:
 * - zms_kv_format erases the 16 sectors: operations 1 to 16.
 * - The mount, 423 operations:
 *   - the two header ATEs of each sector (zms.c:1197-1251), 32 reads;
 *   - no sector is closed, so one ATE and the header of sector 0 (zms.c:1267-1274), 3 reads;
 *   - the erase of sector 0 and its 128 reads of 32 bytes (zms.c:393-399);
 *   - two reads and the program of the empty ATE (zms_add_empty_ate, zms.c:855-877);
 *   - the cycle (zms.c:1301), 1 read;
 *   - the 252 slots from offset 4032 down to 16 (zms_recover_last_ate, zms.c:643-658);
 *   - the free slot at 4032 (zms.c:1332) and the header of sector 1 (zms.c:1387), 3 reads.
 * - The old value programs its data at offset 0 and its ATE at 4032: operations 440 and 441.
 * The update programs its data at offset 16 (operation 442) and its ATE at 4016 (operation 443).
 *
 * The cause of the write-probe violations: the mount sets the data write address from the last
 * valid ATE (zms_recover_last_ate, zms.c:651-653) and checks that the next ATE slot is erased
 * (zms.c:1341-1354), but never the data area. A cut after a data program and before its valid ATE
 * leaves programmed bytes that no ATE names at the next data write address. The next put with
 * external data programs over them (zms_flash_data_wrt, zms.c:265-276); a NOR program leaves the
 * old byte AND the new one (docs/fault-model.md, "Scope"), and no data CRC is kept
 * (CONFIG_ZMS_DATA_CRC), so the value reads back wrong. The trace of the clean cut before operation
 * 443 shows the probe program its data at offset 16, over the update's data. */

/* The campaign of seed 0x20261018 on the flash layout, with the retry and the preload as given. */
static struct scan_config zms_campaign_config(bool retry, bool preload)
{
    struct scan_config config = {.flash_geometry = zms_layout,
                                 .workload_seed = UINT64_C(0x20261018)};
    config.retry_interrupted_update = retry;
    config.preload_before_update = preload;
    return config;
}

/* The counts that a campaign summary holds. */
struct expected_summary {
    uint64_t record_count;
    uint64_t clean_cut_cases;
    uint64_t torn_program_cases;
    uint64_t torn_erase_cases;
    uint64_t weak_sector_cases;
    uint64_t nested_recovery_cases;
    uint64_t violation_count;
    uint64_t flash_operations_per_update;
};

static void expect_summary(const struct expected_summary *expected,
                           const struct scan_summary *summary)
{
    TEST_ASSERT_EQUAL_UINT64(expected->record_count, summary->record_count);
    TEST_ASSERT_EQUAL_UINT64(expected->clean_cut_cases, summary->clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(expected->torn_program_cases, summary->torn_program_cases);
    TEST_ASSERT_EQUAL_UINT64(expected->torn_erase_cases, summary->torn_erase_cases);
    TEST_ASSERT_EQUAL_UINT64(expected->weak_sector_cases, summary->weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(expected->nested_recovery_cases, summary->nested_recovery_cases);
    TEST_ASSERT_EQUAL_UINT64(expected->violation_count, summary->violation_count);
    TEST_ASSERT_EQUAL_UINT64(expected->flash_operations_per_update,
                             summary->flash_operations_per_update);
    TEST_ASSERT_EQUAL_UINT64(0U, summary->skipped_target_count);
    TEST_ASSERT_FALSE(summary->preload_not_reached);
}

/* Runs the campaign of `config` into a temporary stream, which the caller closes. */
static FILE *run_zms_campaign(const struct scan_config *config, struct scan_summary *summary_out)
{
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_campaign(zms_scan_target(), config, output, summary_out));
    return output;
}

/* The 8 records of the plain campaign: two clean cuts and a torn program at each of the 2
 * operations, the weak-sector case and the nested recovery case.
 * - Cut 442 after the data and cut 443 before the ATE: the store holds the old value, and the write
 *   probe programs over the update's data (recovery_not_writable).
 * - Torn program at 442, [3,...]: 3 data bytes complete and the fourth is partly programmed; the
 *   probe programs over them.
 * - Torn program at 443, [13,...]: 13 of the 16 ATE bytes complete, so the ATE's CRC fails
 *   (zms_ate_crc8_check, zms.c:421-433); the old value stays and the probe programs over the data.
 * - Cut 442 before the data and cut 443 after the ATE leave a complete state; the nested recovery
 *   case cuts the first mount after cut 442, and the second mount finds the old value.
 * - The weak-sector case is a stress case: it marks every sector weak at once, a state that one
 *   power cut does not produce. ZMS does not read back what it programs (zms_flash_al_wrt,
 *   zms.c:195-232), so the accepted update holds other bytes (confirmed_write_missing).
 * - The weak-sector index, 749, is the operation after its mount: the 441 operations above, 16
 *   marking erases, and a mount of 291 operations. The mount's walk stops after the old value's
 *   slot (zms.c:643, 251 reads), and its free-slot loop reads two slots (zms.c:1331). */
static const char plain_campaign_records[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"zms\",\"workload_seed\":53"
    "9365400,\"cut_operation_index\":442,\"fault_model\":\"clean_cut\",\"choice_sequence\":[0],\"vi"
    "olation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n{\"schem"
    "a_version\":1,\"record_type\":\"scan_result\",\"library\":\"zms\",\"workload_seed\":539365400,"
    "\"cut_operation_index\":442,\"fault_model\":\"clean_cut\",\"choice_sequence\":[1],\"violation_"
    "rule\":\"recovery_not_writable\",\"details\":\"store could not write, read back and remove the"
    " probe key\"}\n{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"zms\",\"wor"
    "kload_seed\":539365400,\"cut_operation_index\":442,\"fault_model\":\"torn_program\",\"choice_s"
    "equence\":[3,2,0,1,2,2,1,1,0],\"violation_rule\":\"recovery_not_writable\",\"details\":\"store"
    " could not write, read back and remove the probe key\"}\n{\"schema_version\":1,\"record_type\""
    ":\"scan_result\",\"library\":\"zms\",\"workload_seed\":539365400,\"cut_operation_index\":443,"
    "\"fault_model\":\"clean_cut\",\"choice_sequence\":[0],\"violation_rule\":\"recovery_not_writab"
    "le\",\"details\":\"store could not write, read back and remove the probe key\"}\n{\"schema_ver"
    "sion\":1,\"record_type\":\"scan_result\",\"library\":\"zms\",\"workload_seed\":539365400,\"cut"
    "_operation_index\":443,\"fault_model\":\"clean_cut\",\"choice_sequence\":[1],\"violation_rule"
    "\":null,\"details\":\"recovered state matches a complete update state\"}\n{\"schema_version\":"
    "1,\"record_type\":\"scan_result\",\"library\":\"zms\",\"workload_seed\":539365400,\"cut_operat"
    "ion_index\":443,\"fault_model\":\"torn_program\",\"choice_sequence\":[13,0,0,0,0,2,1,0,1,0,1,1"
    ",1,0,0,0,1],\"violation_rule\":\"recovery_not_writable\",\"details\":\"store could not write, "
    "read back and remove the probe key\"}\n{\"schema_version\":1,\"record_type\":\"scan_result\","
    "\"library\":\"zms\",\"workload_seed\":539365400,\"cut_operation_index\":749,\"fault_model\":\""
    "weak_sector\",\"choice_sequence\":[1,2,1,1,1,1,0,1,0,1,1,0,2,1,2,1,1,0,0,0,1,2,0,0,0,2,0,2,0,2"
    ",2,1,0,2,2,2,0,1,0,1,2,2,1,1,0,1,0,0,0,1,0,2,2,1,0,0,2,2,0,0,0,2,0,2,1,1,0,1,1,1,0,1,1,1,2,1,2"
    ",1,1,2,1,1,1,2,0,2,0,1,0,0,2,1,0,0,0,1,0,1,0,1,1,2,0,0,1,1,1,0,2,2,0,0,0,2,1,1,2,1,2,2,2,0,2,1"
    ",0,1,2,0,1,2,1,1,1,1,2,0,1,1,2,0,2,0,1,0,2,0,1,1,0,2,0,2,0,2,2,2,1,2,0,2,0,2,1,0,1,1,0,2,2,2,1"
    ",0,1,2,1,2,2,1,2,2,1,0,1,0,0,2,2,1,1,0,0,1,0,0,0,1,1,0,1,1,0,1,1,1,1,1,1,0,1,0,1,0,0,1,0,1,1,0"
    ",1,0,1,1,0,1,0,1,1,1,1],\"violation_rule\":\"confirmed_write_missing\",\"details\":\"committed"
    " update differs from the expected state\"}\n{\"schema_version\":1,\"record_type\":\"scan_resul"
    "t\",\"library\":\"zms\",\"workload_seed\":539365400,\"cut_operation_index\":442,\"fault_model"
    "\":\"clean_cut\",\"choice_sequence\":[0,0],\"violation_rule\":null,\"details\":\"nested recove"
    "ry cut interrupted first mount; retry restored atomic state\"}\n";

static void test_campaign_finds_the_unchecked_data_area_and_the_weak_sector_stress_case(void)
{
    const struct scan_config config = zms_campaign_config(false, false);
    const struct expected_summary expected = {8U, 4U, 2U, 0U, 1U, 1U, 5U, 2U};
    struct scan_summary summary = {0};
    FILE *output = run_zms_campaign(&config, &summary);
    expect_stream_text(output, plain_campaign_records);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    expect_summary(&expected, &summary);
}

/* The 6 records of the retry campaign. A retried put programs the same data at the same address as
 * the interrupted one (zms.c:651-653), and the old byte AND the same byte is that byte, so every
 * clean cut ends with the new value. The torn ATE at 443 is not erased, so the mount moves the next
 * ATE slot past it (zms.c:1371). The torn data program at 442, [3,2,0,1,2,2,...], leaves unstable
 * bits (choice 2) in its fourth byte; a program does not settle them (docs/fault-model.md, "Program
 * over an unstable bit"), so the retried value reads back wrong (confirmed_write_missing). */
static const char retry_campaign_records[] =
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"zms\",\"workload_see"
    "d\":539365400,\"cut_operation_index\":442,\"fault_model\":\"clean_cut\",\"choice_sequence\":[0"
    "],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new state"
    "\"}\n{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"zms\",\"workloa"
    "d_seed\":539365400,\"cut_operation_index\":442,\"fault_model\":\"clean_cut\",\"choice_sequence"
    "\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new s"
    "tate\"}\n{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"zms\",\"wor"
    "kload_seed\":539365400,\"cut_operation_index\":442,\"fault_model\":\"torn_program\",\"choice_s"
    "equence\":[3,2,0,1,2,2,1,1,0],\"violation_rule\":\"confirmed_write_missing\",\"details\":\"ret"
    "ried update does not hold the new value\"}\n{\"schema_version\":1,\"record_type\":\"scan_retry"
    "_result\",\"library\":\"zms\",\"workload_seed\":539365400,\"cut_operation_index\":443,\"fault_"
    "model\":\"clean_cut\",\"choice_sequence\":[0],\"violation_rule\":null,\"details\":\"retried up"
    "date committed; state matches the new state\"}\n{\"schema_version\":1,\"record_type\":\"scan_r"
    "etry_result\",\"library\":\"zms\",\"workload_seed\":539365400,\"cut_operation_index\":443,\"fa"
    "ult_model\":\"clean_cut\",\"choice_sequence\":[1],\"violation_rule\":null,\"details\":\"retrie"
    "d update committed; state matches the new state\"}\n{\"schema_version\":1,\"record_type\":\"sc"
    "an_retry_result\",\"library\":\"zms\",\"workload_seed\":539365400,\"cut_operation_index\":443,"
    "\"fault_model\":\"torn_program\",\"choice_sequence\":[13,0,0,0,0,2,1,0,1,0,1,1,1,0],\"violatio"
    "n_rule\":null,\"details\":\"retried update committed; state matches the new state\"}\n";

static void test_retry_campaign_finds_only_the_torn_data_program(void)
{
    const struct scan_config config = zms_campaign_config(true, false);
    const struct expected_summary expected = {6U, 4U, 2U, 0U, 0U, 0U, 1U, 2U};
    struct scan_summary summary = {0};
    FILE *output = run_zms_campaign(&config, &summary);
    expect_stream_text(output, retry_campaign_records);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    expect_summary(&expected, &summary);
}

/* Measures the update of the preloaded campaign after `filler_put_count` filler puts. The caller
 * frees the operations of the trace. */
static struct scan_update_trace measure_update_after(uint32_t filler_put_count)
{
    const struct scan_campaign campaign = {.target = zms_scan_target(),
                                           .geometry = zms_layout,
                                           .filler_put_count = filler_put_count,
                                           .preload_before_update = true};
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U, false};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_measure_update(&campaign, UINT64_C(0x20261018), &trace));
    return trace;
}

/* Counts the operations of `kind` in `trace` at `address_bytes`; an address of UINT64_MAX counts
 * every operation of that kind. */
static size_t count_trace_operations(const struct scan_update_trace *trace,
                                     enum fsim_trace_operation kind, uint64_t address_bytes)
{
    size_t count = 0U;
    for (size_t index = 0U; index < trace->count; ++index) {
        const struct scan_update_operation *operation = &trace->operations[index];
        if (operation->kind == kind &&
            (address_bytes == UINT64_MAX || operation->address_bytes == address_bytes)) {
            ++count;
        }
    }
    return count;
}

/* A put fits in the open sector while its ATE slot is at least its data's end plus 32 bytes, its
 * data and an ATE kept free for a delete (zms.c:1661-1668, 1688-1690). The empty ATE takes offset
 * 4080, the close ATE 4064 and the gc-done ATE 4048, so the first ATE slot is 4032 (zms.c:636); put
 * m (from 1) has its ATE slot at 4032 - 16(m - 1) and its data end at 16(m - 1), so puts 1 to 126
 * fit and put 127 closes sector 0. The update follows the old value and the filler puts, so it is
 * put 127 after 125 filler puts, and put 126, which erases nothing, after 124. */
static void test_preload_plan_of_zms_is_the_smallest_count_that_erases(void)
{
    const struct scan_config config = zms_campaign_config(false, true);
    struct scan_preload_plan plan = {false, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(zms_scan_target(), &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(125U, plan.filler_put_count);
    struct scan_update_trace before = measure_update_after(124U);
    struct scan_update_trace planned = measure_update_after(125U);
    const size_t erases_before =
        count_trace_operations(&before, FSIM_TRACE_OPERATION_ERASE, UINT64_MAX);
    const size_t erases_planned =
        count_trace_operations(&planned, FSIM_TRACE_OPERATION_ERASE, UINT64_MAX);
    free(before.operations);
    free(planned.operations);
    TEST_ASSERT_EQUAL_UINT(0U, erases_before);
    /* The planned update erases sector 1, where it goes on, and sector 2, which zms_gc erases after
     * it finds sector 2 not closed (zms.c:1044-1046, 1136). */
    TEST_ASSERT_EQUAL_UINT(2U, erases_planned);
}

/* The preloaded update closes sector 0 and goes on in sector 1, the site that the preload exists
 * for. Its 274 operations (operations 692 to 965 of the flash): a garbage ATE at 2016, the one free
 * slot (zms_sector_close, zms.c:755-760); the close ATE at 4064; two reads of the cycle of sector 1
 * (zms.c:770, 1009); the erase of sector 1 and its 128 reads (zms.c:1012); two reads and the empty
 * ATE of sector 1 at 8176 (zms.c:1017); three reads (zms.c:1024, 1039); the gc-done ATE at 8144
 * (zms.c:1130); the erase of sector 2 and its 128 reads; two reads and the empty ATE of sector 2 at
 * 12272 (zms.c:1144); the data at 4096 and the ATE at 8128. */
static void test_preloaded_zms_update_closes_sector_zero_and_writes_into_sector_one(void)
{
    struct scan_update_trace planned = measure_update_after(125U);
    const size_t operations = planned.count;
    const size_t close_ates = count_trace_operations(&planned, FSIM_TRACE_OPERATION_PROGRAM, 4064U);
    const size_t sector_one_erases =
        count_trace_operations(&planned, FSIM_TRACE_OPERATION_ERASE, 4096U);
    const size_t data_programs =
        count_trace_operations(&planned, FSIM_TRACE_OPERATION_PROGRAM, 4096U);
    const size_t update_ates =
        count_trace_operations(&planned, FSIM_TRACE_OPERATION_PROGRAM, 8128U);
    const size_t programs =
        count_trace_operations(&planned, FSIM_TRACE_OPERATION_PROGRAM, UINT64_MAX);
    free(planned.operations);
    TEST_ASSERT_EQUAL_UINT(274U, operations);
    TEST_ASSERT_EQUAL_UINT(1U, close_ates);
    TEST_ASSERT_EQUAL_UINT(1U, sector_one_erases);
    TEST_ASSERT_EQUAL_UINT(1U, data_programs);
    TEST_ASSERT_EQUAL_UINT(1U, update_ates);
    TEST_ASSERT_EQUAL_UINT(7U, programs);
}

/* One violating record that a preloaded campaign writes. */
struct expected_violation {
    uint64_t cut_operation_index;
    const char *fault_model;
    /* The choice sequence as the record writes it; NULL for the torn erase at cut 696, whose
     * choices expect_torn_erase_choices checks. */
    const char *choice_sequence;
    const char *violation_rule;
    const char *details;
};

#define EXPECTED_VIOLATION_CAPACITY 288U
#define EXPECTED_RECORD_CAPACITY    1024U

struct expected_violations {
    struct expected_violation items[EXPECTED_VIOLATION_CAPACITY];
    size_t count;
};

static void add_violation(struct expected_violations *list, uint64_t cut_operation_index,
                          const char *fault_model, const char *choice_sequence,
                          const char *violation_rule, const char *details)
{
    if (list->count == EXPECTED_VIOLATION_CAPACITY) {
        TEST_FAIL_MESSAGE("the expected violations do not fit their list");
    }
    list->items[list->count] = (struct expected_violation){
        cut_operation_index, fault_model, choice_sequence, violation_rule, details};
    ++list->count;
}

#define NOT_WRITABLE_RULE    "recovery_not_writable"
#define NOT_WRITABLE_DETAILS "store could not write, read back and remove the probe key"
#define NOT_RETRIED_RULE     "confirmed_write_missing"
#define NOT_RETRIED_DETAILS  "retried update does not hold the new value"

/* Adds the violations of the cuts from the close ATE of sector 0 (operation 693) to the empty ATE
 * of sector 1 (operation 827), in the campaign's order: the clean cut before, the clean cut after,
 * then the torn operation. Between them sector 0 is closed and sector 1 holds no valid empty ATE.
 * The mount takes sector 1 as the open sector after the closed one (zms.c:1235-1249) and its cycle
 * from that invalid empty ATE (zms.c:1244), and a new ATE carries that cycle (zms.c:572). A lookup
 * checks an ATE against the cycle that zms_get_sector_cycle finds; with no valid empty ATE that is
 * 0 (zms.c:469-481, 901-907, 974), so no new entry is ever found. The trace of the clean cut before
 * operation 760 shows the probe programmed into sector 1, at 4096 and 8128.
 * - The torn close ATE, [13]: its last three bytes are 0xFF, as erased, so 13 complete bytes are
 *   the whole close ATE.
 * - The torn empty ATE, [4]: bytes 4 and on stay erased, so the offset and metadata are missing and
 *   the CRC fails.
 * - The torn erase of sector 1 at 696 fails the mount; its record is described at
 *   expect_torn_erase_choices. */
static void add_sector_change_violations(struct expected_violations *list, const char *rule,
                                         const char *details)
{
    for (uint64_t cut = 693U; cut <= 827U; ++cut) {
        if (cut != 693U) {
            add_violation(list, cut, "clean_cut", "[0]", rule, details);
        }
        if (cut != 827U) {
            add_violation(list, cut, "clean_cut", "[1]", rule, details);
        }
        if (cut == 693U) {
            add_violation(list, cut, "torn_program", "[13]", rule, details);
        }
        if (cut == 696U) {
            add_violation(list, cut, "torn_erase", NULL, "recovery_mount_failed",
                          "library did not mount after interruption");
        }
        if (cut == 827U) {
            add_violation(list, cut, "torn_program", "[4]", rule, details);
        }
    }
}

/* Fails the test when snprintf did not fit `capacity`. */
static void expect_formatted(int length, size_t capacity)
{
    if (length < 0 || (size_t)length >= capacity) {
        TEST_FAIL_MESSAGE("the expected record does not fit its buffer");
    }
}

/* Writes the fields of `expected` before its choice sequence, with `record_type`, into `buffer`. */
static void format_record_prefix(char *buffer, size_t capacity, const char *record_type,
                                 const struct expected_violation *expected)
{
    expect_formatted(
        snprintf(buffer, capacity,
                 "{\"schema_version\":1,\"record_type\":\"%s\",\"library\":\"zms\",\"workload_"
                 "seed\":539365400,\"cut_operation_index\":%" PRIu64
                 ",\"fault_model\":\"%s\",\"choice_sequence\":",
                 record_type, expected->cut_operation_index, expected->fault_model),
        capacity);
}

/* Writes the fields of `expected` after its choice sequence into `buffer`. */
static void format_record_suffix(char *buffer, size_t capacity,
                                 const struct expected_violation *expected)
{
    expect_formatted(snprintf(buffer, capacity, ",\"violation_rule\":\"%s\",\"details\":\"%s\"}\n",
                              expected->violation_rule, expected->details),
                     capacity);
}

/* Returns the FNV-1a digest, 64 bits, of `length` bytes of `text`. */
static uint64_t fnv1a_64(const char *text, size_t length)
{
    uint64_t digest = UINT64_C(0xCBF29CE484222325);
    for (size_t index = 0U; index < length; ++index) {
        digest ^= (uint8_t)text[index];
        digest *= UINT64_C(0x100000001B3);
    }
    return digest;
}

/* Reads the JSON array `text` of single-digit choices 0 to 2 into `values`, and returns its count.
 * Any other text fails the test. */
static size_t read_choice_array(const char *text, size_t length, uint8_t *values, size_t capacity)
{
    size_t count = 0U;
    if (length < 3U || text[0] != '[' || text[length - 1U] != ']') {
        TEST_FAIL_MESSAGE("the choice sequence is not an array");
    }
    for (size_t index = 1U; index + 1U < length; index += 2U) {
        const char separator = text[index + 1U];
        if (text[index] < '0' || text[index] > '2' || count == capacity ||
            (separator != ',' && index + 2U != length)) {
            TEST_FAIL_MESSAGE("the choice sequence holds a value other than 0, 1 or 2");
        }
        values[count] = (uint8_t)(text[index] - '0');
        ++count;
    }
    return count;
}

#define SECTOR_BITS 32768U
/* Room for the choices of the torn-erase record: twice the bits of a sector. */
#define CHOICE_CAPACITY    65536U
#define ATE_SLOT_BYTES     16U
#define BITS_PER_BYTE      8U
#define UNSTABLE_ERASE_BIT 2U

/* Counts the bits that the torn erase left unstable (choice 2) in the ATE slot at `offset` of
 * sector 1. */
static size_t unstable_bits_in_slot(const uint8_t *erase_choices, size_t offset)
{
    size_t count = 0U;
    for (size_t bit = offset * BITS_PER_BYTE; bit < (offset + ATE_SLOT_BYTES) * BITS_PER_BYTE;
         ++bit) {
        count += erase_choices[bit] == UNSTABLE_ERASE_BIT ? 1U : 0U;
    }
    return count;
}

/* The draws of the mount after the torn erase: one per unstable bit of each slot it reads. It reads
 * the close and empty ATEs of sector 1 (offsets 4064 and 4080, zms.c:1238), the 252 slots from 4032
 * down to 16 (zms_recover_last_ate, zms.c:643-658), and the 253 slots from 4032 down to 0 of the
 * free-slot loop (zms.c:1331-1372). The trace of the replayed case reads exactly these 507 slots,
 * operations 699 to 1205. */
static size_t modelled_mount_draws(const uint8_t *erase_choices)
{
    size_t draws =
        unstable_bits_in_slot(erase_choices, 4064U) + unstable_bits_in_slot(erase_choices, 4080U);
    for (size_t offset = 16U; offset <= 4032U; offset += ATE_SLOT_BYTES) {
        draws += unstable_bits_in_slot(erase_choices, offset);
    }
    for (size_t offset = 0U; offset <= 4032U; offset += ATE_SLOT_BYTES) {
        draws += unstable_bits_in_slot(erase_choices, offset);
    }
    return draws;
}

/* The torn erase of sector 1 at cut 696 (sector 1 was erased by the format) draws one choice per
 * bit of the sector, 32,768 (docs/fault-model.md, "Torn erase"), and 10,961 of them leave a bit
 * unstable. Every slot of sector 1 then reads not erased, so the free-slot loop walks down to the
 * data write address, the sector's start, and returns -ESPIPE there (zms.c:1365-1368): the mount
 * fails. The mount's unstable reads draw the other 21,680 choices, as modelled_mount_draws derives
 * them from the erase's choices. The digest pins the whole sequence of 54,448 choices. */
static void expect_torn_erase_choices(const char *text, size_t length)
{
    uint8_t *values = malloc(CHOICE_CAPACITY);
    TEST_ASSERT_NOT_NULL(values);
    const size_t count = read_choice_array(text, length, values, CHOICE_CAPACITY);
    if (count < SECTOR_BITS) {
        TEST_FAIL_MESSAGE("the torn erase draws fewer choices than the sector has bits");
    }
    const size_t mount_draws = modelled_mount_draws(values);
    free(values);
    TEST_ASSERT_EQUAL_size_t(54448U, count);
    TEST_ASSERT_EQUAL_size_t(21680U, mount_draws);
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0x95719618C55D7A96), fnv1a_64(text, length));
}

/* Asserts the line of the torn erase field by field: the fields before and after the choice
 * sequence as whole text, and the sequence through expect_torn_erase_choices. */
static void expect_torn_erase_line(const char *line, size_t length, const char *record_type,
                                   const struct expected_violation *expected)
{
    char prefix[EXPECTED_RECORD_CAPACITY];
    char suffix[EXPECTED_RECORD_CAPACITY];
    format_record_prefix(prefix, sizeof(prefix), record_type, expected);
    format_record_suffix(suffix, sizeof(suffix), expected);
    const size_t prefix_length = strlen(prefix);
    const size_t suffix_length = strlen(suffix);
    if (length < prefix_length + suffix_length) {
        TEST_FAIL_MESSAGE("the torn-erase record is shorter than its fields");
    }
    TEST_ASSERT_EQUAL_STRING_LEN(prefix, line, prefix_length);
    TEST_ASSERT_EQUAL_STRING_LEN(suffix, line + length - suffix_length, suffix_length);
    expect_torn_erase_choices(line + prefix_length, length - prefix_length - suffix_length);
}

/* Asserts that `line` is the whole record of `expected` with `record_type`. */
static void expect_violation_line(const char *line, size_t length, const char *record_type,
                                  const struct expected_violation *expected)
{
    char prefix[EXPECTED_RECORD_CAPACITY];
    char suffix[EXPECTED_RECORD_CAPACITY];
    char record[EXPECTED_RECORD_CAPACITY];
    format_record_prefix(prefix, sizeof(prefix), record_type, expected);
    format_record_suffix(suffix, sizeof(suffix), expected);
    expect_formatted(
        snprintf(record, sizeof(record), "%s%s%s", prefix, expected->choice_sequence, suffix),
        sizeof(record));
    TEST_ASSERT_EQUAL_size_t(strlen(record), length);
    TEST_ASSERT_EQUAL_STRING_LEN(record, line, length);
}

/* Asserts that the violating records of `output`, in their order, are those of `expected`, and that
 * `passing_count` records violate no rule. */
static void expect_violations(FILE *output, const char *record_type,
                              const struct expected_violations *expected,
                              unsigned long passing_count)
{
    size_t index = 0U;
    TEST_ASSERT_EQUAL_UINT(passing_count,
                           stream_count_lines_with_field(output, "violation_rule", "null"));
    char *text = stream_copy(output);
    for (const char *line = text; *line != '\0'; line += stream_line_length(line)) {
        const size_t length = stream_line_length(line);
        if (stream_find_in_line(line, length, "\"violation_rule\":null") != NULL) {
            continue;
        }
        if (index == expected->count) {
            TEST_FAIL_MESSAGE("the campaign wrote more violating records than expected");
        }
        const struct expected_violation *item = &expected->items[index];
        ++index;
        if (item->choice_sequence == NULL) {
            expect_torn_erase_line(line, length, record_type, item);
        } else {
            expect_violation_line(line, length, record_type, item);
        }
    }
    free(text);
    TEST_ASSERT_EQUAL_size_t(expected->count, index);
}

static struct expected_violations expected_list;

/* The preloaded campaign writes 559 records: two clean cuts at each of the 274 operations, the 7
 * programs and the 2 erases torn, the weak-sector case and the nested recovery case. Its 275
 * violations, in order:
 * - 270 clean cuts and torn programs from the close ATE of sector 0 to the empty ATE of sector 1
 *   (add_sector_change_violations), and the torn erase of sector 1;
 * - cut 964 after the data at 4096, cut 965 before its ATE, and the torn ATE at 965, [0,...], of
 *   which no byte completes: data that no ATE names at the data write address, so the probe
 *   programs over it, as in the plain campaign (recovery_not_writable);
 * - the weak-sector stress case, at the operation after its mount: 691 operations (the plain 441
 *   and two programs for each filler put), 16 marking erases, and 166 for the mount, whose walk
 *   stops after the 126 slots of the old value and the filler puts (zms.c:643).
 * The other 284 records pass. The clean cuts at 692, the garbage ATE of all 0xFF bytes, and 693
 * before the close ATE leave sector 0 open. From cut 827 after the empty ATE of sector 1 to cut
 * 963, sector 1 has a valid empty ATE. Cut 964 before the data and cut 965 after the ATE leave a
 * complete state. The torn programs at 692, 831, 963 and 964, the torn erase of sector 2 at 832 and
 * the nested recovery case pass as well. */
static void test_preloaded_campaign_finds_the_sector_change_and_the_unchecked_data_area(void)
{
    const struct scan_config config = zms_campaign_config(false, true);
    const struct expected_summary expected = {559U, 548U, 7U, 2U, 1U, 1U, 275U, 274U};
    struct scan_summary summary = {0};
    expected_list.count = 0U;
    add_sector_change_violations(&expected_list, NOT_WRITABLE_RULE, NOT_WRITABLE_DETAILS);
    add_violation(&expected_list, 964U, "clean_cut", "[1]", NOT_WRITABLE_RULE,
                  NOT_WRITABLE_DETAILS);
    add_violation(&expected_list, 965U, "clean_cut", "[0]", NOT_WRITABLE_RULE,
                  NOT_WRITABLE_DETAILS);
    add_violation(&expected_list, 965U, "torn_program", "[0,2,0,1,0,1,1,1,1,1,0,1,1,1,1]",
                  NOT_WRITABLE_RULE, NOT_WRITABLE_DETAILS);
    add_violation(&expected_list, 874U, "weak_sector",
                  "[1,2,1,1,1,1,0,1,0,1,1,0,2,1,2,1,1,0,0,0,1,2,0,0,0,2,0,2,0,2,2,1,0,"
                  "2,2,2,0,1,0,1,2,2,1,1,0,1,0,0,0,1,0,2,1,0,0,1,1,0,1,1,1,0,1,1,0,1]",
                  "confirmed_write_missing", "committed update differs from the expected state");
    FILE *output = run_zms_campaign(&config, &summary);
    expect_violations(output, "scan_preload_result", &expected_list, 284UL);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    expect_summary(&expected, &summary);
}

/* The preloaded retry campaign writes 557 records, the 559 above without the weak-sector and nested
 * cases. Its 272 violations, in order:
 * - the 270 cuts from the close ATE of sector 0 to the empty ATE of sector 1: the retried put
 *   returns OK, but its ATE is never found, so the store keeps the old value
 *   (confirmed_write_missing); and the torn erase of sector 1;
 * - the torn data program at 964, [0,1,0,2,...]: no byte completes and the first byte gets an
 *   unstable bit (choice 2). The retried put programs its data at 4096 again, which does not settle
 *   that bit, so each mount reads it anew and the second cold mount differs (mount_divergence).
 * The retried put writes the same bytes over the data that cut 964 or 965 left without its ATE, so
 * those cuts pass, as in the retry campaign; the other 285 records pass. */
static void test_preloaded_retry_campaign_finds_the_sector_change_and_an_unstable_data_bit(void)
{
    const struct scan_config config = zms_campaign_config(true, true);
    const struct expected_summary expected = {557U, 548U, 7U, 2U, 0U, 0U, 272U, 274U};
    struct scan_summary summary = {0};
    expected_list.count = 0U;
    add_sector_change_violations(&expected_list, NOT_RETRIED_RULE, NOT_RETRIED_DETAILS);
    add_violation(&expected_list, 964U, "torn_program", "[0,1,0,2,0,1,0]", "mount_divergence",
                  "second cold mount differs from the first");
    FILE *output = run_zms_campaign(&config, &summary);
    expect_violations(output, "scan_preload_retry_result", &expected_list, 285UL);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    expect_summary(&expected, &summary);
}

/* The flash layouts of the STM32F407 boards that the target takes: four sectors of 16 Kbytes, and
 * seven sectors of 128 Kbytes. Both are read and programmed byte by byte. */
static const struct fsim_geometry zms_stm32_16k_layout = {.sector_size_bytes = 16384U,
                                                          .sector_count = 4U,
                                                          .read_unit_bytes = 1U,
                                                          .program_unit_bytes = 1U};
static const struct fsim_geometry zms_stm32_128k_layout = {.sector_size_bytes = 131072U,
                                                           .sector_count = 7U,
                                                           .read_unit_bytes = 1U,
                                                           .program_unit_bytes = 1U};

static void test_zms_scan_target_takes_the_stm32f407_layouts(void)
{
    TEST_ASSERT_TRUE(zms_scan_target()->supports_geometry(&zms_stm32_16k_layout));
    TEST_ASSERT_TRUE(zms_scan_target()->supports_geometry(&zms_stm32_128k_layout));
}

/* The target refuses a layout that differs from an STM32F407 layout in one parameter: a sector
 * count, a sector size or the program unit. */
static void test_zms_scan_target_refuses_layouts_next_to_the_stm32f407_layouts(void)
{
    const struct scan_target *target = zms_scan_target();
    const struct fsim_geometry more_16k_sectors = {.sector_size_bytes = 16384U,
                                                   .sector_count = 5U,
                                                   .read_unit_bytes = 1U,
                                                   .program_unit_bytes = 1U};
    const struct fsim_geometry smaller_16k_sectors = {.sector_size_bytes = 8192U,
                                                      .sector_count = 4U,
                                                      .read_unit_bytes = 1U,
                                                      .program_unit_bytes = 1U};
    const struct fsim_geometry more_128k_sectors = {.sector_size_bytes = 131072U,
                                                    .sector_count = 8U,
                                                    .read_unit_bytes = 1U,
                                                    .program_unit_bytes = 1U};
    const struct fsim_geometry word_program_16k = {.sector_size_bytes = 16384U,
                                                   .sector_count = 4U,
                                                   .read_unit_bytes = 1U,
                                                   .program_unit_bytes = 4U};
    TEST_ASSERT_FALSE(target->supports_geometry(&more_16k_sectors));
    TEST_ASSERT_FALSE(target->supports_geometry(&smaller_16k_sectors));
    TEST_ASSERT_FALSE(target->supports_geometry(&more_128k_sectors));
    TEST_ASSERT_FALSE(target->supports_geometry(&word_program_16k));
}

/* Formats the store on a fresh device of `layout`, puts the key 0b 0c 0d 0e with the value a5 5a
 * 01, then destroys the store, creates and mounts it again on the same device, and reads the value
 * back. */
static void expect_round_trip_on_layout(const struct fsim_geometry *layout)
{
    const uint8_t key[4] = {0x0bU, 0x0cU, 0x0dU, 0x0eU};
    const uint8_t value[3] = {0xa5U, 0x5aU, 0x01U};
    uint8_t read_value[3] = {0U, 0U, 0U};
    size_t read_length = 0U;
    const struct scan_target *target = zms_scan_target();
    struct fsim_device *device = NULL;
    void *adapter = NULL;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(layout, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->create(device, &adapter));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->format_and_mount(adapter));
    struct kv_store store = target->as_store(adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    target->destroy(adapter);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->create(device, &adapter));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->mount(adapter));
    store = target->as_store(adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), read_value,
                                                  sizeof(read_value), &read_length));
    TEST_ASSERT_EQUAL_UINT(3U, read_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, read_value, sizeof(value));
    target->destroy(adapter);
    fsim_device_destroy(device);
}

static void test_zms_store_round_trips_a_literal_value_on_the_16k_stm32f407_layout(void)
{
    expect_round_trip_on_layout(&zms_stm32_16k_layout);
}

static void test_zms_store_round_trips_a_literal_value_on_the_128k_stm32f407_layout(void)
{
    expect_round_trip_on_layout(&zms_stm32_128k_layout);
}

/* Returns a copy of `text` in which the number after each cut_operation_index field is replaced by
 * 0. The caller frees the copy. */
static char *mask_cut_indices(const char *text)
{
    static const char field[] = "\"cut_operation_index\":";
    const size_t field_length = sizeof(field) - 1U;
    const size_t text_length = strlen(text);
    char *masked = malloc(text_length + 1U);
    size_t read = 0U;
    size_t written = 0U;
    if (masked == NULL) {
        TEST_FAIL_MESSAGE("malloc failed");
        return NULL;
    }
    while (read < text_length) {
        if (strncmp(text + read, field, field_length) == 0) {
            memcpy(masked + written, field, field_length);
            written += field_length;
            read += field_length;
            while (read < text_length && text[read] >= '0' && text[read] <= '9') {
                ++read;
            }
            masked[written++] = '0';
        } else {
            masked[written++] = text[read++];
        }
    }
    masked[written] = '\0';
    return masked;
}

/* The records of the stream equal the records of the plain campaign on 16 sectors of 4096 bytes in
 * every field except the cut index, which is the operation index of the update on this layout. */
static void expect_plain_records_except_cut_indices(FILE *output)
{
    char *actual = stream_copy(output);
    char *masked_actual = mask_cut_indices(actual);
    char *masked_expected = mask_cut_indices(plain_campaign_records);
    TEST_ASSERT_EQUAL_STRING(masked_expected, masked_actual);
    free(masked_expected);
    free(masked_actual);
    free(actual);
}

/* The campaign of seed 0x20261018 on the 16-Kbyte layout. Its records are those of the plain
 * campaign on 16 sectors of 4096 bytes, with the cut indices of this layout: the 4 records at the
 * data operation (1558), the 3 at the ATE operation (1559) and the weak-sector case (2597), where
 * the 4096 layout has them at 442, 443 and 749 (plain_campaign_records). */
static void test_zms_campaign_on_the_16k_layout_matches_the_plain_campaign(void)
{
    const struct scan_config config = {.flash_geometry = zms_stm32_16k_layout,
                                       .workload_seed = UINT64_C(0x20261018)};
    const struct expected_summary expected = {8U, 4U, 2U, 0U, 1U, 1U, 5U, 2U};
    struct scan_summary summary = {0};
    FILE *output = run_zms_campaign(&config, &summary);
    expect_plain_records_except_cut_indices(output);
    TEST_ASSERT_EQUAL_UINT64(4U,
                             stream_count_lines_with_field(output, "cut_operation_index", "1558"));
    TEST_ASSERT_EQUAL_UINT64(3U,
                             stream_count_lines_with_field(output, "cut_operation_index", "1559"));
    TEST_ASSERT_EQUAL_UINT64(1U,
                             stream_count_lines_with_field(output, "cut_operation_index", "2597"));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    expect_summary(&expected, &summary);
}

/* The campaign of seed 0x20261018 on the 128-Kbyte layout, with the same records as the 16-Kbyte
 * layout at the cut indices 12319 (4 records), 12320 (3 records) and 20535 (the weak-sector case).
 */
static void test_zms_campaign_on_the_128k_layout_matches_the_plain_campaign(void)
{
    const struct scan_config config = {.flash_geometry = zms_stm32_128k_layout,
                                       .workload_seed = UINT64_C(0x20261018)};
    const struct expected_summary expected = {8U, 4U, 2U, 0U, 1U, 1U, 5U, 2U};
    struct scan_summary summary = {0};
    FILE *output = run_zms_campaign(&config, &summary);
    expect_plain_records_except_cut_indices(output);
    TEST_ASSERT_EQUAL_UINT64(4U,
                             stream_count_lines_with_field(output, "cut_operation_index", "12319"));
    TEST_ASSERT_EQUAL_UINT64(3U,
                             stream_count_lines_with_field(output, "cut_operation_index", "12320"));
    TEST_ASSERT_EQUAL_UINT64(1U,
                             stream_count_lines_with_field(output, "cut_operation_index", "20535"));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    expect_summary(&expected, &summary);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_scan_target_is_named_zms);
    RUN_TEST(test_scan_target_supports_only_the_flash_layout);
    RUN_TEST(test_scan_target_supports_the_word_program_and_the_small_sector_geometries);
    RUN_TEST(test_create_refuses_a_device_that_reads_sixteen_bytes);
    RUN_TEST(test_format_and_mount_reports_a_device_error_when_its_first_erase_is_cut);
    RUN_TEST(test_mount_reports_a_device_error_when_its_first_read_is_cut);
    RUN_TEST(test_store_addresses_an_entry_by_all_four_bytes_of_its_key);
    RUN_TEST(test_store_refuses_the_reserved_id_and_accepts_the_id_below_it);
    RUN_TEST(test_campaign_finds_the_unchecked_data_area_and_the_weak_sector_stress_case);
    RUN_TEST(test_retry_campaign_finds_only_the_torn_data_program);
    RUN_TEST(test_preload_plan_of_zms_is_the_smallest_count_that_erases);
    RUN_TEST(test_preloaded_zms_update_closes_sector_zero_and_writes_into_sector_one);
    RUN_TEST(test_preloaded_campaign_finds_the_sector_change_and_the_unchecked_data_area);
    RUN_TEST(test_preloaded_retry_campaign_finds_the_sector_change_and_an_unstable_data_bit);
    RUN_TEST(test_zms_scan_target_takes_the_stm32f407_layouts);
    RUN_TEST(test_zms_scan_target_refuses_layouts_next_to_the_stm32f407_layouts);
    RUN_TEST(test_zms_store_round_trips_a_literal_value_on_the_16k_stm32f407_layout);
    RUN_TEST(test_zms_store_round_trips_a_literal_value_on_the_128k_stm32f407_layout);
    RUN_TEST(test_zms_campaign_on_the_16k_layout_matches_the_plain_campaign);
    RUN_TEST(test_zms_campaign_on_the_128k_layout_matches_the_plain_campaign);
    return UNITY_END();
}
