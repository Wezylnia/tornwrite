#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/trace.h>

#include "engine_fixture.h"

static struct fsim_device *test_device = NULL;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Keys "j", "k" and "l", one byte each. */
static const uint8_t key_j[1] = {0x6AU};
static const uint8_t key_k[1] = {0x6BU};
static const uint8_t key_l[1] = {0x6CU};
static const uint8_t value_abc[3] = {0x61U, 0x62U, 0x63U};
static const uint8_t value_xyz[3] = {0x78U, 0x79U, 0x7AU};

/* The layout that allocation produces. The snapshot at index 8 has sequence 5. The sectors that
 * follow it have sequences 6 and 7, and index 0 is below the snapshot's index. The old state of the
 * store is key k = "abc", key j = "xyz" and key l = "xyz". */
static void program_chain_with_low_index_successor(struct fsim_device *device)
{
    struct sector_image image;

    image_begin(&image, 5U, true);
    image_put(&image, 5U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 5U, 1U);
    fixture_program_sector(device, 8U, &image);
    image_begin(&image, 6U, false);
    image_put(&image, 6U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&image, 6U, 1U);
    fixture_program_sector(device, 0U, &image);
    image_begin(&image, 7U, false);
    image_put(&image, 7U, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz));
    image_commit(&image, 7U, 1U);
    fixture_program_sector(device, 9U, &image);
}

/* The state of a recovered store is the old state or the empty store, and nothing between. */
static void expect_old_state_or_empty(struct fkv_store *store)
{
    uint8_t value[FKV_MAX_VALUE_BYTES] = {0U};
    size_t length = 0U;
    enum fkv_status status = fkv_get(store, key_k, sizeof(key_k), value, sizeof(value), &length);

    if (status == FKV_OK) {
        fixture_expect_value(store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
        fixture_expect_value(store, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
        fixture_expect_value(store, key_l, sizeof(key_l), value_xyz, sizeof(value_xyz));
        return;
    }
    TEST_ASSERT_EQUAL(FKV_NOT_FOUND, status);
    fixture_expect_absent(store, key_j, sizeof(key_j));
    fixture_expect_absent(store, key_l, sizeof(key_l));
}

struct erase_log {
    uint64_t operation_indices[FIXTURE_SECTOR_COUNT];
    size_t count;
};

static void log_erases(void *context, uint64_t operation_index, enum fsim_trace_operation operation,
                       uint64_t address_bytes, uint64_t length_bytes)
{
    struct erase_log *log = context;

    (void)address_bytes;
    (void)length_bytes;
    if (operation == FSIM_TRACE_OPERATION_ERASE && log->count < FIXTURE_SECTOR_COUNT) {
        log->operation_indices[log->count] = operation_index;
        log->count += 1U;
    }
}

/* Runs the format on the layout with a clean cut armed at cut_index. choice 0 leaves the erase
 * unstarted, and choice 1 completes it before the power is lost. Then reopens the flash and checks
 * the recovered state. */
static void expect_format_cut_leaves_old_state_or_empty(uint64_t cut_index, uint32_t choice)
{
    struct fkv_store store;
    struct fkv_flash_port port = {0};
    struct choice_driver *choices = NULL;
    uint32_t selected = choice;

    test_device = fixture_create_device();
    program_chain_with_low_index_successor(test_device);
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(&selected, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_clean_cut(test_device, cut_index, choices));
    choice_driver_destroy(choices);

    TEST_ASSERT_TRUE(flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_format(&store, &port));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(test_device, &store));
    expect_old_state_or_empty(&store);
}

/* Format erases the valid sectors in sequence order, so the snapshot goes first and a cut after any
 * erase leaves either the old state or the empty store. Every erase of the format is cut, once with
 * the erase unstarted and once completed. */
static void test_format_cut_at_each_erase_leaves_the_old_state_or_the_empty_store(void)
{
    struct erase_log log = {{0U}, 0U};
    struct fkv_store store;
    struct fkv_flash_port port = {0};

    test_device = fixture_create_device();
    program_chain_with_low_index_successor(test_device);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_operation_observer(test_device, log_erases, &log));
    TEST_ASSERT_TRUE(flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_format(&store, &port));
    TEST_ASSERT_EQUAL(FIXTURE_SECTOR_COUNT, log.count);
    fsim_device_destroy(test_device);
    test_device = NULL;

    for (size_t erase = 0U; erase < log.count; ++erase) {
        expect_format_cut_leaves_old_state_or_empty(log.operation_indices[erase], 0U);
        fsim_device_destroy(test_device);
        test_device = NULL;
        expect_format_cut_leaves_old_state_or_empty(log.operation_indices[erase], 1U);
        fsim_device_destroy(test_device);
        test_device = NULL;
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_cut_at_each_erase_leaves_the_old_state_or_the_empty_store);
    return UNITY_END();
}
