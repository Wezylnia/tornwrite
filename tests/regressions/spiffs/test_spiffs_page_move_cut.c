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

/* A power cut in the page move of a truncating open, replayed on the 16x4096-prog1 flash with the
 * maintenance workload of seed 0x5A88D1C3: 24 keys, 300 operations, the weights 6, 6, 3, 2, 2, 3,
 * 4, 3, 1 (get, put, delete, restart, collect, snapshot check, transaction begin, commit, abort).
 * The recorded sample is the choices 3951, 0, 0: the cut before flash operation 3952 of the
 * workload, a clean cut at which that operation, a program, does not start.
 *
 * Workload operation 107 is the third put of key 4. The adapter writes the record to the slot file
 * that is not current, here slot a, "/04000000.a", and opens it for truncation (SPIFFS_CREAT |
 * SPIFFS_TRUNC) because the file holds the record of the first put. spiffs_object_truncate deletes
 * the file's data page (spiffs_nucleus.c 1825) and then updates its object index header (1919 to
 * 1922), which moves the header page (1019) with spiffs_page_move as follows:
 * - it finds a free page, here page 11 at address 11008, by its lookup entry alone: the entry is
 *   free when it reads 0xffff, and the page's own bytes are not looked at (spiffs_obj_lu_find_free,
 *   spiffs_nucleus.c 449 to 480);
 * - it programs the 256 bytes of the page, flagged as an unfinalized used index page
 *   (spiffs_nucleus.c 837 to 842: the flags are 0xfa, the object id of the file is 0x8002);
 * - then it programs the lookup entry of the page, the 2 bytes at address 8212 (spiffs_nucleus.c
 *   849 to 854, 850 to 853 for the program).
 * The cut is between the last two programs. Page 11 holds a header, and its lookup entry is free.
 *
 * The recovery mounts the file system, and the write probe puts a new key. spiffs_object_create
 * finds page 11 free and programs its header over the page's bytes (spiffs_nucleus.c 925 to 955)
 * without an erase, so the probe's put returns OK and its get returns NOT_FOUND. SPIFFS_check
 * mends the page: its lookup consistency check finds a free lookup entry with a used header
 * (spiffs_check.c 182 to 241), and with it run before the probe the sample reports no violation.
 *
 * The library leaves that call to the user. spiffs.h 596 to 604 ties SPIFFS_check to SPIFFS_info
 * reporting more used than total bytes. The wiki FAQ of the library
 * (https://github.com/pellepl/spiffs/wiki/FAQ) says that the mount no longer runs the integrity
 * check and that the user invokes it ("How does spiffs handle powerlosses?"), for example at
 * start-up after a detected power loss ("When should I run SPIFFS_check?"). In this state
 * SPIFFS_info reports less used than total, and the probe's get returns NOT_FOUND, which is not one
 * of the error codes that the FAQ lists. The adapter never calls SPIFFS_check, so that the
 * comparison measures the default mount path of the library (docs/spiffs-adapter.md).
 *
 * The choice sequence is the shortest that reproduces the violation: the first choice is the cut,
 * and setting it to 0 moves the cut to the first operation of the workload, which reports no
 * violation; the second is the fault model, a clean cut; the third decides whether the operation
 * starts, and removing it leaves the replay without a choice. The steps of shrink_choice_sequence
 * therefore leave the sequence unchanged. The same cut with the third choice 1 lets the program of
 * the lookup entry complete and reports no violation. */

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
static const uint32_t neighbour_choices[SAMPLE_CHOICE_COUNT] = {3951U, 0U, 1U};

static const uint8_t probe_key[] = {0x18U, 0x00U, 0x00U, 0x00U};
static const uint8_t key_four[] = {0x04U, 0x00U, 0x00U, 0x00U};

/* What the hook sees at the write probe of the recovery. The probe's first put is the call that
 * puts the probe key, whose id is the key count. */
