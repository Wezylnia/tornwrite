/* Tests of the EasyFlash adapter in its build: 16 sectors of 4096 bytes, programmed one byte at a
 * time. The library keeps its state in RAM, and each create zeroes that state, as a boot does, so
 * every store starts from the library's load state. The tests run in one process. */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <easyflash_kv/easyflash_kv.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <kvapi/kvapi.h>
#include <refmodel/refmodel.h>
#include <unity.h>
#include <workload/workload.h>

#include "adapter_workload.h"
#include "inexact_assertions.h"
#include "test_partition.h"

static struct fsim_device *test_device;
static struct easyflash_kv *test_adapter;
static struct ref_model *test_model;
static struct wl_operation *test_operations;

void setUp(void)
{
}

void tearDown(void)
{
    ref_model_destroy(test_model);
    test_model = NULL;
    free(test_operations);
    test_operations = NULL;
    easyflash_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

static enum fsim_status create_test_device(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    return fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device);
}

static enum easyflash_kv_status create_test_store(void)
{
    return easyflash_kv_create(test_device, &test_adapter);
}

void test_create_returns_busy_while_another_adapter_is_alive_and_starts_fresh_after_destroy(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    struct fsim_device *second_device = NULL;
    struct easyflash_kv *second_adapter = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_OK, create_test_store());
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &second_device));
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_BUSY,
                          easyflash_kv_create(second_device, &second_adapter));
    TEST_ASSERT_NULL(second_adapter);

    easyflash_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_OK,
                          easyflash_kv_create(second_device, &second_adapter));
    TEST_ASSERT_NOT_NULL(second_adapter);
    easyflash_kv_destroy(second_adapter);
    fsim_device_destroy(second_device);
}

void test_create_refuses_a_geometry_the_build_does_not_take(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 8U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    struct easyflash_kv *adapter = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_INVALID_ARGUMENT,
                          easyflash_kv_create(test_device, &adapter));
    TEST_ASSERT_NULL(adapter);
}

void test_create_formats_a_blank_device_so_that_an_absent_key_is_not_found(void)
{
    const uint8_t key[] = {0x01U};
    uint8_t output[4] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_OK, create_test_store());
    const struct kv_store store = easyflash_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

void test_put_then_get_returns_the_stored_bytes(void)
{
    const uint8_t key[] = {0x01U, 0x02U};
    const uint8_t value[] = {0xA5U, 0x5AU, 0x00U};
    uint8_t output[3] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_OK, create_test_store());
    const struct kv_store store = easyflash_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT64((uint64_t)3U, (uint64_t)output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
}

void test_put_refuses_an_empty_value_and_leaves_the_key_absent(void)
{
    const uint8_t key[] = {0x01U};
    const uint8_t value[] = {0x7FU};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_OK, create_test_store());
    const struct kv_store store = easyflash_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), value, 0U));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

void test_put_accepts_a_sixteen_byte_key_and_refuses_a_seventeen_byte_key(void)
{
    const uint8_t key_16[16] = {0x10U, 0x11U, 0x12U, 0x13U, 0x14U, 0x15U, 0x16U, 0x17U,
                                0x18U, 0x19U, 0x1AU, 0x1BU, 0x1CU, 0x1DU, 0x1EU, 0x1FU};
    const uint8_t key_17[17] = {0x10U, 0x11U, 0x12U, 0x13U, 0x14U, 0x15U, 0x16U, 0x17U, 0x18U,
                                0x19U, 0x1AU, 0x1BU, 0x1CU, 0x1DU, 0x1EU, 0x1FU, 0x20U};
    const uint8_t value[] = {0x42U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_OK, create_test_store());
    const struct kv_store store = easyflash_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key_16, sizeof(key_16), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key_17, sizeof(key_17), value, sizeof(value)));
}

