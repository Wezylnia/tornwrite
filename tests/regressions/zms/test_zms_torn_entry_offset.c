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
#include <unity.h>
#include <zms_kv/scan_target.h>
#include <zms_kv/zms_kv.h>

/* A torn program of a put's ATE that ZMS accepts, and the recorded power cut of the maintenance
 * workload that it makes the oracle fail on.
 *
 * An ATE is 16 bytes: the CRC byte, the cycle byte, the length (2 bytes), the id (4 bytes) and, for
 * a value stored outside the ATE, the data offset (bytes 8 to 11) followed by four more bytes. A
 * torn program of a NOR flash leaves the bytes before the interrupted one programmed, the
 * interrupted byte with some bits programmed, some unstable and some erased, and the bytes after
 * it erased (docs/fault-model.md, "Torn program"). The CRC byte is the first byte of the ATE, so
 * it holds the CRC of the complete ATE, and zms_ate_valid accepts the entry when that byte equals
 * the CRC of the bytes that are read and the cycle byte is the sector's. The CRC is 8 bits wide.
 *
 * Operation 174 of the workload is a put of key 36 with a 16-byte value. Its ATE is programmed at
 * address 53136 (sector 12, 3984 bytes from the sector start) with the cycle 1, the length 16, the
 * id 36 and the data offset 32, so bytes 10 and 11 of the complete ATE are 0x00. The cut tears the
 * program after 10 units: bytes 0 to 9 are programmed, byte 10 is interrupted and bytes 11 to 15
 * stay erased. The eight bits of byte 10 take the states 2, 2, 1, 2, 0, 0, 0, 1 from the least
 * significant bit (docs/fault-model.md, "Torn program"): bits 0, 1 and 3 are unstable, bits 2 and
 * 7 are programmed and bits 4 to 6 stay erased. The byte reads 0x70 plus its three unstable bits,
 * 0x70 when each read of them draws 0 and 0x7B when each draws 1. Only 0x7B gives the entry the CRC
 * byte 0xD3, so the ATE then reads
 *     D3 01 10 00 24 00 00 00 20 00 7B FF FF FF FF FF
 * and its data offset, bytes 8 to 11 as a little-endian number, is 0xFF7B0020.
 *
 * ZMS uses that offset without comparing it with the sector size:
 * - zms_recover_last_ate adds it to the sector start for the data write address of the mount
 *   (zms.c:643-658);
 * - zms_read_hist reads the value at the sector start plus the offset (zms.c:1792-1796).
 * The adapter's flash driver refuses a read off the device with -EINVAL, zms_read returns that
 * status, and the adapter's get returns IO_ERROR (zms_kv.c:113-118). */

#define SECTOR_SIZE_BYTES  4096U
#define SECTOR_COUNT       16U
#define KEY_BYTES          4U
#define VALUE_BYTES        16U
#define ATE_BYTES          16U
#define TORN_BYTE_INDEX    10U
#define ATE_TAIL_BYTES     (ATE_BYTES - TORN_BYTE_INDEX - 1U)
#define CRC8_POLYNOMIAL    0x07U
#define CRC8_INITIAL_VALUE 0xFFU
/* The empty and close ATEs end a sector, and the gc-done ATE of the mount takes the first entry
 * slot of sector 0 of a formatted store, so entry slot k of a sector starts (3 + k) * 16 bytes
 * before the sector end and the next ATE of a formatted store goes to slot 1, at 4096 - 4 * 16. */
#define SECTOR_ZERO_SLOT_ONE_ADDRESS 4032U
/* Slot 4 of sector 12, which starts at 49152: 49152 + 4096 - (3 + 4) * 16. */
#define RECORDED_ENTRY_ADDRESS 53136U

static const uint8_t key_thirty_six[KEY_BYTES] = {0x24U, 0x00U, 0x00U, 0x00U};