struct probe_view {
    struct spiffs_kv *adapter;
    struct kv_store store;
    bool check_before_probe;
    bool reached;
    uint8_t lookup_entry[2];
    uint8_t page_header[PAGE_HEADER_BYTES];
    s32_t info_status;
    u32_t info_total;
    u32_t info_used;
    enum kv_status key_four_status;
    size_t key_four_length;
    uint8_t key_four_value[VALUE_BYTES];
    s32_t check_status;
    enum kv_status key_four_status_after_check;
    size_t key_four_length_after_check;
    uint8_t key_four_value_after_check[VALUE_BYTES];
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
    if (view.check_before_probe) {
        view.check_status = SPIFFS_check(&view.adapter->filesystem);
        read_key_four(&view.key_four_status_after_check, &view.key_four_length_after_check,
                      view.key_four_value_after_check);
    }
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
    return spiffs_scan_target();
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

static const struct scan_target hooked_target = {.name = "spiffs",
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

/* The value of key 4 after the recovery is the value of its second put, the one that the
 * interrupted put replaces: the workload puts key 4 at operations 15, 48 and 107, and a put has the
 * generation of its operation number, so the value has the generation 48. wl_encode_value writes
 * `WLV1`, the key id 4, the generation 48 (0x30) and the complement of 4 XOR 48 (~0x34 =
 * 0xffffffcb), each little-endian. */
static const uint8_t key_four_value_literal[VALUE_BYTES] = {
    0x57U, 0x4CU, 0x56U, 0x31U, 0x04U, 0x00U, 0x00U, 0x00U,
    0x30U, 0x00U, 0x00U, 0x00U, 0xCBU, 0xFFU, 0xFFU, 0xFFU};

/* The probe value is wl_encode_value(24, 1): the probe key id is the key count, 24, and the probe's
 * generation is 1 (harness/maintenance/src/recovery.c, RECOVERY_PROBE_GENERATION). The words are
 * `WLV1`, 24 (0x18), 1 and the complement of 24 XOR 1 (~0x19 = 0xffffffe6), each little-endian. */
static const uint8_t probe_value_literal[VALUE_BYTES] = {0x57U, 0x4CU, 0x56U, 0x31U, 0x18U, 0x00U,
                                                         0x00U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U,
                                                         0xE6U, 0xFFU, 0xFFU, 0xFFU};

/* The estimate that the library ties to a power loss when used exceeds total (spiffs.h 596 to 604):
 * total is ((16 - 2) * (16 - 1) + 1) * (256 - 5) = 52,961, from the two spare blocks, the lookup
 * page of each block, the emergency page and the 251 data bytes of a page (spiffs_hydrogen.c 1133
 * to 1137). used is 31 allocated pages of 251 bytes (spiffs_hydrogen.c 1141), read from the run. */
#define INFO_TOTAL_BYTES 52961U
#define INFO_USED_BYTES  7781U

static void expect_page_move_cut_state(void)
{
    static const uint8_t free_lookup_entry[] = {0xFFU, 0xFFU};
    /* The object id 0x8002, span 0, and the flags 0xfa: used, not final, index. */
    static const uint8_t moved_page_header[PAGE_HEADER_BYTES] = {0x02U, 0x80U, 0x00U, 0x00U, 0xFAU};

    TEST_ASSERT_TRUE(view.reached);
    TEST_ASSERT_EQUAL_INT(0, view.info_status);
    TEST_ASSERT_EQUAL_UINT32(INFO_TOTAL_BYTES, view.info_total);
    TEST_ASSERT_EQUAL_UINT32(INFO_USED_BYTES, view.info_used);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(free_lookup_entry, view.lookup_entry, sizeof(free_lookup_entry));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(moved_page_header, view.page_header, sizeof(moved_page_header));
    TEST_ASSERT_EQUAL(KV_STATUS_OK, view.key_four_status);
    TEST_ASSERT_EQUAL_UINT64(VALUE_BYTES, view.key_four_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(key_four_value_literal, view.key_four_value, VALUE_BYTES);
}

/* On the default path the recovered store holds page 11's header and a free lookup entry, and the
 * probe's put succeeds but its get does not find the key. */
static void test_a_cut_between_the_page_and_its_lookup_entry_fails_the_write_probe(void)
{
    struct maintenance_sample_outcome outcome;

    run_sample(recorded_choices, &outcome);
    TEST_ASSERT_EQUAL_UINT64(3952U, outcome.cut_operation_index);
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_FAULT_CLEAN_CUT, outcome.fault_model);
    TEST_ASSERT_EQUAL_UINT64(107U, outcome.interrupted_operation);
    TEST_ASSERT_EQUAL_INT(WL_OPERATION_PUT, outcome.interrupted_kind);
    TEST_ASSERT_NOT_NULL(outcome.rule);
    TEST_ASSERT_EQUAL_STRING("recovery_not_writable", outcome.rule);
    TEST_ASSERT_NOT_NULL(outcome.details);
    TEST_ASSERT_EQUAL_STRING("store could not write, read back and remove the probe key",
                             outcome.details);
    maintenance_sample_outcome_destroy(&outcome);
    expect_page_move_cut_state();
    TEST_ASSERT_EQUAL(KV_STATUS_OK, view.put_status);
    TEST_ASSERT_EQUAL(KV_STATUS_NOT_FOUND, view.get_status);
    TEST_ASSERT_EQUAL_UINT64(0U, view.get_length);
}

/* With SPIFFS_check run on the recovered file system before the probe, the same sample reports no
 * violation: the probe's put and get succeed, and key 4 holds the same value before and after the
 * check. */
static void test_spiffs_check_before_the_probe_mends_the_page_move_cut(void)
{
    struct maintenance_sample_outcome outcome;

    view.check_before_probe = true;
    run_sample(recorded_choices, &outcome);
    TEST_ASSERT_EQUAL_UINT64(3952U, outcome.cut_operation_index);
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_FAULT_CLEAN_CUT, outcome.fault_model);
    TEST_ASSERT_EQUAL_UINT64(107U, outcome.interrupted_operation);
    TEST_ASSERT_EQUAL_INT(WL_OPERATION_PUT, outcome.interrupted_kind);
    TEST_ASSERT_NULL(outcome.rule);
    TEST_ASSERT_NOT_NULL(outcome.details);
    TEST_ASSERT_EQUAL_STRING(
        "recovered store passes the state check, mount determinism and the probe", outcome.details);
    maintenance_sample_outcome_destroy(&outcome);
    expect_page_move_cut_state();
    TEST_ASSERT_EQUAL_INT(0, view.check_status);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, view.key_four_status_after_check);
    TEST_ASSERT_EQUAL_UINT64(VALUE_BYTES, view.key_four_length_after_check);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(key_four_value_literal, view.key_four_value_after_check,
                                  VALUE_BYTES);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, view.put_status);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, view.get_status);
    TEST_ASSERT_EQUAL_UINT64(VALUE_BYTES, view.get_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(probe_value_literal, view.get_value, VALUE_BYTES);
}

