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

/* A torn delete whose flags byte reads 0xF8 at the lookups of one get of the check. The maintenance
 * workload is seed 0xC4B6F1D8, 24 keys, 300 operations, the weights 6, 6, 3, 2, 2, 3, 4, 3, 1 (get,
 * put, delete, restart, collect, snapshot check, transaction begin, commit, abort), on the
 * 16x4096-prog1 flash.
 *
 * Operation 114 deletes key 19. The adapter deletes a slot file with spiffs_page_delete, which
 * clears the index-deleted bit of the flags byte of the file's index header page in one one-byte
 * program (SPIFFS_PH_FLAG_IXDELE, bit 6: the flags are 0xF8 for a live file and 0xB8 for a deleted
 * one). The page starts at address 6656, so the flags are at 6660. The cut falls before that
 * program, flash operation 4302 of the workload, and tears it: the program completes no unit and
 * leaves the one bit that it changes, bit 6, unstable (docs/fault-model.md, "Torn program"). Each
 * read of the byte then draws one value, 1 for 0xF8 and 0 for 0xB8 (docs/fault-model.md, "Unstable
 * read").
 *
 * Of the library's reads of the byte, only the name lookup acts on it: it takes a page as the live
 * file when the flags are 0xF8 (spiffs_object_find_object_index_header_by_name_v, spiffs_nucleus.c
 * 1662 to 1666). The lookup runs in SPIFFS_stat and again in SPIFFS_open, which the adapter calls
 * one after the other for each slot (spiffs_kv_inspect_slot); spiffs_stat_pix (spiffs_hydrogen.c
 * 730), spiffs_object_open_by_page (spiffs_nucleus.c 1169) and spiffs_object_read (spiffs_nucleus.c
 * 1992) read the same page and take its size and name, not its flags.
 *
 * The oracle checks the cut by reading each tracked key once and comparing that one set of reads
 * with the state before the delete and with the state after it (oracle_check_cut_atomicity). The
 * gets of the keys before key 19 draw at positions 4 to 48, and the get of key 19 draws from
 * position 49 on:
 * - when both lookups read 0xF8 the get finds the key and returns its value, which is the state
 *   before the delete, so the check passes;
 * - when a lookup reads 0xB8 the get does not find the key, which is the state after the delete, so
 *   the check passes.
 * Each get acts on its own lookup reads and the check judges the key on that one get, so no draw of
 * the get is a violation. */

#define TORN_BYTE_ADDRESS    6660U
#define LOG_CAPACITY         32U
#define KEY_BYTES_MAX        4U
#define STATUS_SLOT_COUNT    256U
#define DRAW_PREFIX_COUNT    52U
#define FLAGS_LIVE           0xF8U
#define FLAGS_INDEX_DELETED  0xB8U
#define STAT_LOOKUP_POSITION 49U
#define OPEN_LOOKUP_POSITION 51U
#define NO_POSITION          UINT32_MAX