/* The torn ATE with byte 10 at 0x7B, and the same ATE with byte 10 at 0x70. */
static const uint8_t torn_entry_with_matching_crc[ATE_BYTES] = {
    0xD3U, 0x01U, 0x10U, 0x00U, 0x24U, 0x00U, 0x00U, 0x00U,
    0x20U, 0x00U, 0x7BU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
static const uint8_t torn_entry_with_other_byte[ATE_BYTES] = {
    0xD3U, 0x01U, 0x10U, 0x00U, 0x24U, 0x00U, 0x00U, 0x00U,
    0x20U, 0x00U, 0x70U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};

static struct fsim_device *test_device;
static struct zms_kv *test_adapter;

void setUp(void)
{
    test_device = NULL;
    test_adapter = NULL;
}

void tearDown(void)
{
    zms_kv_destroy(test_adapter);
    fsim_device_destroy(test_device);
}

/* CRC-8 with polynomial 0x07 and initial value 0xFF, most significant bit first, as crc8_ccitt
 * computes it in zms_ate_crc8_update (zms.c:408-416). */
static uint8_t crc8_model(const uint8_t *bytes, size_t length)
{
    uint8_t crc = CRC8_INITIAL_VALUE;
    for (size_t index = 0U; index < length; ++index) {
        crc ^= bytes[index];
        for (unsigned int bit = 0U; bit < 8U; ++bit) {
            crc = (uint8_t)((crc & 0x80U) != 0U ? (uint8_t)(crc << 1U) ^ CRC8_POLYNOMIAL
                                                : (uint8_t)(crc << 1U));
        }
    }
    return crc;
}

static uint8_t crc_of_entry_bytes(const uint8_t *entry)
{
    return crc8_model(&entry[1], ATE_BYTES - 1U);
}

/* Creates a formatted store on a device of its own and releases the store of an earlier call. */
static void create_formatted_store(void)
{
    zms_kv_destroy(test_adapter);
    fsim_device_destroy(test_device);
    test_adapter = NULL;
    test_device = NULL;
    const struct fsim_geometry geometry = {.sector_size_bytes = SECTOR_SIZE_BYTES,
                                           .sector_count = SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_format(test_adapter));
}

/* Drops the adapter and mounts the flash with another one, as a restart does. */
static struct kv_store remount(void)
{
    zms_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(ZMS_KV_STATUS_OK, zms_kv_mount(test_adapter));
    return zms_kv_as_store(test_adapter);
}

/* Programs `entry` into slot 1 of sector 0 of a formatted store and mounts it. */
static struct kv_store mount_store_with_entry(const uint8_t *entry)
{
    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_program(test_device, SECTOR_ZERO_SLOT_ONE_ADDRESS, entry, ATE_BYTES));
    return remount();
}

static enum kv_status get_key(const struct kv_store *store, const uint8_t *key)
{
    uint8_t output[VALUE_BYTES] = {0U};
    size_t output_length = 0U;
    return store->get(store->context, key, KEY_BYTES, output, sizeof(output), &output_length);
}

/* The torn ATE of the cut, programmed whole into slot 1: its CRC byte is the CRC of its other 15
 * bytes, the mount accepts it, and the get of its id reads at the sector start plus 0xFF7B0020, so
 * it fails with IO_ERROR. */
static void test_a_torn_entry_with_a_matching_crc_fails_the_get_of_its_id(void)
{
    TEST_ASSERT_EQUAL_HEX8(0xD3U, crc_of_entry_bytes(torn_entry_with_matching_crc));
    const struct kv_store store = mount_store_with_entry(torn_entry_with_matching_crc);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR, get_key(&store, key_thirty_six));
}

/* The same ATE with byte 10 at 0x70 has another CRC, so the get skips it and finds no key 36. */
static void test_the_same_entry_with_another_torn_byte_is_skipped(void)
{
    TEST_ASSERT_EQUAL_HEX8(0xE7U, crc_of_entry_bytes(torn_entry_with_other_byte));
    const struct kv_store store = mount_store_with_entry(torn_entry_with_other_byte);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, get_key(&store, key_thirty_six));
}

/* Byte 10 reads one of eight values, 0x70 plus the three unstable bits 0, 1 and 3. `crc` is the
 * CRC-8 of the 15 bytes after the CRC byte for that value, from an independent bitwise
 * computation. Only 0x7B gives 0xD3, the CRC byte that the cut programmed, and only then does the
 * get of key 36 fail; for the other seven values the entry is skipped. */