/* The same cut with the third choice 1 lets the program of the lookup entry complete: the page is
 * listed, the probe's put and get succeed, and the sample reports no violation. */
static void test_the_neighbour_that_completes_the_lookup_entry_reports_no_violation(void)
{
    static const uint8_t listed_lookup_entry[] = {0x02U, 0x80U};
    struct maintenance_sample_outcome outcome;

    run_sample(neighbour_choices, &outcome);
    TEST_ASSERT_EQUAL_UINT64(3952U, outcome.cut_operation_index);
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_FAULT_CLEAN_CUT, outcome.fault_model);
    TEST_ASSERT_EQUAL_UINT64(107U, outcome.interrupted_operation);
    TEST_ASSERT_EQUAL_INT(WL_OPERATION_PUT, outcome.interrupted_kind);
    TEST_ASSERT_NULL(outcome.rule);
    TEST_ASSERT_NOT_NULL(outcome.details);
    TEST_ASSERT_EQUAL_STRING(
        "recovered store passes the state check, mount determinism and the probe", outcome.details);
    maintenance_sample_outcome_destroy(&outcome);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(listed_lookup_entry, view.lookup_entry,
                                  sizeof(listed_lookup_entry));
    TEST_ASSERT_EQUAL(KV_STATUS_OK, view.put_status);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, view.get_status);
    TEST_ASSERT_EQUAL_UINT64(VALUE_BYTES, view.get_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(probe_value_literal, view.get_value, VALUE_BYTES);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_cut_between_the_page_and_its_lookup_entry_fails_the_write_probe);
    RUN_TEST(test_spiffs_check_before_the_probe_mends_the_page_move_cut);
    RUN_TEST(test_the_neighbour_that_completes_the_lookup_entry_reports_no_violation);
    return UNITY_END();
}
