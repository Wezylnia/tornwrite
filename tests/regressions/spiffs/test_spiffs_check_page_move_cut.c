#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <maintenance/maintenance.h>
#include <maintenance/sample.h>
#include <scan/target.h>
#include <spiffs_kv/scan_target.h>
#include <unity.h>

#include "spiffs_kv_internal.h"

/* The page-move cut of test_spiffs_page_move_cut.c, replayed through the "spiffs_check"
 * configuration on the same flash and workload: the 16x4096-prog1 flash, the maintenance workload
 * of seed 0x5A88D1C3 with 24 keys, 300 operations and the weights 6, 6, 3, 2, 2, 3, 4, 3, 1.
 *
 * The default configuration reaches the page move of workload operation 107 with the choices
 * 3951, 0, 0: the cut before flash operation 3952, a clean cut, in the lookup-entry program of the
 * move. Under this configuration each mount runs the check, which takes flash operations of its
 * own, so the same flash operation count falls in a different workload operation. The choices
 * 6838, 0, 0 cut the same operation at the same offset: the cut before flash operation 6839, which
 * is 64 flash operations after the first flash operation of workload operation 107, as 3952 is in
 * the default configuration.
 * Its mount runs SPIFFS_check after the library's mount, so the store that the write probe sees has
 * been mended, and the sample reports no violation.
 *
 * The recorded choices 3951, 0, 0 cut another operation under this configuration: flash operation
 * 3952 falls in workload operation 54, which the test below names. */

#define VALUE_BYTES             16U
#define LOOKUP_ENTRY_OF_PAGE_11 8212U
#define PAGE_11_ADDRESS         11008U
#define PAGE_HEADER_BYTES       5U
#define SAMPLE_CHOICE_COUNT     3U

