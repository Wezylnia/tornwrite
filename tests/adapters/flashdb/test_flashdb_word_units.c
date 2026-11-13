/* Tests of the FlashDB adapter in the build whose write granularity is 32 bits, the four-byte
 * program unit of the nRF52840 flash. The file is compiled only in that build tree. */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <flashdb_kv/flashdb_kv.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <refmodel/refmodel.h>
#include <unity.h>
#include <workload/workload.h>

#include "adapter_workload.h"
#include "inexact_assertions.h"

/* The seeded workloads: keys of the reference model, and the total of the sector count. */
#define SEEDED_KEY_COUNT        24U
#define SEEDED_SECTOR_COUNT     16U
#define WORD_PROGRAM_UNIT_BYTES 4U

static struct fsim_device *test_device;
static struct flashdb_kv *test_adapter;
static struct ref_model *test_model;
static struct wl_operation *test_operations;
static uint64_t test_program_count;
static uint64_t test_misaligned_program_count;

void setUp(void)
{
}

void tearDown(void)
{
    ref_model_destroy(test_model);
    test_model = NULL;
    free(test_operations);
    test_operations = NULL;
    flashdb_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
    test_program_count = 0U;
    test_misaligned_program_count = 0U;
}

/* Counts the programs of the device, and those that do not start and end on a multiple of the
 * four-byte program unit. */
static void count_program_alignment(void *context, uint64_t operation_index,
                                    enum fsim_trace_operation operation, uint64_t address_bytes,
                                    uint64_t length_bytes)
{
    (void)context;
    (void)operation_index;
    if (operation == FSIM_TRACE_OPERATION_PROGRAM) {
        ++test_program_count;
        if (address_bytes % WORD_PROGRAM_UNIT_BYTES != 0U ||
            length_bytes % WORD_PROGRAM_UNIT_BYTES != 0U) {
            ++test_misaligned_program_count;
        }
    }
}

/* The comparison geometry: 16 sectors of 4096 bytes, read one byte at a time and programmed in
 * four-byte words. */
static void create_test_device(void)
{
    test_program_count = 0U;
    test_misaligned_program_count = 0U;
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = WORD_PROGRAM_UNIT_BYTES};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_operation_observer(
                                              test_device, count_program_alignment, NULL));
}

static void create_formatted_store(void)
{
    create_test_device();
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_create(test_device, &test_adapter));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_format(test_adapter));
}

/* The sum of the erase counts of every sector. */
static uint64_t total_erase_count(void)
{
    uint64_t total = 0U;
    TEST_ASSERT_TRUE(adapter_total_erase_count(test_device, SEEDED_SECTOR_COUNT, &total));
    return total;
}

/* Runs one seeded workload of `operation_total` operations on a formatted store, checks it against
 * the reference model after every step, and returns the number of sector erases it made. Every
 * program of the device must start and end on a multiple of the four-byte unit. */
static uint64_t run_seeded_workload(uint64_t seed, size_t operation_total,
                                    size_t expected_absent_gets, size_t expected_absent_deletes,
                                    uint64_t expected_programs)
{
    size_t absent_gets = 0U;
    size_t absent_deletes = 0U;

    create_formatted_store();
    TEST_ASSERT_EQUAL_INT(REF_STATUS_OK, ref_model_create(SEEDED_KEY_COUNT, WL_KEY_BYTES,
                                                          WL_VALUE_BYTES, &test_model));
    test_operations = malloc(operation_total * sizeof(*test_operations));
    TEST_ASSERT_NOT_NULL(test_operations);
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK,
                          wl_generate(seed, SEEDED_KEY_COUNT, test_operations, operation_total));
    TEST_ASSERT_TRUE(adapter_count_absent_operations(
        test_operations, operation_total, SEEDED_KEY_COUNT, &absent_gets, &absent_deletes));
    TEST_ASSERT_EQUAL_UINT64(expected_absent_gets, absent_gets);
    TEST_ASSERT_EQUAL_UINT64(expected_absent_deletes, absent_deletes);

    struct adapter_workload workload = {.model = test_model};
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    workload.store = &store;
    const uint64_t erases_before = total_erase_count();
    TEST_ASSERT_TRUE(adapter_workload_run(&workload, test_operations, operation_total));
    const uint64_t erases = total_erase_count() - erases_before;
    TEST_ASSERT_EQUAL_UINT64(expected_programs, test_program_count);
    TEST_ASSERT_EQUAL_UINT64(0U, test_misaligned_program_count);
    ref_model_destroy(test_model);
    test_model = NULL;
    free(test_operations);
    test_operations = NULL;
    flashdb_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
    return erases;
}

/* The comparison layout takes four-byte program units. The one-byte geometry of the other build and
 * the sectors of 256 bytes are refused. */
static void test_supports_geometry_takes_the_word_unit_on_the_comparison_layout(void)
{
    const struct fsim_geometry word_program = {.sector_size_bytes = 4096U,
                                               .sector_count = 16U,
                                               .read_unit_bytes = 1U,
                                               .program_unit_bytes = 4U};
    const struct fsim_geometry byte_program = {.sector_size_bytes = 4096U,
                                               .sector_count = 16U,
                                               .read_unit_bytes = 1U,
                                               .program_unit_bytes = 1U};
    const struct fsim_geometry narrow_sectors = {.sector_size_bytes = 256U,
                                                 .sector_count = 8U,
                                                 .read_unit_bytes = 16U,
                                                 .program_unit_bytes = 16U};
    TEST_ASSERT_TRUE(flashdb_kv_supports_geometry(&word_program));
    TEST_ASSERT_FALSE(flashdb_kv_supports_geometry(&byte_program));
    TEST_ASSERT_FALSE(flashdb_kv_supports_geometry(&narrow_sectors));
}