static void test_the_get_fails_only_for_the_torn_byte_0x7b_whose_crc_matches(void)
{
    static const struct {
        uint8_t torn_byte;
        uint8_t crc;
        enum kv_status get_status;
    } rows[] = {{0x70U, 0xE7U, KV_STATUS_NOT_FOUND}, {0x71U, 0xCEU, KV_STATUS_NOT_FOUND},
                {0x72U, 0xB5U, KV_STATUS_NOT_FOUND}, {0x73U, 0x9CU, KV_STATUS_NOT_FOUND},
                {0x78U, 0xA8U, KV_STATUS_NOT_FOUND}, {0x79U, 0x81U, KV_STATUS_NOT_FOUND},
                {0x7AU, 0xFAU, KV_STATUS_NOT_FOUND}, {0x7BU, 0xD3U, KV_STATUS_IO_ERROR}};
    uint8_t entry[ATE_BYTES];

    memcpy(entry, torn_entry_with_matching_crc, sizeof(entry));
    for (size_t row = 0U; row < sizeof(rows) / sizeof(rows[0]); ++row) {
        entry[TORN_BYTE_INDEX] = rows[row].torn_byte;
        TEST_ASSERT_EQUAL_HEX8_MESSAGE(rows[row].crc, crc_of_entry_bytes(entry),
                                       "CRC of the entry for this value of the torn byte");
        const struct kv_store store = mount_store_with_entry(entry);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            rows[row].get_status, get_key(&store, key_thirty_six),
            "status of the get of key 36 for this value of the torn byte");
    }
}

/* The maintenance workload of the recorded cut: seed 0xB71D3E66, 48 keys, 300 operations, the
 * weights 6, 6, 3, 2, 2, 3, 4, 3, 1 (get, put, delete, restart, collect, snapshot check,
 * transaction begin, commit, abort), on the 16x4096-prog1 flash. */