static const struct maintenance_config config = {
    .geometry = {.sector_size_bytes = 4096U,
                 .sector_count = 16U,
                 .read_unit_bytes = 1U,
                 .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0xC4B6F1D8),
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

/* One read of the flash that covers the torn byte, as the library's read callback saw it. */
struct byte_read {
    uint32_t address;
    uint32_t size_bytes;
    uint8_t value;
};

/* What the hook sees: the reads of the byte in the get that is running, and the first get whose
 * reads of the byte are not all the same. `last_status` has a slot for each value of the first byte
 * of a key, which is how the hook tells the keys of the workload and the probe key apart. */
struct reads_view {
    struct spiffs_kv *adapter;
    struct kv_store store;
    s32_t (*original_read)(spiffs *, u32_t, u32_t, u8_t *);
    struct byte_read log[LOG_CAPACITY];
    size_t log_count;
    size_t dropped_reads;
    uint32_t overflowed_gets;
    uint32_t disagreeing_gets;
    enum kv_status last_status[STATUS_SLOT_COUNT];
    enum kv_status first_disagreeing_previous_status;
    enum kv_status first_disagreeing_status;
    size_t first_disagreeing_value_length;
    struct byte_read first_disagreeing_log[LOG_CAPACITY];
    size_t first_disagreeing_count;
    uint8_t first_disagreeing_key[KEY_BYTES_MAX];
    size_t first_disagreeing_key_length;
};

static struct reads_view view;

void setUp(void)
{
    memset(&view, 0, sizeof(view));
}

void tearDown(void)
{
}

static s32_t logging_read(spiffs *file_system, u32_t address, u32_t size, u8_t *destination)
{
    const s32_t status = view.original_read(file_system, address, size, destination);

    if (status == SPIFFS_OK && address <= TORN_BYTE_ADDRESS && TORN_BYTE_ADDRESS - address < size) {
        if (view.log_count < LOG_CAPACITY) {
            view.log[view.log_count] =
                (struct byte_read){address, size, destination[TORN_BYTE_ADDRESS - address]};
            ++view.log_count;
        } else {
            ++view.dropped_reads;
        }
    }
    return status;
}

/* Replaces the library's read callback of the adapter that was just mounted with the logging one.
 */
static void wrap_read_callback(void)
{
    if (view.adapter->filesystem.cfg.hal_read_f != logging_read) {
        view.original_read = view.adapter->filesystem.cfg.hal_read_f;
        view.adapter->filesystem.cfg.hal_read_f = logging_read;
    }
}

static bool log_has_value(uint8_t value)
{
    for (size_t index = 0U; index < view.log_count; ++index) {
        if (view.log[index].value == value) {
            return true;
        }
    }
    return false;
}

static void remember_disagreeing_get(const uint8_t *key, size_t key_length_bytes,
                                     enum kv_status status, size_t value_length_bytes)
{
    ++view.disagreeing_gets;
    if (view.disagreeing_gets == 1U) {
        view.first_disagreeing_previous_status = view.last_status[key[0]];
        view.first_disagreeing_status = status;
        view.first_disagreeing_value_length = value_length_bytes;
        memcpy(view.first_disagreeing_log, view.log, sizeof(view.log));
        view.first_disagreeing_count = view.log_count;
        view.first_disagreeing_key_length = key_length_bytes;
        memcpy(view.first_disagreeing_key, key, key_length_bytes);
    }
}

static enum kv_status hook_get(void *context, const uint8_t *key, size_t key_length_bytes,
                               uint8_t *value, size_t value_capacity_bytes,
                               size_t *value_length_out)
{
    view.log_count = 0U;
    view.dropped_reads = 0U;
    const enum kv_status status = view.store.get(context, key, key_length_bytes, value,
                                                 value_capacity_bytes, value_length_out);
    view.overflowed_gets += view.dropped_reads != 0U ? 1U : 0U;
    if (log_has_value(FLAGS_LIVE) && log_has_value(FLAGS_INDEX_DELETED)) {
        remember_disagreeing_get(key, key_length_bytes, status,
                                 status == KV_STATUS_OK ? *value_length_out : 0U);
    }
    view.last_status[key[0]] = status;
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
    const enum scan_status status = real_target()->format_and_mount(adapter);

    wrap_read_callback();
    return status;
}

static enum scan_status hook_mount(void *adapter)
{
    const enum scan_status status = real_target()->mount(adapter);

    wrap_read_callback();
    return status;
}

static struct kv_store hook_as_store(void *adapter)
{
    view.store = real_target()->as_store(adapter);
    struct kv_store store = view.store;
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

/* Runs the sample on the choices of the cut (4301, before flash operation 4302), the tear (1), the
 * units that complete (0) and the state of bit 6 (2, unstable), then one draw for each read of the
 * byte: 1 at the two positions given (NO_POSITION for none) and 0 at every other read, which the
 * prefix driver gives after the last choice. */
static void run_sample_with_draws(uint32_t first_position, uint32_t second_position,
                                  struct maintenance_sample_outcome *outcome)
{
    uint32_t choices[DRAW_PREFIX_COUNT] = {[0] = 4301U, [1] = 1U, [3] = 2U};
    struct choice_driver *driver = NULL;

    if (first_position != NO_POSITION) {
        choices[first_position] = 1U;
    }
    if (second_position != NO_POSITION) {
        choices[second_position] = 1U;
    }
    memset(&view, 0, sizeof(view));
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_prefix(choices, DRAW_PREFIX_COUNT, &driver));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run_sample(&hooked_target, &config, driver, outcome));
    choice_driver_destroy(driver);
}

static void expect_recorded_cut(const struct maintenance_sample_outcome *outcome)
{
    TEST_ASSERT_EQUAL_UINT64(4302U, outcome->cut_operation_index);
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_FAULT_TORN_PROGRAM, outcome->fault_model);
    TEST_ASSERT_EQUAL_UINT64(114U, outcome->interrupted_operation);
    TEST_ASSERT_EQUAL_INT(WL_OPERATION_DELETE, outcome->interrupted_kind);
    TEST_ASSERT_NOT_NULL(outcome->details);
}

/* The get of key 19 (0x13) in the check reads the byte seven times when both lookups read 0xF8,
 * all at address 6656, the start of the page:
 * 1. the lookup of SPIFFS_stat for slot a reads the 53-byte header: 0xF8;
 * 2. spiffs_stat_pix reads it again: 0xB8;
 * 3. the lookup of SPIFFS_open reads it: 0xF8;
 * 4. spiffs_object_open_by_page reads it: 0xB8;
 * 5. spiffs_object_read reads the whole page of 256 bytes: 0xB8;
 * 6. and 7. the two header reads of the lookup of SPIFFS_stat for slot b: 0xB8 and 0xB8.
 * The last get of key 19 before the cut returned its value, and this one returns the 16-byte value
 * again. The reads come from a gdb listing of the replay that names the library function of each
 * read and the choice position that gives its value. */