/* The three seeds on the four-byte unit have the absent gets and deletes of the one-byte build.
 * Each program count is the trace total of the run: the create phase, then the workload.
 *
 * The create phase programs 96 words: 6 per sector of 16 sectors, 4 of 4 bytes and 2 of 12 bytes.
 * The trace attributes each workload operation its programs. Seed 0x7A11CE (4000 operations)
 * programs 8,816: 668 puts of a new key with 5 programs, 9 with 6 and 2 with 10; 645 overwrites
 * with 7, 17 with 8 and 6 with 12; 655 deletes of a present key with 1 and 12 with 2; gets and
 * deletes of absent keys program nothing. That makes 3,340 + 54 + 20 + 4,515 + 136 + 72 + 655 +
 * 24 = 8,816, so the run totals 8,912 with the create phase. Seed 0x20261018 (1000 operations)
 * programs 2,220: 170 new puts of 5 and 4 of 6, 161 overwrites of 7 and 7 of 8, 161 deletes of 1
 * and 1 of 2, which is 2,220 with the create phase 2,316. Seed 0x20261019 programs 2,234: 179 new
 * puts of 5 and 4 of 6, 158 overwrites of 7 and 4 of 8, 169 deletes of 1 and 4 of 2, which is
 * 2,234 with the create phase 2,330.
 *
 * The one-byte build erases 2 sectors in the first seed's workload and this build erases 8. The
 * trace of seed 0x7A11CE shows the 8 erases, of sectors 0 to 7 in that order, each the reclaim of
 * the oldest sector. The 15 data sectors fill with 53,128 program bytes of the workload (the 16th
 * is kept empty for the collector), and each later reclaim follows about 3,560 more bytes: at
 * 56,680, 60,248, 63,864, 67,384, 70,960, 74,536 and 78,100 bytes. The workload programs 78,432
 * bytes, so the eighth reclaim is the last one before its operations end. The other two seeds
 * program too few bytes to fill the store and erase no sector. */
static void test_seeded_workloads_on_the_word_unit_match_reference_and_erase_sectors(void)
{
    TEST_ASSERT_EQUAL_UINT64(8U, run_seeded_workload(UINT64_C(0x7A11CE), 4000U, 697U, 679U, 8912U));
    TEST_ASSERT_EQUAL_UINT64(0U,
                             run_seeded_workload(UINT64_C(0x20261018), 1000U, 154U, 166U, 2316U));
    TEST_ASSERT_EQUAL_UINT64(0U,
                             run_seeded_workload(UINT64_C(0x20261019), 1000U, 143U, 151U, 2330U));
}

/* A 3-byte key with a 5-byte value and a 1-byte key with a 13-byte value are stored on the word
 * unit: every program starts and ends on a multiple of four, and both values read back after a
 * reopen. The 110 programs are the 96 of the create phase (see the seeded test) and 14 of the
 * workload. The trace lists the first put's 8 programs at offsets 4, 36, 56, 76, 80, 84, 88 and 40,
 * of 4, 4, 20, 4, 4, 4, 4 and 4 bytes, and the second put's 6 at offsets 92, 112, 132, 136, 148
 * and 96, of 4, 20, 4, 12, 4 and 4 bytes. The reopen writes none. */
static void test_programs_on_the_word_unit_are_aligned_for_odd_key_and_value_sizes(void)
{
    static const uint8_t key_three[] = {0x61U, 0x62U, 0x63U};
    static const uint8_t value_five[] = {0x01U, 0x02U, 0x03U, 0x04U, 0x05U};
    static const uint8_t key_one[] = {0x64U};
    uint8_t value_thirteen[13];
    uint8_t output[16] = {0U};
    size_t output_length = 0U;

    memset(value_thirteen, 0x5AU, sizeof(value_thirteen));
    create_formatted_store();
    const struct kv_store store = flashdb_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, key_three, sizeof(key_three),
                                                  value_five, sizeof(value_five)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, key_one, sizeof(key_one),
                                                  value_thirteen, sizeof(value_thirteen)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.reopen(store.context));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key_three, sizeof(key_three),
                                                  output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value_five), output_length);
    TEST_ASSERT_EQUAL_MEMORY(value_five, output, sizeof(value_five));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, key_one, sizeof(key_one), output,
                                                  sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value_thirteen), output_length);
    TEST_ASSERT_EQUAL_MEMORY(value_thirteen, output, sizeof(value_thirteen));
    TEST_ASSERT_EQUAL_UINT64(110U, test_program_count);
    TEST_ASSERT_EQUAL_UINT64(0U, test_misaligned_program_count);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_supports_geometry_takes_the_word_unit_on_the_comparison_layout);
    RUN_TEST(test_seeded_workloads_on_the_word_unit_match_reference_and_erase_sectors);
    RUN_TEST(test_programs_on_the_word_unit_are_aligned_for_odd_key_and_value_sizes);
    return UNITY_END();
}