void test_get_returns_buffer_too_small_and_leaves_output_unchanged(void)
{
    const uint8_t key[] = {0x03U};
    const uint8_t value[] = {0x11U, 0x22U, 0x33U};
    uint8_t output[2] = {0xEEU, 0xEEU};
    size_t output_length = 99U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_OK, create_test_store());
    const struct kv_store store = easyflash_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_BUFFER_TOO_SMALL,
        store.get(store.context, key, sizeof(key), output, sizeof(output), &output_length));
    const uint8_t untouched[] = {0xEEU, 0xEEU};
    TEST_ASSERT_EQUAL_UINT64((uint64_t)99U, (uint64_t)output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(untouched, output, sizeof(output));
}

void test_remove_returns_not_found_for_an_absent_key_and_deletes_a_present_one(void)
{
    const uint8_t key[] = {0x04U};
    const uint8_t value[] = {0x55U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_OK, create_test_store());
    const struct kv_store store = easyflash_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.remove(store.context, key, sizeof(key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.remove(store.context, key, sizeof(key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND, store.get(store.context, key, sizeof(key), output,
                                                         sizeof(output), &output_length));
}

void test_put_replaces_the_value_of_the_same_key(void)
{
    const uint8_t key[] = {0x05U};
    const uint8_t first[] = {0x01U, 0x02U, 0x03U, 0x04U};
    const uint8_t second[] = {0x09U};
    uint8_t output[4] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_OK, create_test_store());
    const struct kv_store store = easyflash_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), first, sizeof(first)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), second, sizeof(second)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT64((uint64_t)1U, (uint64_t)output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(second, output, sizeof(second));
}

void test_sync_keeps_every_key_and_value(void)
{
    const uint8_t key[] = {0x06U};
    const uint8_t value[] = {0x6CU, 0x6DU};
    uint8_t output[2] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_OK, create_test_store());
    const struct kv_store store = easyflash_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.sync(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
}

void test_callbacks_refuse_a_null_context(void)
{
    const uint8_t key[] = {0x07U};
    const uint8_t value[] = {0x08U};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;
    const struct kv_store store = easyflash_kv_as_store(NULL);

    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.get(store.context, key, sizeof(key), output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT,
                          store.remove(store.context, key, sizeof(key)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_INVALID_ARGUMENT, store.sync(store.context));
}

void test_keys_that_differ_only_in_the_high_nibble_stay_distinct(void)
{
    const uint8_t low_key[] = {0x01U};
    const uint8_t high_key[] = {0x11U};
    const uint8_t low_value[] = {0xAAU};
    const uint8_t high_value[] = {0xBBU};
    uint8_t output[1] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_OK, create_test_store());
    const struct kv_store store = easyflash_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, low_key, sizeof(low_key),
                                                  low_value, sizeof(low_value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, high_key, sizeof(high_key),
                                                  high_value, sizeof(high_value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, low_key, sizeof(low_key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT64((uint64_t)1U, (uint64_t)output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(low_value, output, sizeof(low_value));
}

/* The seeded workloads: a fixed key count, an operation count large enough to fill the environment
 * so that the library collects its sectors, and the literal seeds of the tests. */
#define SEEDED_KEY_COUNT       24U
#define SEEDED_OPERATION_COUNT 4000U
#define SEEDED_SECTOR_COUNT    16U

/* Returns the sum of the erase counts of every sector. */
static uint64_t total_erase_count(void)
{
    uint64_t total = 0U;

    TEST_ASSERT_TRUE(adapter_total_erase_count(test_device, SEEDED_SECTOR_COUNT, &total));
    return total;
}

/* Runs one seeded workload on a fresh store. After every operation the store must agree with the
 * reference model. The run must reach a get and a delete of an absent key, and at least one sector
 * erase. */
static void run_seeded_workload(uint64_t seed, const char *message)
{
    size_t absent_gets = 0U;
    size_t absent_deletes = 0U;
    uint64_t erases_before = 0U;
    struct adapter_workload workload = {.model = NULL};
    struct kv_store store;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_OK, create_test_store());
    TEST_ASSERT_EQUAL_INT(REF_STATUS_OK, ref_model_create(SEEDED_KEY_COUNT, WL_KEY_BYTES,
                                                          WL_VALUE_BYTES, &test_model));
    test_operations = malloc(SEEDED_OPERATION_COUNT * sizeof(*test_operations));
    TEST_ASSERT_NOT_NULL(test_operations);
    TEST_ASSERT_EQUAL_INT(
        WL_STATUS_OK, wl_generate(seed, SEEDED_KEY_COUNT, test_operations, SEEDED_OPERATION_COUNT));
    TEST_ASSERT_TRUE(adapter_count_absent_operations(
        test_operations, SEEDED_OPERATION_COUNT, SEEDED_KEY_COUNT, &absent_gets, &absent_deletes));
    ASSERT_CLASS_REACHED(absent_gets);
    ASSERT_CLASS_REACHED(absent_deletes);
    store = easyflash_kv_as_store(test_adapter);
    workload.model = test_model;
    workload.store = &store;
    erases_before = total_erase_count();
    TEST_ASSERT_TRUE_MESSAGE(
        adapter_workload_run(&workload, test_operations, SEEDED_OPERATION_COUNT), message);
    ASSERT_CLASS_REACHED(total_erase_count() - erases_before);
}

void test_seeded_workload_0x1001_matches_the_reference_model_and_erases_a_sector(void)
{
    run_seeded_workload(0x1001U, "seed 0x1001 diverged from the reference model");
}

void test_seeded_workload_0x2002_matches_the_reference_model_and_erases_a_sector(void)
{
    run_seeded_workload(0x2002U, "seed 0x2002 diverged from the reference model");
}

void test_seeded_workload_0x3003_matches_the_reference_model_and_erases_a_sector(void)
{
    run_seeded_workload(0x3003U, "seed 0x3003 diverged from the reference model");
}

/* Counts the programs that the device performs, and remembers the address of the last one. */
static uint64_t test_program_total;
static uint64_t test_last_program_address;

static void record_program(void *context, uint64_t operation_index,
                           enum fsim_trace_operation operation, uint64_t address_bytes,
                           uint64_t length_bytes)
{
    (void)context;
    (void)operation_index;
    (void)address_bytes;
    (void)length_bytes;
    if (operation == FSIM_TRACE_OPERATION_PROGRAM) {
        ++test_program_total;
        test_last_program_address = address_bytes;
    }
}

/* A reopen resets the library's RAM and mounts the store again, so the values stay. */
void test_reopen_resets_the_library_and_keeps_every_value(void)
{
    const uint8_t key[] = {0x10U};
    const uint8_t value[] = {0x5AU, 0xA5U, 0x01U};
    uint8_t output[3] = {0U};
    size_t output_length = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_OK, create_test_store());
    const struct kv_store store = easyflash_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key, sizeof(key), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT64((uint64_t)3U, (uint64_t)output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
}

/* After the remount, the new value reads back, and a delete leaves the key absent: the results of a
 * fresh boot on the same flash. */
static void assert_remount_matches_a_fresh_boot(const uint8_t *key, size_t key_length_bytes,
                                                const uint8_t new_value[16])
{
    uint8_t output[16] = {0U};
    size_t output_length = 0U;

    test_program_total = 0U;
    test_last_program_address = 0U;
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_OK, create_test_store());
    /* The start recovers the interrupted overwrite: it writes the DELETED status of the old record,
     * at address 62, which is the program the cut stopped. A start without the recovery writes
     * nothing. */
    TEST_ASSERT_EQUAL_UINT64((uint64_t)1U, test_program_total);
    TEST_ASSERT_EQUAL_UINT64((uint64_t)62U, test_last_program_address);
    const struct kv_store remounted = easyflash_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, remounted.get(remounted.context, key, key_length_bytes,
                                                      output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT64((uint64_t)16U, (uint64_t)output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(new_value, output, 16U);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, remounted.remove(remounted.context, key, key_length_bytes));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_NOT_FOUND,
                          remounted.get(remounted.context, key, key_length_bytes, output,
                                        sizeof(output), &output_length));
}

/* The overwrite of a 16-byte value by another one, on a device of the tests. Its programs are at
 * operations 204 and 206 to 212, where the operation index counts every read, program and erase of
 * the device; operation 205 is a read. Operation 212 is the last program: the DELETED status of the
 * old record, at address 62. The cut before it leaves the old record in PRE_DELETE with a valid
 * CRC. The start after the remount recovers that record; without the reset the start returns at
 * once and does not recover. */
void test_remount_after_a_cut_before_the_deleted_status_matches_a_fresh_boot(void)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    const uint64_t deleted_status_operation = 212U;
    const uint8_t key[] = {0x20U};
    const uint8_t old_value[16] = {0x11U, 0x11U, 0x11U, 0x11U, 0x11U, 0x11U, 0x11U, 0x11U,
                                   0x11U, 0x11U, 0x11U, 0x11U, 0x11U, 0x11U, 0x11U, 0x11U};
    const uint8_t new_value[16] = {0x22U, 0x22U, 0x22U, 0x22U, 0x22U, 0x22U, 0x22U, 0x22U,
                                   0x22U, 0x22U, 0x22U, 0x22U, 0x22U, 0x22U, 0x22U, 0x22U};
    struct choice_driver *choices = NULL;
    bool interrupted = false;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_test_device());
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_operation_observer(test_device, record_program, NULL));
    TEST_ASSERT_EQUAL_INT(EASYFLASH_KV_STATUS_OK, create_test_store());
    const struct kv_store store = easyflash_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK,
                          store.put(store.context, key, sizeof(key), old_value, sizeof(old_value)));
    test_program_total = 0U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_arm_clean_cut(test_device, deleted_status_operation, choices));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_IO_ERROR,
                          store.put(store.context, key, sizeof(key), new_value, sizeof(new_value)));
    choice_driver_destroy(choices);
    /* The overwrite performs eight programs; the cut stops the last one, so seven are performed. */
    TEST_ASSERT_EQUAL_UINT64((uint64_t)7U, test_program_total);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(test_device, &interrupted));
    TEST_ASSERT_TRUE(interrupted);
    easyflash_kv_destroy(test_adapter);
    test_adapter = NULL;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    assert_remount_matches_a_fresh_boot(key, sizeof(key), new_value);
}