static const uint8_t key_nineteen[] = {0x13U, 0x00U, 0x00U, 0x00U};
static const struct byte_read expected_reads[] = {
    {6656U, 53U, 0xF8U},  {6656U, 53U, 0xB8U}, {6656U, 53U, 0xF8U}, {6656U, 53U, 0xB8U},
    {6656U, 256U, 0xB8U}, {6656U, 53U, 0xB8U}, {6656U, 53U, 0xB8U},
};

static void expect_check_passes(const struct maintenance_sample_outcome *outcome)
{
    TEST_ASSERT_NULL(outcome->rule);
    TEST_ASSERT_EQUAL_STRING(
        "recovered store passes the state check, mount determinism and the probe",
        outcome->details);
    TEST_ASSERT_EQUAL_UINT32(0U, view.overflowed_gets);
}

/* Both lookups of the get of key 19 read 0xF8: the get returns the value of the state before the
 * delete, with the reads above, and the check passes. */
static void test_the_check_passes_when_both_lookups_of_its_get_read_the_key_live(void)
{
    struct maintenance_sample_outcome outcome;

    run_sample_with_draws(STAT_LOOKUP_POSITION, OPEN_LOOKUP_POSITION, &outcome);
    expect_recorded_cut(&outcome);
    expect_check_passes(&outcome);
    maintenance_sample_outcome_destroy(&outcome);
    TEST_ASSERT_EQUAL_UINT32(1U, view.disagreeing_gets);
    TEST_ASSERT_EQUAL_UINT(sizeof(key_nineteen), view.first_disagreeing_key_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(key_nineteen, view.first_disagreeing_key, sizeof(key_nineteen));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, view.first_disagreeing_previous_status);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, view.first_disagreeing_status);
    TEST_ASSERT_EQUAL_UINT(16U, view.first_disagreeing_value_length);
    TEST_ASSERT_EQUAL_UINT(sizeof(expected_reads) / sizeof(expected_reads[0]),
                           view.first_disagreeing_count);
    for (size_t index = 0U; index < view.first_disagreeing_count; ++index) {
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(expected_reads[index].address,
                                         view.first_disagreeing_log[index].address,
                                         "address of the read");
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(expected_reads[index].size_bytes,
                                         view.first_disagreeing_log[index].size_bytes,
                                         "size of the read");
        TEST_ASSERT_EQUAL_HEX8_MESSAGE(expected_reads[index].value,
                                       view.first_disagreeing_log[index].value,
                                       "value of the read");
    }
}

/* Only the lookup of SPIFFS_stat reads 0xF8: the get of key 19 does not find the key, which is the
 * state after the delete, and the check passes. */
static void test_the_check_passes_when_only_the_stat_lookup_of_its_get_reads_the_key_live(void)
{
    struct maintenance_sample_outcome outcome;

    run_sample_with_draws(STAT_LOOKUP_POSITION, NO_POSITION, &outcome);
    expect_recorded_cut(&outcome);
    expect_check_passes(&outcome);
    maintenance_sample_outcome_destroy(&outcome);
    TEST_ASSERT_EQUAL_UINT32(1U, view.disagreeing_gets);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, view.first_disagreeing_status);
}

/* Only the third read of the get reads 0xF8, while the lookup of SPIFFS_stat reads 0xB8: the get
 * does not find the key and the check passes. */
static void test_the_check_passes_when_only_the_third_read_of_its_get_reads_the_key_live(void)
{
    struct maintenance_sample_outcome outcome;

    run_sample_with_draws(OPEN_LOOKUP_POSITION, NO_POSITION, &outcome);
    expect_recorded_cut(&outcome);
    expect_check_passes(&outcome);
    maintenance_sample_outcome_destroy(&outcome);
    TEST_ASSERT_EQUAL_UINT32(1U, view.disagreeing_gets);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, view.first_disagreeing_status);
}

/* Every read of the byte gives 0xB8: no get reads both values, key 19 reads absent, which is the
 * state after the delete, and the check passes. */
static void test_the_check_passes_when_every_read_of_the_byte_gives_the_key_deleted(void)
{
    struct maintenance_sample_outcome outcome;

    run_sample_with_draws(NO_POSITION, NO_POSITION, &outcome);
    expect_recorded_cut(&outcome);
    expect_check_passes(&outcome);
    maintenance_sample_outcome_destroy(&outcome);
    TEST_ASSERT_EQUAL_UINT32(0U, view.disagreeing_gets);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_check_passes_when_both_lookups_of_its_get_read_the_key_live);
    RUN_TEST(test_the_check_passes_when_only_the_stat_lookup_of_its_get_reads_the_key_live);
    RUN_TEST(test_the_check_passes_when_only_the_third_read_of_its_get_reads_the_key_live);
    RUN_TEST(test_the_check_passes_when_every_read_of_the_byte_gives_the_key_deleted);
    return UNITY_END();
}