static const struct maintenance_config config = {
    .geometry = {.sector_size_bytes = 4096U,
                 .sector_count = 16U,
                 .read_unit_bytes = 1U,
                 .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x5A88D1C3),
    .key_count = 24U,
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

static const uint32_t recorded_choices[SAMPLE_CHOICE_COUNT] = {3951U, 0U, 0U};
static const uint32_t aligned_choices[SAMPLE_CHOICE_COUNT] = {6838U, 0U, 0U};

static const uint8_t probe_key[] = {0x18U, 0x00U, 0x00U, 0x00U};
static const uint8_t key_four[] = {0x04U, 0x00U, 0x00U, 0x00U};

/* What the hook sees at the write probe of the recovery: the store after the mount, which for this
 * configuration includes the check. */
struct probe_view {
    struct spiffs_kv *adapter;
    struct kv_store store;
    bool reached;
    uint8_t lookup_entry[2];
    uint8_t page_header[PAGE_HEADER_BYTES];
    s32_t info_status;
    u32_t info_total;
    u32_t info_used;
    enum kv_status key_four_status;
    size_t key_four_length;
    uint8_t key_four_value[VALUE_BYTES];
    enum kv_status put_status;
    enum kv_status get_status;
    size_t get_length;
    uint8_t get_value[VALUE_BYTES];
};

static struct probe_view view;

void setUp(void)
{
    memset(&view, 0, sizeof(view));
}

void tearDown(void)
{
}

static bool is_probe_key(const uint8_t *key, size_t key_length_bytes)
{
    return key_length_bytes == sizeof(probe_key) && memcmp(key, probe_key, sizeof(probe_key)) == 0;
}

static void read_key_four(enum kv_status *status_out, size_t *length_out, uint8_t *value_out)
{
    *status_out = view.store.get(view.store.context, key_four, sizeof(key_four), value_out,
                                 VALUE_BYTES, length_out);
}

static void observe_recovered_store(void)
{
    view.reached = true;
    TEST_ASSERT_EQUAL(FSIM_STATUS_OK, fsim_read(view.adapter->device, LOOKUP_ENTRY_OF_PAGE_11,
                                                view.lookup_entry, sizeof(view.lookup_entry)));
    TEST_ASSERT_EQUAL(FSIM_STATUS_OK, fsim_read(view.adapter->device, PAGE_11_ADDRESS,
                                                view.page_header, sizeof(view.page_header)));
    view.info_status = SPIFFS_info(&view.adapter->filesystem, &view.info_total, &view.info_used);
    read_key_four(&view.key_four_status, &view.key_four_length, view.key_four_value);
}

static enum kv_status hook_put(void *context, const uint8_t *key, size_t key_length_bytes,
                               const uint8_t *value, size_t value_length_bytes)
{
    const bool probe = is_probe_key(key, key_length_bytes);

    if (probe && !view.reached) {
        observe_recovered_store();
    }
    const enum kv_status status =
        view.store.put(context, key, key_length_bytes, value, value_length_bytes);
    if (probe) {
        view.put_status = status;
    }
    return status;
}

static enum kv_status hook_get(void *context, const uint8_t *key, size_t key_length_bytes,
                               uint8_t *value, size_t value_capacity_bytes,
                               size_t *value_length_out)
{
    const enum kv_status status = view.store.get(context, key, key_length_bytes, value,
                                                 value_capacity_bytes, value_length_out);
    if (is_probe_key(key, key_length_bytes) && view.reached) {
        view.get_status = status;
        if (status == KV_STATUS_OK) {
            view.get_length = *value_length_out;
            memcpy(view.get_value, value, *value_length_out);
        }
    }
    return status;
}

static const struct scan_target *real_target(void)
{
    return spiffs_check_scan_target();
}

static bool hook_supports_geometry(const struct fsim_geometry *geometry)
{
    return real_target()->supports_geometry(geometry);
}

static enum scan_status hook_create(struct fsim_device *device, void **adapter_out)
{
    const enum scan_status status = real_target()->create(device, adapter_out);

    if (status == SCAN_STATUS_OK) {
        view.adapter = *adapter_out;
    }
    return status;
}

static void hook_destroy(void *adapter)
{
    real_target()->destroy(adapter);
}

static enum scan_status hook_format_and_mount(void *adapter)
{
    return real_target()->format_and_mount(adapter);
}

static enum scan_status hook_mount(void *adapter)
{
    return real_target()->mount(adapter);
}

static struct kv_store hook_as_store(void *adapter)
{
    view.store = real_target()->as_store(adapter);
    struct kv_store store = view.store;
    store.put = hook_put;
    store.get = hook_get;
    return store;
}

static const struct scan_target hooked_target = {.name = "spiffs_check",
                                                 .supports_geometry = hook_supports_geometry,
                                                 .create = hook_create,
                                                 .destroy = hook_destroy,
                                                 .format_and_mount = hook_format_and_mount,
                                                 .mount = hook_mount,
                                                 .as_store = hook_as_store};

static void run_sample(const uint32_t *choices, struct maintenance_sample_outcome *outcome)
{
    struct choice_driver *driver = NULL;

    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK,
                      choice_create_prefix(choices, SAMPLE_CHOICE_COUNT, &driver));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run_sample(&hooked_target, &config, driver, outcome));
    choice_driver_destroy(driver);
}

/* The value of key 4 is the value of its second put, which the interrupted put replaces: the
 * workload puts key 4 at operations 15, 48 and 107, and a put has the generation of its operation
 * number, so the value has the generation 48 (0x30). wl_encode_value writes `WLV1`, the key id 4,
 * the generation 48 and the complement of 4 XOR 48 (~0x34 = 0xffffffcb), each little-endian. */
static const uint8_t key_four_value_literal[VALUE_BYTES] = {
    0x57U, 0x4CU, 0x56U, 0x31U, 0x04U, 0x00U, 0x00U, 0x00U,
    0x30U, 0x00U, 0x00U, 0x00U, 0xCBU, 0xFFU, 0xFFU, 0xFFU};

/* The probe value is wl_encode_value(24, 1): the probe key id is the key count, 24, and the probe's
 * generation is 1 (harness/maintenance/src/recovery.c, RECOVERY_PROBE_GENERATION). The words are
 * `WLV1`, 24 (0x18), 1 and the complement of 24 XOR 1 (~0x19 = 0xffffffe6), each little-endian. */
static const uint8_t probe_value_literal[VALUE_BYTES] = {0x57U, 0x4CU, 0x56U, 0x31U, 0x18U, 0x00U,
                                                         0x00U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U,
                                                         0xE6U, 0xFFU, 0xFFU, 0xFFU};