static const struct maintenance_config config = {
    .geometry = {.sector_size_bytes = SECTOR_SIZE_BYTES,
                 .sector_count = SECTOR_COUNT,
                 .read_unit_bytes = 1U,
                 .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0xB71D3E66),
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

/* A sample draws the cut (9731, the cut before flash operation 9732), whether it tears the program
 * (1), the units that complete (10), the state of each of the 8 bits of byte 10 (positions 3 to
 * 10: 2, 2, 1, 2, 0, 0, 0, 1) and then three values for each read of the unstable byte, one for
 * each unstable bit, from position 11.
 *
 * The reads of the byte come one per walk of a get over the entry, and one or two per mount. In
 * this sequence the mount's recovery reads the byte once, at positions 11 to 13, as 0x7B, so it
 * accepts the entry and does not read the slot again. The next 84 reads, at positions 14 to 265,
 * are the walks of the 48 gets of the state check and of the first 36 gets of the copy of the
 * recovered values, and they read 0x70. The 86th read, at positions 266 to 268, is the walk of the
 * get of key 36 in that copy, and it reads 0x7B. */
#define RECORDED_CHOICE_COUNT 269U
static const uint32_t recorded_choices[RECORDED_CHOICE_COUNT] = {
    [0] = 9731U, [1] = 1U,  [2] = 10U, [3] = 2U,  [4] = 2U,   [5] = 1U,   [6] = 2U,
    [10] = 1U,   [11] = 1U, [12] = 1U, [13] = 1U, [266] = 1U, [267] = 1U, [268] = 1U,
};

/* The same sample with a mount that skips the entry. The mount's recovery reads the byte as 0x70,
 * then reads the slot a second time, because the slot is not erased and the write address moves
 * past it (zms.c:1333-1372), and that read is 0x70 too. Each later read moves by one position, so
 * the walk of the get of key 36 is the 87th read, at positions 269 to 271, and it reads 0x7B. */
#define MOUNT_SKIPS_ENTRY_CHOICE_COUNT 272U
static const uint32_t mount_skips_entry_choices[MOUNT_SKIPS_ENTRY_CHOICE_COUNT] = {
    [0] = 9731U, [1] = 1U,  [2] = 10U,  [3] = 2U,   [4] = 2U,   [5] = 1U,
    [6] = 2U,    [10] = 1U, [269] = 1U, [270] = 1U, [271] = 1U,
};

/* The first eleven choices alone: every read of the byte then draws 0, from the prefix driver. */
#define HEAD_CHOICE_COUNT 11U

#define RECORDED_CUT_OPERATION       9732U
#define RECORDED_INTERRUPTED_PUT     174U
#define COPY_FAILED_DETAILS          "oracle could not copy the value of the first mount"
#define WRITE_PROBE_FAILED_DETAILS   "store could not write, read back and remove the probe key"
#define ENTRY_PROGRAMMED_PREFIX_SIZE TORN_BYTE_INDEX

/* What the hook sees when the get of key 36 fails: the number of such gets and the bytes of the
 * entry that the cut left, read without the interrupted byte, which would draw choices. */
struct failed_get_view {
    struct fsim_device *device;
    struct kv_store store;
    uint32_t failed_get_count;
    uint8_t prefix[TORN_BYTE_INDEX];
    uint8_t tail[ATE_TAIL_BYTES];
};

static struct failed_get_view view;

static void observe_entry(void)
{
    ++view.failed_get_count;
    TEST_ASSERT_EQUAL(FSIM_STATUS_OK, fsim_read(view.device, RECORDED_ENTRY_ADDRESS, view.prefix,
                                                sizeof(view.prefix)));
    TEST_ASSERT_EQUAL(FSIM_STATUS_OK,
                      fsim_read(view.device, RECORDED_ENTRY_ADDRESS + TORN_BYTE_INDEX + 1U,
                                view.tail, sizeof(view.tail)));
}

static enum kv_status hook_get(void *context, const uint8_t *key, size_t key_length_bytes,
                               uint8_t *value, size_t value_capacity_bytes,
                               size_t *value_length_out)
{
    const enum kv_status status = view.store.get(context, key, key_length_bytes, value,
                                                 value_capacity_bytes, value_length_out);
    if (status == KV_STATUS_IO_ERROR && key_length_bytes == KEY_BYTES &&
        memcmp(key, key_thirty_six, KEY_BYTES) == 0) {
        observe_entry();
    }
    return status;
}

static const struct scan_target *real_target(void)
{
    return zms_scan_target();
}

static bool hook_supports_geometry(const struct fsim_geometry *geometry)
{
    return real_target()->supports_geometry(geometry);
}

static enum scan_status hook_create(struct fsim_device *device, void **adapter_out)
{
    view.device = device;
    return real_target()->create(device, adapter_out);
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
    store.get = hook_get;
    return store;
}

static const struct scan_target hooked_target = {.name = "zms",
                                                 .supports_geometry = hook_supports_geometry,
                                                 .create = hook_create,
                                                 .destroy = hook_destroy,
                                                 .format_and_mount = hook_format_and_mount,
                                                 .mount = hook_mount,
                                                 .as_store = hook_as_store};

/* Runs the sample with a replay driver, which refuses a draw past the last choice, and reports
 * whether the choices ran out. */
static void replay_sample(const uint32_t *choices, size_t choice_count,
                          struct maintenance_sample_outcome *outcome, bool *ran_out)
{
    struct choice_driver *driver = NULL;

    memset(&view, 0, sizeof(view));
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(choices, choice_count, &driver));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run_sample(&hooked_target, &config, driver, outcome));
    *ran_out = choice_replay_exhausted(driver);
    choice_driver_destroy(driver);
}

/* Runs the sample with a prefix driver, which draws 0 after the last choice. */
static void prefix_sample(const uint32_t *choices, size_t choice_count,
                          struct maintenance_sample_outcome *outcome)
{
    struct choice_driver *driver = NULL;

    memset(&view, 0, sizeof(view));
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_prefix(choices, choice_count, &driver));
    TEST_ASSERT_EQUAL(MAINTENANCE_STATUS_OK,
                      maintenance_run_sample(&hooked_target, &config, driver, outcome));
    choice_driver_destroy(driver);
}

static void expect_recorded_cut(const struct maintenance_sample_outcome *outcome)
{
    TEST_ASSERT_EQUAL_UINT64(RECORDED_CUT_OPERATION, outcome->cut_operation_index);
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_FAULT_TORN_PROGRAM, outcome->fault_model);
    TEST_ASSERT_EQUAL_UINT64(RECORDED_INTERRUPTED_PUT, outcome->interrupted_operation);
    TEST_ASSERT_EQUAL_INT(WL_OPERATION_PUT, outcome->interrupted_kind);
    TEST_ASSERT_NOT_NULL(outcome->rule);
    TEST_ASSERT_NOT_NULL(outcome->details);
}