static const struct test_entry tests[] = {
    TEST_ENTRY(
        test_create_returns_busy_while_another_adapter_is_alive_and_starts_fresh_after_destroy),
    TEST_ENTRY(test_create_refuses_a_geometry_the_build_does_not_take),
    TEST_ENTRY(test_create_formats_a_blank_device_so_that_an_absent_key_is_not_found),
    TEST_ENTRY(test_put_then_get_returns_the_stored_bytes),
    TEST_ENTRY(test_put_refuses_an_empty_value_and_leaves_the_key_absent),
    TEST_ENTRY(test_put_accepts_a_sixteen_byte_key_and_refuses_a_seventeen_byte_key),
    TEST_ENTRY(test_get_returns_buffer_too_small_and_leaves_output_unchanged),
    TEST_ENTRY(test_remove_returns_not_found_for_an_absent_key_and_deletes_a_present_one),
    TEST_ENTRY(test_put_replaces_the_value_of_the_same_key),
    TEST_ENTRY(test_sync_keeps_every_key_and_value),
    TEST_ENTRY(test_callbacks_refuse_a_null_context),
    TEST_ENTRY(test_keys_that_differ_only_in_the_high_nibble_stay_distinct),
    TEST_ENTRY(test_seeded_workload_0x1001_matches_the_reference_model_and_erases_a_sector),
    TEST_ENTRY(test_seeded_workload_0x2002_matches_the_reference_model_and_erases_a_sector),
    TEST_ENTRY(test_seeded_workload_0x3003_matches_the_reference_model_and_erases_a_sector),
    TEST_ENTRY(test_reopen_resets_the_library_and_keeps_every_value),
    TEST_ENTRY(test_remount_after_a_cut_before_the_deleted_status_matches_a_fresh_boot),
};

int main(int argc, char **argv)
{
    UNITY_BEGIN();
    run_selected_tests(argc, argv, tests, sizeof(tests) / sizeof(tests[0]));
    return UNITY_END();
}