/* The total and used bytes that SPIFFS_info reports for the mended store. The check frees the
 * page of the interrupted move, which holds 251 data bytes (256 bytes less the 5-byte header), so
 * the used bytes are 251 below the 7781 of the unmended store in test_spiffs_page_move_cut.c. */
#define INFO_TOTAL_BYTES 52961U
#define INFO_USED_BYTES  7530U

static void expect_outcome_without_violation(const struct maintenance_sample_outcome *outcome,
                                             uint64_t cut_operation_index,
                                             uint64_t interrupted_operation)
{
    TEST_ASSERT_EQUAL_UINT64(cut_operation_index, outcome->cut_operation_index);
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_FAULT_CLEAN_CUT, outcome->fault_model);
    TEST_ASSERT_EQUAL_UINT64(interrupted_operation, outcome->interrupted_operation);
    TEST_ASSERT_NULL(outcome->rule);
    TEST_ASSERT_NOT_NULL(outcome->details);
    TEST_ASSERT_EQUAL_STRING(
        "recovered store passes the state check, mount determinism and the probe",
        outcome->details);
}

/* The cut of workload operation 107 under this configuration: the mount has run SPIFFS_check, so
 * the page move is mended before the probe reads the store, and the sample reports no violation. */
static void test_check_mount_mends_the_page_move_cut_before_the_probe(void)
{
    /* 0x0000 is SPIFFS_OBJ_ID_DELETED (spiffs_nucleus.h 141): the check marks the moved page
     * deleted, which is why the used bytes fall by one page. */
    static const uint8_t mended_lookup_entry[] = {0x00U, 0x00U};
    /* The flags are stored inverted: 0x7a has bit 7 cleared, which sets SPIFFS_PH_FLAG_DELET
     * (spiffs_nucleus.h 277), so the page is marked deleted; the unmended header has 0xfa. */
    static const uint8_t mended_page_header[PAGE_HEADER_BYTES] = {0x02U, 0x80U, 0x00U, 0x00U,
                                                                  0x7AU};
    struct maintenance_sample_outcome outcome;

    run_sample(aligned_choices, &outcome);
    expect_outcome_without_violation(&outcome, 6839U, 107U);
    TEST_ASSERT_EQUAL_INT(WL_OPERATION_PUT, outcome.interrupted_kind);
    maintenance_sample_outcome_destroy(&outcome);

    TEST_ASSERT_TRUE(view.reached);
    TEST_ASSERT_EQUAL_INT(0, view.info_status);
    TEST_ASSERT_EQUAL_UINT32(INFO_TOTAL_BYTES, view.info_total);
    TEST_ASSERT_EQUAL_UINT32(INFO_USED_BYTES, view.info_used);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(mended_lookup_entry, view.lookup_entry,
                                  sizeof(mended_lookup_entry));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(mended_page_header, view.page_header, sizeof(mended_page_header));
    TEST_ASSERT_EQUAL(KV_STATUS_OK, view.key_four_status);
    TEST_ASSERT_EQUAL_UINT64(VALUE_BYTES, view.key_four_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(key_four_value_literal, view.key_four_value, VALUE_BYTES);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, view.put_status);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, view.get_status);
    TEST_ASSERT_EQUAL_UINT64(VALUE_BYTES, view.get_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(probe_value_literal, view.get_value, VALUE_BYTES);
}

/* The recorded choices of the default regression, unchanged, under this configuration: flash
 * operation 3952 falls in workload operation 54, which is not a page move, so the sample reports no
 * violation. The check's reads at the earlier restarts move the later flash operations. */
static void test_recorded_choices_interrupt_another_operation_under_the_check_configuration(void)
{
    struct maintenance_sample_outcome outcome;

    run_sample(recorded_choices, &outcome);
    expect_outcome_without_violation(&outcome, 3952U, 54U);
    maintenance_sample_outcome_destroy(&outcome);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_check_mount_mends_the_page_move_cut_before_the_probe);
    RUN_TEST(test_recorded_choices_interrupt_another_operation_under_the_check_configuration);
    return UNITY_END();
}