static void expect_copy_failure(const struct maintenance_sample_outcome *outcome,
                                const uint32_t *choices, size_t choice_count, bool ran_out)
{
    expect_recorded_cut(outcome);
    TEST_ASSERT_FALSE(ran_out);
    TEST_ASSERT_EQUAL_STRING("store_error_during_check", outcome->rule);
    TEST_ASSERT_EQUAL_STRING(COPY_FAILED_DETAILS, outcome->details);
    TEST_ASSERT_EQUAL_UINT(choice_count, outcome->choice_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(choices, outcome->choices, choice_count);
    TEST_ASSERT_EQUAL_UINT32(1U, view.failed_get_count);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(torn_entry_with_matching_crc, view.prefix,
                                  ENTRY_PROGRAMMED_PREFIX_SIZE);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(&torn_entry_with_matching_crc[TORN_BYTE_INDEX + 1U], view.tail,
                                  ATE_TAIL_BYTES);
}

/* The cut leaves the programmed prefix D3 01 10 00 24 00 00 00 20 00 and the erased tail, and the
 * walk of the get of key 36 reads the byte as 0x7B: the entry is accepted, and the get fails with
 * IO_ERROR, which the oracle reports as a copy it could not make. */
static void test_the_recorded_cut_fails_the_copy_of_the_value_of_the_first_mount(void)
{
    struct maintenance_sample_outcome outcome;
    bool ran_out = true;

    replay_sample(recorded_choices, RECORDED_CHOICE_COUNT, &outcome, &ran_out);
    expect_copy_failure(&outcome, recorded_choices, RECORDED_CHOICE_COUNT, ran_out);
    maintenance_sample_outcome_destroy(&outcome);
}

/* The mount reads 0x70 twice and skips the entry; only the walk of the get of key 36 reads 0x7B,
 * and the copy fails the same way. */
static void test_the_copy_fails_the_same_way_when_the_mount_skips_the_entry(void)
{
    struct maintenance_sample_outcome outcome;
    bool ran_out = true;

    replay_sample(mount_skips_entry_choices, MOUNT_SKIPS_ENTRY_CHOICE_COUNT, &outcome, &ran_out);
    expect_copy_failure(&outcome, mount_skips_entry_choices, MOUNT_SKIPS_ENTRY_CHOICE_COUNT,
                        ran_out);
    maintenance_sample_outcome_destroy(&outcome);
}

/* With every read of the byte at 0x70, no get fails and the copy succeeds. The replay ends in the
 * write probe: the put of the probe key programs its 16 data bytes at address 49184, offset 32 of
 * sector 12, where the interrupted put's data is, and the probe reports recovery_not_writable. */
static void test_the_cut_with_every_read_at_0x70_ends_in_the_write_probe_failure(void)
{
    struct maintenance_sample_outcome outcome;

    prefix_sample(recorded_choices, HEAD_CHOICE_COUNT, &outcome);
    expect_recorded_cut(&outcome);
    TEST_ASSERT_EQUAL_STRING("recovery_not_writable", outcome.rule);
    TEST_ASSERT_EQUAL_STRING(WRITE_PROBE_FAILED_DETAILS, outcome.details);
    maintenance_sample_outcome_destroy(&outcome);
    TEST_ASSERT_EQUAL_UINT32(0U, view.failed_get_count);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_torn_entry_with_a_matching_crc_fails_the_get_of_its_id);
    RUN_TEST(test_the_same_entry_with_another_torn_byte_is_skipped);
    RUN_TEST(test_the_get_fails_only_for_the_torn_byte_0x7b_whose_crc_matches);
    RUN_TEST(test_the_recorded_cut_fails_the_copy_of_the_value_of_the_first_mount);
    RUN_TEST(test_the_copy_fails_the_same_way_when_the_mount_skips_the_entry);
    RUN_TEST(test_the_cut_with_every_read_at_0x70_ends_in_the_write_probe_failure);
    return UNITY_END();
}
