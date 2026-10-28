#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <esp_idf_nvs_kv/scan_target.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <kvapi/kvapi.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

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
static const struct fsim_geometry nvs_layout = {.sector_size_bytes = 4096U,
                                                .sector_count = 16U,
                                                .read_unit_bytes = 1U,
                                                .program_unit_bytes = 1U};

static void test_scan_target_is_named_esp_idf_nvs(void)
{
    TEST_ASSERT_EQUAL_STRING("esp_idf_nvs", esp_idf_nvs_scan_target()->name);
}

/* The layouts of the STM32F407 boards, 4 sectors of 16,384 bytes and 7 sectors of 131,072 bytes,
 * are refused: NVS erases one 4096-byte page at a time (nvs_page.cpp, Page::SEC_SIZE and the
 * erase_range of a page), and a sector of 16 or 128 Kbytes cannot be erased in 4096-byte parts. */
static void test_scan_target_refuses_the_stm32f407_layouts(void)
{
    const struct scan_target *target = esp_idf_nvs_scan_target();
    const struct fsim_geometry layout_16k = {.sector_size_bytes = 16384U,
                                             .sector_count = 4U,
                                             .read_unit_bytes = 1U,
                                             .program_unit_bytes = 1U};
    const struct fsim_geometry layout_128k = {.sector_size_bytes = 131072U,
                                              .sector_count = 7U,
                                              .read_unit_bytes = 1U,
                                              .program_unit_bytes = 1U};
    TEST_ASSERT_FALSE(target->supports_geometry(&layout_16k));
    TEST_ASSERT_FALSE(target->supports_geometry(&layout_128k));
}

static void test_scan_target_supports_only_the_flash_layout(void)
{
    const struct scan_target *target = esp_idf_nvs_scan_target();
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
    TEST_ASSERT_TRUE(target->supports_geometry(&nvs_layout));
    TEST_ASSERT_FALSE(target->supports_geometry(&other_sector_count));
    TEST_ASSERT_FALSE(target->supports_geometry(&other_sector_size));
    TEST_ASSERT_FALSE(target->supports_geometry(&word_program));
    TEST_ASSERT_FALSE(target->supports_geometry(&word_read));
}

/* The campaign of seed 0x20261018 on the flash layout, with the retry and the preload as given. */
static struct scan_config nvs_campaign_config(bool retry, bool preload)
{
    struct scan_config config = {.flash_geometry = nvs_layout,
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
static FILE *run_nvs_campaign(const struct scan_config *config, struct scan_summary *summary_out)
{
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, scan_run_campaign(esp_idf_nvs_scan_target(), config, output, summary_out));
    return output;
}

/* Asserts that the stream holds `count` records, one line each, and nothing after them. A record is
 * the pieces of `expected` before a NULL, which concatenate to its line, newline included; each
 * record is compared whole, byte for byte. */
static void expect_record_lines(FILE *stream, const char *const *expected, size_t count)
{
    static char line[1U << 17];
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    size_t next = 0U;
    for (size_t record = 0U; record < count; ++record) {
        TEST_ASSERT_NOT_NULL(fgets(line, sizeof(line), stream));
        size_t offset = 0U;
        while (expected[next] != NULL) {
            const size_t length = strlen(expected[next]);
            TEST_ASSERT_EQUAL_MEMORY(expected[next], line + offset, length);
            offset += length;
            ++next;
        }
        ++next;
        TEST_ASSERT_EQUAL_STRING("", line + offset);
    }
    TEST_ASSERT_NULL(fgets(line, sizeof(line), stream));
}

/* Measures the update of the preloaded campaign after `filler_put_count` filler puts. The caller
 * frees the operations of the trace. */
static struct scan_update_trace measure_update_after(uint32_t filler_put_count)
{
    const struct scan_campaign campaign = {.target = esp_idf_nvs_scan_target(),
                                           .geometry = nvs_layout,
                                           .filler_put_count = filler_put_count,
                                           .preload_before_update = true};
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U, false};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_measure_update(&campaign, UINT64_C(0x20261018), &trace));
    return trace;
}

/* Counts the operations of `kind` in `trace`; an address of UINT64_MAX counts every address. */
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

/* The 40 records of the plain campaign. The update's flash operations are 170 to 184, so the
 * clean cuts are 15 operations with two choices each (30 records), 8 torn programs, the weak-sector
 * case and the nested recovery case.
 * - The overwrite is versioned: the new value's chunk gets the offset 128 (VER_1_OFFSET), and the
 *   index that names it is written last. The old value's chunk, offset 0, is erased only after the
 *   new index is in place (nvs_storage.cpp, writeItem).
 * - Cut 176 with choice 1 completes operation 176, the bitmap write that marks the new chunk's last
 *   entry written, and then power fails. The new chunk is complete but has no index. At the next
 *   mount the page load keeps the new chunk as its last item (lastItemIndex 4), and the final
 *   duplicate check (Page::mLoadEntryTable, nvs_page.cpp:734-741) searches the key's BLOB_DATA of
 * any version: the old chunk at entry 1 lies below it, so the check erases it. The old index then
 * names no data and the mount erases it (nvs_storage.cpp, eraseMismatchedBlobIndexes), so the key
 * reads as absent: neither the old nor the new value (cut_partial_value).
 * - Cut 177 with choice 0 stops before the read that follows that bitmap write, so it leaves the
 *   same state as cut 176 with choice 1.
 * - Cut 176 with choice 0 does not start that bitmap write. The new chunk's last entry stays empty,
 *   so the span check of the page load erases the incomplete chunk (nvs_page.cpp:719), and
 *   the old value survives.
 * - The weak-sector case is a stress case: it marks every sector weak at once, so
 *   the accepted update holds other bytes (confirmed_write_missing). Its cut is 343. */
static const char *const plain_campaign_records[] = {
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":170,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "0],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":170,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "1],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":171,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "0],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":171,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "1],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":172,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "0],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":172,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "1],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":173,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "0],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":173,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "1],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":173,\"fault_model\":\"torn_program\",\"choice_"
    "sequence\":[",
    "9,1,0,1,1,0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":174,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "0],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":174,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "1],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":174,\"fault_model\":\"torn_program\",\"choice_"
    "sequence\":[",
    "1,0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":175,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "0],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":175,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "1],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":175,\"fault_model\":\"torn_program\",\"choice_"
    "sequence\":[",
    "18],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":176,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "0],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":176,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "1],",
    "\"violation_rule\":\"cut_partial_value\",\"details\":\"recovered state is neither complete "
    "updat",
    "e state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":176,\"fault_model\":\"torn_program\",\"choice_"
    "sequence\":[",
    "0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":177,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "0],",
    "\"violation_rule\":\"cut_partial_value\",\"details\":\"recovered state is neither complete "
    "updat",
    "e state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":177,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "1],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":177,\"fault_model\":\"torn_program\",\"choice_"
    "sequence\":[",
    "10,0,1,0,2,1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "st",
    "ate\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":178,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "0],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":178,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "1],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":178,\"fault_model\":\"torn_program\",\"choice_"
    "sequence\":[",
    "2],\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":179,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "0],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":179,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "1],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":180,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "0],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":180,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "1],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":181,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "0],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":181,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "1],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":181,\"fault_model\":\"torn_program\",\"choice_"
    "sequence\":[",
    "3],\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":182,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "0],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":182,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "1],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":183,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "0],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":183,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "1],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":184,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "0],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":184,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "1],",
    "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":184,\"fault_model\":\"torn_program\",\"choice_"
    "sequence\":[",
    "2],\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":343,\"fault_model\":\"weak_sector\",\"choice_sequence\":"
    "[1",
    ",2,1,1,1,1,0,1,0,1,1,0,2,1,2,1,1,0,0,0,1,2,0,0,0,2,0,2,0,2,2,1,0,2,2,2,0,1,0,1,2,2,1,1,0,1,0,"
    "0,0",
    ",1,0,2,2,1,0,0,2,2,0,0,0,2,0,2,1,1,0,1,1,1,0,1,1,1,2,1,2,1,1,2,1,1,1,2,0,2,0,1,0,0,2,1,0,0,0,"
    "1,0",
    ",1,0,1,1,2,0,0,1,1,1,0,2,2,0,0,0,2,1,1,2,1,2,2,2,0,2,1,0,1,2,0,1,2,1,1,1,1,2,0,1,1,2,0,2,0,1,"
    "0,2",
    ",0,1,1,0,2,0,2,0,2,2,2,1,2,0,2,0,2,1,0,1,1,0,2,2,2,1,0,1,2,1,2,2,1,2,2,1,0,1,0,0,2,2,1,1,0,0,"
    "1,0",
    ",1,2,2,0,0,2,1,2,2,0,1,2,0,1,0,2,1,2,2,0,2,0,0,0,0,0,0,2,2,2,0,0,0,1,1,2,0,2,0,1,0,2,2,2,1,0,"
    "1,1",
    ",2,0,2,1,2,0,0,1,1,2,0,0,2,2,2,2,1,1,1,2,2,0,2,2,0,0,2,1,1,2,1,2,2,0,1,1,2,0,1,2,0,0,0,1,2,2,"
    "1,1",
    ",1,2,2,1,2,1,2,1,0,2,2,1,0,1,2,1,2,0,0,0,0,0,0,0,0,1,2,1,2,0,2,2,2,1,1,2,2,0,0,1,0,1,1,2,2,1,"
    "2,1",
    ",0,2,2,0,1,0,0,1,1,0,1,2,0,0,2,1,2,1,0,2,0,0,2,1,2,2,2,0,0,0,2,2,0,2,1,0,0,1,2,1,2,2,1,0,2,0,"
    "1,0",
    ",1,1,0,2,1,0,0,0,0,1,1,1,1,0,0,2,0,2,0,2,2,1,1,2,2,0,1,0,2,1,1,2,0,1,0,0,0,1,0,0,0,1,0,1,2,1,"
    "0,2",
    ",1,2,1,1,0,0,1,2,0,0,0,0,0,1,2,1,1,2,1,2,1,2,1,2,1,0,1,0,1,0,1,0,0,0,1,1,0,1,1,0,1,0,0,1,0,1,"
    "1,0",
    ",1,0,1,1,0,1,1,0,1,1,1,0,0,1,1,1,1,1,0,1,1,0,1,0,0,0,1,0,1,0,0,1,0,1,0,0,1,0,0,0,0,0,1,0,0,0,"
    "1,1",
    ",0,1,1,1,0,1,1,1,1,0,1,0,0,1,1,0,1,1,1,1,0,0,1,0,0,1,1,0,0,1,1,0,1,1,0,0,0,0,0,1,0,1,1,0,1,0,"
    "1,2",
    ",2],\"violation_rule\":\"confirmed_write_missing\",\"details\":\"committed update differs "
    "from t",
    "he expected state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"esp_idf_nvs\",\"workload_"
    "see",
    "d\":539365400,\"cut_operation_index\":170,\"fault_model\":\"clean_cut\",\"choice_sequence\":["
    "0,0",
    "],\"violation_rule\":null,\"details\":\"nested recovery cut interrupted first mount; retry "
    "resto",
    "red atomic state\"}\n",
    NULL,
};

/* The 38 records of the retry campaign: the plain campaign without the weak-sector and nested
 * cases, which do not run under retry, with the interrupted update put again after recovery. The
 * two cut_partial_value records of cuts 176 and 177 remain, because the first check of the retry
 * campaign, cut atomicity on the restarted instance, runs before the retry. */

static const char *const retry_campaign_records[] = {
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":170,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":170,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":171,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":171,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":172,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":172,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":173,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":173,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":173,\"fault_model\":\"torn_program\",\"choice_"
    "sequen",
    "ce\":[9,1,0,1,1,0],\"violation_rule\":null,\"details\":\"retried update committed; state "
    "matches",
    " the new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":174,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":174,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":174,\"fault_model\":\"torn_program\",\"choice_"
    "sequen",
    "ce\":[1,0],\"violation_rule\":null,\"details\":\"retried update committed; state matches the "
    "new",
    " state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":175,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":175,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":175,\"fault_model\":\"torn_program\",\"choice_"
    "sequen",
    "ce\":[18],\"violation_rule\":null,\"details\":\"retried update committed; state matches the "
    "new ",
    "state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":176,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":176,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[1],\"violation_rule\":\"cut_partial_value\",\"details\":\"recovered state is neither "
    "complet",
    "e update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":176,\"fault_model\":\"torn_program\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches the "
    "new s",
    "tate\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":177,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[0],\"violation_rule\":\"cut_partial_value\",\"details\":\"recovered state is neither "
    "complet",
    "e update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":177,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":177,\"fault_model\":\"torn_program\",\"choice_"
    "sequen",
    "ce\":[10,0,1,0,2,1],\"violation_rule\":null,\"details\":\"retried update committed; state "
    "matche",
    "s the new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":178,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":178,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":178,\"fault_model\":\"torn_program\",\"choice_"
    "sequen",
    "ce\":[2],\"violation_rule\":null,\"details\":\"retried update committed; state matches the "
    "new s",
    "tate\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":179,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":179,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":180,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":180,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":181,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":181,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":181,\"fault_model\":\"torn_program\",\"choice_"
    "sequen",
    "ce\":[3],\"violation_rule\":null,\"details\":\"retried update committed; state matches the "
    "new s",
    "tate\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":182,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":182,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":183,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":183,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":184,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":184,\"fault_model\":\"clean_cut\",\"choice_"
    "sequence",
    "\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches the new "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_retry_result\",\"library\":\"esp_idf_nvs\","
    "\"worklo",
    "ad_seed\":539365400,\"cut_operation_index\":184,\"fault_model\":\"torn_program\",\"choice_"
    "sequen",
    "ce\":[2],\"violation_rule\":null,\"details\":\"retried update committed; state matches the "
    "new s",
    "tate\"}\n",
    NULL,
};

/* The 52 records of the preload campaign. The preload makes 628 filler puts before the update, so
 * the update erases a sector (torn_erase 1) and its operations are 19. None of its clean cuts is a
 * violation in this layout; the one violation is the weak-sector stress case at cut 9723. */

static const char *const preload_campaign_records[] = {
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9639,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9639,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9640,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9640,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9641,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9641,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9642,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9642,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9642,\"fault_model\":\"torn_program\",\"choice_"
    "seq",
    "uence\":[9,1,0,1,1,0],\"violation_rule\":null,\"details\":\"recovered state matches a "
    "complete u",
    "pdate state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9643,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9643,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9643,\"fault_model\":\"torn_program\",\"choice_"
    "seq",
    "uence\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "stat",
    "e\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9644,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9644,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9644,\"fault_model\":\"torn_program\",\"choice_"
    "seq",
    "uence\":[18],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "sta",
    "te\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9645,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9645,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9645,\"fault_model\":\"torn_program\",\"choice_"
    "seq",
    "uence\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "stat",
    "e\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9646,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9646,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9646,\"fault_model\":\"torn_program\",\"choice_"
    "seq",
    "uence\":[2],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "stat",
    "e\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9647,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9647,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9647,\"fault_model\":\"torn_program\",\"choice_"
    "seq",
    "uence\":[2],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "stat",
    "e\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9648,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9648,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9648,\"fault_model\":\"torn_erase\",\"choice_"
    "seque",
    "nce\":[2,1,1,1,0,2,2,0,1,2,1,0,1,1,0,2,1,2,1,2,0,0,1,0,2,2,0,1,2,1,1,2,2,1,2,0,0,2,2,2,2,0,2,"
    "1,0",
    ",2,0,2,1,0,2,1,0,0,2,0,0,2,0,2,0,0,1,0,1,1,1,2,1,2,0,1,0,1,2,0,1,2,0,2,0,2,1,0,2,1,1,1,0,0,1,"
    "1,0",
    ",1,0,2,2,2,2,0,2,1,0,0,2,2,1,2,0,0,1,1,0,2,2,1,1,0,2,1,0,2,2,0,0,2,1,0,1,2,0,2,1,0,1,0,0,0,1,"
    "1,1",
    ",2,0,1,1,0,1,2,0,1,1,0,1,2,0,0,2,0,2,1,2,0,0,0,0,0,1,2,0,0,2,0,0,2,0,0,2,1,2,2,1,0,0,1,2,0,1,"
    "2,0",
    ",1,2,2,0,2,0,1,0,2,1,2,2,1,1,0,2,2,1,2,2,2,0,1,2,1,0,2,2,1,1,1,2,1,0,2,1,1,0,0,1,1,1,1,1,1,0,"
    "2,2",
    ",1,2,2,0,1,2,1,0,0,1,0,2,2,2,0,1,0,0,1,2,0,0,0,2,2,2,2,2,0,2,1,1,1,1,0,0,2,1,2,0,2,0,1,1,2,0,"
    "1,1",
    ",1,2,2,2,1,0,1,2,2,2,0,0,0,2,2,2,1,2,1,2,2,2,0,1,2,0,1,2,1,2,1,0,0,0,2,0,1,1,2,0,2,1,0,0,2,0,"
    "0,0",
    ",1,1,1,0,0,0,2,2,0,0,1,0,2,0,1,0,2,1,2,2,2,0,1,0,0,1,0,0,1,1,0,2,2,0,2,2,0,1,2,0,0,0,2,0,1,2,"
    "1,1",
    ",1,1,0,2,2,1,2,1,2,2,2,0,2,1,1,1,2,1,1,0,2,2,2,1,2,2,2,2,2,1,1,2,1,1,1,1,1,0,0,1,1,2,2,2,1,1,"
    "1,0",
    ",2,0,1,1,2,1,1,1,1,2,0,0,0,1,0,0,1,0,2,1,1,1,1,2,0,0,0,2,2,0,2,0,0,2,0,0,2,0,2,0,0,1,1,1,1,1,"
    "0,2",
    ",0,2,1,2,2,2,0,2,1,0,1,0,0,2,2,0,0,2,0,2,2,0,1,2,0,0,0,1,0,0,2,2,1,1,0,0,2,1,1,1,0,2,2,1,0,1,"
    "1,2",
    ",2,0,2,1,0,1,2,2,1,1,0,2,0,0,2,2,2,1,0,1,0,1,2,2,2,2,1,2,1,0,1,1,1,1,0,2,0,2,0,1,1,2,1,2,1,0,"
    "1,2",
    ",0,0,0,1,0,2,1,0,0,0,2,1,1,2,2,0,0,0,2,1,2,0,1,2,0,2,0,1,2,1,0,2,1,2,1,0,2,2,2,0,2,0,2,2,0,1,"
    "2,2",
    ",2,2,0,1,2,1,0,0,0,1,1,0,2,2,0,0,0,1,2,1,2,1,1,1,2,0,1,2,1,1,2,1,1,2,0,1,0,0,1,0,0,1,1,2,0,2,"
    "0,2",
    ",2,0,0,1,0,1,1,0,0,2,2,0,0,2,0,1,0,0,0,1,1,1,1,2,1,0,2,0,2,1,1,2,0,1,0,1,1,2,2,1,1,1,0,1,1,2,"
    "2,1",
    ",1,0,0,1,2,0,0,2,0,2,0,2,1,1,0,0,2,2,0,1,2,2,1,0,1,2,1,2,2,1,1,2,1,1,1,0,1,2,0,1,0,0,2,1,0,1,"
    "1,1",
    ",2,1,0,1,0,0,2,1,2,2,1,1,2,2,2,0,2,0,2,1,2,0,2,1,1,2,0,2,2,2,0,0,1,0,1,2,2,2,0,1,1,1,1,1,2,2,"
    "0,2",
    ",0,2,2,0,0,0,1,1,1,1,1,0,0,0,2,0,2,2,0,2,1,1,1,0,0,2,0,0,1,2,0,1,0,1,2,2,1,1,1,1,1,2,0,0,1,0,"
    "0,1",
    ",1,1,0,1,0,1,2,1,2,0,0,1,2,1,0,0,1,2,0,2,1,0,0,2,1,0,1,2,1,2,2,2,2,0,0,1,1,0,2,0,2,0,1,1,2,0,"
    "2,0",
    ",2,1,2,1,0,1,2,0,1,2,0,2,2,2,1,2,0,0,2,2,1,2,0,1,1,2,2,1,1,2,2,2,2,2,0,2,1,2,2,0,1,0,1,0,0,1,"
    "1,0",
    ",2,2,2,2,1,2,2,2,0,0,0,2,1,2,1,2,0,1,2,2,0,2,0,1,0,0,2,0,0,2,0,2,0,2,1,1,0,1,1,1,1,2,2,0,1,1,"
    "0,2",
    ",2,0,2,2,1,0,0,1,1,0,1,2,1,1,0,0,2,1,2,2,1,1,2,1,0,2,0,0,0,1,2,0,2,1,0,2,0,1,0,0,0,0,0,2,2,1,"
    "1,1",
    ",1,2,1,2,1,1,2,2,1,1,0,2,2,1,0,0,2,2,0,1,0,0,2,1,0,0,1,1,0,0,1,0,2,1,1,2,1,1,1,1,1,1,1,1,2,1,"
    "0,2",
    ",2,0,0,2,0,0,2,2,0,2,2,1,1,2,2,0,2,0,1,0,0,0,1,2,0,0,2,0,2,2,2,2,2,1,0,2,0,1,2,2,1,2,2,1,2,2,"
    "1,0",
    ",0,0,1,0,1,1,1,1,2,2,2,1,2,2,2,1,1,1,0,1,2,1,0,2,1,1,1,0,1,0,2,1,1,0,0,1,0,2,0,1,2,1,2,1,0,1,"
    "2,0",
    ",1,1,0,0,2,0,1,0,0,1,1,0,0,1,2,2,2,0,2,0,0,0,0,1,1,0,0,2,0,1,0,2,0,2,1,0,2,2,0,0,2,1,2,0,2,0,"
    "2,2",
    ",1,0,0,2,2,0,1,1,1,1,0,1,0,1,0,1,1,1,0,0,0,1,2,2,2,2,0,2,0,0,2,1,0,1,0,1,2,0,1,2,1,1,2,0,2,1,"
    "1,0",
    ",2,0,2,0,2,1,0,1,0,1,2,1,0,2,2,1,0,1,1,2,0,1,2,1,2,1,2,1,2,0,0,0,2,0,1,0,0,1,2,2,0,0,2,2,2,2,"
    "1,0",
    ",2,2,0,0,0,2,0,0,1,1,1,0,1,1,0,0,0,0,0,1,0,2,0,1,2,1,1,1,0,2,1,0,1,0,1,0,1,1,2,2,0,0,0,1,1,1,"
    "1,1",
    ",1,2,0,2,0,1,0,0,2,2,1,1,0,1,0,0,0,2,0,1,1,1,1,1,0,0,1,0,1,2,2,1,1,0,2,0,2,0,2,0,0,2,2,0,2,1,"
    "0,2",
    ",1,0,2,1,2,0,0,1,1,0,1,1,0,0,0,2,1,1,0,1,1,1,2,1,1,1,0,1,2,2,1,1,1,2,1,2,1,0,0,2,0,2,0,2,2,2,"
    "1,0",
    ",2,1,1,0,0,0,1,1,1,1,1,0,1,1,0,0,1,1,1,1,0,2,1,1,2,1,0,1,2,2,2,1,2,1,0,0,0,1,2,1,0,1,2,2,1,2,"
    "1,2",
    ",1,0,0,1,1,0,1,2,2,2,1,1,1,0,1,1,1,0,1,2,1,2,1,2,0,1,2,0,0,1,2,1,1,1,1,1,2,1,0,2,0,2,1,0,0,2,"
    "2,2",
    ",2,0,0,2,1,2,0,2,2,2,0,0,2,0,2,1,0,2,0,1,0,1,0,0,1,2,1,0,0,2,0,2,2,2,2,0,0,0,0,2,0,0,2,2,0,1,"
    "0,1",
    ",1,2,1,0,0,2,0,0,2,0,1,2,0,1,1,1,0,2,1,1,0,0,0,0,1,0,1,2,1,2,0,2,0,2,2,0,2,0,1,1,1,0,0,0,2,0,"
    "0,0",
    ",2,2,1,2,1,0,1,2,2,1,0,1,1,0,0,1,1,0,1,0,2,1,1,1,2,1,2,2,1,1,2,1,1,2,2,2,0,0,2,1,2,2,2,1,0,2,"
    "2,0",
    ",0,2,2,0,1,1,0,2,0,1,2,0,1,1,2,0,0,2,0,2,2,0,1,2,1,1,2,1,2,1,2,2,2,0,2,2,2,1,2,2,0,0,2,2,1,2,"
    "1,0",
    ",2,0,0,0,2,1,2,2,2,1,0,1,2,0,2,2,2,0,2,2,2,2,0,0,2,1,0,0,0,1,2,1,0,0,2,2,1,2,0,1,1,1,2,1,0,2,"
    "0,0",
    ",2,1,1,1,0,1,2,1,1,2,0,0,2,1,0,0,0,2,1,1,0,2,1,0,2,1,0,0,1,0,1,1,1,1,1,1,1,0,2,1,2,2,1,2,0,0,"
    "1,0",
    ",2,0,0,1,1,2,0,0,2,2,0,0,2,0,2,1,1,1,2,2,1,0,0,1,1,2,1,0,2,1,0,0,0,1,0,2,0,2,2,1,1,2,1,0,0,2,"
    "2,1",
    ",2,0,2,2,2,1,2,1,1,2,0,2,2,0,0,1,2,1,2,0,0,1,2,2,2,1,1,0,2,1,1,2,0,2,2,2,0,1,2,0,0,2,0,1,2,0,"
    "0,1",
    ",2,0,2,1,0,2,0,1,0,1,2,2,2,2,2,0,0,1,0,0,0,1,0,2,2,0,0,0,0,1,0,0,1,1,1,2,0,0,0,2,2,2,2,0,0,1,"
    "2,1",
    ",0,1,1,2,0,1,1,1,2,2,0,2,0,1,1,1,2,2,0,2,0,0,0,1,2,1,2,2,1,1,2,1,2,1,0,2,0,0,1,2,0,2,2,2,0,1,"
    "0,1",
    ",1,0,1,2,1,1,2,1,1,2,0,1,2,2,1,2,0,0,0,0,0,0,0,2,0,1,1,2,1,1,1,2,0,2,0,2,0,1,0,0,2,0,0,0,2,2,"
    "2,0",
    ",0,1,1,1,2,2,1,2,1,0,1,0,2,2,2,2,1,0,2,2,2,2,0,0,1,1,0,2,2,1,1,0,2,0,1,1,2,0,0,0,0,1,1,1,2,2,"
    "0,2",
    ",1,2,1,2,1,1,2,1,0,2,1,1,2,2,2,0,1,0,1,2,0,0,1,1,1,0,2,2,1,0,1,1,0,2,2,1,0,2,2,2,0,0,2,1,2,2,"
    "0,0",
    ",0,0,1,0,1,1,2,2,0,1,2,0,0,0,2,1,0,2,0,2,2,1,0,2,1,0,2,0,1,0,1,2,1,2,0,1,1,0,1,2,0,2,0,2,2,0,"
    "1,0",
    ",1,0,2,2,0,1,0,0,2,2,0,1,0,2,2,2,0,0,2,0,2,0,1,1,2,2,1,2,2,2,1,0,1,0,1,0,1,2,0,2,2,2,0,2,1,1,"
    "1,0",
    ",2,2,0,1,2,0,0,1,0,2,2,0,0,2,1,0,1,1,0,1,0,2,2,2,1,1,1,0,1,1,2,2,0,1,2,2,0,1,1,0,0,2,0,0,0,0,"
    "2,1",
    ",0,2,1,1,0,0,0,0,1,2,2,0,2,0,0,0,1,1,0,1,0,1,2,0,0,1,2,1,2,2,2,2,1,0,1,0,2,2,0,2,1,2,2,1,1,1,"
    "2,1",
    ",0,1,1,0,0,0,2,2,2,2,1,2,2,1,2,2,1,0,1,0,1,0,2,0,1,2,1,1,1,0,0,1,1,2,2,1,0,2,0,2,0,2,0,2,0,2,"
    "2,0",
    ",0,0,2,1,0,0,0,1,1,2,2,2,0,2,2,1,1,2,2,1,1,2,0,2,2,1,1,0,2,0,2,0,2,2,0,1,0,1,1,0,0,0,0,1,2,2,"
    "0,2",
    ",0,2,2,0,1,0,1,0,0,2,1,1,0,2,2,1,1,0,0,2,0,1,2,0,1,2,2,0,0,0,0,1,2,2,0,2,0,1,1,1,0,0,0,0,1,0,"
    "2,0",
    ",0,0,1,1,1,0,1,0,2,0,1,0,1,1,1,1,0,1,1,1,0,2,0,1,2,2,0,0,1,0,2,1,1,0,0,2,1,2,2,1,0,0,1,1,0,2,"
    "2,0",
    ",2,1,2,1,1,0,1,0,1,1,0,0,1,0,0,2,0,2,1,0,1,1,2,0,2,1,1,1,2,2,0,1,1,0,0,2,0,0,2,1,2,1,2,1,1,1,"
    "1,0",
    ",0,1,2,0,1,2,0,1,1,2,0,2,2,0,2,0,0,1,0,1,2,0,0,1,2,2,0,1,1,2,2,1,1,1,2,2,0,0,1,2,2,2,2,1,1,0,"
    "0,1",
    ",0,1,0,2,1,0,0,2,0,1,0,1,1,0,2,1,1,2,0,2,2,0,0,0,2,1,1,2,2,1,2,2,0,2,1,0,2,1,0,0,1,0,0,2,1,1,"
    "0,1",
    ",2,0,0,2,2,1,0,1,2,0,1,0,2,1,2,1,1,0,2,2,1,2,1,0,2,2,1,0,1,2,0,1,2,2,0,0,1,1,2,1,0,0,1,2,0,0,"
    "2,2",
    ",2,2,0,0,0,2,1,2,1,1,2,1,0,2,1,0,0,2,1,1,1,2,0,2,1,0,1,0,1,1,2,0,1,0,1,1,0,0,0,0,0,0,1,0,1,2,"
    "0,2",
    ",0,0,0,1,2,0,0,1,2,1,0,0,2,0,1,1,2,0,0,2,2,1,0,1,2,2,1,0,1,0,2,0,1,1,0,1,2,1,0,0,1,1,0,0,2,2,"
    "1,0",
    ",0,0,2,0,1,1,2,1,2,1,2,0,2,0,1,0,2,0,2,0,0,0,1,2,2,2,1,2,0,0,1,0,2,0,0,0,2,2,1,2,1,1,2,1,2,0,"
    "0,2",
    ",0,2,0,0,2,2,2,1,1,1,1,0,2,0,2,2,1,2,1,0,1,0,1,0,1,1,2,0,0,2,2,0,1,2,2,2,0,0,1,1,2,2,0,1,2,2,"
    "2,0",
    ",1,1,2,1,1,2,0,2,0,1,0,2,2,0,2,0,1,2,0,2,1,2,0,1,0,2,1,2,1,0,2,2,2,1,1,0,2,0,0,2,0,0,1,2,1,1,"
    "2,0",
    ",1,1,2,2,2,0,0,1,2,1,0,1,2,2,1,2,0,2,2,0,2,1,2,1,0,2,1,0,2,2,2,0,2,0,1,1,2,0,2,0,0,0,0,2,0,1,"
    "2,0",
    ",2,0,2,1,1,1,2,1,1,0,1,1,2,2,1,0,2,1,1,0,1,0,0,2,1,2,0,1,2,0,1,2,2,1,1,1,2,2,0,1,0,2,0,1,0,1,"
    "0,0",
    ",1,0,1,0,1,0,1,1,2,1,0,2,0,1,0,1,0,1,2,0,1,2,2,1,2,1,1,2,1,1,0,1,0,2,0,0,0,0,0,1,1,1,0,2,0,0,"
    "2,2",
    ",2,2,1,0,1,1,0,2,1,0,0,2,2,0,1,0,0,0,2,2,2,0,0,2,0,0,2,0,0,2,2,0,1,0,2,2,2,1,1,1,0,0,1,2,0,0,"
    "1,0",
    ",2,2,2,1,2,2,1,0,0,0,0,1,2,2,2,2,2,1,0,1,1,0,1,1,2,2,2,1,1,2,0,1,0,2,1,1,2,1,2,1,2,2,0,0,2,0,"
    "2,1",
    ",2,0,2,0,2,0,1,0,1,2,2,2,2,0,2,0,2,1,1,2,0,2,2,1,0,1,1,1,0,1,1,0,1,0,2,2,0,2,0,1,2,0,2,2,2,0,"
    "0,1",
    ",1,0,0,2,0,1,0,1,2,0,2,1,0,2,0,1,2,1,1,0,1,2,0,2,0,1,2,0,0,1,2,1,1,2,0,1,1,2,1,2,1,0,2,0,0,1,"
    "2,1",
    ",0,0,1,2,1,0,0,2,1,2,2,2,0,0,0,2,1,1,0,0,0,0,1,0,0,1,2,0,0,1,1,2,1,1,0,2,2,2,0,0,1,2,1,0,2,2,"
    "1,1",
    ",0,2,0,1,0,1,0,1,2,2,1,1,2,2,2,0,0,0,0,1,2,0,2,2,1,2,1,0,0,2,2,1,1,0,0,2,0,2,1,2,1,1,0,0,1,0,"
    "2,2",
    ",2,2,1,1,0,1,0,0,0,2,0,1,0,0,2,2,2,0,1,2,1,2,2,0,1,2,1,2,1,2,0,0,1,2,1,1,0,0,2,2,2,0,1,0,2,1,"
    "0,0",
    ",0,2,2,1,1,1,2,0,0,2,0,1,1,0,2,0,0,2,0,2,2,1,2,2,1,1,1,0,2,0,0,1,0,0,2,2,0,1,1,2,1,1,1,1,0,2,"
    "1,2",
    ",1,2,2,1,2,1,0,2,1,1,0,0,1,1,0,2,1,0,2,1,2,0,0,1,2,1,2,1,1,2,0,1,0,1,2,2,1,0,0,2,0,1,1,0,2,2,"
    "0,1",
    ",1,0,2,1,0,0,2,1,1,0,1,1,1,2,1,0,2,2,1,0,2,0,1,0,2,0,0,0,2,1,0,0,0,2,2,1,0,2,0,0,2,1,2,1,2,0,"
    "1,2",
    ",2,1,2,1,2,2,1,1,1,0,2,1,0,2,2,0,0,1,2,0,0,0,1,2,2,2,0,2,1,2,1,0,1,0,0,2,1,0,1,1,0,2,0,2,0,1,"
    "2,1",
    ",2,2,1,0,1,2,2,2,2,0,0,2,2,1,1,2,1,0,0,1,0,1,1,2,2,1,2,0,1,1,0,0,1,0,2,2,1,0,2,0,1,1,2,2,2,1,"
    "0,0",
    ",1,2,0,1,1,2,0,2,2,1,0,1,2,1,2,2,0,2,1,0,1,1,2,1,1,2,2,0,2,0,2,1,2,2,1,1,0,0,0,2,0,0,1,0,2,0,"
    "1,1",
    ",0,1,0,1,0,1,0,1,2,2,0,1,1,2,2,0,1,1,1,0,2,2,1,2,0,2,0,2,2,2,2,1,1,1,0,1,1,1,2,0,0,2,2,2,1,0,"
    "1,1",
    ",1,1,0,2,0,0,0,0,2,2,0,2,1,1,1,1,2,2,1,1,2,1,2,0,1,1,1,2,2,1,0,2,0,0,1,2,0,0,1,1,1,0,2,0,0,1,"
    "1,2",
    ",1,2,1,0,0,1,1,0,0,1,0,2,1,1,2,1,1,1,1,1,1,2,0,0,2,2,1,0,0,2,1,2,1,1,2,1,2,2,2,2,2,2,1,2,1,0,"
    "0,2",
    ",1,1,0,2,0,1,0,2,2,1,1,1,0,2,1,1,2,2,2,1,2,0,0,0,1,1,2,0,1,1,1,2,1,1,2,1,0,2,0,0,1,1,2,2,0,2,"
    "1,2",
    ",2,0,2,2,1,1,0,2,1,1,0,1,2,1,1,2,0,2,1,0,1,2,2,0,1,1,2,0,1,0,2,1,2,1,2,0,0,1,1,1,0,0,2,1,2,1,"
    "1,0",
    ",0,0,0,2,0,0,0,0,2,0,1,1,0,1,0,0,2,1,2,2,1,2,0,0,0,2,0,1,2,0,0,0,2,2,2,1,1,1,0,1,2,2,0,1,0,1,"
    "1,2",
    ",0,2,0,2,0,1,0,2,1,2,2,1,2,2,2,2,1,1,0,1,0,2,2,0,0,0,1,2,1,2,1,1,0,0,0,0,0,1,2,2,1,0,1,1,0,1,"
    "2,1",
    ",0,1,0,1,2,0,1,2,1,2,1,0,1,2,2,0,2,0,0,1,1,2,0,0,1,1,0,2,1,2,1,0,1,2,1,2,1,1,0,0,1,2,2,2,1,1,"
    "0,1",
    ",1,0,1,0,0,1,0,0,1,0,1,2,1,0,2,0,0,0,1,2,1,2,2,2,2,1,2,2,2,1,0,1,1,2,0,0,2,0,1,1,0,2,2,0,0,0,"
    "0,1",
    ",2,2,2,2,0,2,1,1,1,2,1,2,0,0,0,2,1,1,0,0,1,2,0,0,0,2,2,2,2,1,2,0,2,1,0,2,2,1,0,0,2,2,2,0,1,0,"
    "1,2",
    ",1,0,1,0,1,2,1,2,2,0,0,2,1,2,0,1,1,1,2,2,2,0,0,2,1,1,2,2,1,0,2,0,2,1,0,0,0,0,1,0,2,2,2,1,2,1,"
    "0,0",
    ",1,1,1,2,1,2,1,0,2,1,1,1,2,2,1,0,2,1,0,0,2,1,1,1,0,0,2,2,0,1,1,1,0,1,1,0,0,0,0,2,1,0,1,0,1,0,"
    "0,1",
    ",0,0,2,2,0,2,0,1,1,2,0,1,0,0,0,2,0,1,2,2,1,1,2,1,2,0,2,1,1,1,1,1,2,2,1,0,2,1,0,0,2,0,0,2,2,0,"
    "2,2",
    ",1,1,0,0,1,0,0,0,0,1,2,2,0,0,1,0,1,1,2,1,0,1,2,1,1,0,2,0,2,2,1,1,1,2,2,1,2,0,1,1,1,2,2,2,1,0,"
    "0,2",
    ",1,0,0,0,0,0,0,1,0,0,1,0,2,2,0,1,0,2,1,0,1,0,1,2,1,1,0,1,1,2,1,1,0,2,0,1,1,1,2,0,1,0,1,0,1,1,"
    "1,2",
    ",1,2,0,0,1,0,1,1,2,2,1,2,1,2,0,1,0,2,2,1,1,1,2,2,0,0,1,2,2,0,1,1,2,0,1,2,0,0,2,0,0,2,2,1,1,1,"
    "0,2",
    ",0,2,1,1,2,1,0,1,2,2,2,0,2,2,0,2,1,0,2,2,2,1,1,0,2,2,2,0,1,0,2,2,2,2,1,2,1,2,2,2,2,1,0,2,2,1,"
    "2,1",
    ",2,0,2,0,0,2,1,1,1,2,0,2,0,1,0,2,2,2,0,2,2,0,1,1,0,2,0,0,0,0,0,1,1,0,1,1,1,0,2,0,2,2,1,2,1,2,"
    "0,1",
    ",2,2,2,0,2,0,2,0,0,1,1,1,1,0,1,0,0,0,0,1,1,0,0,1,0,1,1,1,0,1,1,0,0,0,1,2,2,2,2,2,1,1,2,0,2,1,"
    "0,0",
    ",2,1,2,2,1,1,2,0,1,2,0,0,0,0,1,1,1,1,0,2,0,0,2,2,1,0,1,0,0,2,0,2,0,2,0,2,1,0,0,1,0,1,1,2,1,0,"
    "1,0",
    ",0,1,0,0,2,1,2,2,0,2,2,1,1,1,0,1,1,0,0,0,2,2,0,0,1,2,0,1,1,1,1,0,0,2,2,1,0,0,1,2,2,1,2,1,1,0,"
    "1,0",
    ",1,1,2,1,0,2,1,1,1,1,2,0,0,1,2,1,1,0,1,2,2,0,2,1,1,2,2,1,0,2,0,0,2,2,0,2,0,1,0,0,2,0,2,1,2,1,"
    "0,0",
    ",0,0,1,2,2,0,2,2,0,1,1,2,1,2,0,1,1,2,2,0,2,1,0,0,1,0,1,1,0,2,1,1,0,1,1,0,2,2,2,2,1,0,1,2,2,2,"
    "2,2",
    ",2,0,1,0,1,0,1,2,2,1,2,0,1,0,1,0,0,0,2,0,2,1,2,1,2,0,1,2,2,1,0,0,1,2,2,0,0,0,2,0,1,2,1,0,2,0,"
    "0,1",
    ",0,2,2,0,0,1,2,2,0,0,1,2,2,2,1,2,1,0,0,2,1,1,1,0,0,2,1,1,2,1,2,0,1,2,0,0,1,1,1,1,0,2,0,2,0,2,"
    "2,2",
    ",2,1,2,1,0,0,2,1,0,2,1,1,1,0,1,2,2,0,2,1,0,2,2,0,0,2,1,1,1,1,1,0,1,1,1,2,1,1,1,2,2,1,2,1,1,1,"
    "2,2",
    ",2,1,1,1,1,1,2,2,2,2,2,2,0,2,2,1,0,0,1,1,0,2,1,2,1,1,2,0,0,2,2,0,1,1,1,0,1,2,0,0,1,2,1,0,0,1,"
    "1,0",
    ",0,2,1,1,1,0,2,1,2,2,2,2,0,1,2,1,1,1,1,0,0,1,0,0,2,2,1,1,0,0,1,1,0,2,0,1,2,1,0,0,2,2,2,0,2,1,"
    "1,0",
    ",2,0,2,0,1,2,0,1,0,1,0,0,1,2,2,0,0,1,1,2,1,2,0,1,1,1,2,1,0,0,2,1,0,0,1,0,2,1,0,2,1,2,1,2,2,1,"
    "0,1",
    ",0,1,2,2,1,1,1,1,1,2,2,0,1,1,0,1,0,1,0,0,2,0,1,0,1,0,1,0,0,1,2,2,2,2,2,2,2,2,1,1,0,2,2,0,2,0,"
    "0,0",
    ",1,0,1,0,1,0,1,0,1,2,0,1,1,2,2,1,1,0,2,2,2,1,0,0,1,1,2,2,0,0,0,0,0,1,0,0,0,1,1,0,1,1,0,0,2,0,"
    "2,2",
    ",2,2,2,1,0,0,2,1,0,2,1,0,1,2,2,1,2,2,1,2,1,0,2,2,1,1,2,1,1,2,0,2,2,1,2,0,0,1,2,0,2,1,0,0,0,1,"
    "1,1",
    ",2,0,2,0,2,1,2,1,1,0,0,1,1,1,2,1,1,0,0,1,1,1,2,0,0,2,2,2,0,0,0,1,2,0,0,0,1,1,2,1,0,1,2,0,0,1,"
    "2,1",
    ",2,0,2,0,1,0,1,0,1,0,2,2,2,0,2,1,0,1,2,2,2,1,2,2,2,1,1,0,2,0,2,1,0,2,0,1,1,0,2,0,2,1,0,2,2,0,"
    "2,0",
    ",2,1,1,0,1,0,2,0,0,0,0,0,1,0,1,2,0,0,0,2,0,0,2,0,1,2,2,1,2,0,0,2,1,0,1,2,2,2,1,2,0,0,0,2,1,1,"
    "0,2",
    ",1,2,2,2,1,0,1,0,0,1,0,0,1,0,0,1,0,0,0,1,0,0,0,1,1,2,0,0,2,2,0,2,2,2,2,2,2,1,1,2,2,1,2,0,0,2,"
    "1,0",
    ",0,1,0,0,0,1,1,2,0,2,1,2,2,1,2,2,2,0,2,0,0,1,0,1,0,2,2,0,1,0,0,2,0,1,2,1,2,1,1,1,2,2,2,1,0,0,"
    "2,0",
    ",1,2,0,0,0,1,2,1,0,2,1,0,1,0,1,2,1,0,0,1,2,1,2,0,0,1,2,2,0,1,2,1,0,1,0,0,2,1,0,0,0,2,2,0,1,0,"
    "1,1",
    ",0,0,1,1,0,1,0,2,1,2,2,1,1,0,0,2,2,0,0,2,2,2,2,0,2,2,1,2,2,2,1,2,2,1,1,0,0,0,0,2,0,1,2,0,2,1,"
    "1,2",
    ",2,1,0,2,0,0,2,2,1,1,2,2,0,1,1,1,1,1,0,1,1,0,0,1,0,0,2,2,2,2,0,1,2,0,2,0,1,1,0,1,0,2,0,1,1,0,"
    "0,1",
    ",0,1,2,0,1,0,0,1,1,1,0,0,0,1,0,2,2,1,1,2,0,2,0,0,1,0,1,1,1,1,0,1,0,2,0,1,0,0,2,0,2,1,1,1,1,0,"
    "2,2",
    ",0,1,0,1,2,2,1,2,2,1,0,0,2,2,2,1,0,0,2,1,0,2,0,0,2,0,2,1,0,0,0,0,2,1,1,1,2,1,1,1,0,0,0,2,0,1,"
    "1,1",
    ",2,0,2,0,2,0,1,0,2,1,2,1,2,1,2,2,2,0,2,1,1,1,2,1,1,2,1,0,2,1,0,0,1,2,0,1,2,0,1,1,1,0,1,2,0,2,"
    "2,0",
    ",2,2,1,2,1,1,0,2,1,0,1,2,1,0,1,0,0,1,0,2,1,0,0,2,1,1,0,1,1,1,0,2,0,0,0,0,1,1,2,1,1,0,0,0,2,2,"
    "1,0",
    ",0,0,1,0,2,2,2,0,0,0,0,2,0,0,2,1,2,0,2,0,1,0,0,2,2,1,2,0,1,1,1,2,0,1,1,2,0,0,0,1,0,2,1,2,1,1,"
    "0,2",
    ",0,1,2,2,0,1,2,1,2,0,1,2,2,1,0,1,1,1,2,2,0,1,2,2,0,0,2,1,2,1,2,0,0,0,2,1,0,2,1,0,2,1,2,2,2,2,"
    "1,2",
    ",1,1,0,1,1,0,0,0,0,0,1,1,0,0,0,1,1,1,1,1,2,1,1,1,2,2,1,2,0,2,0,0,0,2,1,2,1,2,0,0,2,1,2,2,2,0,"
    "2,0",
    ",0,0,1,1,0,0,0,0,1,0,2,2,0,2,0,0,0,1,0,0,1,2,2,0,1,1,0,1,0,2,2,2,1,2,2,2,2,0,0,0,1,1,2,2,1,1,"
    "2,2",
    ",2,1,0,2,0,1,2,0,0,0,1,1,2,2,0,2,2,2,0,2,2,2,2,1,1,0,1,1,1,2,0,2,2,2,2,0,2,2,1,2,2,2,0,1,2,1,"
    "1,0",
    ",2,1,0,2,0,0,2,1,2,1,2,0,0,0,2,1,1,2,2,2,0,2,1,1,2,0,0,2,2,0,2,1,0,1,1,1,0,2,1,2,1,1,1,1,2,0,"
    "2,1",
    ",0,0,1,2,1,1,0,1,1,2,1,1,2,2,1,2,2,0,0,2,0,0,2,0,2,0,0,0,0,2,2,1,1,0,0,2,2,2,0,2,1,0,0,1,1,1,"
    "1,2",
    ",0,1,0,1,2,2,1,1,2,2,2,2,1,2,2,2,1,1,0,0,0,1,1,0,2,2,1,1,2,2,2,1,1,0,1,0,1,2,0,1,0,2,2,1,1,0,"
    "1,2",
    ",1,1,0,2,2,2,2,2,0,2,0,0,0,0,1,0,0,1,0,0,2,0,1,1,2,2,1,2,2,0,2,0,0,2,2,2,1,2,2,1,0,1,0,0,1,1,"
    "1,1",
    ",2,0,1,0,2,2,1,2,0,2,0,2,0,2,2,1,0,2,0,1,1,1,0,1,1,0,1,1,0,1,0,0,2,2,2,0,0,0,0,1,1,1,1,2,2,0,"
    "0,1",
    ",2,0,0,1,1,1,2,0,0,2,0,1,2,0,2,0,0,1,0,0,1,0,1,2,0,0,1,1,0,2,0,0,0,2,2,2,1,0,0,0,0,0,2,1,2,0,"
    "1,1",
    ",2,1,2,0,1,2,1,0,2,1,0,2,2,1,0,0,1,2,1,2,2,1,2,1,0,2,1,0,1,1,2,0,1,2,0,1,0,0,2,0,0,0,1,0,2,0,"
    "2,1",
    ",1,1,0,2,2,0,1,2,0,0,2,0,2,0,0,0,1,1,1,1,0,2,2,2,2,0,0,2,0,0,0,2,1,1,2,1,2,2,2,0,2,2,0,2,1,1,"
    "0,0",
    ",2,2,1,2,1,0,0,2,1,1,0,2,0,2,2,0,1,1,1,0,0,2,1,0,1,2,1,0,0,0,0,1,0,1,0,2,0,0,2,1,2,0,0,0,2,2,"
    "0,0",
    ",0,1,0,0,1,0,1,2,1,1,2,0,0,1,1,0,0,2,0,1,0,1,2,0,1,2,0,0,0,0,2,2,2,2,1,1,1,1,2,1,1,2,0,1,2,0,"
    "0,1",
    ",2,2,0,0,2,1,0,2,0,0,1,0,0,0,1,0,2,2,2,0,2,2,2,2,2,2,1,0,0,0,0,0,1,2,2,2,1,0,2,2,0,1,2,2,0,2,"
    "0,2",
    ",1,1,1,0,2,2,1,2,1,2,2,0,2,0,2,2,2,0,2,2,2,2,0,1,2,1,2,1,2,1,2,0,1,1,2,1,1,1,1,1,1,1,2,0,1,2,"
    "0,1",
    ",2,2,0,0,1,0,0,2,0,1,0,2,1,0,1,2,0,1,0,0,0,1,2,2,0,0,0,0,2,1,0,0,0,1,0,2,0,2,1,2,2,0,0,0,1,1,"
    "2,2",
    ",0,2,2,1,0,1,1,0,0,1,2,2,2,0,1,2,0,1,0,0,0,0,2,1,2,0,2,2,0,1,1,1,2,2,2,0,2,1,1,1,0,0,2,2,2,0,"
    "2,1",
    ",1,2,2,1,1,0,0,1,0,0,0,0,0,0,2,1,0,0,2,0,1,1,1,2,0,0,1,1,2,0,2,0,0,0,0,2,2,2,2,0,0,0,0,1,0,1,"
    "1,1",
    ",0,0,1,1,1,2,0,0,1,1,0,2,2,0,1,0,0,1,1,1,2,0,0,1,1,0,2,2,0,1,1,0,1,2,1,2,0,0,1,1,2,1,0,1,1,2,"
    "1,1",
    ",0,1,0,1,2,0,2,0,1,0,0,1,2,1,2,0,0,0,1,2,0,2,2,1,0,0,0,0,0,1,1,1,2,0,2,1,1,0,1,0,2,1,1,0,0,0,"
    "2,1",
    ",0,2,1,2,0,2,1,2,2,0,0,0,2,2,1,0,2,1,1,0,2,0,2,0,0,1,0,0,0,0,2,0,2,0,0,1,1,1,1,2,0,0,2,0,2,2,"
    "2,1",
    ",2,1,2,0,0,0,2,0,2,0,0,1,0,2,0,2,0,1,0,0,1,1,1,1,2,1,0,1,1,0,0,2,2,1,0,0,1,2,2,1,0,1,1,1,1,2,"
    "0,2",
    ",1,2,0,1,1,1,1,0,2,2,2,2,2,2,0,0,2,1,1,0,2,2,1,0,0,2,1,1,0,2,2,1,1,0,0,0,1,1,2,1,0,0,0,0,1,1,"
    "1,2",
    ",0,0,2,1,2,0,2,0,1,0,0,0,0,1,0,2,0,0,2,1,1,2,0,0,0,1,0,1,1,1,0,2,2,2,1,2,0,2,0,1,2,0,2,2,0,2,"
    "1,1",
    ",1,1,1,0,1,2,2,0,0,0,1,0,0,1,2,1,2,2,0,2,0,2,1,1,1,2,2,1,2,1,1,1,1,1,0,1,2,1,0,2,2,0,1,1,2,1,"
    "2,0",
    ",2,0,2,0,0,1,1,2,1,1,2,2,1,1,0,0,0,2,1,2,0,0,2,0,0,2,1,0,1,0,0,0,0,2,0,0,2,2,1,1,1,1,1,2,1,0,"
    "0,1",
    ",1,1,2,0,0,1,1,2,2,1,1,0,2,2,1,2,2,1,0,2,0,0,1,0,0,0,1,1,2,2,1,1,2,1,1,0,0,1,0,0,1,2,2,1,2,2,"
    "0,0",
    ",1,0,2,0,2,2,0,0,1,2,2,1,0,2,0,1,0,2,0,0,0,2,0,2,1,0,2,2,1,1,1,1,0,1,2,0,2,0,1,2,1,2,1,0,0,0,"
    "1,1",
    ",0,0,1,0,1,2,2,1,0,2,2,1,1,0,2,2,0,0,2,2,2,1,1,1,0,1,1,2,1,2,1,1,0,2,1,0,0,2,2,2,2,0,0,2,1,2,"
    "1,2",
    ",0,1,1,0,2,1,0,2,1,2,0,2,1,2,2,0,0,0,0,2,2,1,2,1,2,0,2,2,1,2,1,2,2,1,2,2,0,2,1,0,0,2,2,2,2,2,"
    "0,1",
    ",2,0,0,1,1,0,1,2,2,0,0,2,1,1,1,2,1,1,0,1,1,0,1,2,2,0,1,0,0,2,2,0,1,0,2,0,1,0,1,1,1,0,1,1,0,2,"
    "2,0",
    ",2,1,1,0,0,1,2,1,2,1,0,2,2,2,2,0,0,2,1,0,1,2,2,2,0,1,0,0,2,0,2,1,0,0,0,1,2,2,0,0,2,2,0,0,0,2,"
    "0,2",
    ",0,2,1,2,2,2,2,2,0,0,0,1,1,1,1,2,2,0,2,0,2,0,2,2,0,0,2,2,2,2,0,1,1,0,1,1,0,1,0,2,1,0,2,1,2,2,"
    "1,0",
    ",2,0,1,1,2,1,0,0,2,1,0,1,1,2,1,1,2,1,1,1,2,1,2,1,1,2,0,1,1,0,1,0,0,0,1,2,2,2,0,0,2,1,0,2,2,2,"
    "0,1",
    ",0,0,2,1,2,2,1,2,1,2,1,0,2,2,2,0,1,1,2,2,1,0,2,2,1,0,1,1,0,2,0,0,1,0,1,1,1,0,2,1,1,1,2,2,0,0,"
    "2,1",
    ",2,2,1,1,0,0,1,0,1,0,0,1,1,2,2,0,0,0,2,0,2,0,1,1,1,1,0,0,1,2,0,0,2,2,2,1,2,1,0,2,2,0,1,1,1,1,"
    "0,2",
    ",2,0,0,2,1,1,1,0,1,0,1,0,1,1,2,1,1,0,0,1,0,2,1,2,0,0,0,2,2,1,1,1,1,0,0,0,1,1,1,2,1,0,2,1,0,0,"
    "2,0",
    ",1,0,1,1,2,0,0,2,1,1,1,2,2,2,0,0,2,2,2,0,0,1,1,1,2,1,0,2,2,0,2,2,2,2,2,2,1,2,0,2,0,1,0,0,1,1,"
    "2,0",
    ",1,1,0,0,0,2,0,0,2,1,1,1,2,0,0,2,0,2,0,0,0,1,2,0,0,1,1,2,2,1,2,0,1,0,2,1,0,0,0,1,0,2,1,0,0,2,"
    "1,0",
    ",1,2,1,0,2,1,1,2,1,2,2,0,1,0,0,2,0,1,2,2,2,1,2,2,2,0,1,0,2,1,1,2,2,0,2,1,1,0,2,1,1,1,1,2,2,0,"
    "0,0",
    ",0,1,1,0,1,2,1,1,0,0,0,1,2,2,1,2,0,0,0,0,2,0,1,0,0,1,2,0,2,0,1,2,0,2,2,1,1,2,1,0,0,1,1,0,2,0,"
    "2,0",
    ",0,2,0,0,1,2,1,0,1,1,1,0,1,0,2,2,1,1,1,1,1,1,0,0,0,2,0,0,1,2,1,0,2,2,1,1,2,2,2,1,1,1,0,0,2,2,"
    "2,1",
    ",0,1,0,0,1,0,1,2,1,1,1,1,1,0,1,1,1,0,0,0,0,0,1,2,1,2,0,0,1,0,1,0,2,2,2,1,0,2,2,2,1,1,0,2,2,1,"
    "2,0",
    ",0,2,0,1,2,1,1,0,2,0,1,2,1,1,1,0,1,2,2,2,2,2,2,2,0,0,1,2,1,0,1,1,1,2,1,2,0,0,2,2,0,0,0,2,1,2,"
    "2,0",
    ",0,1,2,2,1,0,2,0,2,1,1,2,0,1,1,0,2,1,0,1,2,0,2,0,1,2,0,0,0,2,1,1,2,2,1,2,0,2,1,0,1,2,0,0,1,0,"
    "1,0",
    ",0,1,0,1,2,2,0,0,1,1,2,0,2,2,2,2,0,2,1,1,2,1,0,0,1,0,1,0,2,2,2,0,2,0,1,1,2,0,0,2,1,2,0,1,1,1,"
    "2,0",
    ",0,1,2,2,0,2,0,0,2,0,1,2,0,1,1,0,1,1,0,1,1,1,2,1,2,0,1,0,0,1,0,1,1,2,1,2,2,0,2,1,2,0,2,1,1,0,"
    "0,2",
    ",1,0,2,0,1,0,2,2,2,0,2,2,2,2,2,1,0,2,0,1,0,1,0,1,1,2,1,2,1,2,0,0,1,2,1,1,1,1,0,0,0,2,0,0,1,2,"
    "1,1",
    ",2,0,2,2,0,0,1,0,1,2,1,1,0,1,0,1,1,0,1,1,2,0,2,1,2,2,2,0,1,0,1,0,1,1,0,2,0,2,1,1,1,2,0,2,2,1,"
    "0,1",
    ",1,2,0,2,1,0,2,2,0,1,2,1,0,1,1,0,2,2,1,0,0,2,2,0,2,1,2,0,2,0,1,0,2,0,0,2,1,0,0,1,0,2,2,0,1,0,"
    "0,0",
    ",1,1,0,1,2,1,2,1,2,2,2,1,2,1,0,0,2,1,0,2,0,2,0,1,1,2,1,2,1,2,2,2,0,2,2,1,0,0,2,2,2,1,1,2,0,2,"
    "0,0",
    ",1,1,2,1,1,2,0,0,1,0,1,1,2,1,1,0,0,0,2,1,0,0,1,1,2,2,0,2,2,1,1,0,1,1,2,2,0,1,1,1,0,0,1,0,1,0,"
    "0,1",
    ",1,0,1,2,0,0,0,0,0,0,2,1,0,0,0,1,1,1,1,1,1,0,0,0,0,2,0,1,1,0,0,2,1,2,0,2,0,2,0,1,2,2,1,2,0,2,"
    "0,2",
    ",1,0,0,1,2,0,0,2,1,0,0,0,0,1,0,1,1,0,0,2,0,2,2,2,2,1,0,0,1,1,0,2,2,2,0,1,0,0,1,0,0,1,1,1,1,0,"
    "1,0",
    ",1,2,0,0,0,2,2,1,2,0,1,0,1,0,1,2,2,1,1,1,2,2,2,1,0,0,2,0,0,0,0,2,0,0,1,1,2,2,2,1,1,0,0,0,1,0,"
    "1,2",
    ",0,0,0,1,0,0,2,2,2,0,1,2,2,0,0,1,1,1,0,0,2,1,1,1,0,1,0,0,1,1,2,2,0,0,1,0,2,1,0,0,0,0,2,1,2,2,"
    "2,0",
    ",1,2,2,1,1,2,2,2,0,0,1,0,1,1,0,1,1,2,1,1,0,2,2,2,1,1,2,0,1,0,1,1,2,2,0,0,2,1,2,1,0,2,2,1,0,2,"
    "1,0",
    ",1,2,2,0,0,2,2,1,0,1,1,1,0,2,1,0,2,1,0,1,1,1,0,1,2,2,2,0,2,0,0,1,1,1,0,0,0,1,0,2,1,1,1,0,2,1,"
    "0,2",
    ",1,0,2,1,1,1,1,0,1,2,1,2,1,2,0,1,1,1,1,1,1,2,2,2,1,2,0,2,1,1,1,0,1,2,0,1,2,1,2,0,2,2,2,2,2,1,"
    "2,2",
    ",0,0,1,0,0,2,1,1,1,2,2,2,1,1,0,2,1,2,0,2,0,2,2,0,1,0,1,1,1,1,0,2,2,1,1,2,2,0,1,1,0,1,0,1,0,2,"
    "2,1",
    ",1,0,1,1,1,2,2,2,0,1,1,0,0,1,1,1,0,1,1,0,2,0,0,0,1,1,0,0,1,2,1,2,1,1,0,0,2,1,2,2,1,0,1,2,0,1,"
    "2,1",
    ",2,1,2,2,2,1,1,1,0,1,0,2,2,0,0,2,0,2,2,0,2,0,1,2,1,1,1,1,2,2,0,0,0,2,0,1,0,1,1,0,1,1,1,2,1,0,"
    "1,0",
    ",0,2,2,0,0,1,1,1,1,0,1,2,2,2,2,1,2,1,2,1,2,2,2,0,1,1,2,2,0,2,0,0,1,1,0,1,2,0,1,1,1,2,2,0,2,1,"
    "0,1",
    ",0,0,0,2,1,1,2,2,1,0,0,2,2,2,0,2,0,2,2,1,0,1,0,1,1,2,2,1,2,0,2,2,2,2,2,1,2,2,2,1,2,2,2,1,1,2,"
    "2,2",
    ",2,0,2,0,0,0,2,1,0,2,0,0,2,0,1,1,1,1,1,1,2,2,1,2,2,2,2,2,1,0,1,2,2,1,0,2,1,2,1,2,0,0,0,2,2,2,"
    "0,2",
    ",0,1,1,0,1,2,2,1,2,2,1,0,1,1,1,1,2,2,1,1,0,1,2,1,2,1,1,1,2,1,0,2,0,1,0,0,1,1,0,1,0,2,1,1,1,0,"
    "2,2",
    ",0,0,0,1,1,1,2,2,1,0,2,2,1,2,0,2,0,0,2,1,2,0,0,0,1,0,2,1,1,0,2,1,0,0,2,0,1,1,0,1,2,2,1,2,1,1,"
    "0,1",
    ",1,2,2,0,1,0,2,2,2,0,0,2,1,2,0,2,1,0,1,0,1,1,0,0,0,0,0,2,2,0,2,0,0,2,0,0,2,1,2,0,0,1,0,1,1,0,"
    "1,0",
    ",0,1,2,1,0,1,2,0,0,1,0,2,2,2,2,0,2,2,2,2,1,2,1,2,2,0,1,0,2,0,2,1,2,1,2,2,2,0,0,1,2,1,0,0,2,0,"
    "1,1",
    ",1,1,0,1,0,2,1,1,1,0,0,0,0,1,1,1,1,1,1,2,2,2,0,2,1,2,1,2,1,0,2,2,2,0,1,2,0,0,1,0,2,0,1,1,0,1,"
    "0,2",
    ",1,0,2,0,0,0,0,0,0,2,2,2,1,2,0,2,2,2,2,0,2,1,0,0,0,2,2,0,0,2,0,2,0,2,0,0,2,2,0,1,0,2,0,0,0,0,"
    "2,2",
    ",0,0,0,1,0,0,2,2,0,1,0,0,2,0,1,2,1,2,0,2,2,1,2,2,2,1,1,0,1,1,1,0,1,2,1,2,0,2,1,0,2,0,0,0,1,0,"
    "2,0",
    ",1,2,0,0,1,2,1,2,0,0,1,2,0,1,1,0,2,0,0,2,1,2,0,2,0,0,0,0,1,1,0,1,0,2,1,0,0,2,0,1,0,1,0,2,1,1,"
    "2,2",
    ",1,1,1,1,1,2,0,2,2,1,0,1,1,1,1,1,0,0,1,1,0,2,1,0,2,1,0,2,1,2,2,0,2,2,2,2,1,0,1,1,1,0,0,0,2,2,"
    "0,0",
    ",1,0,0,1,1,0,0,0,2,2,2,0,1,0,2,0,2,1,2,0,2,1,2,0,2,0,0,2,2,0,0,1,1,2,2,0,0,0,0,0,2,1,0,0,0,0,"
    "0,1",
    ",2,0,2,2,1,2,2,1,0,1,0,0,2,0,1,0,1,1,2,1,2,2,1,2,1,0,1,1,0,0,1,2,0,2,0,0,1,0,1,0,2,0,1,0,1,2,"
    "0,1",
    ",0,2,1,1,0,2,0,2,2,0,1,1,2,0,1,1,1,2,2,0,0,2,2,2,0,2,1,2,0,0,1,0,0,0,0,1,1,1,0,1,0,0,0,0,1,0,"
    "1,1",
    ",2,1,2,0,0,2,2,2,2,1,0,0,1,2,1,1,2,1,1,1,0,2,1,1,1,1,1,0,2,0,0,2,1,2,2,2,2,0,1,1,2,1,1,0,0,0,"
    "0,2",
    ",1,0,0,1,1,1,1,2,1,0,0,2,1,0,0,0,0,2,2,2,0,2,1,0,1,0,0,2,0,1,1,2,0,1,1,2,1,1,0,0,2,2,0,2,1,1,"
    "1,1",
    ",0,1,2,2,0,0,2,0,0,0,1,1,0,1,0,0,0,0,1,2,2,2,2,2,1,0,1,0,1,2,0,0,1,0,1,0,0,1,2,2,1,2,2,1,0,0,"
    "0,0",
    ",0,0,1,2,1,0,1,2,1,1,0,0,2,2,1,0,2,2,1,2,1,1,0,1,1,0,1,0,1,2,2,1,1,1,1,2,1,0,1,1,0,0,2,2,0,2,"
    "0,1",
    ",1,0,2,0,0,0,2,1,2,0,0,2,1,1,0,0,1,0,1,2,2,0,1,1,0,2,0,0,0,2,0,1,1,2,0,2,1,0,0,2,2,2,0,2,0,2,"
    "0,1",
    ",0,2,1,0,0,2,2,1,2,1,1,1,2,1,2,1,2,0,2,1,1,1,2,1,2,2,1,0,1,1,2,1,1,0,2,0,1,1,2,0,2,0,2,2,1,1,"
    "0,1",
    ",1,2,0,2,1,1,0,2,2,2,1,2,1,2,0,1,2,2,1,2,2,2,0,0,0,0,1,1,0,1,2,0,1,2,0,0,2,1,1,0,0,0,1,0,0,2,"
    "0,0",
    ",0,1,0,2,0,2,0,0,2,0,1,2,1,0,0,0,2,2,0,0,1,1,0,2,1,0,0,1,1,1,1,2,0,1,2,2,1,1,2,2,0,1,0,0,0,2,"
    "0,0",
    ",2,2,1,2,1,1,0,2,2,2,2,1,0,0,2,2,0,1,0,1,1,2,2,0,1,0,1,2,1,0,0,2,0,2,0,0,2,2,1,0,0,0,0,2,2,0,"
    "0,1",
    ",0,2,0,0,0,1,0,1,1,2,2,0,0,0,2,2,0,0,0,2,2,2,1,2,1,0,2,0,1,2,1,1,2,1,0,1,1,0,1,1,1,2,1,1,1,1,"
    "1,0",
    ",1,1,2,0,1,2,2,1,2,1,1,1,0,2,0,0,2,2,0,1,1,1,1,1,2,0,2,1,2,2,0,2,0,0,0,0,2,0,2,2,2,0,1,0,1,1,"
    "0,0",
    ",1,2,2,1,0,2,2,1,1,1,2,2,2,1,2,0,1,0,0,2,1,1,0,1,0,0,0,2,0,2,2,2,0,2,0,2,0,1,1,2,2,0,0,0,0,1,"
    "2,2",
    ",2,0,2,0,1,0,1,1,1,1,0,0,0,2,0,0,0,1,1,1,0,2,2,2,0,1,1,1,2,1,0,1,1,2,0,1,0,0,2,1,2,1,1,0,2,2,"
    "1,2",
    ",2,2,1,1,1,1,2,2,1,1,2,1,2,0,1,1,1,2,2,2,0,1,0,0,0,1,0,0,0,0,0,1,1,0,2,0,0,0,1,2,1,1,1,1,0,0,"
    "1,2",
    ",0,2,2,0,1,1,1,2,2,1,1,0,1,2,2,1,2,2,0,0,2,1,1,2,1,2,1,0,0,1,2,1,2,2,2,1,2,1,1,1,0,2,1,2,1,0,"
    "1,1",
    ",2,1,2,0,1,0,1,1,1,2,2,2,2,1,0,1,0,0,2,0,0,2,2,2,0,0,2,0,2,2,1,1,1,2,0,2,1,1,2,2,0,1,0,2,1,2,"
    "2,2",
    ",0,0,0,2,2,0,2,2,0,0,0,0,0,2,2,1,0,2,1,2,2,1,2,1,2,0,1,0,0,0,2,1,0,0,2,1,2,2,0,1,1,2,1,0,1,2,"
    "1,1",
    ",0,0,0,0,0,2,1,2,0,0,2,1,0,2,0,2,0,1,1,0,1,0,0,1,1,0,2,0,1,1,0,0,1,2,2,2,0,1,1,0,2,2,2,0,0,0,"
    "1,0",
    ",2,0,0,1,2,1,0,1,1,2,2,1,2,1,0,0,1,2,2,0,2,2,0,2,2,0,1,0,1,0,1,1,2,2,2,0,1,0,2,2,0,0,1,0,1,2,"
    "2,1",
    ",0,0,1,0,2,0,0,0,2,1,1,0,0,2,1,1,0,0,1,2,2,0,0,0,0,2,2,0,1,1,2,0,2,2,1,2,0,2,2,2,0,2,1,0,1,1,"
    "0,1",
    ",1,1,2,2,2,0,2,2,0,0,1,2,0,2,0,1,0,0,2,1,1,2,1,2,1,1,1,2,1,2,0,2,1,2,2,2,2,1,2,2,0,0,2,2,2,1,"
    "0,0",
    ",1,0,2,2,1,0,1,2,2,0,1,0,0,2,1,2,1,2,1,1,2,2,1,0,1,0,0,0,0,1,2,1,1,2,1,1,0,2,1,2,1,2,2,1,1,1,"
    "0,2",
    ",0,0,2,0,2,2,0,1,0,2,2,1,1,1,0,1,0,1,0,2,1,0,0,1,2,2,1,0,0,1,1,1,1,0,2,1,2,1,0,2,2,0,0,0,1,2,"
    "1,2",
    ",2,1,1,0,1,1,1,2,1,1,2,2,0,1,1,1,0,2,0,0,2,2,0,2,2,2,0,0,2,1,1,0,1,1,1,1,2,2,1,1,2,2,0,0,1,0,"
    "1,1",
    ",2,2,0,2,2,0,0,0,1,0,0,0,2,1,2,0,1,2,1,2,1,0,1,1,1,0,2,1,0,1,2,0,1,2,0,0,1,1,0,2,0,0,1,1,2,1,"
    "2,0",
    ",1,1,1,0,0,2,0,1,1,2,2,2,0,0,0,2,1,1,1,0,2,0,2,2,0,2,0,2,2,1,2,1,1,0,1,1,2,2,0,0,1,0,2,1,1,0,"
    "1,2",
    ",1,2,1,0,1,1,0,2,1,0,1,0,2,1,0,1,0,2,2,0,2,0,0,2,0,2,0,1,2,2,0,2,2,1,1,2,0,1,1,0,2,2,1,2,0,0,"
    "0,0",
    ",2,2,1,2,1,1,2,2,0,2,2,0,0,1,1,2,2,2,0,2,1,1,2,2,0,2,1,2,1,1,2,1,1,1,1,0,1,0,2,1,0,1,0,1,1,0,"
    "0,2",
    ",0,0,0,2,0,0,0,2,1,0,2,0,2,0,1,0,0,1,1,0,0,2,2,1,0,0,1,2,2,0,0,0,2,2,2,1,2,1,1,0,2,2,0,2,2,2,"
    "2,2",
    ",2,2,2,2,0,0,0,0,1,0,1,0,0,0,0,2,2,0,1,0,1,0,2,2,1,1,0,0,2,2,1,0,1,0,2,1,0,1,0,0,1,0,1,1,1,0,"
    "2,2",
    ",1,1,0,2,2,1,2,0,0,2,2,1,1,1,2,2,1,0,2,1,0,2,1,1,2,1,2,0,2,2,1,1,2,1,0,1,2,0,0,0,1,2,2,0,2,0,"
    "2,0",
    ",2,2,0,2,0,1,0,0,2,2,2,1,1,2,1,1,0,0,0,0,2,0,0,1,0,2,0,0,0,1,1,1,1,1,0,2,1,0,1,0,0,2,0,2,1,1,"
    "1,0",
    ",0,1,1,2,2,0,2,0,2,1,1,0,0,2,2,1,0,0,1,0,0,0,2,1,2,1,2,2,0,0,0,1,2,0,0,1,1,1,0,0,1,2,1,1,1,2,"
    "1,1",
    ",1,1,2,2,2,0,1,0,1,1,2,2,1,1,2,0,2,0,2,1,1,1,0,0,2,2,2,0,1,1,2,2,2,1,1,0,2,2,1,2,0,0,0,2,2,1,"
    "0,1",
    ",1,0,1,2,2,2,2,0,1,0,1,0,1,2,0,2,2,0,2,1,0,0,1,0,0,2,0,1,1,1,2,0,2,2,0,2,0,1,0,1,0,1,1,0,2,0,"
    "1,2",
    ",1,1,0,2,0,0,1,0,0,1,2,0,2,1,1,2,2,1,0,2,0,0,1,1,1,1,2,2,2,1,2,1,1,2,1,0,2,2,1,0,2,2,0,0,1,2,"
    "2,2",
    ",2,2,2,1,0,2,2,1,1,1,0,0,2,2,1,2,0,0,2,2,2,1,0,2,1,2,0,1,0,0,0,2,2,0,1,1,1,0,0,0,1,0,1,0,1,0,"
    "2,2",
    ",0,0,0,0,1,1,0,1,2,0,2,0,2,1,1,2,2,2,1,1,0,1,0,2,1,1,1,1,2,1,2,1,0,0,2,0,0,2,1,1,1,2,1,1,2,2,"
    "1,1",
    ",1,1,2,1,0,1,0,0,2,0,2,0,2,0,1,0,0,1,2,0,1,0,1,2,1,1,2,2,1,0,1,0,2,1,1,2,0,0,2,0,1,1,0,2,1,2,"
    "2,0",
    ",2,1,0,1,1,2,1,1,1,1,1,2,2,2,0,0,0,0,1,0,2,1,1,1,0,1,2,0,1,0,2,1,2,1,2,1,0,0,0,2,2,0,0,1,1,0,"
    "2,0",
    ",0,2,2,0,2,1,1,2,2,1,0,2,2,0,0,0,0,1,2,1,0,1,0,2,1,2,1,0,1,2,0,0,1,1,1,0,0,0,0,2,0,1,2,0,1,0,"
    "1,0",
    ",0,0,1,2,1,1,2,1,2,2,1,2,1,2,2,0,0,1,2,0,1,1,2,2,0,2,2,1,2,0,2,1,2,0,2,2,2,2,1,0,1,0,1,1,0,2,"
    "2,2",
    ",2,2,1,0,2,1,2,0,2,0,2,1,0,2,2,0,2,2,1,1,1,2,1,2,2,0,2,2,1,1,0,1,2,0,2,0,0,1,1,0,0,0,2,2,2,2,"
    "1,0",
    ",1,2,0,2,2,0,0,0,2,0,0,0,0,2,0,0,2,2,1,2,0,2,0,0,1,2,2,0,1,2,1,0,2,2,0,0,2,0,0,0,1,2,2,2,1,2,"
    "0,2",
    ",0,0,0,2,0,2,2,1,0,2,2,2,0,2,2,1,0,2,1,0,0,1,0,2,1,2,1,1,1,0,2,2,2,1,2,1,0,2,1,1,2,1,2,1,2,0,"
    "0,1",
    ",2,1,0,0,0,1,0,0,1,2,1,0,1,0,0,2,0,1,2,1,0,2,0,1,2,0,1,2,1,0,2,0,2,0,1,1,0,1,0,0,2,0,0,2,2,0,"
    "2,1",
    ",0,1,1,1,1,0,1,1,0,1,1,2,1,1,1,0,1,0,2,0,0,2,1,0,0,0,2,1,0,0,2,2,1,0,0,2,1,1,1,2,2,1,1,1,0,2,"
    "1,0",
    ",1,0,0,2,0,1,2,1,0,0,0,0,2,2,0,0,2,0,1,2,2,2,0,1,2,1,2,1,2,0,0,2,2,2,1,2,0,1,0,2,2,2,2,0,0,1,"
    "1,0",
    ",1,1,2,2,2,1,0,0,0,0,2,1,2,2,2,1,1,2,0,2,1,2,1,1,0,1,1,1,2,1,2,0,2,1,1,0,1,1,1,2,1,0,2,1,0,1,"
    "1,1",
    ",1,0,0,2,0,1,1,1,2,0,0,1,2,0,0,0,0,2,2,2,1,0,1,0,1,0,1,2,2,0,1,1,0,2,1,2,1,2,1,1,0,1,0,0,1,0,"
    "1,0",
    ",1,0,1,2,2,1,2,2,1,0,2,0,1,1,1,1,1,1,1,1,2,2,1,2,2,1,1,1,2,0,1,1,1,2,2,0,2,2,0,1,1,0,1,1,2,0,"
    "2,0",
    ",1,0,2,2,2,2,1,0,2,1,0,0,2,0,1,2,1,0,0,2,0,2,0,1,1,1,1,2,2,2,1,1,2,2,1,0,1,2,2,0,1,1,1,1,1,2,"
    "2,2",
    ",1,2,1,2,2,1,0,2,1,2,2,2,2,0,0,0,2,0,1,0,0,1,1,2,0,2,2,2,0,2,2,1,0,2,1,2,1,0,2,1,1,1,1,0,2,2,"
    "1,1",
    ",0,1,0,2,2,0,1,2,1,2,2,0,0,1,2,1,1,1,2,0,1,2,0,0,0,0,1,0,2,2,1,0,0,0,0,1,0,1,1,0,0,2,2,0,1,1,"
    "1,1",
    ",0,2,2,1,0,1,1,1,1,0,0,1,1,1,1,1,1,2,2,2,0,2,2,1,1,2,0,1,2,1,1,0,2,1,0,2,1,2,1,1,2,2,0,1,1,0,"
    "2,0",
    ",0,2,2,2,0,1,0,1,2,2,1,0,0,2,0,0,1,2,0,1,1,1,2,2,1,1,0,2,2,2,2,0,2,2,2,1,0,1,1,1,0,1,2,2,1,1,"
    "2,0",
    ",2,1,1,2,0,1,1,1,1,0,1,0,1,1,1,2,0,0,1,1,0,0,2,2,1,2,0,2,0,2,0,2,1,2,0,1,2,0,0,0,2,2,1,1,1,1,"
    "1,1",
    ",1,2,0,1,1,2,1,2,0,2,1,1,1,0,0,0,0,2,2,2,0,2,2,0,1,0,1,1,2,1,2,2,0,0,0,0,2,2,1,2,0,0,2,0,2,1,"
    "1,1",
    ",1,2,0,0,0,0,2,1,2,2,0,0,0,1,1,1,0,1,1,2,1,2,1,2,0,1,0,2,0,2,1,2,0,0,2,0,2,2,2,0,1,0,0,2,0,2,"
    "0,2",
    ",2,2,2,0,2,0,2,2,0,0,1,0,2,0,1,2,0,1,1,1,0,1,0,2,1,0,0,1,0,2,0,1,2,2,1,1,2,0,2,1,0,1,1,2,2,0,"
    "1,2",
    ",2,2,1,2,0,1,2,2,1,1,0,2,1,1,0,0,0,1,1,0,1,1,0,2,0,0,2,0,2,2,0,0,0,2,2,0,1,2,0,1,2,0,1,2,0,0,"
    "0,0",
    ",0,0,2,1,1,2,0,1,1,1,1,2,2,1,0,1,1,1,1,1,1,0,1,1,1,0,1,0,1,2,1,0,2,1,1,2,0,0,1,2,1,2,0,0,2,1,"
    "0,0",
    ",2,0,0,1,0,0,0,2,2,2,1,2,0,2,1,0,0,1,0,2,2,2,1,1,1,1,1,2,1,0,2,1,2,0,0,1,0,2,1,1,1,0,0,2,0,2,"
    "1,0",
    ",1,1,0,0,1,2,1,1,0,2,2,0,1,0,0,0,1,0,1,1,2,1,1,0,2,0,0,0,1,2,2,2,1,1,0,2,1,2,2,1,1,1,0,0,0,1,"
    "1,2",
    ",1,0,2,2,1,2,0,2,1,1,0,0,1,1,1,2,1,1,1,2,2,1,1,1,0,1,2,0,1,1,1,2,0,1,1,2,1,1,1,0,2,0,0,1,2,0,"
    "0,2",
    ",2,1,1,0,2,1,2,2,0,0,1,1,2,1,0,2,2,2,1,1,1,2,1,0,0,0,1,2,0,2,2,1,0,1,2,1,0,0,1,1,2,0,2,2,0,2,"
    "2,1",
    ",0,2,2,1,1,1,2,1,1,0,2,2,0,1,0,1,1,0,0,1,1,2,1,2,0,2,1,1,1,2,1,2,1,2,2,0,1,1,0,1,0,2,2,1,0,2,"
    "1,0",
    ",0,0,0,1,0,2,1,0,2,2,1,2,2,2,2,2,0,1,2,2,2,1,1,1,1,0,2,2,2,1,2,2,2,1,1,1,2,1,2,0,2,0,2,2,2,0,"
    "1,1",
    ",0,2,0,0,1,2,0,0,0,2,1,0,0,0,0,2,0,2,2,1,0,0,1,1,2,1,1,2,0,2,0,2,1,1,0,2,0,1,2,2,0,2,0,2,1,1,"
    "2,1",
    ",1,0,0,0,0,0,0,2,2,2,0,2,0,2,2,0,2,1,1,1,0,0,0,1,1,2,1,2,0,2,0,0,2,0,0,2,1,2,0,2,0,1,0,1,1,0,"
    "0,2",
    ",0,0,1,0,1,1,2,1,2,2,0,2,2,0,0,0,0,0,1,1,1,1,1,0,1,1,1,1,1,1,0,2,0,1,1,2,0,1,1,0,0,0,0,1,2,1,"
    "2,1",
    ",0,2,2,1,2,1,1,0,0,1,1,1,0,1,0,1,2,1,2,2,1,2,1,2,0,0,0,2,0,0,1,1,1,2,2,2,0,1,2,2,2,1,2,1,0,2,"
    "0,2",
    ",1,1,2,1,0,0,1,1,0,2,0,0,2,2,1,1,1,2,0,2,2,0,0,2,2,2,1,2,1,2,2,0,1,1,1,2,2,2,1,2,1,1,2,2,0,0,"
    "1,2",
    ",1,1,2,1,1,0,0,0,2,0,2,0,0,0,0,2,2,0,0,1,1,0,1,2,0,0,2,1,0,2,0,1,2,0,1,2,2,2,2,1,2,2,1,0,2,2,"
    "1,2",
    ",1,1,1,2,1,1,1,0,2,2,2,2,2,1,1,0,1,1,1,0,0,1,0,2,0,0,1,1,2,2,0,2,0,1,2,1,1,0,1,2,1,0,1,1,2,0,"
    "0,1",
    ",0,0,2,1,1,0,1,1,2,0,2,1,2,2,2,0,0,0,1,0,2,1,0,1,2,1,0,0,2,0,2,0,0,1,0,2,1,0,1,1,2,2,0,1,1,0,"
    "1,1",
    ",0,0,0,1,0,1,1,0,2,1,2,2,0,2,0,0,1,1,0,0,2,0,1,2,2,0,2,2,2,1,0,0,0,0,0,1,0,2,2,1,0,1,0,1,0,0,"
    "1,0",
    ",0,0,2,2,1,1,1,2,0,0,0,2,0,1,2,0,2,1,2,0,1,2,1,1,2,2,0,1,2,1,0,0,0,0,1,1,0,0,1,1,1,2,2,1,0,1,"
    "1,1",
    ",2,2,1,1,2,0,0,2,2,0,2,1,0,2,1,1,1,0,0,1,2,2,0,1,2,2,0,1,1,2,0,0,2,2,0,1,1,2,0,0,1,2,1,1,2,1,"
    "2,2",
    ",0,1,0,1,0,1,1,0,1,1,0,2,2,0,2,1,2,2,2,0,0,0,0,0,1,1,2,1,0,2,0,0,2,0,0,1,1,0,0,2,0,0,0,1,0,1,"
    "2,1",
    ",2,0,1,2,1,0,0,1,1,1,1,0,1,0,1,1,2,0,2,2,2,1,1,2,1,0,0,2,0,2,2,0,0,1,1,2,2,2,0,0,0,0,0,0,0,1,"
    "1,2",
    ",2,0,2,0,0,1,0,2,0,1,2,1,1,0,2,1,0,0,1,1,1,2,0,2,1,2,2,2,1,1,1,2,2,2,2,2,0,1,0,2,0,1,1,0,1,1,"
    "2,1",
    ",2,0,2,1,1,1,1,1,1,1,0,1,1,1,2,1,1,2,0,2,1,2,1,0,0,0,2,0,1,0,2,2,0,0,1,1,0,1,1,2,2,0,1,0,2,0,"
    "1,2",
    ",1,1,2,1,2,0,1,0,0,1,2,0,0,1,0,1,2,0,0,2,2,1,1,1,1,1,0,0,0,1,2,0,1,2,1,2,0,1,1,2,1,2,2,2,1,0,"
    "2,1",
    ",0,0,2,1,0,2,1,2,0,1,1,1,0,2,0,1,1,2,0,0,2,1,1,0,2,1,1,2,2,1,0,0,1,2,2,2,1,0,1,0,1,0,1,1,2,2,"
    "1,2",
    ",0,0,2,2,1,2,2,0,1,0,0,2,1,2,2,0,0,2,0,2,0,1,1,2,2,0,0,0,1,1,0,0,1,2,1,2,1,1,1,2,1,1,0,1,0,0,"
    "2,0",
    ",2,1,0,0,2,1,1,0,1,2,0,0,1,2,2,1,2,0,2,2,1,2,0,0,0,0,2,1,0,1,2,1,1,1,1,0,2,0,2,0,0,1,0,1,2,2,"
    "0,2",
    ",2,1,1,2,0,1,2,2,1,1,1,2,2,2,2,0,1,0,1,0,0,2,0,0,2,1,2,2,1,2,2,1,0,2,2,2,2,0,1,0,0,1,1,2,0,2,"
    "0,2",
    ",2,2,2,0,2,0,2,1,1,1,0,1,0,2,0,2,0,1,0,2,2,1,0,1,2,2,1,1,0,2,2,2,1,0,0,0,1,0,0,1,2,2,0,1,1,2,"
    "0,1",
    ",1,0,1,2,0,0,0,2,2,2,2,1,2,1,0,0,1,2,1,2,1,1,0,1,0,2,0,1,1,1,0,0,0,2,0,1,2,0,2,0,0,1,0,2,1,0,"
    "1,0",
    ",1,1,0,2,0,1,2,1,2,2,0,1,0,1,2,1,1,2,2,0,1,0,1,0,0,2,2,0,2,0,0,2,1,0,2,0,0,2,2,2,1,2,0,0,2,2,"
    "1,0",
    ",2,2,0,1,1,2,0,1,1,2,1,0,0,0,2,0,2,2,1,2,2,2,1,2,1,0,0,2,1,1,2,1,0,2,1,2,1,1,1,1,1,2,0,0,1,0,"
    "0,0",
    ",2,0,0,1,0,2,2,2,2,0,1,1,2,1,1,0,1,2,2,2,2,1,2,2,0,0,0,1,2,1,2,0,1,1,1,2,1,2,1,1,1,2,1,2,2,2,"
    "0,0",
    ",1,0,2,2,1,0,1,2,1,1,2,0,1,1,0,1,1,0,0,2,2,1,1,1,1,0,2,2,2,1,0,0,0,2,1,0,2,2,2,0,0,2,2,2,1,0,"
    "0,1",
    ",0,1,2,1,1,1,1,0,2,2,1,0,0,2,1,2,2,1,2,1,2,1,1,1,0,1,2,0,2,0,0,2,0,2,0,1,1,1,2,0,0,2,0,2,1,0,"
    "0,2",
    ",1,0,2,2,0,0,1,2,2,0,2,1,2,0,2,2,2,0,1,2,1,0,2,0,1,0,2,0,0,2,0,1,0,1,0,1,1,2,1,2,2,2,0,1,0,2,"
    "0,2",
    ",2,0,2,1,1,2,0,0,2,0,1,1,1,1,1,0,2,2,0,1,0,1,1,1,0,0,1,2,2,1,0,1,0,0,1,1,2,2,1,1,0,2,1,0,2,1,"
    "2,0",
    ",2,2,0,2,2,2,1,1,0,0,0,2,2,1,1,2,0,1,0,0,0,2,0,1,0,0,0,1,1,1,2,1,1,1,2,2,2,0,2,0,0,1,2,1,0,2,"
    "1,2",
    ",2,2,1,1,1,1,1,0,1,2,0,2,2,1,2,2,1,1,1,2,2,1,2,0,1,0,1,0,2,0,0,2,0,1,1,0,2,1,1,2,2,2,2,1,2,1,"
    "0,2",
    ",2,1,0,2,1,0,2,2,1,1,0,1,0,0,0,0,1,0,1,1,0,0,2,1,0,1,2,2,1,0,0,0,1,0,1,1,1,2,2,0,0,2,1,2,1,0,"
    "2,0",
    ",0,1,2,1,1,0,0,1,2,2,2,0,1,1,0,2,1,1,2,1,1,1,1,1,0,0,1,2,2,1,0,2,0,2,1,0,2,0,2,2,1,1,2,2,0,1,"
    "1,0",
    ",0,1,2,2,1,1,1,2,0,1,2,1,2,1,2,1,1,2,1,0,0,2,2,2,0,0,2,1,1,2,0,1,2,2,2,0,1,2,0,0,2,0,2,1,1,0,"
    "1,0",
    ",2,0,1,1,0,0,1,1,0,1,1,2,2,1,2,1,1,2,2,0,1,1,2,1,2,2,0,0,2,2,2,2,2,2,1,2,1,2,2,0,2,0,0,1,0,1,"
    "1,2",
    ",1,0,1,0,0,0,2,0,2,2,1,1,2,2,0,2,2,1,0,0,1,2,0,1,2,0,0,0,1,1,2,1,2,2,2,0,1,1,1,2,1,0,1,0,1,2,"
    "1,2",
    ",0,1,1,0,0,0,0,0,2,2,2,1,0,2,0,1,2,1,1,0,0,0,2,0,1,0,2,0,2,0,0,2,2,2,2,0,2,2,0,2,2,1,2,2,0,1,"
    "1,1",
    ",2,0,0,1,2,2,0,0,0,2,1,0,2,2,2,1,2,2,2,2,1,1,0,1,1,0,0,2,0,2,2,1,2,0,0,0,0,1,2,2,2,2,1,1,1,1,"
    "2,1",
    ",1,2,2,0,0,2,2,0,0,1,1,0,2,0,2,2,0,1,0,0,0,1,0,2,1,0,0,1,0,0,1,1,2,0,1,0,1,0,2,2,2,1,2,1,0,0,"
    "2,1",
    ",2,0,2,1,2,2,0,2,1,0,2,0,1,0,1,2,0,2,0,1,0,2,0,2,2,2,1,0,1,0,1,1,2,1,0,1,2,1,0,1,0,0,2,0,2,0,"
    "0,0",
    ",0,1,0,0,0,1,0,0,2,1,0,1,1,0,1,1,2,0,2,0,0,2,1,1,0,2,2,0,0,0,1,0,2,1,0,2,2,1,1,2,1,0,0,0,1,2,"
    "1,0",
    ",0,2,0,1,0,0,1,2,1,1,1,1,2,0,1,1,0,2,1,1,1,2,1,2,1,0,1,2,0,1,1,1,1,2,0,2,1,2,0,0,1,0,1,0,0,0,"
    "1,1",
    ",2,0,0,2,0,1,2,2,2,2,0,1,2,0,2,2,2,0,0,0,1,1,1,2,0,2,1,1,1,0,1,1,2,2,2,2,2,1,2,1,0,0,0,0,0,1,"
    "0,1",
    ",0,2,2,2,1,0,2,2,2,2,1,2,0,1,2,0,1,2,1,0,0,0,1,0,0,0,0,2,0,2,2,2,1,2,0,0,2,0,2,0,1,2,2,1,0,2,"
    "0,1",
    ",2,0,2,1,0,0,2,1,1,0,1,1,1,2,2,1,0,2,1,2,1,1,0,0,2,1,1,2,1,2,2,1,2,2,1,1,2,0,1,2,0,2,2,0,1,2,"
    "0,0",
    ",2,0,0,1,1,2,1,1,0,2,2,2,2,2,2,0,2,0,0,0,0,2,0,1,0,2,1,1,2,2,0,0,1,1,2,2,1,1,2,0,1,0,1,2,0,2,"
    "1,2",
    ",0,0,2,2,2,1,2,2,0,0,1,1,1,1,0,1,0,1,2,2,2,2,1,0,0,0,2,0,1,2,2,1,1,0,2,0,2,2,0,2,1,0,0,0,0,0,"
    "0,0",
    ",2,0,0,0,0,2,1,1,0,1,2,2,2,1,0,1,0,1,0,0,0,2,0,2,1,1,0,0,1,1,2,0,2,0,2,1,1,1,2,0,2,2,0,1,0,0,"
    "1,2",
    ",1,0,2,0,0,1,1,1,2,2,0,1,2,2,2,1,0,0,0,0,1,1,0,2,0,2,2,1,1,2,0,2,1,2,0,2,0,0,0,0,2,2,2,0,1,2,"
    "2,1",
    ",1,1,2,1,2,2,2,0,0,0,1,1,1,1,0,1,2,0,0,1,2,2,2,1,1,0,2,2,2,2,1,0,1,0,0,2,2,0,2,0,0,0,0,0,1,1,"
    "0,1",
    ",0,0,0,1,1,1,1,2,0,0,1,1,1,1,1,2,2,1,1,2,0,0,0,1,1,0,1,1,0,0,0,0,2,1,1,1,0,0,2,1,1,0,1,1,0,1,"
    "2,2",
    ",1,2,1,2,0,0,1,1,0,1,0,0,0,2,0,1,2,1,1,2,1,0,1,2,1,0,2,1,1,1,2,2,0,1,0,1,2,1,2,1,1,1,1,1,2,0,"
    "2,1",
    ",1,2,2,0,0,0,1,0,0,2,0,1,2,1,1,2,2,0,1,2,2,2,2,0,0,1,1,0,2,1,2,0,0,0,1,0,1,2,2,0,0,2,0,2,2,1,"
    "1,0",
    ",0,1,1,0,1,0,0,1,0,2,1,0,0,0,2,2,2,0,2,0,0,1,1,1,0,2,2,1,2,2,1,2,1,1,2,1,2,1,0,0,2,2,0,0,2,2,"
    "0,2",
    ",0,2,2,1,1,1,2,2,2,0,1,1,1,1,0,2,0,0,1,0,1,2,2,2,0,2,1,1,2,1,2,1,2,2,2,1,0,0,0,0,2,2,2,0,1,1,"
    "1,2",
    ",2,2,1,2,0,1,2,2,2,1,0,1,0,2,2,2,1,2,0,2,2,2,2,2,0,2,1,1,0,0,1,0,1,2,0,2,1,0,0,2,1,0,1,2,2,0,"
    "1,0",
    ",0,2,0,0,2,2,1,0,0,0,0,2,2,1,2,1,0,2,0,1,2,0,0,1,0,2,0,2,0,1,0,2,0,2,2,1,1,1,2,0,0,2,1,1,2,1,"
    "2,1",
    ",2,2,1,0,1,0,2,0,0,2,2,2,1,2,0,0,0,1,1,2,2,1,2,0,2,2,2,0,2,1,0,0,0,1,0,2,0,1,0,2,0,1,1,1,0,2,"
    "2,0",
    ",2,1,2,2,2,1,1,2,1,2,1,0,1,0,2,1,0,2,0,1,0,0,2,0,0,2,0,2,2,1,0,0,1,1,0,1,1,0,0,0,2,2,2,1,0,1,"
    "1,0",
    ",1,2,0,1,1,0,1,2,2,1,1,2,0,2,2,2,1,2,0,0,2,1,2,0,1,2,0,0,2,0,2,1,1,2,2,0,2,1,2,2,0,0,0,0,2,1,"
    "0,1",
    ",1,1,1,2,2,1,1,1,0,0,2,0,0,1,2,2,0,1,2,1,1,0,0,0,1,0,1,0,1,1,1,0,1,0,1,2,1,0,1,2,2,1,2,0,2,1,"
    "1,0",
    ",0,0,2,2,0,1,2,0,0,1,2,0,2,1,1,1,1,1,2,0,0,0,1,0,1,2,1,2,1,0,1,1,2,0,1,0,1,0,1,0,1,0,2,1,2,0,"
    "2,0",
    ",1,1,0,0,2,0,1,0,2,0,2,0,2,2,0,1,1,1,0,1,0,0,1,0,2,0,1,0,1,2,0,1,2,1,2,0,1,1,1,0,1,2,1,0,2,0,"
    "0,0",
    ",1,0,0,2,2,1,2,0,1,1,0,0,1,2,0,0,1,1,1,2,2,0,0,0,0,1,1,0,1,1,1,2,2,2,2,2,2,0,1,0,2,0,0,0,1,1,"
    "1,0",
    ",0,0,0,1,2,2,0,0,1,2,0,0,1,1,0,0,1,1,0,2,1,0,2,2,1,0,1,1,0,1,1,1,2,1,2,2,0,2,2,0,1,1,2,1,1,0,"
    "0,0",
    ",2,1,0,0,2,0,1,1,2,2,1,0,0,2,0,0,1,0,2,0,1,0,0,0,0,2,0,0,0,1,1,0,2,2,2,0,1,0,1,0,1,1,1,2,2,2,"
    "0,0",
    ",1,0,1,0,0,0,2,2,0,0,2,2,1,1,2,2,2,0,2,1,2,2,0,1,0,2,1,1,1,2,2,2,2,0,2,0,2,0,2,0,1,0,1,0,0,1,"
    "1,1",
    ",2,2,2,2,1,0,0,2,1,0,1,2,0,2,2,1,1,0,2,1,0,1,1,0,1,0,1,1,1,0,2,1,1,2,2,0,0,1,1,2,1,1,2,2,2,0,"
    "1,1",
    ",0,1,1,2,0,0,0,0,1,2,0,2,2,0,2,0,2,0,0,0,0,1,1,2,0,0,1,0,1,2,1,0,0,1,0,0,0,0,2,0,0,2,0,1,2,1,"
    "0,1",
    ",1,2,1,0,1,0,2,1,1,1,1,0,1,2,2,2,1,0,1,0,1,2,1,0,0,1,0,2,1,0,0,2,0,1,0,0,1,1,2,0,1,0,0,2,1,2,"
    "2,2",
    ",1,2,0,0,0,0,2,1,2,2,1,2,0,1,0,1,2,1,1,0,2,2,1,1,2,1,2,1,1,0,2,2,2,2,0,0,2,1,2,1,0,1,2,1,2,1,"
    "1,0",
    ",2,1,1,2,1,0,2,2,2,0,0,2,1,0,0,1,1,0,2,1,0,2,2,0,2,2,0,0,1,0,0,2,2,1,0,1,2,0,1,0,0,0,0,0,1,2,"
    "0,2",
    ",0,0,1,0,0,2,1,2,0,1,2,2,2,2,0,0,1,2,1,1,2,1,2,0,0,1,2,2,2,0,2,1,1,1,2,1,1,1,0,2,0,1,2,2,2,0,"
    "1,2",
    ",1,1,2,1,2,0,2,2,0,0,2,2,2,0,1,0,0,0,2,2,1,1,1,1,1,1,1,0,1,0,1,2,0,0,1,2,0,0,2,2,0,1,0,2,1,2,"
    "1,2",
    ",0,2,0,0,1,1,2,1,0,0,2,1,2,0,1,1,0,0,1,0,2,1,1,2,0,1,1,2,0,0,2,2,1,1,0,0,1,0,0,1,1,1,2,1,2,2,"
    "2,1",
    ",0,1,0,0,0,2,2,0,2,2,2,0,2,0,1,0,2,0,0,1,0,0,0,2,0,2,1,0,2,0,1,0,2,1,1,1,1,2,2,0,0,1,2,2,1,2,"
    "2,1",
    ",1,1,1,2,0,2,1,1,0,1,0,2,0,1,2,2,1,1,1,2,1,0,2,1,0,1,0,2,2,2,1,0,0,2,2,1,0,2,1,2,0,0,2,2,1,0,"
    "1,2",
    ",0,1,0,2,2,0,1,0,2,2,1,2,0,1,0,0,2,2,1,1,0,1,1,1,0,1,0,2,1,1,2,0,1,2,1,1,1,1,0,0,2,1,1,2,1,2,"
    "0,2",
    ",1,2,2,2,0,0,2,2,1,0,1,1,1,1,0,0,2,1,2,1,2,0,2,1,1,2,0,2,1,1,0,0,2,0,0,2,0,0,0,0,0,2,1,2,1,0,"
    "0,0",
    ",2,0,2,2,1,1,1,1,2,2,2,0,2,2,0,2,1,1,2,1,1,0,2,2,1,1,1,2,0,2,0,2,0,2,2,0,0,2,1,2,0,0,0,1,0,0,"
    "2,1",
    ",0,2,1,0,2,1,0,0,0,0,2,1,1,1,1,0,2,1,0,2,1,1,2,1,0,1,1,1,2,2,0,2,1,1,0,1,2,1,1,0,2,1,1,1,1,2,"
    "0,2",
    ",2,0,0,0,2,0,0,1,0,2,0,0,1,2,0,2,1,0,2,2,1,1,0,2,0,0,1,0,2,0,2,2,2,2,1,0,0,1,2,2,2,0,2,0,0,1,"
    "0,0",
    ",1,1,2,2,2,1,1,2,1,0,0,2,1,2,0,1,1,2,1,1,2,0,2,0,2,0,2,1,1,1,1,0,1,1,2,2,1,2,2,2,2,2,0,2,2,1,"
    "0,0",
    ",0,1,0,0,2,0,1,2,0,2,0,1,2,2,0,2,1,1,1,2,0,0,2,0,2,1,1,1,2,1,1,1,1,0,0,2,2,2,1,2,0,0,1,2,0,2,"
    "0,0",
    ",0,0,0,0,2,1,1,0,1,2,2,1,0,2,0,2,2,1,2,1,2,1,1,0,0,1,2,0,2,1,2,0,0,0,0,2,2,0,2,0,0,1,2,1,1,1,"
    "1,1",
    ",1,1,0,2,2,2,0,2,2,2,1,0,1,0,1,1,1,2,2,2,0,1,1,2,2,1,2,2,0,1,2,0,2,0,1,0,0,2,0,0,1,0,2,0,0,0,"
    "0,2",
    ",1,1,0,0,2,0,0,2,2,2,2,2,0,1,1,1,2,0,1,1,0,1,2,0,2,1,1,0,1,1,0,0,0,2,0,2,0,2,2,0,1,0,2,1,1,0,"
    "1,0",
    ",1,0,2,0,2,0,2,0,0,2,2,2,2,0,1,0,2,2,2,1,2,1,0,1,0,1,0,1,2,1,2,0,1,0,0,1,0,0,2,2,2,1,0,2,1,0,"
    "0,0",
    ",1,2,1,0,2,0,0,2,2,1,1,1,0,1,1,0,0,0,0,0,1,2,0,0,0,1,0,0,1,2,0,1,2,1,1,1,1,2,0,0,1,2,1,0,1,1,"
    "1,1",
    ",1,0,1,2,2,2,2,2,1,0,2,0,2,0,1,2,2,0,0,1,0,1,2,1,1,1,0,1,2,2,1,2,2,2,1,1,1,0,0,2,1,1,2,2,0,2,"
    "1,1",
    ",0,2,2,2,1,1,1,0,2,1,1,2,2,0,2,1,1,0,1,1,1,0,2,0,0,1,0,2,0,1,2,0,2,2,1,2,2,2,0,1,2,2,2,2,0,1,"
    "0,2",
    ",2,0,0,1,0,2,0,1,1,0,0,1,1,1,1,1,0,0,0,2,1,2,0,2,2,2,0,1,1,1,2,1,2,1,2,1,0,2,1,0,2,2,2,1,2,0,"
    "2,0",
    ",1,1,1,1,0,0,2,0,2,0,2,1,2,0,2,0,2,2,2,1,0,0,0,2,2,0,1,0,0,2,1,0,1,2,0,2,1,1,1,1,0,0,0,0,1,0,"
    "0,2",
    ",2,1,0,2,0,1,2,1,1,1,2,2,1,0,1,0,1,1,2,1,1,0,0,2,1,0,2,1,0,1,0,0,0,0,1,2,0,2,1,1,0,1,0,0,0,2,"
    "1,1",
    ",0,2,1,1,0,1,1,1,0,1,2,2,0,0,2,1,0,1,2,0,2,1,2,2,0,2,1,1,2,0,2,0,0,1,0,2,2,1,1,0,2,0,1,1,1,2,"
    "1,2",
    ",0,2,2,0,1,2,0,2,0,1,2,0,0,1,2,2,0,0,0,1,0,2,0,2,0,0,2,2,1,1,1,0,1,2,0,1,2,1,0,1,1,0,2,2,2,2,"
    "2,1",
    ",2,0,0,1,1,1,1,0,2,2,2,1,1,0,0,2,2,1,2,2,0,0,0,2,2,1,1,0,1,0,2,1,0,0,2,2,1,1,0,0,2,1,2,2,2,0,"
    "2,2",
    ",0,2,0,0,2,1,2,0,1,0,1,1,1,2,1,2,1,2,1,0,0,0,1,2,1,1,1,0,2,2,0,0,1,1,1,1,1,0,2,0,1,1,2,1,1,0,"
    "1,2",
    ",0,0,2,1,1,2,2,2,1,1,0,1,2,2,0,2,1,1,0,2,2,1,0,0,1,1,1,1,2,1,1,1,1,1,1,1,2,1,2,1,2,0,0,2,1,0,"
    "2,0",
    ",0,0,0,2,2,2,2,1,1,1,1,0,2,1,2,0,2,2,0,2,1,2,0,0,2,1,1,1,2,0,1,0,0,0,1,2,0,2,0,2,2,2,2,2,0,1,"
    "2,0",
    ",1,0,2,2,2,2,1,0,2,0,0,1,1,0,0,2,1,2,2,2,0,1,2,0,0,2,2,2,0,2,0,0,2,2,1,2,2,1,2,2,0,0,0,0,2,0,"
    "0,2",
    ",0,2,2,2,0,0,2,2,1,2,2,2,2,1,0,1,2,2,1,2,1,1,2,1,1,0,1,1,0,2,2,2,1,1,0,1,0,0,0,0,1,2,2,1,2,0,"
    "0,2",
    ",2,1,1,1,1,1,0,2,2,1,0,0,0,2,0,1,2,1,0,1,1,0,0,1,1,0,2,2,2,1,1,2,0,0,2,2,0,2,0,1,1,0,1,2,0,2,"
    "2,1",
    ",2,2,0,1,0,2,2,0,0,1,0,1,2,1,1,1,0,1,1,1,0,2,0,2,2,2,2,2,2,2,2,2,0,0,1,2,2,0,2,1,0,1,1,0,1,0,"
    "2,1",
    ",1,0,1,1,1,2,2,1,2,0,1,1,1,2,2,1,2,1,0,1,2,0,0,2,1,1,1,1,0,2,2,0,0,0,2,2,2,2,1,0,0,0,0,2,0,2,"
    "2,2",
    ",0,1,2,1,2,2,0,2,0,0,2,2,2,1,0,0,0,2,2,1,1,0,0,1,0,1,0,1,1,1,1,2,2,1,0,1,0,1,2,1,0,2,1,2,0,1,"
    "0,0",
    ",1,1,2,1,1,0,0,2,1,0,1,1,1,0,2,0,1,2,2,0,0,0,2,0,2,0,2,0,0,0,2,2,2,2,2,1,2,2,1,2,2,1,2,2,2,2,"
    "0,1",
    ",1,0,2,0,1,2,2,2,1,0,2,0,2,1,0,0,2,1,2,2,2,0,1,2,2,0,1,2,0,1,1,2,2,1,1,2,0,2,2,2,1,2,0,0,0,0,"
    "2,2",
    ",1,2,1,1,1,0,0,0,0,2,2,0,1,2,1,2,0,2,0,2,2,2,2,2,0,1,2,0,2,0,1,1,1,2,1,1,1,0,0,0,2,0,1,1,1,0,"
    "0,1",
    ",0,2,1,2,0,2,1,0,1,0,0,2,2,2,0,2,0,1,2,1,1,1,0,0,1,0,0,2,0,2,2,2,0,0,0,0,0,2,2,1,1,1,0,1,0,1,"
    "2,0",
    ",1,2,1,2,2,1,0,0,2,0,0,0,2,0,2,2,1,2,2,2,1,0,0,1,2,0,2,1,1,1,1,1,0,1,1,2,1,1,1,0,0,1,0,0,2,1,"
    "2,2",
    ",1,0,2,0,2,0,0,0,2,2,2,1,2,2,0,1,0,2,0,1,2,2,0,1,0,0,1,0,0,2,1,0,1,2,0,2,0,0,1,1,1,0,0,1,1,0,"
    "2,2",
    ",0,2,2,1,2,0,0,1,2,0,2,1,0,0,2,1,0,0,1,0,2,2,1,1,2,1,2,0,0,0,0,2,1,2,1,0,0,0,0,2,2,1,2,0,2,0,"
    "0,0",
    ",2,2,1,1,1,2,2,0,0,2,2,1,2,0,2,2,0,1,2,1,0,0,1,1,1,0,1,0,0,1,0,2,0,2,1,0,0,0,1,1,2,2,2,1,1,1,"
    "0,2",
    ",0,2,1,1,1,2,0,1,0,0,0,1,1,0,0,1,2,1,1,1,2,2,0,1,0,1,1,0,2,2,0,0,0,1,0,1,1,0,2,2,0,1,1,2,0,2,"
    "2,2",
    ",1,0,1,1,2,2,2,2,1,1,0,2,2,1,2,0,0,2,0,1,0,1,2,0,2,1,2,1,0,2,0,1,1,0,1,0,1,2,1,0,1,2,1,2,1,1,"
    "2,2",
    ",1,0,2,1,2,1,2,2,1,1,1,1,0,1,2,0,2,2,2,2,0,1,2,2,1,0,1,1,0,0,1,2,0,1,2,1,2,2,1,2,2,2,1,2,0,1,"
    "1,2",
    ",0,2,2,2,1,0,2,0,0,0,2,1,2,2,1,1,0,2,0,0,2,0,0,0,1,2,2,2,0,0,2,2,2,0,2,1,0,1,2,1,1,0,1,1,2,1,"
    "1,0",
    ",1,2,0,1,1,1,1,1,1,1,2,0,1,1,0,2,2,2,0,2,0,2,0,2,0,1,1,1,1,1,2,0,0,0,0,1,2,0,2,0,0,0,0,2,1,1,"
    "2,0",
    ",2,0,0,2,2,2,1,1,0,2,1,2,2,1,0,0,2,0,2,2,2,1,0,0,2,2,0,1,0,1,0,1,1,0,2,0,2,0,2,1,1,2,1,0,0,0,"
    "0,1",
    ",2,1,1,0,2,2,0,0,0,0,0,0,1,1,1,0,2,2,0,1,0,1,0,2,0,0,0,2,1,0,1,1,0,1,1,1,2,2,0,1,2,1,1,0,2,1,"
    "1,2",
    ",2,0,1,2,1,2,0,2,2,2,1,2,0,0,0,2,2,0,0,1,1,0,2,2,2,1,1,0,2,2,0,2,2,0,0,0,1,2,2,0,0,2,1,0,0,1,"
    "2,2",
    ",1,1,1,1,2,1,1,2,1,1,0,0,1,1,0,2,2,2,1,2,2,1,0,2,0,2,2,0,2,1,1,0,0,0,1,2,2,0,2,2,0,0,0,1,2,0,"
    "1,2",
    ",0,0,2,2,2,2,0,1,1,1,1,1,1,2,1,2,1,1,1,0,0,2,1,1,0,2,2,2,0,2,2,0,0,1,1,2,0,2,0,1,2,2,2,1,2,2,"
    "0,0",
    ",0,1,0,1,1,2,0,0,0,2,0,1,1,0,1,0,0,0,1,2,2,0,2,0,2,0,0,1,2,0,1,0,2,1,2,2,1,1,0,2,0,0,2,1,0,1,"
    "0,1",
    ",0,2,1,0,1,1,1,0,2,1,1,0,1,1,0,2,0,2,2,2,0,0,2,1,2,0,2,0,0,0,2,0,2,1,1,2,0,2,2,2,2,2,0,0,0,2,"
    "0,1",
    ",2,0,2,1,1,2,2,0,2,2,2,2,1,2,2,0,2,0,1,0,0,0,2,1,1,1,2,1,0,2,0,2,0,0,2,0,1,2,2,1,2,1,1,0,0,2,"
    "0,2",
    ",0,0,1,1,2,1,2,0,0,2,2,2,0,0,0,0,0,2,0,2,0,0,0,1,2,2,0,1,0,1,1,1,2,2,1,1,1,2,0,1,1,2,1,2,2,1,"
    "1,2",
    ",0,0,2,0,1,2,0,0,0,0,2,2,0,0,2,0,2,2,1,2,0,2,0,2,2,2,0,1,2,0,1,1,1,0,2,2,1,1,1,1,0,0,0,2,1,0,"
    "0,1",
    ",2,1,0,2,0,1,1,0,2,0,0,0,2,2,0,2,2,1,1,0,1,1,2,1,0,1,1,1,0,1,1,0,1,1,1,0,1,2,2,2,2,2,1,2,0,0,"
    "2,0",
    ",2,2,0,1,0,2,2,0,0,2,0,0,2,0,2,0,0,0,0,0,2,0,1,2,0,1,0,0,0,2,0,1,2,0,0,2,1,1,1,0,1,1,1,0,0,0,"
    "2,1",
    ",2,1,2,2,2,2,1,1,1,1,0,0,0,0,0,1,1,0,2,2,0,1,2,1,2,0,2,2,0,0,1,1,0,0,2,1,0,1,0,1,1,1,2,0,0,1,"
    "0,2",
    ",2,1,1,0,0,2,1,0,2,0,2,1,1,2,1,0,0,1,1,0,1,0,2,2,1,2,2,0,1,2,0,0,2,1,1,2,1,2,1,0,2,0,0,2,2,1,"
    "1,2",
    ",2,2,0,1,2,0,2,0,2,1,1,1,0,1,2,1,1,0,2,0,2,0,0,1,1,0,1,0,2,0,2,0,1,1,0,0,1,0,0,0,2,2,0,1,0,0,"
    "2,1",
    ",0,1,2,2,0,2,1,0,1,1,0,2,2,2,1,0,2,2,0,2,0,1,0,2,0,2,0,2,0,2,0,1,1,2,1,0,1,2,2,1,2,2,1,0,2,1,"
    "1,0",
    ",1,2,0,2,0,1,2,0,2,0,2,1,0,1,2,2,1,0,0,0,0,1,2,1,1,2,2,1,0,0,0,1,2,0,1,2,1,2,1,2,2,1,1,1,1,1,"
    "0,1",
    ",0,2,2,1,1,1,2,2,1,1,0,1,0,1,0,0,2,2,2,2,0,2,2,2,2,0,2,2,1,1,2,2,2,1,1,2,1,2,0,0,1,0,2,0,2,0,"
    "2,1",
    ",2,1,1,1,0,0,2,1,1,0,2,0,1,2,2,2,1,0,1,2,2,1,1,0,2,2,0,2,2,1,0,2,1,1,0,0,2,1,1,2,2,0,2,0,0,0,"
    "2,2",
    ",1,0,0,0,1,2,1,0,2,1,2,1,2,1,1,1,1,0,1,2,2,0,2,1,0,1,2,0,0,1,1,2,2,2,0,0,2,0,2,1,1,2,0,1,2,0,"
    "1,2",
    ",0,1,0,0,0,2,0,2,0,0,0,2,1,2,1,0,0,0,2,0,2,2,0,0,2,2,1,0,2,0,2,2,1,1,1,2,2,0,0,1,1,1,0,0,2,2,"
    "1,2",
    ",1,0,2,1,0,0,1,2,2,1,1,2,0,2,1,0,1,0,2,1,0,1,1,0,1,0,2,2,0,0,2,0,0,1,2,0,2,1,0,1,0,1,0,0,2,2,"
    "1,2",
    ",2,1,2,2,1,0,1,2,2,2,0,2,0,0,2,2,2,1,1,2,2,0,2,2,2,1,1,2,2,1,1,2,1,0,0,0,1,2,0,0,2,1,2,0,2,2,"
    "0,0",
    ",1,0,0,0,1,1,1,0,0,0,1,2,1,2,2,0,2,2,1,0,2,2,1,0,2,1,0,1,0,2,1,0,1,1,1,1,0,2,2,2,1,0,2,0,2,1,"
    "2,2",
    ",0,2,0,1,1,1,1,0,2,1,2,0,1,0,2,2,0,1,2,0,2,0,1,0,0,0,2,0,0,2,0,2,0,2,0,2,2,2,1,0,1,2,0,1,0,1,"
    "0,1",
    ",0,0,0,0,2,2,1,0,0,2,0,0,1,0,0,1,2,2,0,0,0,2,1,2,2,1,1,0,2,1,0,0,2,0,0,1,1,1,0,2,2,0,2,0,2,1,"
    "1,0",
    ",2,2,2,1,1,1,2,2,0,1,1,1,0,0,2,0,2,2,0,1,0,0,1,2,2,0,1,2,2,1,1,0,1,1,2,0,2,1,2,2,2,1,2,1,0,0,"
    "1,1",
    ",1,2,1,2,2,2,1,0,0,2,0,0,1,0,0,2,0,2,0,2,1,0,2,0,1,1,2,2,1,2,2,2,2,2,1,1,0,1,0,0,2,1,1,0,2,0,"
    "1,0",
    ",1,1,0,0,1,2,0,0,0,1,1,1,2,2,1,2,0,1,0,0,1,2,2,2,0,2,2,1,2,1,0,2,0,2,2,0,0,2,0,2,2,1,2,0,1,0,"
    "0,1",
    ",1,2,2,2,1,1,2,2,2,0,2,2,2,0,0,1,1,2,0,2,2,2,2,2,2,1,2,2,0,1,0,0,1,2,1,2,0,0,0,2,0,1,0,1,0,0,"
    "1,1",
    ",1,1,2,2,0,0,1,1,2,0,1,2,0,2,1,0,0,1,1,2,0,0,0,1,2,2,0,2,0,2,2,1,1,0,0,1,2,0,2,0,1,0,0,0,0,2,"
    "0,0",
    ",0,2,0,2,0,0,2,0,2,1,0,1,2,1,1,0,0,1,0,2,2,2,0,0,1,2,0,1,2,1,0,2,0,0,0,1,0,2,2,2,2,1,1,1,0,0,"
    "0,0",
    ",0,1,2,2,0,0,2,2,1,1,0,0,2,2,1,1,0,0,2,0,1,1,1,0,0,2,1,1,0,1,1,2,1,0,0,1,2,2,2,1,2,2,1,0,0,2,"
    "1,0",
    ",1,0,1,2,1,2,1,2,2,0,1,1,0,0,2,0,2,0,2,1,0,0,2,0,2,0,1,2,0,1,1,0,2,0,1,2,2,2,1,0,0,1,0,0,2,2,"
    "2,2",
    ",2,0,1,2,2,0,2,0,0,0,0,1,1,1,1,2,0,1,1,2,0,1,0,1,1,0,0,0,0,1,2,2,1,1,0,0,1,0,2,0,0,0,1,1,0,2,"
    "2,2",
    ",1,2,1,2,0,2,1,0,1,0,0,2,1,2,1,2,2,1,0,1,2,2,0,2,1,0,2,2,1,2,0,2,0,0,0,0,1,2,0,1,1,0,2,2,2,2,"
    "2,2",
    ",2,1,2,2,1,1,2,0,1,2,2,1,0,0,2,1,1,0,1,2,0,2,2,2,2,0,2,1,1,0,1,1,0,2,1,0,1,0,2,2,0,1,1,0,0,0,"
    "0,1",
    ",2,1,1,2,2,1,0,1,0,0,1,0,0,1,1,2,1,2,0,1,1,0,2,1,0,0,0,1,0,0,2,1,2,2,1,0,1,0,1,0,0,1,1,1,1,1,"
    "0,2",
    ",0,0,1,2,0,0,1,2,0,1,0,1,0,0,0,2,0,1,2,2,0,2,0,1,1,2,2,2,1,2,1,0,2,0,0,2,0,0,1,0,2,2,0,2,0,1,"
    "1,2",
    ",1,2,2,2,1,2,2,0,1,1,1,0,2,1,1,0,0,0,2,1,2,1,0,1,1,2,1,2,2,1,0,0,1,2,1,0,0,0,2,2,2,0,2,2,0,1,"
    "1,1",
    ",1,1,1,1,2,1,1,2,2,2,0,1,0,2,0,1,0,1,1,0,1,1,1,2,0,1,1,1,2,2,0,0,0,1,0,2,0,0,2,2,2,0,0,0,0,1,"
    "0,0",
    ",1,1,1,2,2,0,1,2,1,0,2,1,2,1,1,1,0,2,0,2,1,2,1,0,2,1,0,1,0,2,0,1,0,2,0,0,0,0,0,1,1,2,1,1,2,2,"
    "1,1",
    ",0,0,0,2,2,2,0,0,0,0,1,0,2,2,1,2,0,1,2,0,2,0,2,1,2,1,0,2,0,2,0,2,0,1,2,0,2,0,2,1,2,1,1,2,1,1,"
    "1,0",
    ",2,1,1,2,0,0,2,0,1,1,1,1,0,0,1,2,0,2,0,1,2,0,0,1,0,1,0,1,2,1,0,2,0,0,0,2,0,0,0,0,2,1,1,1,1,1,"
    "0,2",
    ",0,0,0,1,1,0,0,0,1,1,2,0,1,0,1,1,2,2,0,2,1,1,1,2,2,1,1,0,1,2,1,2,1,2,0,1,1,1,0,0,1,2,1,2,0,2,"
    "1,1",
    ",2,1,1,0,1,0,0,2,0,1,0,1,2,1,0,0,0,2,0,1,0,0,2,1,0,0,1,0,1,0,2,2,0,2,0,0,2,2,2,2,0,1,0,1,2,0,"
    "2,2",
    ",0,0,0,1,0,1,2,2,2,1,0,2,1,2,0,2,2,0,2,2,1,0,0,0,0,2,0,2,0,1,2,2,2,0,2,0,1,1,0,2,2,0,1,2,2,1,"
    "2,2",
    ",1,2,2,1,1,2,1,0,0,1,1,0,1,1,1,1,1,1,2,2,0,1,0,0,2,0,2,2,0,2,0,2,1,0,2,1,1,0,0,1,2,0,2,1,2,2,"
    "0,1",
    ",2,2,2,0,0,0,2,2,1,2,0,1,0,0,2,2,0,0,2,2,0,2,1,1,2,1,1,1,0,0,0,1,1,1,0,0,2,2,1,1,1,0,1,2,1,1,"
    "2,2",
    ",1,1,2,1,0,2,1,1,1,0,0,1,1,2,0,2,1,0,2,1,0,2,0,2,1,2,0,2,1,2,1,0,1,2,0,1,0,0,1,0,2,0,2,2,0,2,"
    "0,0",
    ",0,0,0,2,1,1,2,1,1,2,2,2,2,2,0,1,1,0,2,0,2,2,1,1,2,0,1,1,1,2,2,2,2,2,1,0,1,0,1,1,1,2,1,1,1,1,"
    "0,2",
    ",2,0,0,0,0,0,2,1,1,1,0,0,2,0,0,0,0,0,2,2,0,2,0,1,1,2,2,1,0,0,2,1,0,1,2,1,2,0,2,2,0,0,0,2,2,2,"
    "2,1",
    ",0,2,2,2,2,0,1,0,2,0,2,2,1,2,2,0,0,2,0,0,2,1,1,1,2,0,0,0,2,1,0,2,2,0,1,1,1,2,2,1,0,0,0,1,2,0,"
    "1,0",
    ",2,1,2,1,2,2,0,1,2,2,0,1,2,0,0,0,2,1,1,1,0,1,2,1,1,2,1,2,0,0,1,1,2,0,2,0,1,1,2,1,0,2,0,2,0,1,"
    "2,1",
    ",0,2,2,2,1,1,1,0,2,1,0,0,2,0,1,1,1,2,2,0,1,2,2,0,0,1,0,0,0,1,1,0,2,1,2,0,2,1,1,2,0,0,0,1,1,2,"
    "2,2",
    ",0,0,2,1,2,1,0,2,0,0,1,1,0,0,0,2,1,0,1,2,0,1,0,2,1,2,0,1,2,1,0,1,0,1,2,1,1,2,0,2,0,1,1,0,2,0,"
    "2,2",
    ",0,1,0,0,0,2,0,2,0,0,0,2,0,1,2,1,1,1,1,0,1,2,2,0,1,2,0,2,0,0,1,1,1,0,1,2,2,0,2,0,1,1,2,0,0,1,"
    "1,1",
    ",2,2,1,0,1,0,1,2,0,1,0,1,2,1,2,0,2,0,1,1,2,1,1,0,0,0,1,1,1,1,0,2,1,2,1,1,0,1,1,0,1,2,2,1,0,0,"
    "0,2",
    ",0,1,0,1,0,1,1,2,2,0,0,2,1,2,0,2,1,0,0,2,0,1,0,1,1,1,0,1,0,0,2,2,0,1,2,1,2,1,2,2,0,2,2,2,1,0,"
    "1,1",
    ",0,0,1,1,1,2,0,1,0,1,0,0,0,2,0,0,0,1,0,1,2,1,1,1,1,1,1,1,1,0,2,1,1,2,1,1,1,0,1,1,1,2,0,1,1,0,"
    "1,1",
    ",2,0,2,2,1,2,2,2,2,0,2,0,2,2,1,2,0,0,1,0,0,1,0,2,1,1,2,1,1,0,1,1,0,1,0,2,1,0,1,0,2,2,0,2,1,1,"
    "1,2",
    ",0,2,2,1,1,2,1,2,0,2,2,2,0,2,2,1,1,2,0,0,2,1,1,1,0,2,2,2,1,2,1,2,1,2,2,1,1,0,1,2,1,0,1,2,2,2,"
    "0,0",
    ",2,2,1,2,0,2,0,2,0,0,2,0,0,1,0,1,1,1,2,2,0,2,0,2,2,1,1,2,2,0,0,2,0,0,2,0,1,0,0,1,2,2,1,0,1,2,"
    "2,0",
    ",1,1,2,2,0,1,1,0,2,0,0,2,1,1,2,1,2,1,1,2,2,2,1,2,1,1,2,0,1,1,2,1,1,1,1,1,0,2,0,0,1,0,0,2,0,1,"
    "2,2",
    ",1,1,2,2,0,2,0,1,2,0,0,0,1,1,2,0,1,1,1,2,1,1,2,1,0,2,0,1,0,0,1,0,1,2,1,1,1,0,2,1,2,1,1,1,2,0,"
    "1,1",
    ",0,0,0,2,0,2,2,1,2,1,1,2,2,1,0,0,2,2,2,0,1,0,2,2,1,1,0,1,2,2,1,0,1,1,0,1,1,0,0,2,1,1,1,2,0,0,"
    "2,0",
    ",0,0,1,2,1,0,1,1,2,2,0,1,2,1,1,1,2,2,1,1,2,2,1,1,1,2,2,0,1,1,1,0,1,2,1,1,0,0,1,1,0,0,0,2,0,2,"
    "1,0",
    ",2,0,2,0,2,0,2,0,2,1,1,1,2,1,2,1,1,0,0,2,0,0,0,0,1,0,0,2,1,2,0,2,2,1,2,2,2,2,0,2,0,0,2,1,1,2,"
    "0,0",
    ",2,2,1,0,1,1,1,1,1,2,2,2,0,0,2,2,2,2,2,0,1,0,1,1,2,1,2,0,2,1,2,2,0,0,2,2,2,1,2,2,0,1,1,2,1,2,"
    "2,2",
    ",1,0,2,2,0,2,2,2,0,0,0,1,2,2,1,1,0,0,2,1,1,2,0,0,1,1,0,1,0,0,2,0,0,0,2,2,0,1,2,0,1,0,1,1,0,2,"
    "0,1",
    ",2,0,0,1,2,1,2,2,0,1,0,2,0,0,0,0,1,0,2,0,1,1,0,2,2,2,1,0,2,2,2,1,2,0,1,2,2,2,2,2,2,0,0,0,0,0,"
    "0,1",
    ",2,1,1,1,2,2,2,1,2,0,2,2,0,0,0,1,2,0,2,2,2,0,0,1,2,1,1,0,2,0,2,1,2,2,1,1,1,0,2,2,0,2,1,1,1,1,"
    "1,2",
    ",2,1,2,2,0,2,2,2,0,0,2,2,1,1,2,0,2,2,1,0,1,0,2,0,2,2,1,1,1,2,1,2,2,2,2,1,2,0,2,2,0,0,0,1,0,1,"
    "1,1",
    ",2,0,1,2,1,0,2,0,1,0,0,2,0,1,2,1,2,2,2,0,1,0,0,1,1,1,0,2,0,0,1,1,2,0,1,0,2,2,2,0,2,2,2,2,0,2,"
    "0,2",
    ",0,2,1,0,1,2,0,1,1,1,1,2,0,0,2,1,0,2,0,2,2,2,0,0,1,2,0,0,2,2,2,1,0,1,0,0,0,2,2,0,1,0,1,1,0,0,"
    "0,1",
    ",2,0,0,1,1,0,1,2,0,2,2,1,0,2,2,0,1,2,1,0,0,2,0,0,2,0,0,2,2,1,0,0,0,2,2,0,0,1,2,1,0,2,2,1,0,1,"
    "1,1",
    ",0,1,0,1,0,2,1,1,1,0,2,1,0,1,2,1,2,1,2,0,2,1,0,0,2,1,2,1,0,0,2,2,2,0,0,0,2,1,0,0,2,1,0,1,1,1,"
    "0,1",
    ",0,0,0,0,1,1,0,0,2,1,1,1,2,2,0,0,0,2,1,0,0,0,1,1,0,0,2,1,2,2,1,1,2,2,1,2,2,2,1,0,0,1,0,1,1,1,"
    "2,1",
    ",0,0,0,2,0,2,0,1,2,0,2,2,1,0,0,1,1,2,1,0,0,0,2,1,0,0,2,2,2,0,0,1,0,2,2,0,2,2,1,1,1,0,0,2,2,2,"
    "1,2",
    ",1,0,1,2,2,0,2,0,2,1,2,1,2,2,1,0,2,2,2,0,0,2,1,0,2,1,2,0,0,1,2,0,2,1,1,2,2,0,2,0,2,0,0,1,0,2,"
    "2,1",
    ",0,2,1,1,1,2,1,1,1,1,2,2,0,0,0,1,0,1,1,0,1,2,1,0,1,1,0,1,0,0,0,2,0,0,2,0,0,1,0,1,1,2,1,2,0,0,"
    "1,1",
    ",1,0,1,1,1,0,1,1,0,2,0,0,0,2,1,1,1,0,0,1,0,2,0,2,1,2,0,2,0,0,1,2,0,0,2,2,0,1,2,0,2,2,2,0,1,1,"
    "1,1",
    ",2,1,1,0,1,1,2,1,1,2,1,0,2,1,2,0,2,0,1,1,0,2,0,1,0,2,0,1,0,2,2,0,0,0,0,0,1,1,2,0,1,2,2,1,1,2,"
    "1,1",
    ",1,2,2,2,1,2,0,1,0,2,0,1,2,0,0,0,0,0,2,1,2,2,0,2,0,2,1,0,1,2,2,2,0,2,0,0,1,1,0,2,0,1,2,2,1,2,"
    "1,0",
    ",2,1,2,2,2,1,2,1,1,0,0,1,0,1,2,1,2,1,2,0,1,2,0,0,2,1,1,1,1,1,2,1,2,0,1,2,1,1,1,2,1,1,1,1,1,0,"
    "0,2",
    ",0,2,0,2,2,0,0,0,0,1,0,1,2,0,2,1,2,2,1,0,2,0,1,2,1,1,0,1,1,2,1,2,1,2,0,0,1,2,2,0,0,1,1,2,0,1,"
    "2,0",
    ",1,1,1,1,1,2,2,1,0,0,0,2,0,1,2,0,2,0,0,2,1,2,1,1,2,2,1,0,0,2,2,0,2,1,1,2,1,2,0,2,1,2,2,1,0,0,"
    "1,0",
    ",0,0,2,1,0,2,2,2,2,0,2,2,2,0,1,0,2,1,2,1,2,1,1,2,0,2,0,2,2,1,1,0,2,1,0,1,0,1,0,1,1,2,0,0,2,2,"
    "1,2",
    ",0,2,0,1,0,1,2,1,1,1,0,0,1,0,2,1,0,2,2,1,2,1,0,0,2,1,0,1,0,0,1,0,0,1,1,0,0,0,2,1,2,1,1,0,0,0,"
    "1,1",
    ",2,2,1,1,2,0,2,1,2,1,2,2,1,1,2,0,0,1,0,2,1,1,2,2,2,1,0,2,2,1,1,0,0,0,1,1,2,1,2,1,0,0,1,2,1,0,"
    "1,1",
    ",2,0,0,2,0,2,0,1,1,0,0,0,2,1,2,0,2,2,2,0,0,2,0,0,0,2,0,2,1,0,0,0,1,1,1,0,0,2,1,2,0,2,1,1,2,2,"
    "2,0",
    ",0,0,0,2,1,1,0,2,0,2,2,1,1,2,2,0,1,1,0,0,2,1,0,0,1,1,1,0,1,0,1,0,0,0,0,2,0,0,2,1,1,0,2,1,1,1,"
    "2,1",
    ",1,2,1,0,1,0,0,0,2,0,0,2,1,0,1,2,1,0,1,2,1,2,1,2,1,1,0,0,1,0,0,2,2,1,0,1,2,2,2,1,0,1,1,2,0,1,"
    "2,0",
    ",0,1,2,0,2,2,0,0,2,2,1,2,0,2,2,0,0,0,1,1,1,0,0,0,0,0,2,1,1,1,0,0,0,2,2,2,2,1,1,0,0,1,0,2,1,2,"
    "2,2",
    ",1,0,1,2,2,0,2,2,1,1,1,2,1,2,1,2,1,0,2,1,1,1,0,0,2,1,2,1,2,0,1,2,2,2,1,0,2,1,0,2,2,1,1,1,0,1,"
    "1,1",
    ",2,2,2,0,2,0,0,2,2,1,1,0,0,0,0,2,2,1,0,2,2,2,0,1,1,2,1,0,2,1,1,1,0,1,0,1,2,2,0,1,2,2,1,1,1,0,"
    "1,0",
    ",2,2,2,0,1,2,2,0,2,2,1,2,0,2,1,1,0,0,1,1,2,2,0,1,2,1,0,1,2,1,0,0,1,0,1,2,1,0,1,2,0,0,1,2,2,0,"
    "1,0",
    ",1,0,0,1,1,2,2,0,2,0,1,1,1,1,2,1,1,1,0,2,0,0,1,2,1,0,2,0,0,2,2,0,1,2,2,1,1,0,2,1,1,0,0,0,0,1,"
    "2,0",
    ",2,0,1,0,1,1,0,2,1,2,1,0,2,0,1,1,0,2,2,1,0,1,2,0,1,1,0,2,0,1,1,2,2,0,2,1,1,0,2,1,1,0,2,0,2,1,"
    "1,2",
    ",0,1,0,2,0,1,1,2,0,0,0,0,2,1,2,0,0,2,1,1,0,1,1,1,2,2,0,0,1,2,0,0,0,0,0,0,2,1,2,2,1,2,2,0,2,0,"
    "2,0",
    ",2,1,0,2,2,0,2,0,0,2,0,2,0,2,1,1,2,0,0,1,0,2,0,0,0,1,1,0,1,2,0,0,1,2,2,2,2,0,2,1,0,2,0,0,2,2,"
    "2,2",
    ",0,0,2,0,1,1,2,0,0,2,2,1,1,1,2,2,1,0,2,0,0,0,0,2,2,0,1,1,2,0,0,2,0,1,2,0,1,2,0,2,2,1,0,0,0,1,"
    "0,2",
    ",2,1,2,0,2,1,1,0,1,0,0,0,0,1,1,1,0,1,1,1,0,1,0,2,2,2,0,1,2,0,1,0,1,1,1,0,1,0,1,1,2,2,1,2,0,2,"
    "2,2",
    ",0,2,0,2,0,1,2,2,1,2,1,2,0,0,0,2,0,2,2,2,2,0,1,1,0,1,1,2,1,1,2,0,1,0,0,0,1,1,2,0,1,1,1,2,2,2,"
    "0,1",
    ",1,0,0,2,0,0,2,0,1,0,0,1,0,2,1,1,0,0,0,1,2,0,2,1,1,2,2,1,1,2,2,1,1,2,2,1,2,1,2,2,1,0,0,0,0,0,"
    "0,1",
    ",0,0,2,0,2,1,1,2,0,0,0,0,2,1,0,0,0,2,1,2,0,0,1,2,1,1,2,1,2,2,0,1,1,0,2,1,1,0,0,1,0,1,1,0,1,0,"
    "0,0",
    ",1,0,1,2,1,0,0,2,2,2,0,2,2,2,1,2,0,0,1,1,0,2,1,2,2,2,0,2,0,0,0,2,2,0,0,1,0,0,2,1,2,1,2,0,1,2,"
    "1,2",
    ",0,1,2,0,1,2,0,1,1,1,2,2,1,1,2,0,1,0,0,2,2,0,1,1,1,0,0,0,1,1,2,0,1,2,1,1,1,0,2,2,2,1,2,0,0,1,"
    "1,0",
    ",1,1,0,2,1,2,2,2,0,0,2,2,0,2,2,2,2,2,0,0,0,0,2,0,2,1,0,0,2,1,2,2,2,1,1,1,1,1,0,2,2,2,2,2,0,1,"
    "2,2",
    ",1,2,1,0,2,1,0,0,2,1,0,2,1,0,2,2,2,1,1,1,0,2,1,2,2,0,1,1,0,1,0,2,0,0,2,2,2,2,0,2,1,1,0,2,0,2,"
    "0,0",
    ",0,0,0,2,1,0,2,0,2,0,2,1,2,0,1,1,1,0,1,0,1,0,0,0,1,0,2,1,2,2,2,0,2,1,1,1,2,1,1,2,2,1,0,2,0,1,"
    "2,2",
    ",0,1,0,1,2,2,1,2,0,2,2,1,0,1,0,0,1,1,1,0,1,0,2,0,0,0,1,2,2,2,1,1,0,2,2,1,1,2,0,2,2,2,1,1,1,0,"
    "2,0",
    ",1,2,1,0,0,2,1,0,0,1,2,1,0,2,1,2,2,1,0,1,2,2,2,0,1,1,1,0,0,0,1,1,1,1,1,1,2,1,0,0,1,2,2,1,1,0,"
    "1,0",
    ",0,2,1,0,0,2,2,1,2,2,0,1,2,2,2,2,1,0,1,0,2,2,2,2,2,0,1,1,0,2,1,2,1,0,0,0,1,2,2,2,2,0,2,1,2,0,"
    "1,0",
    ",0,0,1,1,0,0,1,1,2,2,2,2,2,0,0,0,1,2,2,2,2,0,0,1,2,0,1,2,2,2,0,1,2,0,1,2,0,1,1,0,0,1,0,2,2,0,"
    "2,2",
    ",0,1,2,0,2,0,2,2,0,0,2,0,2,0,1,1,0,0,0,1,2,2,0,1,1,2,0,2,1,0,2,1,1,0,2,0,1,2,1,0,2,0,0,0,2,1,"
    "0,1",
    ",2,2,0,0,2,0,2,1,2,2,0,0,0,0,1,1,1,0,0,1,2,1,1,0,2,0,2,0,0,2,1,0,1,2,0,2,0,1,1,0,1,1,0,0,1,1,"
    "0,2",
    ",1,2,0,1,2,2,1,2,2,2,0,1,1,2,2,2,0,0,2,0,1,2,1,1,1,2,0,1,0,0,2,2,0,2,2,1,1,1,0,0,2,2,0,1,1,2,"
    "2,1",
    ",1,1,2,2,2,0,1,2,1,1,2,2,0,2,0,0,0,1,1,1,0,0,2,0,0,0,2,1,1,1,2,0,0,2,2,1,2,2,1,2,1,2,0,1,2,0,"
    "2,0",
    ",1,0,1,2,0,2,2,0,2,2,2,0,1,2,2,0,0,1,2,1,0,0,2,2,2,0,2,0,0,1,1,2,2,2,1,2,2,2,2,2,2,0,0,1,1,2,"
    "1,0",
    ",0,1,0,2,1,2,1,0,1,0,1,0,1,1,1,0,0,1,0,0,0,1,2,0,1,1,0,2,2,0,1,1,0,1,1,2,2,0,0,0,2,1,0,1,0,0,"
    "1,0",
    ",0,1,0,0,2,0,1,1,2,1,0,0,1,0,1,0,2,2,1,1,0,1,2,0,2,1,0,2,0,2,0,2,1,1,0,0,1,0,2,1,2,1,2,1,1,2,"
    "0,0",
    ",2,0,1,2,1,1,1,0,0,0,0,2,2,1,2,1,2,0,1,1,2,1,1,2,0,2,1,2,0,2,0,2,0,0,2,2,2,2,1,0,2,2,0,1,0,1,"
    "1,2",
    ",1,2,2,1,1,1,1,0,0,2,1,1,1,2,0,1,0,2,1,1,1,2,2,0,1,2,1,1,1,0,0,1,0,0,0,1,1,2,0,1,0,1,2,1,0,1,"
    "0,1",
    ",2,1,1,1,2,0,2,0,0,2,2,1,0,1,0,0,1,0,1,2,2,0,2,2,0,1,2,2,1,0,2,1,1,1,2,2,0,2,1,0,1,2,0,1,2,2,"
    "0,1",
    ",0,1,0,2,0,1,0,1,0,2,1,2,1,2,0,1,1,1,1,2,2,2,1,1,2,2,1,2,2,1,2,0,1,1,1,2,2,2,0,2,2,0,0,2,1,0,"
    "0,2",
    ",0,0,1,2,0,2,2,1,1,2,1,1,2,0,2,2,2,1,1,1,1,2,1,2,2,2,0,2,0,2,1,0,1,2,1,1,0,2,0,1,0,0,1,2,1,0,"
    "1,0",
    ",0,0,0,0,0,0,2,0,1,2,0,0,0,2,2,0,2,1,0,0,2,1,2,2,1,1,1,2,2,2,1,1,0,1,2,1,2,1,2,2,1,1,0,2,0,0,"
    "0,1",
    ",1,2,0,0,2,1,1,1,1,1,0,0,2,2,0,0,1,1,0,2,0,1,0,0,1,0,1,1,1,1,2,2,1,0,0,0,0,2,1,2,2,1,2,0,0,2,"
    "1,1",
    ",2,2,2,0,2,1,1,0,0,1,1,2,2,2,1,2,1,1,1,2,0,0,1,1,1,1,0,0,1,0,1,0,2,2,1,1,2,2,0,2,0,0,2,1,0,0,"
    "2,2",
    ",2,1,1,2,2,0,2,0,0,2,2,2,2,2,0,0,1,2,1,2,1,1,1,2,2,0,0,2,1,0,0,0,2,1,1,0,2,1,2,1,2,0,0,1,0,1,"
    "0,2",
    ",2,1,2,0,1,0,2,0,0,0,1,0,1,1,2,0,0,2,2,2,1,2,1,2,2,1,0,1,2,2,0,1,2,2,1,0,0,1,1,0,0,2,0,1,2,1,"
    "1,0",
    ",1,0,1,1,1,0,0,1,1,1,1,1,1,0,0,1,2,0,1,0,0,0,2,1,1,2,1,1,1,2,1,1,1,1,1,2,1,2,2,2,2,1,0,0,2,1,"
    "1,0",
    ",0,0,1,0,0,0,0,0,0,2,0,0,2,0,0,2,1,2,1,2,1,2,2,1,2,1,1,2,2,1,0,2,0,2,2,2,0,1,0,2,2,2,0,2,1,0,"
    "1,0",
    ",1,0,2,2,0,0,0,1,1,2,2,1,1,2,0,0,1,1,1,0,1,0,0,0,0,1,2,0,0,1,1,0,1,1,2,1,0,0,0,2,2,1,2,1,2,2,"
    "1,2",
    ",1,2,2,1,2,0,0,2,1,1,1,2,2,1,2,1,2,2,1,1,2,0,0,1,0,2,2,2,1,2,1,0,1,2,1,2,0,1,0,2,2,0,0,2,1,2,"
    "1,0",
    ",2,0,1,0,1,1,1,1,2,2,1,0,2,1,2,1,2,1,1,0,1,2,2,1,2,0,0,1,1,2,1,1,2,0,0,2,0,2,1,2,0,2,1,2,1,2,"
    "0,0",
    ",1,0,2,2,0,1,0,0,2,1,2,2,2,0,0,1,0,2,0,0,2,2,1,1,2,0,1,0,1,1,0,1,0,1,1,1,0,2,2,0,1,2,2,0,2,1,"
    "1,1",
    ",2,2,0,1,2,2,0,1,2,2,2,1,0,0,0,1,0,2,0,0,0,2,2,1,0,2,1,1,0,0,1,0,1,0,2,0,1,1,0,1,1,0,1,0,2,0,"
    "0,1",
    ",0,2,0,1,1,1,2,0,0,1,1,2,0,0,2,0,0,0,1,2,0,1,2,2,0,0,1,0,2,1,1,2,2,1,1,2,1,0,2,1,0,2,0,0,0,0,"
    "2,0",
    ",0,0,2,2,2,2,0,1,1,1,0,2,0,1,2,1,0,0,1,2,0,1,0,0,0,0,2,0,0,1,0,2,1,0,0,2,0,2,0,2,0,2,1,1,1,2,"
    "1,1",
    ",1,2,2,1,1,2,1,0,1,0,1,1,0,0,2,0,1,1,1,2,2,0,2,1,0,2,0,0,2,1,2,1,0,1,0,1,0,2,2,1,1,2,0,1,1,0,"
    "1,2",
    ",0,1,0,2,0,2,1,1,1,0,0,2,1,2,0,1,2,1,1,1,1,2,1,0,2,1,1,1,1,0,1,0,1,0,0,1,2,2,2,1,2,1,0,0,2,0,"
    "2,1",
    ",2,0,2,0,2,1,1,1,2,0,0,2,0,1,0,1,1,2,1,2,1,0,1,0,2,1,0,2,0,0,1,0,1,2,1,1,1,2,0,1,2,2,0,0,0,1,"
    "2,0",
    ",1,1,0,1,2,1,1,1,0,0,1,1,2,1,2,1,2,2,1,2,1,1,1,0,1,2,2,2,0,1,1,1,0,1,1,2,1,2,1,1,2,1,2,1,2,2,"
    "1,1",
    ",1,0,0,0,1,2,2,1,2,0,2,0,2,1,0,2,1,2,2,0,2,0,2,1,1,1,1,2,1,0,0,0,2,2,0,0,2,2,0,2,2,0,1,0,0,2,"
    "2,0",
    ",2,1,0,2,2,1,2,2,0,1,1,0,1,2,0,1,1,0,0,1,2,0,1,2,0,1,1,0,2,0,0,2,2,0,1,2,0,1,2,0,2,0,0,0,1,0,"
    "1,0",
    ",1,0,2,1,0,1,1,2,1,0,0,2,0,1,0,1,1,0,0,1,1,1,0,1,2,2,1,0,1,0,2,2,0,2,1,1,1,2,1,0,2,0,1,0,2,1,"
    "2,2",
    ",1,0,1,2,1,2,1,0,1,0,2,1,2,0,2,2,0,1,0,0,2,1,2,0,1,1,1,1,0,1,1,1,0,2,0,1,1,2,0,2,2,2,2,0,1,2,"
    "0,1",
    ",0,0,2,0,1,0,0,1,1,0,2,2,1,1,2,2,2,0,1,2,2,2,1,1,0,2,0,1,1,1,0,2,2,2,1,1,2,1,0,0,2,2,0,0,2,0,"
    "1,2",
    ",1,0,2,1,2,2,0,2,2,0,0,2,1,2,0,2,2,1,0,0,2,0,0,0,2,0,0,1,1,2,1,1,0,2,1,0,1,1,2,2,2,1,0,0,0,1,"
    "1,2",
    ",0,1,2,1,0,2,1,1,1,1,2,2,0,1,0,0,0,1,2,2,2,0,1,2,1,0,2,2,0,0,0,1,1,1,2,0,2,1,0,1,2,0,2,0,1,1,"
    "1,1",
    ",1,1,1,0,0,0,1,0,1,2,0,0,2,0,2,2,2,0,0,2,0,1,2,0,0,2,0,0,2,0,0,1,1,0,1,2,2,2,0,2,1,0,2,0,0,2,"
    "1,2",
    ",1,0,2,0,2,1,0,2,2,2,0,2,1,2,0,0,1,0,1,2,1,0,2,0,0,0,0,2,2,2,0,1,1,0,0,0,1,0,0,1,1,0,2,1,0,0,"
    "2,1",
    ",2,1,1,0,2,2,0,1,1,2,0,0,1,1,1,2,1,0,1,1,1,2,2,2,0,1,1,2,1,0,2,1,1,2,1,1,0,2,1,2,2,2,1,0,2,2,"
    "2,0",
    ",2,1,1,2,0,1,1,0,0,2,0,0,0,1,0,1,2,1,1,2,0,0,2,1,0,1,1,0,2,1,0,0,0,0,1,0,0,2,2,1,0,0,2,1,1,1,"
    "1,0",
    ",1,2,0,1,2,2,0,1,0,2,2,2,2,1,2,2,2,1,2,1,1,1,1,1,2,1,0,2,0,1,1,1,1,1,1,1,0,0,0,1,2,1,0,1,1,0,"
    "1,2",
    ",0,0,1,0,0,2,0,2,1,1,2,2,2,1,2,1,0,2,2,2,0,0,2,0,0,1,0,1,1,1,0,0,0,2,1,1,0,0,2,2,2,1,0,0,1,0,"
    "2,1",
    ",2,2,0,2,2,1,2,0,2,1,1,0,2,0,2,1,1,0,0,0,1,0,1,1,1,2,2,1,1,1,2,0,0,2,1,0,2,0,1,1,2,1,2,1,1,2,"
    "0,2",
    ",2,0,2,0,1,1,0,1,2,2,0,1,1,1,1,2,1,2,1,0,2,1,1,2,2,2,1,2,2,0,2,1,2,0,1,0,0,1,1,1,2,2,2,0,1,0,"
    "1,2",
    ",0,2,0,1,0,2,1,1,2,2,2,1,1,2,0,1,0,2,0,0,0,0,1,2,0,2,0,1,2,1,0,0,2,1,0,1,2,0,2,0,1,0,2,1,0,0,"
    "2,1",
    ",0,1,1,1,0,0,1,2,1,0,1,2,1,1,2,2,2,1,2,1,1,2,1,1,2,2,0,1,2,1,1,0,2,1,2,0,0,2,1,1,2,0,2,2,0,1,"
    "0,1",
    ",0,2,2,0,1,2,1,0,2,1,1,2,1,0,2,2,0,1,0,0,0,2,1,2,2,1,0,0,2,0,1,1,0,0,2,0,1,1,1,2,1,2,0,1,0,2,"
    "2,1",
    ",2,0,2,1,1,0,1,1,2,0,2,2,0,0,2,2,0,2,2,1,0,2,1,0,2,0,1,2,0,1,1,0,2,0,1,1,1,0,1,0,0,2,2,0,2,1,"
    "2,0",
    ",0,1,2,1,2,0,2,0,2,1,0,0,2,1,1,0,1,2,0,0,0,0,2,1,0,0,2,0,1,2,1,2,2,2,2,0,2,1,1,2,1,2,0,1,0,1,"
    "2,1",
    ",1,1,0,1,1,0,2,0,1,1,0,1,1,1,1,2,0,0,2,2,2,1,1,2,1,0,2,0,2,2,2,0,0,1,2,2,2,1,2,2,0,0,2,2,1,2,"
    "0,1",
    ",1,0,1,2,2,2,1,2,2,2,0,1,1,0,0,2,2,2,0,0,0,0,0,0,2,0,0,2,2,0,1,0,1,1,2,2,0,1,1,1,2,1,0,0,0,1,"
    "2,0",
    ",2,1,1,0,1,0,1,2,0,0,2,1,0,1,0,0,0,1,0,1,0,1,2,0,0,0,1,1,2,2,1,2,1,0,1,1,0,1,1,2,0,0,0,2,1,1,"
    "0,0",
    ",0,1,0,0,2,2,2,1,0,0,0,2,1,2,1,0,2,1,1,2,2,0,0,0,1,2,2,0,2,2,2,2,0,0,0,0,1,2,0,1,2,0,2,0,2,1,"
    "0,1",
    ",1,0,1,0,0,2,2,1,2,0,2,2,1,2,2,2,0,2,0,0,0,1,2,2,1,0,1,0,1,1,0,0,2,2,0,1,2,2,1,0,1,1,1,0,1,0,"
    "2,2",
    ",1,2,0,0,2,0,0,0,1,2,1,2,2,1,2,2,2,0,2,2,2,1,2,2,2,1,2,2,2,2,2,1,2,1,2,2,0,0,2,2,1,2,1,1,0,2,"
    "0,2",
    ",2,1,1,0,0,1,1,2,1,2,2,1,1,0,0,1,2,1,1,1,1,2,0,0,1,1,1,0,1,1,1,2,1,0,0,0,2,0,1,1,0,2,2,1,1,0,"
    "2,1",
    ",0,0,1,2,1,0,1,0,2,0,0,2,2,0,2,2,0,2,0,1,0,1,2,0,0,0,1,2,2,1,1,1,2,1,1,2,0,2,0,1,2,0,1,1,1,0,"
    "1,1",
    ",1,2,1,2,2,1,2,0,1,2,2,2,1,1,2,2,0,2,0,2,0,2,2,1,0,1,2,0,1,2,2,0,1,1,0,0,0,2,2,1,1,2,2,2,1,1,"
    "1,2",
    ",1,2,2,1,0,1,0,0,0,1,2,0,0,0,2,0,2,1,2,1,1,2,0,1,0,2,0,0,2,2,2,2,0,2,2,0,2,1,1,0,0,0,2,1,0,0,"
    "1,0",
    ",1,1,1,0,0,1,0,0,2,1,0,2,1,0,1,0,0,0,1,1,2,2,2,1,2,1,0,1,2,0,0,2,1,2,2,2,0,1,1,1,2,0,2,2,1,1,"
    "2,1",
    ",2,0,1,2,1,1,0,1,1,1,0,2,0,2,2,2,0,2,1,1,1,2,0,1,2,1,0,2,0,0,0,1,1,1,0,1,1,1,0,2,1,1,1,2,2,2,"
    "1,1",
    ",0,1,1,0,1,1,2,1,1,2,1,0,0,1,2,0,0,0,1,0,2,1,1,1,2,0,2,2,1,0,2,1,2,2,0,2,2,2,2,2,0,1,0,1,2,0,"
    "2,2",
    ",0,1,1,1,1,1,0,0,2,0,2,0,0,1,2,1,2,2,1,2,1,1,2,0,0,1,0,1,2,2,0,1,0,1,1,0,0,2,0,2,1,2,1,1,0,0,"
    "1,1",
    ",1,2,1,0,2,1,1,1,1,0,2,1,2,0,2,2,2,1,2,2,2,1,0,1,2,0,1,0,1,2,2,0,2,0,1,1,2,1,1,2,0,1,2,1,0,0,"
    "1,2",
    ",1,2,1,2,1,0,2,2,1,2,0,2,2,0,1,1,0,2,0,2,1,1,2,2,1,2,1,2,2,0,1,2,2,1,1,2,1,0,0,0,0,2,1,2,2,1,"
    "1,0",
    ",0,2,0,0,2,1,1,0,1,1,0,0,1,2,1,0,0,1,0,2,0,2,1,1,0,2,1,0,0,1,1,0,0,2,1,0,0,2,2,1,0,0,2,2,0,0,"
    "1,2",
    ",0,2,2,0,0,2,1,2,2,0,2,1,2,2,0,2,0,2,2,2,2,1,2,2,1,2,1,0,0,2,0,2,2,2,2,1,0,2,1,1,1,1,0,1,1,0,"
    "2,0",
    ",0,0,0,1,1,0,2,0,0,1,0,2,2,1,1,1,0,2,2,0,1,1,0,2,0,2,1,2,1,1,0,0,0,2,0,2,1,2,0,1,2,0,1,2,1,0,"
    "0,2",
    ",1,1,2,1,2,1,2,1,2,2,0,0,2,0,0,2,1,0,2,2,1,2,1,2,1,0,2,2,1,1,0,0,1,0,2,1,2,1,1,1,2,2,0,0,0,2,"
    "2,1",
    ",0,0,1,2,1,1,0,0,2,2,1,0,1,0,2,0,0,2,2,1,1,2,0,0,0,1,1,2,1,0,0,2,1,0,1,2,0,0,2,0,2,1,2,0,2,2,"
    "2,2",
    ",2,1,1,0,2,0,1,2,2,2,1,1,0,1,1,2,0,1,0,2,1,0,0,1,0,2,0,0,1,0,0,1,2,1,1,2,0,0,2,0,0,1,1,0,1,2,"
    "2,0",
    ",1,2,2,1,2,0,0,2,2,2,1,1,0,0,2,2,0,2,0,0,1,1,1,0,2,2,2,0,0,0,1,2,1,2,0,1,2,2,2,2,2,0,1,2,2,1,"
    "2,0",
    ",1,1,0,1,0,0,2,1,2,2,1,0,0,2,1,1,1,1,1,0,1,2,2,0,2,0,0,1,2,0,2,0,0,1,1,1,0,0,2,2,2,0,2,2,0,1,"
    "1,2",
    ",0,1,2,2,0,2,0,2,1,1,0,1,0,0,1,0,0,0,2,0,0,0,0,2,1,1,0,0,0,0,2,2,2,2,1,2,0,0,0,1,0,0,2,2,0,0,"
    "0,2",
    ",2,2,2,1,2,1,0,1,0,1,1,0,1,1,2,0,2,1,2,1,2,0,2,0,2,2,2,0,2,2,2,0,0,0,2,1,1,1,2,1,0,1,1,0,0,2,"
    "2,0",
    ",2,0,2,1,0,0,0,1,0,1,1,1,0,1,0,2,2,0,2,1,0,1,1,2,0,0,0,0,2,2,0,2,2,2,2,0,1,0,1,1,0,1,1,1,2,1,"
    "1,0",
    ",0,0,1,1,0,0,2,2,1,0,1,1,2,1,1,1,2,2,1,0,0,2,1,1,1,0,2,1,1,2,1,0,0,0,1,1,0,2,1,1,0,2,0,2,0,1,"
    "2,1",
    ",2,1,2,2,1,1,1,1,2,1,0,2,1,1,0,1,2,2,0,0,0,1,2,0,1,0,1,2,2,0,0,1,2,2,2,2,2,0,0,1,2,0,0,0,0,0,"
    "1,2",
    ",1,1,0,1,0,1,0,1,2,2,2,1,2,0,1,2,2,1,1,0,2,0,1,2,0,2,2,2,2,2,0,2,1,2,0,0,1,2,2,2,0,1,2,2,0,1,"
    "1,2",
    ",0,0,1,0,2,2,1,0,0,2,1,2,0,2,2,2,2,2,1,0,1,0,0,0,2,1,0,2,2,0,1,2,1,2,1,1,2,1,0,2,1,2,2,2,0,0,"
    "1,0",
    ",2,0,2,0,1,0,2,0,0,2,0,1,1,1,0,0,1,0,0,1,0,0,1,2,2,1,0,2,1,0,0,0,2,0,0,2,2,1,2,2,2,0,1,0,0,1,"
    "0,0",
    ",1,2,0,2,0,0,0,2,2,0,2,1,1,2,2,1,2,0,2,2,0,0,0,1,0,2,2,0,1,1,0,1,1,0,2,1,1,2,1,0,0,0,1,1,1,1,"
    "2,1",
    ",2,2,2,2,1,2,1,2,0,1,1,0,0,1,2,2,2,2,0,1,1,2,0,0,2,0,1,1,1,1,2,0,1,1,0,1,0,0,0,1,1,0,1,0,2,1,"
    "1,0",
    ",2,2,2,1,2,0,0,2,2,1,0,1,2,0,2,0,0,2,1,2,0,2,0,1,1,2,0,2,1,0,2,1,2,2,0,1,2,2,0,0,1,0,1,2,2,1,"
    "0,0",
    ",0,2,1,1,1,0,2,0,2,2,0,1,1,0,2,2,2,0,2,1,1,0,1,1,0,2,1,2,0,0,1,2,2,1,2,1,0,2,1,0,0,0,1,2,2,0,"
    "0,1",
    ",2,1,1,2,2,1,2,2,1,0,0,1,2,0,0,1,1,1,0,1,0,1,0,2,2,0,1,2,0,0,2,2,2,2,2,1,1,1,1,0,0,0,0,2,2,0,"
    "1,0",
    ",2,1,2,2,2,1,2,2,0,0,2,0,0,0,0,1,2,2,1,0,2,2,1,2,2,2,1,0,2,0,2,0,2,0,0,0,2,2,2,2,1,1,0,1,1,0,"
    "1,0",
    ",1,0,0,0,2,1,0,2,2,1,2,0,1,1,2,2,1,2,2,0,2,2,1,1,1,1,1,0,1,1,2,2,1,1,1,2,1,1,0,1,1,2,2,0,0,0,"
    "0,1",
    ",1,1,0,1,0,2,2,2,0,0,1,1,0,1,0,2,0,0,2,1,1,1,1,0,1,1,0,2,0,1,2,0,1,2,2,2,2,2,0,0,2,2,0,0,2,0,"
    "1,0",
    ",2,1,0,2,0,1,0,1,2,0,0,0,0,0,2,1,0,1,1,1,2,0,2,0,1,1,0,1,1,1,2,2,0,1,2,1,0,0,2,1,0,1,1,0,1,0,"
    "2,0",
    ",1,0,0,0,0,0,1,0,2,2,2,0,2,1,0,2,1,2,1,2,1,0,0,2,2,1,1,1,1,2,0,2,1,1,2,1,0,0,1,1,0,0,2,2,2,0,"
    "0,1",
    ",0,2,0,0,2,1,1,1,1,0,2,2,2,1,1,0,2,1,2,1,2,2,1,1,2,0,0,0,1,2,0,0,0,1,0,1,0,2,2,1,2,0,2,0,1,0,"
    "2,2",
    ",2,0,2,2,2,1,0,0,1,0,0,0,0,0,0,2,1,1,2,1,2,0,1,0,2,0,0,1,2,2,0,2,0,0,0,0,2,1,1,1,2,1,2,0,1,2,"
    "1,2",
    ",0,0,1,1,2,0,1,2,2,2,0,1,0,2,0,0,2,1,1,1,1,2,2,1,2,1,1,0,0,2,1,1,0,0,1,0,1,0,1,1,2,1,1,2,1,2,"
    "2,0",
    ",1,1,1,0,2,2,0,0,0,2,2,1,2,0,1,2,1,2,2,0,1,2,0,1,0,2,0,0,2,1,1,0,1,0,0,0,1,2,0,2,0,1,0,2,0,2,"
    "0,0",
    ",2,2,2,2,2,2,2,0,1,2,2,1,2,1,2,1,1,2,0,2,2,1,1,0,1,1,1,0,0,2,2,0,1,0,0,1,2,2,0,0,0,2,1,0,1,1,"
    "1,1",
    ",1,2,0,2,2,0,1,1,0,0,2,0,1,2,0,2,2,0,0,0,0,1,1,1,1,1,0,0,0,2,2,2,2,2,0,0,0,0,0,1,1,0,2,1,0,1,"
    "0,2",
    ",0,0,2,0,0,1,0,1,0,2,0,0,2,1,2,1,2,1,2,2,1,2,0,2,2,1,1,1,0,0,1,2,1,1,1,2,1,0,0,2,2,1,1,0,0,0,"
    "1,1",
    ",2,1,0,1,2,2,2,0,0,1,1,1,1,2,0,1,1,2,2,1,1,2,1,0,0,1,2,0,1,2,0,2,2,1,0,1,1,2,1,1,0,0,1,2,1,1,"
    "2,0",
    ",1,2,0,1,2,1,1,1,0,1,2,1,1,1,1,0,1,1,1,0,1,0,2,2,2,2,2,1,0,1,1,1,2,2,1,0,1,0,1,1,1,1,0,1,0,2,"
    "2,1",
    ",0,0,0,2,1,0,0,2,2,1,0,2,0,1,0,0,1,1,2,0,0,2,0,0,0,2,1,1,0,2,1,2,1,2,1,2,2,2,1,2,1,1,1,2,0,0,"
    "0,2",
    ",0,2,2,0,2,1,2,0,2,0,2,2,1,2,0,0,1,1,0,1,0,0,0,1,1,0,1,0,1,1,1,2,1,1,0,2,1,2,1,1,0,2,2,2,0,2,"
    "0,2",
    ",1,0,0,1,1,2,0,2,0,2,1,2,2,2,1,2,2,2,0,2,2,1,2,0,2,2,0,1,2,1,0,0,2,1,1,0,2,2,2,2,2,2,1,1,0,2,"
    "1,1",
    ",1,2,1,2,2,1,2,2,1,2,2,2,0,0,2,2,1,0,2,1,2,2,2,1,2,1,0,1,2,0,1,2,2,1,0,0,1,0,1,2,1,2,1,2,2,2,"
    "1,0",
    ",0,0,2,2,1,0,1,0,2,1,2,2,2,0,2,1,0,1,2,1,0,2,2,0,2,1,0,2,0,0,0,1,1,1,2,0,2,0,2,1,2,2,0,0,1,0,"
    "0,2",
    ",2,0,2,1,0,0,2,2,0,1,0,2,0,0,2,0,0,1,0,2,1,0,2,2,1,2,1,1,2,2,1,2,1,2,0,2,1,2,1,1,1,1,2,2,0,2,"
    "2,0",
    ",0,0,1,2,2,2,1,2,2,2,0,2,2,2,1,2,1,2,2,0,1,0,1,0,1,2,1,0,2,0,2,2,1,0,2,0,2,2,2,1,2,1,1,1,0,0,"
    "0,2",
    ",0,1,1,2,0,1,1,0,0,0,0,0,0,0,1,2,1,0,1,1,2,1,2,2,1,2,0,1,2,1,2,1,0,1,1,0,1,1,0,0,2,2,2,1,0,2,"
    "1,2",
    ",2,2,2,0,2,2,0,2,1,1,2,1,1,0,1,1,2,2,0,1,2,1,0,0,0,1,0,1,0,1,2,2,0,1,1,0,2,1,0,1,0,1,0,2,2,0,"
    "1,2",
    ",0,1,0,2,2,2,2,0,2,1,0,0,0,1,1,1,0,1,2,1,1,0,2,0,0,2,2,0,0,2,0,0,1,2,1,1,2,1,1,1,2,1,0,1,1,2,"
    "2,0",
    ",0,1,2,2,2,1,0,0,1,0,1,1,1,1,1,0,1,1,2,0,1,0,1,2,1,2,1,2,0,1,2,0,0,1,2,0,2,1,0,2,1,2,1,1,1,1,"
    "0,1",
    ",0,1,2,0,1,1,2,2,0,2,2,1,1,2,1,0,1,1,1,1,2,2,0,1,1,2,2,2,2,0,2,0,0,0,2,0,1,1,2,0,0,0,0,1,0,2,"
    "1,1",
    ",2,1,0,0,2,0,0,2,0,1,1,1,1,2,1,2,0,0,1,2,1,2,2,2,2,2,1,2,2,0,0,2,2,0,2,0,0,1,0,0,1,0,2,0,2,1,"
    "1,2",
    ",0,1,1,1,1,2,1,2,0,2,2,0,2,1,1,2,1,2,0,2,1,0,1,0,0,2,2,0,1,2,1,2,1,1,2,0,1,2,0,1,1,1,0,0,1,1,"
    "1,2",
    ",2,0,2,1,0,1,0,2,2,1,0,2,1,2,1,0,0,1,0,2,0,1,0,0,1,2,0,0,0,2,1,2,0,0,1,2,1,1,1,1,1,2,2,0,1,0,"
    "0,2",
    ",1,2,1,0,2,2,0,2,2,0,0,2,2,2,1,0,2,1,2,1,2,2,0,1,0,2,2,0,2,1,1,2,2,1,2,1,0,0,2,0,0,0,1,2,1,1,"
    "1,1",
    ",0,1,1,0,2,1,1,1,2,2,1,0,2,2,2,0,0,0,0,0,2,2,0,0,0,1,2,2,1,2,2,0,0,1,1,1,1,2,2,0,2,2,2,1,1,1,"
    "1,1",
    ",0,0,0,2,0,2,2,2,0,1,1,2,2,2,0,1,2,0,1,2,2,0,0,2,1,0,0,1,2,0,1,0,1,2,1,0,2,0,1,1,0,2,2,1,1,1,"
    "2,0",
    ",1,1,0,0,1,1,0,0,0,1,2,0,1,2,0,0,2,0,0,1,2,0,1,0,2,0,2,1,0,2,1,0,2,1,2,1,1,0,0,1,2,0,1,0,1,2,"
    "2,2",
    ",2,1,0,2,0,0,0,1,0,1,2,0,1,0,1,2,2,2,2,2,0,0,0,0,1,0,1,1,0,1,0,2,1,0,0,0,2,0,0,2,2,0,2,2,1,1,"
    "0,0",
    ",1,1,0,1,0,2,2,1,1,1,0,2,2,0,1,0,2,1,2,0,1,1,0,2,1,2,2,2,1,2,1,0,0,2,1,2,2,2,2,1,1,2,0,2,2,2,"
    "0,0",
    ",1,2,1,1,0,1,1,0,0,1,1,0,1,0,2,0,1,0,2,0,0,0,1,2,1,0,2,0,0,1,1,0,2,1,2,1,0,1,0,0,1,1,2,0,2,1,"
    "2,2",
    ",2,1,1,1,1,0,2,0,2,1,0,1,0,1,1,1,1,1,2,0,2,2,0,0,0,0,2,1,2,0,1,0,2,2,0,0,2,1,0,1,1,1,1,1,2,1,"
    "1,0",
    ",0,1,2,0,2,1,2,0,0,2,2,1,0,1,0,1,2,1,1,1,0,1,2,0,0,2,2,2,0,0,0,1,2,2,2,2,0,1,2,0,2,2,2,0,2,2,"
    "2,1",
    ",0,1,1,0,0,0,2,1,0,2,2,1,0,2,1,1,2,2,1,2,0,2,1,0,0,1,1,2,2,1,1,1,0,0,1,0,1,1,2,1,1,0,0,0,0,1,"
    "1,0",
    ",1,0,0,1,1,1,2,1,1,2,1,1,0,1,2,0,0,0,0,0,0,1,0,1,2,2,2,0,2,0,2,2,2,2,1,0,0,1,0,2,2,2,0,2,2,0,"
    "0,0",
    ",0,1,2,1,1,0,0,0,2,1,1,1,1,0,2,1,2,1,2,2,0,1,0,2,1,2,0,2,2,0,2,0,2,0,1,2,2,1,0,2,0,0,1,1,1,2,"
    "2,1",
    ",1,1,1,1,0,1,2,0,2,2,2,2,1,0,0,2,2,2,1,1,1,2,2,1,0,2,2,2,2,1,2,0,1,2,1,1,2,1,2,1,2,2,1,0,0,1,"
    "2,1",
    ",0,2,1,2,2,1,0,1,2,1,0,2,1,1,2,1,0,1,2,1,2,2,2,2,0,0,2,1,1,2,0,1,1,2,0,1,2,0,2,1,2,1,1,0,2,1,"
    "2,1",
    ",0,0,0,0,1,0,0,2,2,2,2,2,0,2,2,2,2,1,1,2,1,1,0,0,2,2,1,0,2,0,2,2,0,0,0,1,2,0,1,1,1,0,1,0,1,2,"
    "1,1",
    ",1,1,2,1,0,0,1,0,1,2,1,2,1,0,1,1,2,1,2,1,1,1,0,1,2,2,1,1,2,1,2,2,1,0,0,1,0,0,2,1,1,2,2,2,1,2,"
    "2,1",
    ",1,0,2,1,0,0,0,2,1,0,0,0,0,1,1,1,2,0,0,2,0,1,2,0,0,1,0,1,2,2,0,1,2,2,2,1,1,1,1,0,1,1,0,0,2,1,"
    "2,1",
    ",2,2,2,2,0,1,0,2,2,0,0,1,0,2,2,0,0,2,2,1,2,2,2,1,0,1,0,2,0,2,2,2,1,2,1,0,2,0,2,2,1,2,2,1,0,0,"
    "2,1",
    ",0,0,2,0,0,1,1,0,2,2,0,1,0,1,2,1,2,2,2,2,1,2,1,2,2,2,2,0,0,1,1,1,2,1,2,2,0,2,2,1,0,0,2,0,1,0,"
    "1,0",
    ",0,0,0,0,0,1,0,1,2,0,1,2,1,2,0,1,0,2,0,1,0,2,0,2,0,2,1,0,1,0,0,1,0,0,2,1,0,0,0,0,0,2,2,2,2,2,"
    "1,1",
    ",2,2,1,1,0,0,1,2,0,1,1,0,2,1,1,2,2,1,2,1,0,1,0,1,1,1,2,1,1,0,1,0,0,1,2,2,2,2,2,1,1,2,2,1,2,2,"
    "0,2",
    ",1,2,1,0,1,2,0,1,2,0,2,1,1,0,0,1,0,1,2,0,0,1,1,2,2,0,0,1,2,0,2,0,2,2,1,0,2,2,2,0,1,0,0,1,2,1,"
    "0,0",
    ",1,2,2,2,0,2,1,2,0,1,1,2,1,0,2,2,2,0,2,2,1,0,1,0,1,0,1,1,2,0,2,2,1,0,2,2,0,1,2,1,1,0,2,0,0,0,"
    "1,2",
    ",2,2,2,2,1,0,1,2,0,2,2,2,0,1,1,0,2,0,1,0,0,1,0,1,1,0,1,2,1,0,0,1,0,0,1,0,1,1,2,1,1,0,0,2,0,2,"
    "2,0",
    ",2,2,2,0,0,0,0,1,2,1,1,1,2,2,1,1,2,2,2,0,1,1,2,0,1,1,0,1,0,0,2,0,0,0,1,0,0,1,1,2,2,1,0,2,0,2,"
    "2,1",
    ",0,1,0,0,0,0,0,1,0,2,0,1,2,2,1,0,1,1,1,2,2,2,0,1,1,2,1,0,2,1,1,1,2,1,0,1,0,1,2,2,0,1,0,1,2,1,"
    "2,2",
    ",0,0,0,0,0,1,2,2,1,0,0,2,2,0,0,0,1,1,0,1,1,1,1,2,1,1,2,2,1,0,1,1,1,0,2,1,0,0,0,1,0,2,2,2,0,2,"
    "2,2",
    ",0,0,1,0,2,0,2,1,1,1,1,2,1,2,0,0,2,2,0,0,2,1,1,0,1,2,0,2,0,1,1,2,1,0,2,1,1,2,2,1,2,1,1,2,1,0,"
    "2,1",
    ",0,2,1,2,2,0,0,0,1,2,1,2,1,2,0,1,2,0,2,0,2,1,2,0,2,2,1,2,1,1,2,1,1,1,2,0,2,2,1,0,1,1,2,0,2,1,"
    "0,2",
    ",2,0,2,1,0,2,2,0,2,0,0,1,1,1,1,0,0,0,0,0,1,1,1,1,1,0,2,1,1,2,0,0,0,2,2,1,2,0,2,0,0,1,1,1,0,2,"
    "2,0",
    ",0,0,2,1,0,1,0,1,0,0,0,2,2,2,1,0,0,2,2,2,0,1,1,1,1,1,2,0,2,0,1,2,1,2,1,2,0,0,1,0,0,2,0,0,0,1,"
    "0,1",
    ",1,2,0,1,1,2,2,2,0,1,1,0,0,2,0,2,2,1,0,1,1,1,1,0,1,1,0,0,1,1,1,2,2,1,2,2,1,1,0,1,2,0,1,2,0,0,"
    "0,2",
    ",1,1,0,2,0,1,0,2,1,2,2,2,2,0,0,1,0,0,2,0,1,0,1,1,1,2,2,2,2,2,2,1,2,1,2,1,1,2,0,0,2,0,2,1,1,0,"
    "1,1",
    ",2,1,1,2,2,0,2,0,1,1,0,2,1,0,1,0,1,0,1,0,1,2,1,1,1,2,0,0,2,2,2,2,1,0,1,0,2,1,1,0,1,0,1,0,2,1,"
    "0,2",
    ",1,2,1,2,2,0,2,2,0,1,1,2,1,1,1,1,1,1,0,0,1,1,1,0,0,0,2,2,1,1,0,0,1,0,2,0,2,1,0,1,0,2,0,2,1,0,"
    "0,1",
    ",1,0,2,1,2,1,0,2,2,0,2,2,1,1,1,1,0,0,0,0,1,1,0,2,2,2,1,0,0,2,0,2,2,2,1,2,0,2,0,0,1,0,0,0,1,0,"
    "0,2",
    ",0,2,0,2,0,2,0,1,1,1,1,2,2,0,1,2,1,0,0,1,0,0,2,2,1,0,2,0,2,0,0,2,1,2,0,1,1,2,2,2,1,1,1,2,0,1,"
    "0,2",
    ",0,0,0,1,0,2,1,0,1,1,0,1,0,0,0,2,1,2,2,0,1,0,2,0,1,0,1,2,1,0,2,0,2,0,2,0,2,1,1,1,2,2,0,1,2,2,"
    "0,1",
    ",1,1,2,0,2,1,1,1,0,1,2,0,2,0,0,1,1,1,0,2,0,0,1,1,0,1,1,1,2,2,1,0,1,1,1,2,0,1,2,1,0,1,2,1,0,1,"
    "1,2",
    ",0,0,1,2,2,2,0,2,1,1,1,0,0,1,2,0,2,1,2,2,2,1,1,2,0,0,1,1,1,0,2,0,2,2,0,2,1,1,1,1,1,2,2,1,2,0,"
    "2,1",
    ",1,0,1,1,2,1,0,1,0,2,0,1,2,1,2,1,0,2,1,2,1,0,1,1,1,1,0,1,2,2,2,0,0,2,1,1,1,1,2,2,0,1,1,0,2,2,"
    "1,1",
    ",0,2,1,1,0,2,0,1,0,1,1,1,2,1,0,0,1,0,0,2,0,2,1,2,1,1,0,0,2,2,1,1,0,2,2,0,0,0,1,1,1,1,1,1,2,0,"
    "2,2",
    ",2,2,0,0,0,1,0,2,1,2,2,0,2,1,1,1,0,1,0,0,1,0,0,2,0,0,1,1,1,0,1,1,2,1,2,2,2,1,1,2,1,0,2,2,0,0,"
    "1,1",
    ",1,1,0,2,2,0,1,1,1,2,1,0,0,0,2,1,1,2,2,0,1,1,0,0,0,1,2,1,0,2,2,0,1,1,1,0,0,0,0,1,2,2,1,2,1,0,"
    "2,1",
    ",0,0,0,2,0,0,1,1,1,0,1,2,2,2,0,1,0,0,2,0,0,1,1,0,0,1,1,2,1,2,2,0,2,1,0,0,2,1,0,2,1,1,1,1,2,1,"
    "1,2",
    ",2,1,2,1,0,1,0,1,2,2,1,0,2,1,0,1,2,2,2,1,1,2,1,0,1,2,0,2,2,2,0,0,2,0,2,2,2,0,0,2,2,1,0,2,2,2,"
    "1,1",
    ",0,0,1,1,1,2,2,1,1,2,2,1,1,1,1,1,0,2,2,0,0,1,2,0,0,1,0,2,2,1,2,2,1,2,2,1,2,2,0,0,1,0,2,1,2,2,"
    "1,1",
    ",1,2,2,0,0,1,2,2,2,2,1,2,1,2,1,1,1,0,2,2,2,0,1,0,0,0,2,1,1,1,2,1,2,1,1,0,0,0,2,1,2,2,2,1,2,2,"
    "1,0",
    ",1,0,0,2,0,0,1,1,1,1,1,0,1,2,0,0,2,0,1,1,0,1,2,2,0,2,2,2,2,0,1,0,0,1,0,2,1,1,1,1,1,2,0,1,0,1,"
    "2,1",
    ",0,1,2,1,2,1,1,0,1,0,0,1,2,0,2,2,0,1,0,0,0,1,0,0,2,2,1,0,0,0,0,1,1,2,2,2,0,2,0,0,1,1,1,2,1,1,"
    "1,0",
    ",1,2,2,2,2,1,1,2,1,0,2,2,0,2,1,0,2,0,1,1,0,0,0,1,2,1,2,0,1,1,1,0,1,2,0,1,0,2,0,1,1,1,0,1,1,1,"
    "2,1",
    ",2,1,0,1,1,1,2,2,2,2,1,2,0,2,2,0,0,0,2,1,1,0,1,1,1,1,2,0,2,0,0,0,0,2,1,0,0,1,1,2,1,2,2,0,1,0,"
    "2,2",
    ",1,1,2,2,0,0,2,1,2,2,0,0,1,1,1,2,1,2,1,2,1,1,1,0,2,2,1,2,0,2,2,2,2,2,0,0,1,1,1,2,0,0,2,1,1,1,"
    "1,1",
    ",1,1,0,1,1,2,2,0,0,0,0,1,0,0,2,0,1,2,2,1,0,1,2,2,1,1,1,0,1,1,2,0,0,0,1,2,2,2,0,2,0,2,2,2,1,0,"
    "2,1",
    ",0,2,1,1,2,2,2,2,2,1,1,2,1,1,0,0,2,0,2,2,1,2,2,0,1,2,0,2,2,1,2,0,1,0,2,1,2,2,2,2,2,2,0,1,1,1,"
    "2,2",
    ",2,1,2,2,2,0,1,2,0,2,2,0,0,1,1,2,2,1,1,1,0,2,1,0,1,1,0,1,0,2,0,0,0,0,0,2,0,0,0,2,2,1,2,1,1,2,"
    "2,1",
    ",1,0,0,1,1,2,1,0,0,2,2,0,0,0,1,0,2,1,2,0,2,2,0,2,2,1,1,1,1,2,2,2,2,1,1,0,1,1,0,0,1,1,1,0,0,1,"
    "0,2",
    ",0,1,0,1,1,0,1,1,1,2,1,1,2,1,0,1,1,0,0,1,0,1,2,2,1,2,2,2,0,0,1,1,2,2,1,2,0,0,0,2,0,2,0,2,1,1,"
    "0,2",
    ",2,1,2,1,2,0,2,2,2,1,0,1,2,2,0,0,0,2,1,1,1,2,1,0,2,2,0,2,2,1,0,2,1,0,2,1,2,1,2,0,0,2,2,1,0,1,"
    "0,2",
    ",0,2,1,0,2,1,2,0,2,0,1,1,2,0,2,2,2,2,0,0,1,0,2,1,0,1,2,1,0,1,0,0,2,2,0,1,2,1,1,2,1,0,0,1,0,2,"
    "1,2",
    ",1,1,0,2,2,0,2,2,0,1,1,1,1,0,2,0,2,0,2,0,1,1,0,0,2,1,0,0,1,1,2,1,2,0,1,2,0,2,1,0,1,1,2,0,2,2,"
    "0,0",
    ",1,2,0,2,0,1,0,2,0,2,2,2,1,2,2,2,1,0,0,0,0,0,1,1,1,0,2,0,2,1,2,0,1,0,0,2,2,1,2,0,0,1,2,1,1,2,"
    "1,0",
    ",2,1,2,0,1,0,1,2,2,0,2,2,1,2,1,0,0,2,1,2,0,0,0,1,1,2,1,1,1,2,2,1,1,2,2,1,0,0,1,1,0,1,1,0,1,1,"
    "0,1",
    ",1,0,1,0,0,1,0,0,1,1,1,1,0,1,0,0,1,0,1,0,0,0,1,1,1,1,0,0,1,0,0,1,1,0,0,0,0,1,1,1,0,1,1,1,1,0,"
    "1,1",
    ",1,0,0,0,1,1,1,1,1,1,0,0,0,1,0,1,0,0,0,1,1,1,0,0,1,1,0,1,0,0,0,1,0,0,1,0,1,1,0,0,1,0,1,0,0,0,"
    "1,1",
    ",0,1,0,1,0,0,1,1,1,0,0,0,1,1,1,1,1,0,1,1,1,1,0,0,0,1,1,1,1,0,0,1,1,0,1,1,0,1,1,0,0,0,0,0,1,1,"
    "1,1",
    ",1,1,0,1,0,1,1,0,1,1,1,1,1],\"violation_rule\":null,\"details\":\"recovered state matches a "
    "comp",
    "lete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9649,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9649,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9649,\"fault_model\":\"torn_program\",\"choice_"
    "seq",
    "uence\":[6,1,1,1,0,2,2,0,1,1,1,0,1],\"violation_rule\":null,\"details\":\"recovered state "
    "matche",
    "s a complete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9650,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9650,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9650,\"fault_model\":\"torn_program\",\"choice_"
    "seq",
    "uence\":[23,0,0,0,2,2,0,2,1],\"violation_rule\":null,\"details\":\"recovered state matches a "
    "com",
    "plete update state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9651,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9651,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9651,\"fault_model\":\"torn_program\",\"choice_"
    "seq",
    "uence\":[3],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "stat",
    "e\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9652,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9652,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9653,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9653,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9654,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9654,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9654,\"fault_model\":\"torn_program\",\"choice_"
    "seq",
    "uence\":[3],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "stat",
    "e\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9655,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9655,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9656,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9656,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9657,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9657,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[1],\"violation_rule\":null,\"details\":\"recovered state matches a complete update "
    "state\"",
    "}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9657,\"fault_model\":\"torn_program\",\"choice_"
    "seq",
    "uence\":[0,0,0],\"violation_rule\":null,\"details\":\"recovered state matches a complete "
    "update ",
    "state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9723,\"fault_model\":\"weak_sector\",\"choice_"
    "sequ",
    "ence\":[1,2,1,1,1,1,0,1,0,1,1,0,2,1,2,1,1,0,0,0,1,2,0,0,0,2,0,2,0,2,2,1,0,2,2,2,0,1,0,1,2,2,1,"
    "1,",
    "0,1,0,0,0,1,0,2,2,1,0,0,2,2,0,0,0,2,0,2,1,1,0,1,1,1,0,1,1,1,2,1,2,1,1,2,1,1,1,2,0,2,0,1,0,0,2,"
    "1,",
    "0,0,0,1,0,1,0,1,1,2,0,0,1,1,1,0,2,2,0,0,0,2,1,1,2,1,2,2,2,0,2,1,0,1,2,0,1,2,1,1,1,1,2,0,1,1,2,"
    "0,",
    "2,0,1,0,2,0,1,1,0,2,0,2,0,2,2,2,1,2,0,2,0,2,1,0,1,1,0,2,2,2,1,0,1,2,1,2,2,1,2,2,1,0,1,0,0,2,2,"
    "1,",
    "1,0,0,1,0,1,2,2,0,0,2,1,2,2,0,1,2,0,1,0,2,1,2,2,0,2,0,0,0,0,0,0,2,2,2,0,0,0,1,1,2,0,2,0,1,0,2,"
    "2,",
    "2,1,0,1,1,2,0,2,1,2,0,0,1,1,2,0,0,2,2,2,2,1,1,1,2,2,0,2,2,0,0,2,1,1,2,1,2,2,0,1,1,2,0,1,2,0,0,"
    "0,",
    "1,2,2,1,1,1,2,2,1,2,1,2,1,0,2,2,1,0,1,2,1,2,0,0,0,0,0,0,0,0,1,2,1,2,0,2,2,2,1,1,2,2,0,0,1,0,1,"
    "1,",
    "2,2,1,2,1,0,2,2,0,1,0,0,1,1,0,1,2,0,0,2,1,2,1,0,2,0,0,2,1,2,2,2,0,0,0,2,2,0,2,1,0,0,1,2,1,2,2,"
    "1,",
    "0,2,0,1,0,1,1,0,2,1,0,0,0,0,1,1,1,1,0,0,2,0,2,0,2,2,1,1,2,2,0,1,0,2,1,1,2,0,1,0,0,0,1,0,0,0,1,"
    "0,",
    "1,2,1,0,2,1,2,1,1,0,0,1,2,0,0,0,0,0,1,2,1,1,2,1,2,1,2,1,2,0,1,1,1,2,0,1,1,1,2,1,2,0,0,0,2,0,2,"
    "0,",
    "2,1,2,1,0,1,2,2,0,1,0,2,2,0,2,2,0,0,1,0,1,1,1,0,1,1,0,1,0,0,0,1,0,1,0,0,1,0,1,0,0,1,0,0,0,0,0,"
    "1,",
    "0,0,0,1,1,0,1,1,1,0,1,1,1,1,0,1,0,0,1,1,0,1,1,1,1,0,0,1,0,0,1,1,0,0,1,1,0,1,1,0,0,0,0,0,1,0,1,"
    "1,",
    "0,1,0,0,0,1,1,0,1,0,1,1,1,1,0,0,0,1,1,1,0,1,1,0,0,0,0,1,0,0,1,1,1,1,0,0,0,0,1,0,0,1,0,0,1],"
    "\"vio",
    "lation_rule\":\"confirmed_write_missing\",\"details\":\"committed update differs from the "
    "expect",
    "ed state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_result\",\"library\":\"esp_idf_nvs\","
    "\"work",
    "load_seed\":539365400,\"cut_operation_index\":9639,\"fault_model\":\"clean_cut\",\"choice_"
    "sequen",
    "ce\":[0,0],\"violation_rule\":null,\"details\":\"nested recovery cut interrupted first mount; "
    "re",
    "try restored atomic state\"}\n",
    NULL,
};

/* The 50 records of the retry campaign with the preload. No record violates a rule. */

static const char *const retry_preload_campaign_records[] = {
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9639,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9639,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9640,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9640,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9641,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9641,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9642,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9642,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9642,\"fault_model\":\"torn_program\","
    "\"choi",
    "ce_sequence\":[9,1,0,1,1,0],\"violation_rule\":null,\"details\":\"retried update committed; "
    "stat",
    "e matches the new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9643,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9643,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9643,\"fault_model\":\"torn_program\","
    "\"choi",
    "ce_sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state "
    "matches ",
    "the new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9644,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9644,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9644,\"fault_model\":\"torn_program\","
    "\"choi",
    "ce_sequence\":[18],\"violation_rule\":null,\"details\":\"retried update committed; state "
    "matches",
    " the new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9645,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9645,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9645,\"fault_model\":\"torn_program\","
    "\"choi",
    "ce_sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state "
    "matches ",
    "the new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9646,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9646,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9646,\"fault_model\":\"torn_program\","
    "\"choi",
    "ce_sequence\":[2],\"violation_rule\":null,\"details\":\"retried update committed; state "
    "matches ",
    "the new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9647,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9647,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9647,\"fault_model\":\"torn_program\","
    "\"choi",
    "ce_sequence\":[2],\"violation_rule\":null,\"details\":\"retried update committed; state "
    "matches ",
    "the new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9648,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9648,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9648,\"fault_model\":\"torn_erase\","
    "\"choice",
    "_sequence\":[2,1,1,1,0,2,2,0,1,2,1,0,1,1,0,2,1,2,1,2,0,0,1,0,2,2,0,1,2,1,1,2,2,1,2,0,0,2,2,2,"
    "2,0",
    ",2,1,0,2,0,2,1,0,2,1,0,0,2,0,0,2,0,2,0,0,1,0,1,1,1,2,1,2,0,1,0,1,2,0,1,2,0,2,0,2,1,0,2,1,1,1,"
    "0,0",
    ",1,1,0,1,0,2,2,2,2,0,2,1,0,0,2,2,1,2,0,0,1,1,0,2,2,1,1,0,2,1,0,2,2,0,0,2,1,0,1,2,0,2,1,0,1,0,"
    "0,0",
    ",1,1,1,2,0,1,1,0,1,2,0,1,1,0,1,2,0,0,2,0,2,1,2,0,0,0,0,0,1,2,0,0,2,0,0,2,0,0,2,1,2,2,1,0,0,1,"
    "2,0",
    ",1,2,0,1,2,2,0,2,0,1,0,2,1,2,2,1,1,0,2,2,1,2,2,2,0,1,2,1,0,2,2,1,1,1,2,1,0,2,1,1,0,0,1,1,1,1,"
    "1,1",
    ",0,2,2,1,2,2,0,1,2,1,0,0,1,0,2,2,2,0,1,0,0,1,2,0,0,0,2,2,2,2,2,0,2,1,1,1,1,0,0,2,1,2,0,2,0,1,"
    "1,2",
    ",0,1,1,1,2,2,2,1,0,1,2,2,2,0,0,0,2,2,2,1,2,1,2,2,2,0,1,2,0,1,2,1,2,1,0,0,0,2,0,1,1,2,0,2,1,0,"
    "0,2",
    ",0,0,0,1,1,1,0,0,0,2,2,0,0,1,0,2,0,1,0,2,1,2,2,2,0,1,0,0,1,0,0,1,1,0,2,2,0,2,2,0,1,2,0,0,0,2,"
    "0,1",
    ",2,1,1,1,1,0,2,2,1,2,1,2,2,2,0,2,1,1,1,2,1,1,0,2,2,2,1,2,2,2,2,2,1,1,2,1,1,1,1,1,0,0,1,1,2,2,"
    "2,1",
    ",1,1,0,2,0,1,1,2,1,1,1,1,2,0,0,0,1,0,0,1,0,2,1,1,1,1,2,0,0,0,2,2,0,2,0,0,2,0,0,2,0,2,0,0,1,1,"
    "1,1",
    ",1,0,2,0,2,1,2,2,2,0,2,1,0,1,0,0,2,2,0,0,2,0,2,2,0,1,2,0,0,0,1,0,0,2,2,1,1,0,0,2,1,1,1,0,2,2,"
    "1,0",
    ",1,1,2,2,0,2,1,0,1,2,2,1,1,0,2,0,0,2,2,2,1,0,1,0,1,2,2,2,2,1,2,1,0,1,1,1,1,0,2,0,2,0,1,1,2,1,"
    "2,1",
    ",0,1,2,0,0,0,1,0,2,1,0,0,0,2,1,1,2,2,0,0,0,2,1,2,0,1,2,0,2,0,1,2,1,0,2,1,2,1,0,2,2,2,0,2,0,2,"
    "2,0",
    ",1,2,2,2,2,0,1,2,1,0,0,0,1,1,0,2,2,0,0,0,1,2,1,2,1,1,1,2,0,1,2,1,1,2,1,1,2,0,1,0,0,1,0,0,1,1,"
    "2,0",
    ",2,0,2,2,0,0,1,0,1,1,0,0,2,2,0,0,2,0,1,0,0,0,1,1,1,1,2,1,0,2,0,2,1,1,2,0,1,0,1,1,2,2,1,1,1,0,"
    "1,1",
    ",2,2,1,1,0,0,1,2,0,0,2,0,2,0,2,1,1,0,0,2,2,0,1,2,2,1,0,1,2,1,2,2,1,1,2,1,1,1,0,1,2,0,1,0,0,2,"
    "1,0",
    ",1,1,1,2,1,0,1,0,0,2,1,2,2,1,1,2,2,2,0,2,0,2,1,2,0,2,1,1,2,0,2,2,2,0,0,1,0,1,2,2,2,0,1,1,1,1,"
    "1,2",
    ",2,0,2,0,2,2,0,0,0,1,1,1,1,1,0,0,0,2,0,2,2,0,2,1,1,1,0,0,2,0,0,1,2,0,1,0,1,2,2,1,1,1,1,1,2,0,"
    "0,1",
    ",0,0,1,1,1,0,1,0,1,2,1,2,0,0,1,2,1,0,0,1,2,0,2,1,0,0,2,1,0,1,2,1,2,2,2,2,0,0,1,1,0,2,0,2,0,1,"
    "1,2",
    ",0,2,0,2,1,2,1,0,1,2,0,1,2,0,2,2,2,1,2,0,0,2,2,1,2,0,1,1,2,2,1,1,2,2,2,2,2,0,2,1,2,2,0,1,0,1,"
    "0,0",
    ",1,1,0,2,2,2,2,1,2,2,2,0,0,0,2,1,2,1,2,0,1,2,2,0,2,0,1,0,0,2,0,0,2,0,2,0,2,1,1,0,1,1,1,1,2,2,"
    "0,1",
    ",1,0,2,2,0,2,2,1,0,0,1,1,0,1,2,1,1,0,0,2,1,2,2,1,1,2,1,0,2,0,0,0,1,2,0,2,1,0,2,0,1,0,0,0,0,0,"
    "2,2",
    ",1,1,1,1,2,1,2,1,1,2,2,1,1,0,2,2,1,0,0,2,2,0,1,0,0,2,1,0,0,1,1,0,0,1,0,2,1,1,2,1,1,1,1,1,1,1,"
    "1,2",
    ",1,0,2,2,0,0,2,0,0,2,2,0,2,2,1,1,2,2,0,2,0,1,0,0,0,1,2,0,0,2,0,2,2,2,2,2,1,0,2,0,1,2,2,1,2,2,"
    "1,2",
    ",2,1,0,0,0,1,0,1,1,1,1,2,2,2,1,2,2,2,1,1,1,0,1,2,1,0,2,1,1,1,0,1,0,2,1,1,0,0,1,0,2,0,1,2,1,2,"
    "1,0",
    ",1,2,0,1,1,0,0,2,0,1,0,0,1,1,0,0,1,2,2,2,0,2,0,0,0,0,1,1,0,0,2,0,1,0,2,0,2,1,0,2,2,0,0,2,1,2,"
    "0,2",
    ",0,2,2,1,0,0,2,2,0,1,1,1,1,0,1,0,1,0,1,1,1,0,0,0,1,2,2,2,2,0,2,0,0,2,1,0,1,0,1,2,0,1,2,1,1,2,"
    "0,2",
    ",1,1,0,2,0,2,0,2,1,0,1,0,1,2,1,0,2,2,1,0,1,1,2,0,1,2,1,2,1,2,1,2,0,0,0,2,0,1,0,0,1,2,2,0,0,2,"
    "2,2",
    ",2,1,0,2,2,0,0,0,2,0,0,1,1,1,0,1,1,0,0,0,0,0,1,0,2,0,1,2,1,1,1,0,2,1,0,1,0,1,0,1,1,2,2,0,0,0,"
    "1,1",
    ",1,1,1,1,2,0,2,0,1,0,0,2,2,1,1,0,1,0,0,0,2,0,1,1,1,1,1,0,0,1,0,1,2,2,1,1,0,2,0,2,0,2,0,0,2,2,"
    "0,2",
    ",1,0,2,1,0,2,1,2,0,0,1,1,0,1,1,0,0,0,2,1,1,0,1,1,1,2,1,1,1,0,1,2,2,1,1,1,2,1,2,1,0,0,2,0,2,0,"
    "2,2",
    ",2,1,0,2,1,1,0,0,0,1,1,1,1,1,0,1,1,0,0,1,1,1,1,0,2,1,1,2,1,0,1,2,2,2,1,2,1,0,0,0,1,2,1,0,1,2,"
    "2,1",
    ",2,1,2,1,0,0,1,1,0,1,2,2,2,1,1,1,0,1,1,1,0,1,2,1,2,1,2,0,1,2,0,0,1,2,1,1,1,1,1,2,1,0,2,0,2,1,"
    "0,0",
    ",2,2,2,2,0,0,2,1,2,0,2,2,2,0,0,2,0,2,1,0,2,0,1,0,1,0,0,1,2,1,0,0,2,0,2,2,2,2,0,0,0,0,2,0,0,2,"
    "2,0",
    ",1,0,1,1,2,1,0,0,2,0,0,2,0,1,2,0,1,1,1,0,2,1,1,0,0,0,0,1,0,1,2,1,2,0,2,0,2,2,0,2,0,1,1,1,0,0,"
    "0,2",
    ",0,0,0,2,2,1,2,1,0,1,2,2,1,0,1,1,0,0,1,1,0,1,0,2,1,1,1,2,1,2,2,1,1,2,1,1,2,2,2,0,0,2,1,2,2,2,"
    "1,0",
    ",2,2,0,0,2,2,0,1,1,0,2,0,1,2,0,1,1,2,0,0,2,0,2,2,0,1,2,1,1,2,1,2,1,2,2,2,0,2,2,2,1,2,2,0,0,2,"
    "2,1",
    ",2,1,0,2,0,0,0,2,1,2,2,2,1,0,1,2,0,2,2,2,0,2,2,2,2,0,0,2,1,0,0,0,1,2,1,0,0,2,2,1,2,0,1,1,1,2,"
    "1,0",
    ",2,0,0,2,1,1,1,0,1,2,1,1,2,0,0,2,1,0,0,0,2,1,1,0,2,1,0,2,1,0,0,1,0,1,1,1,1,1,1,1,0,2,1,2,2,1,"
    "2,0",
    ",0,1,0,2,0,0,1,1,2,0,0,2,2,0,0,2,0,2,1,1,1,2,2,1,0,0,1,1,2,1,0,2,1,0,0,0,1,0,2,0,2,2,1,1,2,1,"
    "0,0",
    ",2,2,1,2,0,2,2,2,1,2,1,1,2,0,2,2,0,0,1,2,1,2,0,0,1,2,2,2,1,1,0,2,1,1,2,0,2,2,2,0,1,2,0,0,2,0,"
    "1,2",
    ",0,0,1,2,0,2,1,0,2,0,1,0,1,2,2,2,2,2,0,0,1,0,0,0,1,0,2,2,0,0,0,0,1,0,0,1,1,1,2,0,0,0,2,2,2,2,"
    "0,0",
    ",1,2,1,0,1,1,2,0,1,1,1,2,2,0,2,0,1,1,1,2,2,0,2,0,0,0,1,2,1,2,2,1,1,2,1,2,1,0,2,0,0,1,2,0,2,2,"
    "2,0",
    ",1,0,1,1,0,1,2,1,1,2,1,1,2,0,1,2,2,1,2,0,0,0,0,0,0,0,2,0,1,1,2,1,1,1,2,0,2,0,2,0,1,0,0,2,0,0,"
    "0,2",
    ",2,2,0,0,1,1,1,2,2,1,2,1,0,1,0,2,2,2,2,1,0,2,2,2,2,0,0,1,1,0,2,2,1,1,0,2,0,1,1,2,0,0,0,0,1,1,"
    "1,2",
    ",2,0,2,1,2,1,2,1,1,2,1,0,2,1,1,2,2,2,0,1,0,1,2,0,0,1,1,1,0,2,2,1,0,1,1,0,2,2,1,0,2,2,2,0,0,2,"
    "1,2",
    ",2,0,0,0,0,1,0,1,1,2,2,0,1,2,0,0,0,2,1,0,2,0,2,2,1,0,2,1,0,2,0,1,0,1,2,1,2,0,1,1,0,1,2,0,2,0,"
    "2,2",
    ",0,1,0,1,0,2,2,0,1,0,0,2,2,0,1,0,2,2,2,0,0,2,0,2,0,1,1,2,2,1,2,2,2,1,0,1,0,1,0,1,2,0,2,2,2,0,"
    "2,1",
    ",1,1,0,2,2,0,1,2,0,0,1,0,2,2,0,0,2,1,0,1,1,0,1,0,2,2,2,1,1,1,0,1,1,2,2,0,1,2,2,0,1,1,0,0,2,0,"
    "0,0",
    ",0,2,1,0,2,1,1,0,0,0,0,1,2,2,0,2,0,0,0,1,1,0,1,0,1,2,0,0,1,2,1,2,2,2,2,1,0,1,0,2,2,0,2,1,2,2,"
    "1,1",
    ",1,2,1,0,1,1,0,0,0,2,2,2,2,1,2,2,1,2,2,1,0,1,0,1,0,2,0,1,2,1,1,1,0,0,1,1,2,2,1,0,2,0,2,0,2,0,"
    "2,0",
    ",2,2,0,0,0,2,1,0,0,0,1,1,2,2,2,0,2,2,1,1,2,2,1,1,2,0,2,2,1,1,0,2,0,2,0,2,2,0,1,0,1,1,0,0,0,0,"
    "1,2",
    ",2,0,2,0,2,2,0,1,0,1,0,0,2,1,1,0,2,2,1,1,0,0,2,0,1,2,0,1,2,2,0,0,0,0,1,2,2,0,2,0,1,1,1,0,0,0,"
    "0,1",
    ",0,2,0,0,0,1,1,1,0,1,0,2,0,1,0,1,1,1,1,0,1,1,1,0,2,0,1,2,2,0,0,1,0,2,1,1,0,0,2,1,2,2,1,0,0,1,"
    "1,0",
    ",2,2,0,2,1,2,1,1,0,1,0,1,1,0,0,1,0,0,2,0,2,1,0,1,1,2,0,2,1,1,1,2,2,0,1,1,0,0,2,0,0,2,1,2,1,2,"
    "1,1",
    ",1,1,0,0,1,2,0,1,2,0,1,1,2,0,2,2,0,2,0,0,1,0,1,2,0,0,1,2,2,0,1,1,2,2,1,1,1,2,2,0,0,1,2,2,2,2,"
    "1,1",
    ",0,0,1,0,1,0,2,1,0,0,2,0,1,0,1,1,0,2,1,1,2,0,2,2,0,0,0,2,1,1,2,2,1,2,2,0,2,1,0,2,1,0,0,1,0,0,"
    "2,1",
    ",1,0,1,2,0,0,2,2,1,0,1,2,0,1,0,2,1,2,1,1,0,2,2,1,2,1,0,2,2,1,0,1,2,0,1,2,2,0,0,1,1,2,1,0,0,1,"
    "2,0",
    ",0,2,2,2,2,0,0,0,2,1,2,1,1,2,1,0,2,1,0,0,2,1,1,1,2,0,2,1,0,1,0,1,1,2,0,1,0,1,1,0,0,0,0,0,0,1,"
    "0,1",
    ",2,0,2,0,0,0,1,2,0,0,1,2,1,0,0,2,0,1,1,2,0,0,2,2,1,0,1,2,2,1,0,1,0,2,0,1,1,0,1,2,1,0,0,1,1,0,"
    "0,2",
    ",2,1,0,0,0,2,0,1,1,2,1,2,1,2,0,2,0,1,0,2,0,2,0,0,0,1,2,2,2,1,2,0,0,1,0,2,0,0,0,2,2,1,2,1,1,2,"
    "1,2",
    ",0,0,2,0,2,0,0,2,2,2,1,1,1,1,0,2,0,2,2,1,2,1,0,1,0,1,0,1,1,2,0,0,2,2,0,1,2,2,2,0,0,1,1,2,2,0,"
    "1,2",
    ",2,2,0,1,1,2,1,1,2,0,2,0,1,0,2,2,0,2,0,1,2,0,2,1,2,0,1,0,2,1,2,1,0,2,2,2,1,1,0,2,0,0,2,0,0,1,"
    "2,1",
    ",1,2,0,1,1,2,2,2,0,0,1,2,1,0,1,2,2,1,2,0,2,2,0,2,1,2,1,0,2,1,0,2,2,2,0,2,0,1,1,2,0,2,0,0,0,0,"
    "2,0",
    ",1,2,0,2,0,2,1,1,1,2,1,1,0,1,1,2,2,1,0,2,1,1,0,1,0,0,2,1,2,0,1,2,0,1,2,2,1,1,1,2,2,0,1,0,2,0,"
    "1,0",
    ",1,0,0,1,0,1,0,1,0,1,1,2,1,0,2,0,1,0,1,0,1,2,0,1,2,2,1,2,1,1,2,1,1,0,1,0,2,0,0,0,0,0,1,1,1,0,"
    "2,0",
    ",0,2,2,2,2,1,0,1,1,0,2,1,0,0,2,2,0,1,0,0,0,2,2,2,0,0,2,0,0,2,0,0,2,2,0,1,0,2,2,2,1,1,1,0,0,1,"
    "2,0",
    ",0,1,0,2,2,2,1,2,2,1,0,0,0,0,1,2,2,2,2,2,1,0,1,1,0,1,1,2,2,2,1,1,2,0,1,0,2,1,1,2,1,2,1,2,2,0,"
    "0,2",
    ",0,2,1,2,0,2,0,2,0,1,0,1,2,2,2,2,0,2,0,2,1,1,2,0,2,2,1,0,1,1,1,0,1,1,0,1,0,2,2,0,2,0,1,2,0,2,"
    "2,2",
    ",0,0,1,1,0,0,2,0,1,0,1,2,0,2,1,0,2,0,1,2,1,1,0,1,2,0,2,0,1,2,0,0,1,2,1,1,2,0,1,1,2,1,2,1,0,2,"
    "0,0",
    ",1,2,1,0,0,1,2,1,0,0,2,1,2,2,2,0,0,0,2,1,1,0,0,0,0,1,0,0,1,2,0,0,1,1,2,1,1,0,2,2,2,0,0,1,2,1,"
    "0,2",
    ",2,1,1,0,2,0,1,0,1,0,1,2,2,1,1,2,2,2,0,0,0,0,1,2,0,2,2,1,2,1,0,0,2,2,1,1,0,0,2,0,2,1,2,1,1,0,"
    "0,1",
    ",0,2,2,2,2,1,1,0,1,0,0,0,2,0,1,0,0,2,2,2,0,1,2,1,2,2,0,1,2,1,2,1,2,0,0,1,2,1,1,0,0,2,2,2,0,1,"
    "0,2",
    ",1,0,0,0,2,2,1,1,1,2,0,0,2,0,1,1,0,2,0,0,2,0,2,2,1,2,2,1,1,1,0,2,0,0,1,0,0,2,2,0,1,1,2,1,1,1,"
    "1,0",
    ",2,1,2,1,2,2,1,2,1,0,2,1,1,0,0,1,1,0,2,1,0,2,1,2,0,0,1,2,1,2,1,1,2,0,1,0,1,2,2,1,0,0,2,0,1,1,"
    "0,2",
    ",2,0,1,1,0,2,1,0,0,2,1,1,0,1,1,1,2,1,0,2,2,1,0,2,0,1,0,2,0,0,0,2,1,0,0,0,2,2,1,0,2,0,0,2,1,2,"
    "1,2",
    ",0,1,2,2,1,2,1,2,2,1,1,1,0,2,1,0,2,2,0,0,1,2,0,0,0,1,2,2,2,0,2,1,2,1,0,1,0,0,2,1,0,1,1,0,2,0,"
    "2,0",
    ",1,2,1,2,2,1,0,1,2,2,2,2,0,0,2,2,1,1,2,1,0,0,1,0,1,1,2,2,1,2,0,1,1,0,0,1,0,2,2,1,0,2,0,1,1,2,"
    "2,2",
    ",1,0,0,1,2,0,1,1,2,0,2,2,1,0,1,2,1,2,2,0,2,1,0,1,1,2,1,1,2,2,0,2,0,2,1,2,2,1,1,0,0,0,2,0,0,1,"
    "0,2",
    ",0,1,1,0,1,0,1,0,1,0,1,2,2,0,1,1,2,2,0,1,1,1,0,2,2,1,2,0,2,0,2,2,2,2,1,1,1,0,1,1,1,2,0,0,2,2,"
    "2,1",
    ",0,1,1,1,1,0,2,0,0,0,0,2,2,0,2,1,1,1,1,2,2,1,1,2,1,2,0,1,1,1,2,2,1,0,2,0,0,1,2,0,0,1,1,1,0,2,"
    "0,0",
    ",1,1,2,1,2,1,0,0,1,1,0,0,1,0,2,1,1,2,1,1,1,1,1,1,2,0,0,2,2,1,0,0,2,1,2,1,1,2,1,2,2,2,2,2,2,1,"
    "2,1",
    ",0,0,2,1,1,0,2,0,1,0,2,2,1,1,1,0,2,1,1,2,2,2,1,2,0,0,0,1,1,2,0,1,1,1,2,1,1,2,1,0,2,0,0,1,1,2,"
    "2,0",
    ",2,1,2,2,0,2,2,1,1,0,2,1,1,0,1,2,1,1,2,0,2,1,0,1,2,2,0,1,1,2,0,1,0,2,1,2,1,2,0,0,1,1,1,0,0,2,"
    "1,2",
    ",1,1,0,0,0,0,2,0,0,0,0,2,0,1,1,0,1,0,0,2,1,2,2,1,2,0,0,0,2,0,1,2,0,0,0,2,2,2,1,1,1,0,1,2,2,0,"
    "1,0",
    ",1,1,2,0,2,0,2,0,1,0,2,1,2,2,1,2,2,2,2,1,1,0,1,0,2,2,0,0,0,1,2,1,2,1,1,0,0,0,0,0,1,2,2,1,0,1,"
    "1,0",
    ",1,2,1,0,1,0,1,2,0,1,2,1,2,1,0,1,2,2,0,2,0,0,1,1,2,0,0,1,1,0,2,1,2,1,0,1,2,1,2,1,1,0,0,1,2,2,"
    "2,1",
    ",1,0,1,1,0,1,0,0,1,0,0,1,0,1,2,1,0,2,0,0,0,1,2,1,2,2,2,2,1,2,2,2,1,0,1,1,2,0,0,2,0,1,1,0,2,2,"
    "0,0",
    ",0,0,1,2,2,2,2,0,2,1,1,1,2,1,2,0,0,0,2,1,1,0,0,1,2,0,0,0,2,2,2,2,1,2,0,2,1,0,2,2,1,0,0,2,2,2,"
    "0,1",
    ",0,1,2,1,0,1,0,1,2,1,2,2,0,0,2,1,2,0,1,1,1,2,2,2,0,0,2,1,1,2,2,1,0,2,0,2,1,0,0,0,0,1,0,2,2,2,"
    "1,2",
    ",1,0,0,1,1,1,2,1,2,1,0,2,1,1,1,2,2,1,0,2,1,0,0,2,1,1,1,0,0,2,2,0,1,1,1,0,1,1,0,0,0,0,2,1,0,1,"
    "0,1",
    ",0,0,1,0,0,2,2,0,2,0,1,1,2,0,1,0,0,0,2,0,1,2,2,1,1,2,1,2,0,2,1,1,1,1,1,2,2,1,0,2,1,0,0,2,0,0,"
    "2,2",
    ",0,2,2,1,1,0,0,1,0,0,0,0,1,2,2,0,0,1,0,1,1,2,1,0,1,2,1,1,0,2,0,2,2,1,1,1,2,2,1,2,0,1,1,1,2,2,"
    "2,1",
    ",0,0,2,1,0,0,0,0,0,0,1,0,0,1,0,2,2,0,1,0,2,1,0,1,0,1,2,1,1,0,1,1,2,1,1,0,2,0,1,1,1,2,0,1,0,1,"
    "0,1",
    ",1,1,2,1,2,0,0,1,0,1,1,2,2,1,2,1,2,0,1,0,2,2,1,1,1,2,2,0,0,1,2,2,0,1,1,2,0,1,2,0,0,2,0,0,2,2,"
    "1,1",
    ",1,0,2,0,2,1,1,2,1,0,1,2,2,2,0,2,2,0,2,1,0,2,2,2,1,1,0,2,2,2,0,1,0,2,2,2,2,1,2,1,2,2,2,2,1,0,"
    "2,2",
    ",1,2,1,2,0,2,0,0,2,1,1,1,2,0,2,0,1,0,2,2,2,0,2,2,0,1,1,0,2,0,0,0,0,0,1,1,0,1,1,1,0,2,0,2,2,1,"
    "2,1",
    ",2,0,1,2,2,2,0,2,0,2,0,0,1,1,1,1,0,1,0,0,0,0,1,1,0,0,1,0,1,1,1,0,1,1,0,0,0,1,2,2,2,2,2,1,1,2,"
    "0,2",
    ",1,0,0,2,1,2,2,1,1,2,0,1,2,0,0,0,0,1,1,1,1,0,2,0,0,2,2,1,0,1,0,0,2,0,2,0,2,0,2,1,0,0,1,0,1,1,"
    "2,1",
    ",0,1,0,0,1,0,0,2,1,2,2,0,2,2,1,1,1,0,1,1,0,0,0,2,2,0,0,1,2,0,1,1,1,1,0,0,2,2,1,0,0,1,2,2,1,2,"
    "1,1",
    ",0,1,0,1,1,2,1,0,2,1,1,1,1,2,0,0,1,2,1,1,0,1,2,2,0,2,1,1,2,2,1,0,2,0,0,2,2,0,2,0,1,0,0,2,0,2,"
    "1,2",
    ",1,0,0,0,0,1,2,2,0,2,2,0,1,1,2,1,2,0,1,1,2,2,0,2,1,0,0,1,0,1,1,0,2,1,1,0,1,1,0,2,2,2,2,1,0,1,"
    "2,2",
    ",2,2,2,2,0,1,0,1,0,1,2,2,1,2,0,1,0,1,0,0,0,2,0,2,1,2,1,2,0,1,2,2,1,0,0,1,2,2,0,0,0,2,0,1,2,1,"
    "0,2",
    ",0,0,1,0,2,2,0,0,1,2,2,0,0,1,2,2,2,1,2,1,0,0,2,1,1,1,0,0,2,1,1,2,1,2,0,1,2,0,0,1,1,1,1,0,2,0,"
    "2,0",
    ",2,2,2,2,1,2,1,0,0,2,1,0,2,1,1,1,0,1,2,2,0,2,1,0,2,2,0,0,2,1,1,1,1,1,0,1,1,1,2,1,1,1,2,2,1,2,"
    "1,1",
    ",1,2,2,2,1,1,1,1,1,2,2,2,2,2,2,0,2,2,1,0,0,1,1,0,2,1,2,1,1,2,0,0,2,2,0,1,1,1,0,1,2,0,0,1,2,1,"
    "0,0",
    ",1,1,0,0,2,1,1,1,0,2,1,2,2,2,2,0,1,2,1,1,1,1,0,0,1,0,0,2,2,1,1,0,0,1,1,0,2,0,1,2,1,0,0,2,2,2,"
    "0,2",
    ",1,1,0,2,0,2,0,1,2,0,1,0,1,0,0,1,2,2,0,0,1,1,2,1,2,0,1,1,1,2,1,0,0,2,1,0,0,1,0,2,1,0,2,1,2,1,"
    "2,2",
    ",1,0,1,0,1,2,2,1,1,1,1,1,2,2,0,1,1,0,1,0,1,0,0,2,0,1,0,1,0,1,0,0,1,2,2,2,2,2,2,2,2,1,1,0,2,2,"
    "0,2",
    ",0,0,0,1,0,1,0,1,0,1,0,1,2,0,1,1,2,2,1,1,0,2,2,2,1,0,0,1,1,2,2,0,0,0,0,0,1,0,0,0,1,1,0,1,1,0,"
    "0,2",
    ",0,2,2,2,2,2,1,0,0,2,1,0,2,1,0,1,2,2,1,2,2,1,2,1,0,2,2,1,1,2,1,1,2,0,2,2,1,2,0,0,1,2,0,2,1,0,"
    "0,0",
    ",1,1,1,2,0,2,0,2,1,2,1,1,0,0,1,1,1,2,1,1,0,0,1,1,1,2,0,0,2,2,2,0,0,0,1,2,0,0,0,1,1,2,1,0,1,2,"
    "0,0",
    ",1,2,1,2,0,2,0,1,0,1,0,1,0,2,2,2,0,2,1,0,1,2,2,2,1,2,2,2,1,1,0,2,0,2,1,0,2,0,1,1,0,2,0,2,1,0,"
    "2,2",
    ",0,2,0,2,1,1,0,1,0,2,0,0,0,0,0,1,0,1,2,0,0,0,2,0,0,2,0,1,2,2,1,2,0,0,2,1,0,1,2,2,2,1,2,0,0,0,"
    "2,1",
    ",1,0,2,1,2,2,2,1,0,1,0,0,1,0,0,1,0,0,1,0,0,0,1,0,0,0,1,1,2,0,0,2,2,0,2,2,2,2,2,2,1,1,2,2,1,2,"
    "0,0",
    ",2,1,0,0,1,0,0,0,1,1,2,0,2,1,2,2,1,2,2,2,0,2,0,0,1,0,1,0,2,2,0,1,0,0,2,0,1,2,1,2,1,1,1,2,2,2,"
    "1,0",
    ",0,2,0,1,2,0,0,0,1,2,1,0,2,1,0,1,0,1,2,1,0,0,1,2,1,2,0,0,1,2,2,0,1,2,1,0,1,0,0,2,1,0,0,0,2,2,"
    "0,1",
    ",0,1,1,0,0,1,1,0,1,0,2,1,2,2,1,1,0,0,2,2,0,0,2,2,2,2,0,2,2,1,2,2,2,1,2,2,1,1,0,0,0,0,2,0,1,2,"
    "0,2",
    ",1,1,2,2,1,0,2,0,0,2,2,1,1,2,2,0,1,1,1,1,1,0,1,1,0,0,1,0,0,2,2,2,2,0,1,2,0,2,0,1,1,0,1,0,2,0,"
    "1,1",
    ",0,0,1,0,1,2,0,1,0,0,1,1,1,0,0,0,1,0,2,2,1,1,2,0,2,0,0,1,0,1,1,1,1,0,1,0,2,0,1,0,0,2,0,2,1,1,"
    "1,1",
    ",0,2,2,0,1,0,1,2,2,1,2,2,1,0,0,2,2,2,1,0,0,2,1,0,2,0,0,2,0,2,1,0,0,0,0,2,1,1,1,2,1,1,1,0,0,0,"
    "2,0",
    ",1,1,1,2,0,2,0,2,0,1,0,2,1,2,1,2,1,2,2,2,0,2,1,1,1,2,1,1,2,1,0,2,1,0,0,1,2,0,1,2,0,1,1,1,0,1,"
    "2,0",
    ",2,2,0,2,2,1,2,1,1,0,2,1,0,1,2,1,0,1,0,0,1,0,2,1,0,0,2,1,1,0,1,1,1,0,2,0,0,0,0,1,1,2,1,1,0,0,"
    "0,2",
    ",2,1,0,0,0,1,0,2,2,2,0,0,0,0,2,0,0,2,1,2,0,2,0,1,0,0,2,2,1,2,0,1,1,1,2,0,1,1,2,0,0,0,1,0,2,1,"
    "2,1",
    ",1,0,2,0,1,2,2,0,1,2,1,2,0,1,2,2,1,0,1,1,1,2,2,0,1,2,2,0,0,2,1,2,1,2,0,0,0,2,1,0,2,1,0,2,1,2,"
    "2,2",
    ",2,1,2,1,1,0,1,1,0,0,0,0,0,1,1,0,0,0,1,1,1,1,1,2,1,1,1,2,2,1,2,0,2,0,0,0,2,1,2,1,2,0,0,2,1,2,"
    "2,2",
    ",0,2,0,0,0,1,1,0,0,0,0,1,0,2,2,0,2,0,0,0,1,0,0,1,2,2,0,1,1,0,1,0,2,2,2,1,2,2,2,2,0,0,0,1,1,2,"
    "2,1",
    ",1,2,2,2,1,0,2,0,1,2,0,0,0,1,1,2,2,0,2,2,2,0,2,2,2,2,1,1,0,1,1,1,2,0,2,2,2,2,0,2,2,1,2,2,2,0,"
    "1,2",
    ",1,1,0,2,1,0,2,0,0,2,1,2,1,2,0,0,0,2,1,1,2,2,2,0,2,1,1,2,0,0,2,2,0,2,1,0,1,1,1,0,2,1,2,1,1,1,"
    "1,2",
    ",0,2,1,0,0,1,2,1,1,0,1,1,2,1,1,2,2,1,2,2,0,0,2,0,0,2,0,2,0,0,0,0,2,2,1,1,0,0,2,2,2,0,2,1,0,0,"
    "1,1",
    ",1,1,2,0,1,0,1,2,2,1,1,2,2,2,2,1,2,2,2,1,1,0,0,0,1,1,0,2,2,1,1,2,2,2,1,1,0,1,0,1,2,0,1,0,2,2,"
    "1,1",
    ",0,1,2,1,1,0,2,2,2,2,2,0,2,0,0,0,0,1,0,0,1,0,0,2,0,1,1,2,2,1,2,2,0,2,0,0,2,2,2,1,2,2,1,0,1,0,"
    "0,1",
    ",1,1,1,2,0,1,0,2,2,1,2,0,2,0,2,0,2,2,1,0,2,0,1,1,1,0,1,1,0,1,1,0,1,0,0,2,2,2,0,0,0,0,1,1,1,1,"
    "2,2",
    ",0,0,1,2,0,0,1,1,1,2,0,0,2,0,1,2,0,2,0,0,1,0,0,1,0,1,2,0,0,1,1,0,2,0,0,0,2,2,2,1,0,0,0,0,0,2,"
    "1,2",
    ",0,1,1,2,1,2,0,1,2,1,0,2,1,0,2,2,1,0,0,1,2,1,2,2,1,2,1,0,2,1,0,1,1,2,0,1,2,0,1,0,0,2,0,0,0,1,"
    "0,2",
    ",0,2,1,1,1,0,2,2,0,1,2,0,0,2,0,2,0,0,0,1,1,1,1,0,2,2,2,2,0,0,2,0,0,0,2,1,1,2,1,2,2,2,0,2,2,0,"
    "2,1",
    ",1,0,0,2,2,1,2,1,0,0,2,1,1,0,2,0,2,2,0,1,1,1,0,0,2,1,0,1,2,1,0,0,0,0,1,0,1,0,2,0,0,2,1,2,0,0,"
    "0,2",
    ",2,0,0,0,1,0,0,1,0,1,2,1,1,2,0,0,1,1,0,0,2,0,1,0,1,2,0,1,2,0,0,0,0,2,2,2,2,1,1,1,1,2,1,1,2,0,"
    "1,2",
    ",0,0,1,2,2,0,0,2,1,0,2,0,0,1,0,0,0,1,0,2,2,2,0,2,2,2,2,2,2,1,0,0,0,0,0,1,2,2,2,1,0,2,2,0,1,2,"
    "2,0",
    ",2,0,2,1,1,1,0,2,2,1,2,1,2,2,0,2,0,2,2,2,0,2,2,2,2,0,1,2,1,2,1,2,1,2,0,1,1,2,1,1,1,1,1,1,1,2,"
    "0,1",
    ",2,0,1,2,2,0,0,1,0,0,2,0,1,0,2,1,0,1,2,0,1,0,0,0,1,2,2,0,0,0,0,2,1,0,0,0,1,0,2,0,2,1,2,2,0,0,"
    "0,1",
    ",1,2,2,0,2,2,1,0,1,1,0,0,1,2,2,2,0,1,2,0,1,0,0,0,0,2,1,2,0,2,2,0,1,1,1,2,2,2,0,2,1,1,1,0,0,2,"
    "2,2",
    ",0,2,1,1,2,2,1,1,0,0,1,0,0,0,0,0,0,2,1,0,0,2,0,1,1,1,2,0,0,1,1,2,0,2,0,0,0,0,2,2,2,2,0,0,0,0,"
    "1,0",
    ",1,1,1,0,0,1,1,1,2,0,0,1,1,0,2,2,0,1,0,0,1,1,1,2,0,0,1,1,0,2,2,0,1,1,0,1,2,1,2,0,0,1,1,2,1,0,"
    "1,1",
    ",2,1,1,0,1,0,1,2,0,2,0,1,0,0,1,2,1,2,0,0,0,1,2,0,2,2,1,0,0,0,0,0,1,1,1,2,0,2,1,1,0,1,0,2,1,1,"
    "0,0",
    ",0,2,1,0,2,1,2,0,2,1,2,2,0,0,0,2,2,1,0,2,1,1,0,2,0,2,0,0,1,0,0,0,0,2,0,2,0,0,1,1,1,1,2,0,0,2,"
    "0,2",
    ",2,2,1,2,1,2,0,0,0,2,0,2,0,0,1,0,2,0,2,0,1,0,0,1,1,1,1,2,1,0,1,1,0,0,2,2,1,0,0,1,2,2,1,0,1,1,"
    "1,1",
    ",2,0,2,1,2,0,1,1,1,1,0,2,2,2,2,2,2,0,0,2,1,1,0,2,2,1,0,0,2,1,1,0,2,2,1,1,0,0,0,1,1,2,1,0,0,0,"
    "0,1",
    ",1,1,2,0,0,2,1,2,0,2,0,1,0,0,0,0,1,0,2,0,0,2,1,1,2,0,0,0,1,0,1,1,1,0,2,2,2,1,2,0,2,0,1,2,0,2,"
    "2,0",
    ",2,1,1,1,1,1,0,1,2,2,0,0,0,1,0,0,1,2,1,2,2,0,2,0,2,1,1,1,2,2,1,2,1,1,1,1,1,0,1,2,1,0,2,2,0,1,"
    "1,2",
    ",1,2,0,2,0,2,0,0,1,1,2,1,1,2,2,1,1,0,0,0,2,1,2,0,0,2,0,0,2,1,0,1,0,0,0,0,2,0,0,2,2,1,1,1,1,1,"
    "2,1",
    ",0,0,1,1,1,2,0,0,1,1,2,2,1,1,0,2,2,1,2,2,1,0,2,0,0,1,0,0,0,1,1,2,2,1,1,2,1,1,0,0,1,0,0,1,2,2,"
    "1,2",
    ",2,0,0,1,0,2,0,2,2,0,0,1,2,2,1,0,2,0,1,0,2,0,0,0,2,0,2,1,0,2,2,1,1,1,1,0,1,2,0,2,0,1,2,1,2,1,"
    "0,0",
    ",0,1,1,0,0,1,0,1,2,2,1,0,2,2,1,1,0,2,2,0,0,2,2,2,1,1,1,0,1,1,2,1,2,1,1,0,2,1,0,0,2,2,2,2,0,0,"
    "2,1",
    ",2,1,2,0,1,1,0,2,1,0,2,1,2,0,2,1,2,2,0,0,0,0,2,2,1,2,1,2,0,2,2,1,2,1,2,2,1,2,2,0,2,1,0,0,2,2,"
    "2,2",
    ",2,0,1,2,0,0,1,1,0,1,2,2,0,0,2,1,1,1,2,1,1,0,1,1,0,1,2,2,0,1,0,0,2,2,0,1,0,2,0,1,0,1,1,1,0,1,"
    "1,0",
    ",2,2,0,2,1,1,0,0,1,2,1,2,1,0,2,2,2,2,0,0,2,1,0,1,2,2,2,0,1,0,0,2,0,2,1,0,0,0,1,2,2,0,0,2,2,0,"
    "0,0",
    ",2,0,2,0,2,1,2,2,2,2,2,0,0,0,1,1,1,1,2,2,0,2,0,2,0,2,2,0,0,2,2,2,2,0,1,1,0,1,1,0,1,0,2,1,0,2,"
    "1,2",
    ",2,1,0,2,0,1,1,2,1,0,0,2,1,0,1,1,2,1,1,2,1,1,1,2,1,2,1,1,2,0,1,1,0,1,0,0,0,1,2,2,2,0,0,2,1,0,"
    "2,2",
    ",2,0,1,0,0,2,1,2,2,1,2,1,2,1,0,2,2,2,0,1,1,2,2,1,0,2,2,1,0,1,1,0,2,0,0,1,0,1,1,1,0,2,1,1,1,2,"
    "2,0",
    ",0,2,1,2,2,1,1,0,0,1,0,1,0,0,1,1,2,2,0,0,0,2,0,2,0,1,1,1,1,0,0,1,2,0,0,2,2,2,1,2,1,0,2,2,0,1,"
    "1,1",
    ",1,0,2,2,0,0,2,1,1,1,0,1,0,1,0,1,1,2,1,1,0,0,1,0,2,1,2,0,0,0,2,2,1,1,1,1,0,0,0,1,1,1,2,1,0,2,"
    "1,0",
    ",0,2,0,1,0,1,1,2,0,0,2,1,1,1,2,2,2,0,0,2,2,2,0,0,1,1,1,2,1,0,2,2,0,2,2,2,2,2,2,1,2,0,2,0,1,0,"
    "0,1",
    ",1,2,0,1,1,0,0,0,2,0,0,2,1,1,1,2,0,0,2,0,2,0,0,0,1,2,0,0,1,1,2,2,1,2,0,1,0,2,1,0,0,0,1,0,2,1,"
    "0,0",
    ",2,1,0,1,2,1,0,2,1,1,2,1,2,2,0,1,0,0,2,0,1,2,2,2,1,2,2,2,0,1,0,2,1,1,2,2,0,2,1,1,0,2,1,1,1,1,"
    "2,2",
    ",0,0,0,0,1,1,0,1,2,1,1,0,0,0,1,2,2,1,2,0,0,0,0,2,0,1,0,0,1,2,0,2,0,1,2,0,2,2,1,1,2,1,0,0,1,1,"
    "0,2",
    ",0,2,0,0,2,0,0,1,2,1,0,1,1,1,0,1,0,2,2,1,1,1,1,1,1,0,0,0,2,0,0,1,2,1,0,2,2,1,1,2,2,2,1,1,1,0,"
    "0,2",
    ",2,2,1,0,1,0,0,1,0,1,2,1,1,1,1,1,0,1,1,1,0,0,0,0,0,1,2,1,2,0,0,1,0,1,0,2,2,2,1,0,2,2,2,1,1,0,"
    "2,2",
    ",1,2,0,0,2,0,1,2,1,1,0,2,0,1,2,1,1,1,0,1,2,2,2,2,2,2,2,0,0,1,2,1,0,1,1,1,2,1,2,0,0,2,2,0,0,0,"
    "2,1",
    ",2,2,0,0,1,2,2,1,0,2,0,2,1,1,2,0,1,1,0,2,1,0,1,2,0,2,0,1,2,0,0,0,2,1,1,2,2,1,2,0,2,1,0,1,2,0,"
    "0,1",
    ",0,1,0,0,1,0,1,2,2,0,0,1,1,2,0,2,2,2,2,0,2,1,1,2,1,0,0,1,0,1,0,2,2,2,0,2,0,1,1,2,0,0,2,1,2,0,"
    "1,1",
    ",1,2,0,0,1,2,2,0,2,0,0,2,0,1,2,0,1,1,0,1,1,0,1,1,1,2,1,2,0,1,0,0,1,0,1,1,2,1,2,2,0,2,1,2,0,2,"
    "1,1",
    ",0,0,2,1,0,2,0,1,0,2,2,2,0,2,2,2,2,2,1,0,2,0,1,0,1,0,1,1,2,1,2,1,2,0,0,1,2,1,1,1,1,0,0,0,2,0,"
    "0,1",
    ",2,1,1,2,0,2,2,0,0,1,0,1,2,1,1,0,1,0,1,1,0,1,1,2,0,2,1,2,2,2,0,1,0,1,0,1,1,0,2,0,2,1,1,1,2,0,"
    "2,2",
    ",1,0,1,1,2,0,2,1,0,2,2,0,1,2,1,0,1,1,0,2,2,1,0,0,2,2,0,2,1,2,0,2,0,1,0,2,0,0,2,1,0,0,1,0,2,2,"
    "0,1",
    ",0,0,0,1,1,0,1,2,1,2,1,2,2,2,1,2,1,0,0,2,1,0,2,0,2,0,1,1,2,1,2,1,2,2,2,0,2,2,1,0,0,2,2,2,1,1,"
    "2,0",
    ",2,0,0,1,1,2,1,1,2,0,0,1,0,1,1,2,1,1,0,0,0,2,1,0,0,1,1,2,2,0,2,2,1,1,0,1,1,2,2,0,1,1,1,0,0,1,"
    "0,1",
    ",0,0,1,1,0,1,2,0,0,0,0,0,0,2,1,0,0,0,1,1,1,1,1,1,0,0,0,0,2,0,1,1,0,0,2,1,2,0,2,0,2,0,1,2,2,1,"
    "2,0",
    ",2,0,2,1,0,0,1,2,0,0,2,1,0,0,0,0,1,0,1,1,0,0,2,0,2,2,2,2,1,0,0,1,1,0,2,2,2,0,1,0,0,1,0,0,1,1,"
    "1,1",
    ",0,1,0,1,2,0,0,0,2,2,1,2,0,1,0,1,0,1,2,2,1,1,1,2,2,2,1,0,0,2,0,0,0,0,2,0,0,1,1,2,2,2,1,1,0,0,"
    "0,1",
    ",0,1,2,0,0,0,1,0,0,2,2,2,0,1,2,2,0,0,1,1,1,0,0,2,1,1,1,0,1,0,0,1,1,2,2,0,0,1,0,2,1,0,0,0,0,2,"
    "1,2",
    ",2,2,0,1,2,2,1,1,2,2,2,0,0,1,0,1,1,0,1,1,2,1,1,0,2,2,2,1,1,2,0,1,0,1,1,2,2,0,0,2,1,2,1,0,2,2,"
    "1,0",
    ",2,1,0,1,2,2,0,0,2,2,1,0,1,1,1,0,2,1,0,2,1,0,1,1,1,0,1,2,2,2,0,2,0,0,1,1,1,0,0,0,1,0,2,1,1,1,"
    "0,2",
    ",1,0,2,1,0,2,1,1,1,1,0,1,2,1,2,1,2,0,1,1,1,1,1,1,2,2,2,1,2,0,2,1,1,1,0,1,2,0,1,2,1,2,0,2,2,2,"
    "2,2",
    ",1,2,2,0,0,1,0,0,2,1,1,1,2,2,2,1,1,0,2,1,2,0,2,0,2,2,0,1,0,1,1,1,1,0,2,2,1,1,2,2,0,1,1,0,1,0,"
    "1,0",
    ",2,2,1,1,0,1,1,1,2,2,2,0,1,1,0,0,1,1,1,0,1,1,0,2,0,0,0,1,1,0,0,1,2,1,2,1,1,0,0,2,1,2,2,1,0,1,"
    "2,0",
    ",1,2,1,2,1,2,2,2,1,1,1,0,1,0,2,2,0,0,2,0,2,2,0,2,0,1,2,1,1,1,1,2,2,0,0,0,2,0,1,0,1,1,0,1,1,1,"
    "2,1",
    ",0,1,0,0,2,2,0,0,1,1,1,1,0,1,2,2,2,2,1,2,1,2,1,2,2,2,0,1,1,2,2,0,2,0,0,1,1,0,1,2,0,1,1,1,2,2,"
    "0,2",
    ",1,0,1,0,0,0,2,1,1,2,2,1,0,0,2,2,2,0,2,0,2,2,1,0,1,0,1,1,2,2,1,2,0,2,2,2,2,2,1,2,2,2,1,2,2,2,"
    "1,1",
    ",2,2,2,2,0,2,0,0,0,2,1,0,2,0,0,2,0,1,1,1,1,1,1,2,2,1,2,2,2,2,2,1,0,1,2,2,1,0,2,1,2,1,2,0,0,0,"
    "2,2",
    ",2,0,2,0,1,1,0,1,2,2,1,2,2,1,0,1,1,1,1,2,2,1,1,0,1,2,1,2,1,1,1,2,1,0,2,0,1,0,0,1,1,0,1,0,2,1,"
    "1,1",
    ",0,2,2,0,0,0,1,1,1,2,2,1,0,2,2,1,2,0,2,0,0,2,1,2,0,0,0,1,0,2,1,1,0,2,1,0,0,2,0,1,1,0,1,2,2,1,"
    "2,1",
    ",1,0,1,1,2,2,0,1,0,2,2,2,0,0,2,1,2,0,2,1,0,1,0,1,1,0,0,0,0,0,2,2,0,2,0,0,2,0,0,2,1,2,0,0,1,0,"
    "1,1",
    ",0,1,0,0,1,2,1,0,1,2,0,0,1,0,2,2,2,2,0,2,2,2,2,1,2,1,2,2,0,1,0,2,0,2,1,2,1,2,2,2,0,0,1,2,1,0,"
    "0,2",
    ",0,1,1,1,1,0,1,0,2,1,1,1,0,0,0,0,1,1,1,1,1,1,2,2,2,0,2,1,2,1,2,1,0,2,2,2,0,1,2,0,0,1,0,2,0,1,"
    "1,0",
    ",1,0,2,1,0,2,0,0,0,0,0,0,2,2,2,1,2,0,2,2,2,2,0,2,1,0,0,0,2,2,0,0,2,0,2,0,2,0,0,2,2,0,1,0,2,0,"
    "0,0",
    ",0,2,2,0,0,0,1,0,0,2,2,0,1,0,0,2,0,1,2,1,2,0,2,2,1,2,2,2,1,1,0,1,1,1,0,1,2,1,2,0,2,1,0,2,0,0,"
    "0,1",
    ",0,2,0,1,2,0,0,1,2,1,2,0,0,1,2,0,1,1,0,2,0,0,2,1,2,0,2,0,0,0,0,1,1,0,1,0,2,1,0,0,2,0,1,0,1,0,"
    "2,1",
    ",1,2,2,1,1,1,1,1,2,0,2,2,1,0,1,1,1,1,1,0,0,1,1,0,2,1,0,2,1,0,2,1,2,2,0,2,2,2,2,1,0,1,1,1,0,0,"
    "0,2",
    ",2,0,0,1,0,0,1,1,0,0,0,2,2,2,0,1,0,2,0,2,1,2,0,2,1,2,0,2,0,0,2,2,0,0,1,1,2,2,0,0,0,0,0,2,1,0,"
    "0,0",
    ",0,0,1,2,0,2,2,1,2,2,1,0,1,0,0,2,0,1,0,1,1,2,1,2,2,1,2,1,0,1,1,0,0,1,2,0,2,0,0,1,0,1,0,2,0,1,"
    "0,1",
    ",2,0,1,0,2,1,1,0,2,0,2,2,0,1,1,2,0,1,1,1,2,2,0,0,2,2,2,0,2,1,2,0,0,1,0,0,0,0,1,1,1,0,1,0,0,0,"
    "0,1",
    ",0,1,1,2,1,2,0,0,2,2,2,2,1,0,0,1,2,1,1,2,1,1,1,0,2,1,1,1,1,1,0,2,0,0,2,1,2,2,2,2,0,1,1,2,1,1,"
    "0,0",
    ",0,0,2,1,0,0,1,1,1,1,2,1,0,0,2,1,0,0,0,0,2,2,2,0,2,1,0,1,0,0,2,0,1,1,2,0,1,1,2,1,1,0,0,2,2,0,"
    "2,1",
    ",1,1,1,0,1,2,2,0,0,2,0,0,0,1,1,0,1,0,0,0,0,1,2,2,2,2,2,1,0,1,0,1,2,0,0,1,0,1,0,0,1,2,2,1,2,2,"
    "1,0",
    ",0,0,0,0,0,1,2,1,0,1,2,1,1,0,0,2,2,1,0,2,2,1,2,1,1,0,1,1,0,1,0,1,2,2,1,1,1,1,2,1,0,1,1,0,0,2,"
    "2,0",
    ",2,0,1,1,0,2,0,0,0,2,1,2,0,0,2,1,1,0,0,1,0,1,2,2,0,1,1,0,2,0,0,0,2,0,1,1,2,0,2,1,0,0,2,2,2,0,"
    "2,0",
    ",2,0,1,0,2,1,0,0,2,2,1,2,1,1,1,2,1,2,1,2,0,2,1,1,1,2,1,2,2,1,0,1,1,2,1,1,0,2,0,1,1,2,0,2,0,2,"
    "2,1",
    ",1,0,1,1,2,0,2,1,1,0,2,2,2,1,2,1,2,0,1,2,2,1,2,2,2,0,0,0,0,1,1,0,1,2,0,1,2,0,0,2,1,1,0,0,0,1,"
    "0,0",
    ",2,0,0,0,1,0,2,0,2,0,0,2,0,1,2,1,0,0,0,2,2,0,0,1,1,0,2,1,0,0,1,1,1,1,2,0,1,2,2,1,1,2,2,0,1,0,"
    "0,0",
    ",2,0,0,2,2,1,2,1,1,0,2,2,2,2,1,0,0,2,2,0,1,0,1,1,2,2,0,1,0,1,2,1,0,0,2,0,2,0,0,2,2,1,0,0,0,0,"
    "2,2",
    ",0,0,1,0,2,0,0,0,1,0,1,1,2,2,0,0,0,2,2,0,0,0,2,2,2,1,2,1,0,2,0,1,2,1,1,2,1,0,1,1,0,1,1,1,2,1,"
    "1,1",
    ",1,1,0,1,1,2,0,1,2,2,1,2,1,1,1,0,2,0,0,2,2,0,1,1,1,1,1,2,0,2,1,2,2,0,2,0,0,0,0,2,0,2,2,2,0,1,"
    "0,1",
    ",1,0,0,1,2,2,1,0,2,2,1,1,1,2,2,2,1,2,0,1,0,0,2,1,1,0,1,0,0,0,2,0,2,2,2,0,2,0,2,0,1,1,2,2,0,0,"
    "0,0",
    ",1,2,2,2,0,2,0,1,0,1,1,1,1,0,0,0,2,0,0,0,1,1,1,0,2,2,2,0,1,1,1,2,1,0,1,1,2,0,1,0,0,2,1,2,1,1,"
    "0,2",
    ",2,1,2,2,2,1,1,1,1,2,2,1,1,2,1,2,0,1,1,1,2,2,2,0,1,0,0,0,1,0,0,0,0,0,1,1,0,2,0,0,0,1,2,1,1,1,"
    "1,0",
    ",0,1,2,0,2,2,0,1,1,1,2,2,1,1,0,1,2,2,1,2,2,0,0,2,1,1,2,1,2,1,0,0,1,2,1,2,2,2,1,2,1,1,1,0,2,1,"
    "2,1",
    ",0,1,1,2,1,2,0,1,0,1,1,1,2,2,2,2,1,0,1,0,0,2,0,0,2,2,2,0,0,2,0,2,2,1,1,1,2,0,2,1,1,2,2,0,1,0,"
    "2,1",
    ",2,2,2,0,0,0,2,2,0,2,2,0,0,0,0,0,2,2,1,0,2,1,2,2,1,2,1,2,0,1,0,0,0,2,1,0,0,2,1,2,2,0,1,1,2,1,"
    "0,1",
    ",2,1,1,0,0,0,0,0,2,1,2,0,0,2,1,0,2,0,2,0,1,1,0,1,0,0,1,1,0,2,0,1,1,0,0,1,2,2,2,0,1,1,0,2,2,2,"
    "0,0",
    ",0,1,0,2,0,0,1,2,1,0,1,1,2,2,1,2,1,0,0,1,2,2,0,2,2,0,2,2,0,1,0,1,0,1,1,2,2,2,0,1,0,2,2,0,0,1,"
    "0,1",
    ",2,2,1,0,0,1,0,2,0,0,0,2,1,1,0,0,2,1,1,0,0,1,2,2,0,0,0,0,2,2,0,1,1,2,0,2,2,1,2,0,2,2,2,0,2,1,"
    "0,1",
    ",1,0,1,1,1,2,2,2,0,2,2,0,0,1,2,0,2,0,1,0,0,2,1,1,2,1,2,1,1,1,2,1,2,0,2,1,2,2,2,2,1,2,2,0,0,2,"
    "2,2",
    ",1,0,0,1,0,2,2,1,0,1,2,2,0,1,0,0,2,1,2,1,2,1,1,2,2,1,0,1,0,0,0,0,1,2,1,1,2,1,1,0,2,1,2,1,2,2,"
    "1,1",
    ",1,0,2,0,0,2,0,2,2,0,1,0,2,2,1,1,1,0,1,0,1,0,2,1,0,0,1,2,2,1,0,0,1,1,1,1,0,2,1,2,1,0,2,2,0,0,"
    "0,1",
    ",2,1,2,2,1,1,0,1,1,1,2,1,1,2,2,0,1,1,1,0,2,0,0,2,2,0,2,2,2,0,0,2,1,1,0,1,1,1,1,2,2,1,1,2,2,0,"
    "0,1",
    ",0,1,1,2,2,0,2,2,0,0,0,1,0,0,0,2,1,2,0,1,2,1,2,1,0,1,1,1,0,2,1,0,1,2,0,1,2,0,0,1,1,0,2,0,0,1,"
    "1,2",
    ",1,2,0,1,1,1,0,0,2,0,1,1,2,2,2,0,0,0,2,1,1,1,0,2,0,2,2,0,2,0,2,2,1,2,1,1,0,1,1,2,2,0,0,1,0,2,"
    "1,1",
    ",0,1,2,1,2,1,0,1,1,0,2,1,0,1,0,2,1,0,1,0,2,2,0,2,0,0,2,0,2,0,1,2,2,0,2,2,1,1,2,0,1,1,0,2,2,1,"
    "2,0",
    ",0,0,0,2,2,1,2,1,1,2,2,0,2,2,0,0,1,1,2,2,2,0,2,1,1,2,2,0,2,1,2,1,1,2,1,1,1,1,0,1,0,2,1,0,1,0,"
    "1,1",
    ",0,0,2,0,0,0,2,0,0,0,2,1,0,2,0,2,0,1,0,0,1,1,0,0,2,2,1,0,0,1,2,2,0,0,0,2,2,2,1,2,1,1,0,2,2,0,"
    "2,2",
    ",2,2,2,2,2,2,2,0,0,0,0,1,0,1,0,0,0,0,2,2,0,1,0,1,0,2,2,1,1,0,0,2,2,1,0,1,0,2,1,0,1,0,0,1,0,1,"
    "1,1",
    ",0,2,2,1,1,0,2,2,1,2,0,0,2,2,1,1,1,2,2,1,0,2,1,0,2,1,1,2,1,2,0,2,2,1,1,2,1,0,1,2,0,0,0,1,2,2,"
    "0,2",
    ",0,2,0,2,2,0,2,0,1,0,0,2,2,2,1,1,2,1,1,0,0,0,0,2,0,0,1,0,2,0,0,0,1,1,1,1,1,0,2,1,0,1,0,0,2,0,"
    "2,1",
    ",1,1,0,0,1,1,2,2,0,2,0,2,1,1,0,0,2,2,1,0,0,1,0,0,0,2,1,2,1,2,2,0,0,0,1,2,0,0,1,1,1,0,0,1,2,1,"
    "1,1",
    ",2,1,1,1,1,2,2,2,0,1,0,1,1,2,2,1,1,2,0,2,0,2,1,1,1,0,0,2,2,2,0,1,1,2,2,2,1,1,0,2,2,1,2,0,0,0,"
    "2,2",
    ",1,0,1,1,0,1,2,2,2,2,0,1,0,1,0,1,2,0,2,2,0,2,1,0,0,1,0,0,2,0,1,1,1,2,0,2,2,0,2,0,1,0,1,0,1,1,"
    "0,2",
    ",0,1,2,1,1,0,2,0,0,1,0,0,1,2,0,2,1,1,2,2,1,0,2,0,0,1,1,1,1,2,2,2,1,2,1,1,2,1,0,2,2,1,0,2,2,0,"
    "0,1",
    ",2,2,2,2,2,2,1,0,2,2,1,1,1,0,0,2,2,1,2,0,0,2,2,2,1,0,2,1,2,0,1,0,0,0,2,2,0,1,1,1,0,0,0,1,0,1,"
    "0,1",
    ",0,2,2,0,0,0,0,1,1,0,1,2,0,2,0,2,1,1,2,2,2,1,1,0,1,0,2,1,1,1,1,2,1,2,1,0,0,2,0,0,2,1,1,1,2,1,"
    "1,2",
    ",2,1,1,1,1,2,1,0,1,0,0,2,0,2,0,2,0,1,0,0,1,2,0,1,0,1,2,1,1,2,2,1,0,1,0,2,1,1,2,0,0,2,0,1,1,0,"
    "2,1",
    ",2,2,0,2,1,0,1,1,2,1,1,1,1,1,2,2,2,0,0,0,0,1,0,2,1,1,1,0,1,2,0,1,0,2,1,2,1,2,1,0,0,0,2,2,0,0,"
    "1,1",
    ",0,2,0,0,2,2,0,2,1,1,2,2,1,0,2,2,0,0,0,0,1,2,1,0,1,0,2,1,2,1,0,1,2,0,0,1,1,1,0,0,0,0,2,0,1,2,"
    "0,1",
    ",0,1,0,0,0,1,2,1,1,2,1,2,2,1,2,1,2,2,0,0,1,2,0,1,1,2,2,0,2,2,1,2,0,2,1,2,0,2,2,2,2,1,0,1,0,1,"
    "1,0",
    ",2,2,2,2,2,1,0,2,1,2,0,2,0,2,1,0,2,2,0,2,2,1,1,1,2,1,2,2,0,2,2,1,1,0,1,2,0,2,0,0,1,1,0,0,0,2,"
    "2,2",
    ",2,1,0,1,2,0,2,2,0,0,0,2,0,0,0,0,2,0,0,2,2,1,2,0,2,0,0,1,2,2,0,1,2,1,0,2,2,0,0,2,0,0,0,1,2,2,"
    "2,1",
    ",2,0,2,0,0,0,2,0,2,2,1,0,2,2,2,0,2,2,1,0,2,1,0,0,1,0,2,1,2,1,1,1,0,2,2,2,1,2,1,0,2,1,1,2,1,2,"
    "1,2",
    ",0,0,1,2,1,0,0,0,1,0,0,1,2,1,0,1,0,0,2,0,1,2,1,0,2,0,1,2,0,1,2,1,0,2,0,2,0,1,1,0,1,0,0,2,0,0,"
    "2,2",
    ",0,2,1,0,1,1,1,1,0,1,1,0,1,1,2,1,1,1,0,1,0,2,0,0,2,1,0,0,0,2,1,0,0,2,2,1,0,0,2,1,1,1,2,2,1,1,"
    "1,0",
    ",2,1,0,1,0,0,2,0,1,2,1,0,0,0,0,2,2,0,0,2,0,1,2,2,2,0,1,2,1,2,1,2,0,0,2,2,2,1,2,0,1,0,2,2,2,2,"
    "0,0",
    ",1,1,0,1,1,2,2,2,1,0,0,0,0,2,1,2,2,2,1,1,2,0,2,1,2,1,1,0,1,1,1,2,1,2,0,2,1,1,0,1,1,1,2,1,0,2,"
    "1,0",
    ",1,1,1,1,0,0,2,0,1,1,1,2,0,0,1,2,0,0,0,0,2,2,2,1,0,1,0,1,0,1,2,2,0,1,1,0,2,1,2,1,2,1,1,0,1,0,"
    "0,1",
    ",0,1,0,1,0,1,2,2,1,2,2,1,0,2,0,1,1,1,1,1,1,1,1,2,2,1,2,2,1,1,1,2,0,1,1,1,2,2,0,2,2,0,1,1,0,1,"
    "1,2",
    ",0,2,0,1,0,2,2,2,2,1,0,2,1,0,0,2,0,1,2,1,0,0,2,0,2,0,1,1,1,1,2,2,2,1,1,2,2,1,0,1,2,2,0,1,1,1,"
    "1,1",
    ",2,2,2,1,2,1,2,2,1,0,2,1,2,2,2,2,0,0,0,2,0,1,0,0,1,1,2,0,2,2,2,0,2,2,1,0,2,1,2,1,0,2,1,1,1,1,"
    "0,2",
    ",2,1,1,0,1,0,2,2,0,1,2,1,2,2,0,0,1,2,1,1,1,2,0,1,2,0,0,0,0,1,0,2,2,1,0,0,0,0,1,0,1,1,0,0,2,2,"
    "0,1",
    ",1,1,1,0,2,2,1,0,1,1,1,1,0,0,1,1,1,1,1,1,2,2,2,0,2,2,1,1,2,0,1,2,1,1,0,2,1,0,2,1,2,1,1,2,2,0,"
    "1,1",
    ",0,2,0,0,2,2,2,0,1,0,1,2,2,1,0,0,2,0,0,1,2,0,1,1,1,2,2,1,1,0,2,2,2,2,0,2,2,2,1,0,1,1,1,0,1,2,"
    "2,1",
    ",1,2,0,2,1,1,2,0,1,1,1,1,0,1,0,1,1,1,2,0,0,1,1,0,0,2,2,1,2,0,2,0,2,0,2,1,2,0,1,2,0,0,0,2,2,1,"
    "1,1",
    ",1,1,1,1,2,0,1,1,2,1,2,0,2,1,1,1,0,0,0,0,2,2,2,0,2,2,0,1,0,1,1,2,1,2,2,0,0,0,0,2,2,1,2,0,0,2,"
    "0,2",
    ",1,1,1,1,2,0,0,0,0,2,1,2,2,0,0,0,1,1,1,0,1,1,2,1,2,1,2,0,1,0,2,0,2,1,2,0,0,2,0,2,2,2,0,1,0,0,"
    "2,0",
    ",2,0,2,2,2,2,0,2,0,2,2,0,0,1,0,2,0,1,2,0,1,1,1,0,1,0,2,1,0,0,1,0,2,0,1,2,2,1,1,2,0,2,1,0,1,1,"
    "2,2",
    ",0,1,2,2,2,1,2,0,1,2,2,1,1,0,2,1,1,0,0,0,1,1,0,1,1,0,2,0,0,2,0,2,2,0,0,0,2,2,0,1,2,0,1,2,0,1,"
    "2,0",
    ",0,0,0,0,0,2,1,1,2,0,1,1,1,1,2,2,1,0,1,1,1,1,1,1,0,1,1,1,0,1,0,1,2,1,0,2,1,1,2,0,0,1,2,1,2,0,"
    "0,2",
    ",1,0,0,2,0,0,1,0,0,0,2,2,2,1,2,0,2,1,0,0,1,0,2,2,2,1,1,1,1,1,2,1,0,2,1,2,0,0,1,0,2,1,1,1,0,0,"
    "2,0",
    ",2,1,0,1,1,0,0,1,2,1,1,0,2,2,0,1,0,0,0,1,0,1,1,2,1,1,0,2,0,0,0,1,2,2,2,1,1,0,2,1,2,2,1,1,1,0,"
    "0,0",
    ",1,1,2,1,0,2,2,1,2,0,2,1,1,0,0,1,1,1,2,1,1,1,2,2,1,1,1,0,1,2,0,1,1,1,2,0,1,1,2,1,1,1,0,2,0,0,"
    "1,2",
    ",0,0,2,2,1,1,0,2,1,2,2,0,0,1,1,2,1,0,2,2,2,1,1,1,2,1,0,0,0,1,2,0,2,2,1,0,1,2,1,0,0,1,1,2,0,2,"
    "2,0",
    ",2,2,1,0,2,2,1,1,1,2,1,1,0,2,2,0,1,0,1,1,0,0,1,1,2,1,2,0,2,1,1,1,2,1,2,1,2,2,0,1,1,0,1,0,2,2,"
    "1,0",
    ",2,1,0,0,0,0,1,0,2,1,0,2,2,1,2,2,2,2,2,0,1,2,2,2,1,1,1,1,0,2,2,2,1,2,2,2,1,1,1,2,1,2,0,2,0,2,"
    "2,2",
    ",0,1,1,0,2,0,0,1,2,0,0,0,2,1,0,0,0,0,2,0,2,2,1,0,0,1,1,2,1,1,2,0,2,0,2,1,1,0,2,0,1,2,2,0,2,0,"
    "2,1",
    ",1,2,1,1,0,0,0,0,0,0,2,2,2,0,2,0,2,2,0,2,1,1,1,0,0,0,1,1,2,1,2,0,2,0,0,2,0,0,2,1,2,0,2,0,1,0,"
    "1,1",
    ",0,0,2,0,0,1,0,1,1,2,1,2,2,0,2,2,0,0,0,0,0,1,1,1,1,1,0,1,1,1,1,1,1,0,2,0,1,1,2,0,1,1,0,0,0,0,"
    "1,2",
    ",1,2,1,0,2,2,1,2,1,1,0,0,1,1,1,0,1,0,1,2,1,2,2,1,2,1,2,0,0,0,2,0,0,1,1,1,2,2,2,0,1,2,2,2,1,2,"
    "1,0",
    ",2,0,2,1,1,2,1,0,0,1,1,0,2,0,0,2,2,1,1,1,2,0,2,2,0,0,2,2,2,1,2,1,2,2,0,1,1,1,2,2,2,1,2,1,1,2,"
    "2,0",
    ",0,1,2,1,1,2,1,1,0,0,0,2,0,2,0,0,0,0,2,2,0,0,1,1,0,1,2,0,0,2,1,0,2,0,1,2,0,1,2,2,2,2,1,2,2,1,"
    "0,2",
    ",2,1,2,1,1,1,2,1,1,1,0,2,2,2,2,2,1,1,0,1,1,1,0,0,1,0,2,0,0,1,1,2,2,0,2,0,1,2,1,1,0,1,2,1,0,1,"
    "1,2",
    ",0,0,1,0,0,2,1,1,0,1,1,2,0,2,1,2,2,2,0,0,0,1,0,2,1,0,1,2,1,0,0,2,0,2,0,0,1,0,2,1,0,1,1,2,2,0,"
    "1,1",
    ",0,1,1,0,0,0,1,0,1,1,0,2,1,2,2,0,2,0,0,1,1,0,0,2,0,1,2,2,0,2,2,2,1,0,0,0,0,0,1,0,2,2,1,0,1,0,"
    "1,0",
    ",0,1,0,0,0,2,2,1,1,1,2,0,0,0,2,0,1,2,0,2,1,2,0,1,2,1,1,2,2,0,1,2,1,0,0,0,0,1,1,0,0,1,1,1,2,2,"
    "1,0",
    ",1,1,1,2,2,1,1,2,0,0,2,2,0,2,1,0,2,1,1,1,0,0,1,2,2,0,1,2,2,0,1,1,2,0,0,2,2,0,1,1,2,0,0,1,2,1,"
    "1,2",
    ",1,2,2,0,1,0,1,0,1,1,0,1,1,0,2,2,0,2,1,2,2,2,0,0,0,0,0,1,1,2,1,0,2,0,0,2,0,0,1,1,0,0,2,0,0,0,"
    "1,0",
    ",1,2,1,2,0,1,2,1,0,0,1,1,1,1,0,1,0,1,1,2,0,2,2,2,1,1,2,1,0,0,2,0,2,2,0,0,1,1,2,2,2,0,0,0,0,0,"
    "0,0",
    ",1,1,2,2,0,2,0,0,1,0,2,0,1,2,1,1,0,2,1,0,0,1,1,1,2,0,2,1,2,2,2,1,1,1,2,2,2,2,2,0,1,0,2,0,1,1,"
    "0,1",
    ",1,2,1,2,0,2,1,1,1,1,1,1,1,0,1,1,1,2,1,1,2,0,2,1,2,1,0,0,0,2,0,1,0,2,2,0,0,1,1,0,1,1,2,2,0,1,"
    "0,2",
    ",0,1,2,1,1,2,1,2,0,1,0,0,1,2,0,0,1,0,1,2,0,0,2,2,1,1,1,1,1,0,0,0,1,2,0,1,2,1,2,0,1,1,2,1,2,2,"
    "2,1",
    ",0,2,1,0,0,2,1,0,2,1,2,0,1,1,1,0,2,0,1,1,2,0,0,2,1,1,0,2,1,1,2,2,1,0,0,1,2,2,2,1,0,1,0,1,0,1,"
    "1,2",
    ",2,1,2,0,0,2,2,1,2,2,0,1,0,0,2,1,2,2,0,0,2,0,2,0,1,1,2,2,0,0,0,1,1,0,0,1,2,1,2,1,1,1,2,1,1,0,"
    "1,0",
    ",0,2,0,2,1,0,0,2,1,1,0,1,2,0,0,1,2,2,1,2,0,2,2,1,2,0,0,0,0,2,1,0,1,2,1,1,1,1,0,2,0,2,0,0,1,0,"
    "1,2",
    ",2,0,2,2,1,1,2,0,1,2,2,1,1,1,2,2,2,2,0,1,0,1,0,0,2,0,0,2,1,2,2,1,2,2,1,0,2,2,2,2,0,1,0,0,1,1,"
    "2,0",
    ",2,0,2,2,2,2,0,2,0,2,1,1,1,0,1,0,2,0,2,0,1,0,2,2,1,0,1,2,2,1,1,0,2,2,2,1,0,0,0,1,0,0,1,2,2,0,"
    "1,1",
    ",2,0,1,1,0,1,2,0,0,0,2,2,2,2,1,2,1,0,0,1,2,1,2,1,1,0,1,0,2,0,1,1,1,0,0,0,2,0,1,2,0,2,0,0,1,0,"
    "2,1",
    ",0,1,0,1,1,0,2,0,1,2,1,2,2,0,1,0,1,2,1,1,2,2,0,1,0,1,0,0,2,2,0,2,0,0,2,1,0,2,0,0,2,2,2,1,2,0,"
    "0,2",
    ",2,1,0,2,2,0,1,1,2,0,1,1,2,1,0,0,0,2,0,2,2,1,2,2,2,1,2,1,0,0,2,1,1,2,1,0,2,1,2,1,1,1,1,1,2,0,"
    "0,1",
    ",0,0,0,2,0,0,1,0,2,2,2,2,0,1,1,2,1,1,0,1,2,2,2,2,1,2,2,0,0,0,1,2,1,2,0,1,1,1,2,1,2,1,1,1,2,1,"
    "2,2",
    ",2,0,0,1,0,2,2,1,0,1,2,1,1,2,0,1,1,0,1,1,0,0,2,2,1,1,1,1,0,2,2,2,1,0,0,0,2,1,0,2,2,2,0,0,2,2,"
    "2,1",
    ",0,0,1,0,1,2,1,1,1,1,0,2,2,1,0,0,2,1,2,2,1,2,1,2,1,1,1,0,1,2,0,2,0,0,2,0,2,0,1,1,1,2,0,0,2,0,"
    "2,1",
    ",0,0,2,1,0,2,2,0,0,1,2,2,0,2,1,2,0,2,2,2,0,1,2,1,0,2,0,1,0,2,0,0,2,0,1,0,1,0,1,1,2,1,2,2,2,0,"
    "1,0",
    ",2,0,2,2,0,2,1,1,2,0,0,2,0,1,1,1,1,1,0,2,2,0,1,0,1,1,1,0,0,1,2,2,1,0,1,0,0,1,1,2,2,1,1,0,2,1,"
    "0,2",
    ",1,2,0,2,2,0,2,2,2,1,1,0,0,0,2,2,1,1,2,0,1,0,0,0,2,0,1,0,0,0,1,1,1,2,1,1,1,2,2,2,0,2,0,0,1,2,"
    "1,0",
    ",2,1,2,2,2,1,1,1,1,1,0,1,2,0,2,2,1,2,2,1,1,1,2,2,1,2,0,1,0,1,0,2,0,0,2,0,1,1,0,2,1,1,2,2,2,2,"
    "1,2",
    ",1,0,2,2,1,0,2,1,0,2,2,1,1,0,1,0,0,0,0,1,0,1,1,0,0,2,1,0,1,2,2,1,0,0,0,1,0,1,1,1,2,2,0,0,2,1,"
    "2,1",
    ",0,2,0,0,1,2,1,1,0,0,1,2,2,2,0,1,1,0,2,1,1,2,1,1,1,1,1,0,0,1,2,2,1,0,2,0,2,1,0,2,0,2,2,1,1,2,"
    "2,0",
    ",1,1,0,0,1,2,2,1,1,1,2,0,1,2,1,2,1,2,1,1,2,1,0,0,2,2,2,0,0,2,1,1,2,0,1,2,2,2,0,1,2,0,0,2,0,2,"
    "1,1",
    ",0,1,0,2,0,1,1,0,0,1,1,0,1,1,2,2,1,2,1,1,2,2,0,1,1,2,1,2,2,0,0,2,2,2,2,2,2,1,2,1,2,2,0,2,0,0,"
    "1,0",
    ",1,1,2,1,0,1,0,0,0,2,0,2,2,1,1,2,2,0,2,2,1,0,0,1,2,0,1,2,0,0,0,1,1,2,1,2,2,2,0,1,1,1,2,1,0,1,"
    "0,1",
    ",2,1,2,0,1,1,0,0,0,0,0,2,2,2,1,0,2,0,1,2,1,1,0,0,0,2,0,1,0,2,0,2,0,0,2,2,2,2,0,2,2,0,2,2,1,2,"
    "2,0",
    ",1,1,1,2,0,0,1,2,2,0,0,0,2,1,0,2,2,2,1,2,2,2,2,1,1,0,1,1,0,0,2,0,2,2,1,2,0,0,0,0,1,2,2,2,2,1,"
    "1,1",
    ",1,2,1,1,2,2,0,0,2,2,0,0,1,1,0,2,0,2,2,0,1,0,0,0,1,0,2,1,0,0,1,0,0,1,1,2,0,1,0,1,0,2,2,2,1,2,"
    "1,0",
    ",0,2,1,2,0,2,1,2,2,0,2,1,0,2,0,1,0,1,2,0,2,0,1,0,2,0,2,2,2,1,0,1,0,1,1,2,1,0,1,2,1,0,1,0,0,2,"
    "0,2",
    ",0,0,0,0,1,0,0,0,1,0,0,2,1,0,1,1,0,1,1,2,0,2,0,0,2,1,1,0,2,2,0,0,0,1,0,2,1,0,2,2,1,1,2,1,0,0,"
    "0,1",
    ",2,1,0,0,2,0,1,0,0,1,2,1,1,1,1,2,0,1,1,0,2,1,1,1,2,1,2,1,0,1,2,0,1,1,1,1,2,0,2,1,2,0,0,1,0,1,"
    "0,0",
    ",0,1,1,2,0,0,2,0,1,2,2,2,2,0,1,2,0,2,2,2,0,0,0,1,1,1,2,0,2,1,1,1,0,1,1,2,2,2,2,2,1,2,1,0,0,0,"
    "0,0",
    ",1,0,1,0,2,2,2,1,0,2,2,2,2,1,2,0,1,2,0,1,2,1,0,0,0,1,0,0,0,0,2,0,2,2,2,1,2,0,0,2,0,2,0,1,2,2,"
    "1,0",
    ",2,0,1,2,0,2,1,0,0,2,1,1,0,1,1,1,2,2,1,0,2,1,2,1,1,0,0,2,1,1,2,1,2,2,1,2,2,1,1,2,0,1,2,0,2,2,"
    "0,1",
    ",2,0,0,2,0,0,1,1,2,1,1,0,2,2,2,2,2,2,0,2,0,0,0,0,2,0,1,0,2,1,1,2,2,0,0,1,1,2,2,1,1,2,0,1,0,1,"
    "2,0",
    ",2,1,2,0,0,2,2,2,1,2,2,0,0,1,1,1,1,0,1,0,1,2,2,2,2,1,0,0,0,2,0,1,2,2,1,1,0,2,0,2,2,0,2,1,0,0,"
    "0,0",
    ",0,0,0,2,0,0,0,0,2,1,1,0,1,2,2,2,1,0,1,0,1,0,0,0,2,0,2,1,1,0,0,1,1,2,0,2,0,2,1,1,1,2,0,2,2,0,"
    "1,0",
    ",0,1,2,1,0,2,0,0,1,1,1,2,2,0,1,2,2,2,1,0,0,0,0,1,1,0,2,0,2,2,1,1,2,0,2,1,2,0,2,0,0,0,0,2,2,2,"
    "0,1",
    ",2,2,1,1,1,2,1,2,2,2,0,0,0,1,1,1,1,0,1,2,0,0,1,2,2,2,1,1,0,2,2,2,2,1,0,1,0,0,2,2,0,2,0,0,0,0,"
    "0,1",
    ",1,0,1,0,0,0,1,1,1,1,2,0,0,1,1,1,1,1,2,2,1,1,2,0,0,0,1,1,0,1,1,0,0,0,0,2,1,1,1,0,0,2,1,1,0,1,"
    "1,0",
    ",1,2,2,1,2,1,2,0,0,1,1,0,1,0,0,0,2,0,1,2,1,1,2,1,0,1,2,1,0,2,1,1,1,2,2,0,1,0,1,2,1,2,1,1,1,1,"
    "1,2",
    ",0,2,1,1,2,2,0,0,0,1,0,0,2,0,1,2,1,1,2,2,0,1,2,2,2,2,0,0,1,1,0,2,1,2,0,0,0,1,0,1,2,2,0,0,2,0,"
    "2,2",
    ",1,1,0,0,1,1,0,1,0,0,1,0,2,1,0,0,0,2,2,2,0,2,0,0,1,1,1,0,2,2,1,2,2,1,2,1,1,2,1,2,1,0,0,2,2,0,"
    "0,2",
    ",2,0,2,0,2,2,1,1,1,2,2,2,0,1,1,1,1,0,2,0,0,1,0,1,2,2,2,0,2,1,1,2,1,2,1,2,2,2,1,0,0,0,0,2,2,2,"
    "0,1",
    ",1,1,2,2,2,1,2,0,1,2,2,2,1,0,1,0,2,2,2,1,2,0,2,2,2,2,2,0,2,1,1,0,0,1,0,1,2,0,2,1,0,0,2,1,0,1,"
    "2,2",
    ",0,1,0,0,2,0,0,2,2,1,0,0,0,0,2,2,1,2,1,0,2,0,1,2,0,0,1,0,2,0,2,0,1,0,2,0,2,2,1,1,1,2,0,0,2,1,"
    "1,2",
    ",1,2,1,2,2,1,0,1,0,2,0,0,2,2,2,1,2,0,0,0,1,1,2,2,1,2,0,2,2,2,0,2,1,0,0,0,1,0,2,0,1,0,2,0,1,1,"
    "1,0",
    ",2,2,0,2,1,2,2,2,1,1,2,1,2,1,0,1,0,2,1,0,2,0,1,0,0,2,0,0,2,0,2,2,1,0,0,1,1,0,1,1,0,0,0,2,2,2,"
    "1,0",
    ",1,1,0,1,2,0,1,1,0,1,2,2,1,1,2,0,2,2,2,1,2,0,0,2,1,2,0,1,2,0,0,2,0,2,1,1,2,2,0,2,1,2,2,0,0,0,"
    "0,2",
    ",1,0,1,1,1,1,2,2,1,1,1,0,0,2,0,0,1,2,2,0,1,2,1,1,0,0,0,1,0,1,0,1,1,1,0,1,0,1,2,1,0,1,2,2,1,2,"
    "0,2",
    ",1,1,0,0,0,2,2,0,1,2,0,0,1,2,0,2,1,1,1,1,1,2,0,0,0,1,0,1,2,1,2,1,0,1,1,2,0,1,0,1,0,1,0,1,0,2,"
    "1,2",
    ",0,2,0,1,1,0,0,2,0,1,0,2,0,2,0,2,2,0,1,1,1,0,1,0,0,1,0,2,0,1,0,1,2,0,1,2,1,2,0,1,1,1,0,1,2,1,"
    "0,2",
    ",0,0,0,1,0,0,2,2,1,2,0,1,1,0,0,1,2,0,0,1,1,1,2,2,0,0,0,0,1,1,0,1,1,1,2,2,2,2,2,2,0,1,0,2,0,0,"
    "0,1",
    ",1,1,0,0,0,0,1,2,2,0,0,1,2,0,0,1,1,0,0,1,1,0,2,1,0,2,2,1,0,1,1,0,1,1,1,2,1,2,2,0,2,2,0,1,1,2,"
    "1,1",
    ",0,0,0,2,1,0,0,2,0,1,1,2,2,1,0,0,2,0,0,1,0,2,0,1,0,0,0,0,2,0,0,0,1,1,0,2,2,2,0,1,0,1,0,1,1,1,"
    "2,2",
    ",2,0,0,1,0,1,0,0,0,2,2,0,0,2,2,1,1,2,2,2,0,2,1,2,2,0,1,0,2,1,1,1,2,2,2,2,0,2,0,2,0,2,0,1,0,1,"
    "0,0",
    ",1,1,1,2,2,2,2,1,0,0,2,1,0,1,2,0,2,2,1,1,0,2,1,0,1,1,0,1,0,1,1,1,0,2,1,1,2,2,0,0,1,1,2,1,1,2,"
    "2,2",
    ",0,1,1,0,1,1,2,0,0,0,0,1,2,0,2,2,0,2,0,2,0,0,0,0,1,1,2,0,0,1,0,1,2,1,0,0,1,0,0,0,0,2,0,0,2,0,"
    "1,2",
    ",1,0,1,1,2,1,0,1,0,2,1,1,1,1,0,1,2,2,2,1,0,1,0,1,2,1,0,0,1,0,2,1,0,0,2,0,1,0,0,1,1,2,0,1,0,0,"
    "2,1",
    ",2,2,2,1,2,0,0,0,0,2,1,2,2,1,2,0,1,0,1,2,1,1,0,2,2,1,1,2,1,2,1,1,0,2,2,2,2,0,0,2,1,2,1,0,1,2,"
    "1,2",
    ",1,1,0,2,1,1,2,1,0,2,2,2,0,0,2,1,0,0,1,1,0,2,1,0,2,2,0,2,2,0,0,1,0,0,2,2,1,0,1,2,0,1,0,0,0,0,"
    "0,1",
    ",2,0,2,0,0,1,0,0,2,1,2,0,1,2,2,2,2,0,0,1,2,1,1,2,1,2,0,0,1,2,2,2,0,2,1,1,1,2,1,1,1,0,2,0,1,2,"
    "2,2",
    ",0,1,2,1,1,2,1,2,0,2,2,0,0,2,2,2,0,1,0,0,0,2,2,1,1,1,1,1,1,1,0,1,0,1,2,0,0,1,2,0,0,2,2,0,1,0,"
    "2,1",
    ",2,1,2,0,2,0,0,1,1,2,1,0,0,2,1,2,0,1,1,0,0,1,0,2,1,1,2,0,1,1,2,0,0,2,2,1,1,0,0,1,0,0,1,1,1,2,"
    "1,2",
    ",2,2,1,0,1,0,0,0,2,2,0,2,2,2,0,2,0,1,0,2,0,0,1,0,0,0,2,0,2,1,0,2,0,1,0,2,1,1,1,1,2,2,0,0,1,2,"
    "2,1",
    ",2,2,1,1,1,1,2,0,2,1,1,0,1,0,2,0,1,2,2,1,1,1,2,1,0,2,1,0,1,0,2,2,2,1,0,0,2,2,1,0,2,1,2,0,0,2,"
    "2,1",
    ",0,1,2,0,1,0,2,2,0,1,0,2,2,1,2,0,1,0,0,2,2,1,1,0,1,1,1,0,1,0,2,1,1,2,0,1,2,1,1,1,1,0,0,2,1,1,"
    "2,1",
    ",2,0,2,1,2,2,2,0,0,2,2,1,0,1,1,1,1,0,0,2,1,2,1,2,0,2,1,1,2,0,2,1,1,0,0,2,0,0,2,0,0,0,0,0,2,1,"
    "2,1",
    ",0,0,0,2,0,2,2,1,1,1,1,2,2,2,0,2,2,0,2,1,1,2,1,1,0,2,2,1,1,1,2,0,2,0,2,0,2,2,0,0,2,1,2,0,0,0,"
    "1,0",
    ",0,2,1,0,2,1,0,2,1,0,0,0,0,2,1,1,1,1,0,2,1,0,2,1,1,2,1,0,1,1,1,2,2,0,2,1,1,0,1,2,1,1,0,2,1,1,"
    "1,1",
    ",2,0,2,2,0,0,0,2,0,0,1,0,2,0,0,1,2,0,2,1,0,2,2,1,1,0,2,0,0,1,0,2,0,2,2,2,2,1,0,0,1,2,2,2,0,2,"
    "0,0",
    ",1,0,0,1,1,2,2,2,1,1,2,1,0,0,2,1,2,0,1,1,2,1,1,2,0,2,0,2,0,2,1,1,1,1,0,1,1,2,2,1,2,2,2,2,2,0,"
    "2,2",
    ",1,0,0,0,1,0,0,2,0,1,2,0,2,0,1,2,2,0,2,1,1,1,2,0,0,2,0,2,1,1,1,2,1,1,1,1,0,0,2,2,2,1,2,0,0,1,"
    "2,0",
    ",2,0,0,0,0,0,0,2,1,1,0,1,2,2,1,0,2,0,2,2,1,2,1,2,1,1,0,0,1,2,0,2,1,2,0,0,0,0,2,2,0,2,0,0,1,2,"
    "1,1",
    ",1,1,1,1,1,0,2,2,2,0,2,2,2,1,0,1,0,1,1,1,2,2,2,0,1,1,2,2,1,2,2,0,1,2,0,2,0,1,0,0,2,0,0,1,0,2,"
    "0,0",
    ",0,0,2,1,1,0,0,2,0,0,2,2,2,2,2,0,1,1,1,2,0,1,1,0,1,2,0,2,1,1,0,1,1,0,0,0,2,0,2,0,2,2,0,1,0,2,"
    "1,1",
    ",0,1,0,1,0,2,0,2,0,2,0,0,2,2,2,2,0,1,0,2,2,2,1,2,1,0,1,0,1,0,1,2,1,2,0,1,0,0,1,0,0,2,2,2,1,0,"
    "2,1",
    ",0,0,0,1,2,1,0,2,0,0,2,2,1,1,1,0,1,1,0,0,0,0,0,1,2,0,0,0,1,0,0,1,2,0,1,2,1,1,1,1,2,0,0,1,2,1,"
    "0,1",
    ",1,1,1,1,0,1,2,2,2,2,2,1,0,2,0,2,0,1,2,2,0,0,1,0,1,2,1,1,1,0,1,2,2,1,2,2,2,1,1,1,0,0,2,1,1,2,"
    "2,0",
    ",2,1,1,0,2,2,2,1,1,1,0,2,1,1,2,2,0,2,1,1,0,1,1,1,0,2,0,0,1,0,2,0,1,2,0,2,2,1,2,2,2,0,1,2,2,2,"
    "2,0",
    ",1,0,2,2,0,0,1,0,2,0,1,1,0,0,1,1,1,1,1,0,0,0,2,1,2,0,2,2,2,0,1,1,1,2,1,2,1,2,1,0,2,1,0,2,2,2,"
    "1,2",
    ",0,2,0,1,1,1,1,0,0,2,0,2,0,2,1,2,0,2,0,2,2,2,1,0,0,0,2,2,0,1,0,0,2,1,0,1,2,0,2,1,1,1,1,0,0,0,"
    "0,1",
    ",0,0,2,2,1,0,2,0,1,2,1,1,1,2,2,1,0,1,0,1,1,2,1,1,0,0,2,1,0,2,1,0,1,0,0,0,0,1,2,0,2,1,1,0,1,0,"
    "0,0",
    ",2,1,1,0,2,1,1,0,1,1,1,0,1,2,2,0,0,2,1,0,1,2,0,2,1,2,2,0,2,1,1,2,0,2,0,0,1,0,2,2,1,1,0,2,0,1,"
    "1,1",
    ",2,1,2,0,2,2,0,1,2,0,2,0,1,2,0,0,1,2,2,0,0,0,1,0,2,0,2,0,0,2,2,1,1,1,0,1,2,0,1,2,1,0,1,1,0,2,"
    "2,2",
    ",2,2,1,2,0,0,1,1,1,1,0,2,2,2,1,1,0,0,2,2,1,2,2,0,0,0,2,2,1,1,0,1,0,2,1,0,0,2,2,1,1,0,0,2,1,2,"
    "2,2",
    ",0,2,2,0,2,0,0,2,1,2,0,1,0,1,1,1,2,1,2,1,2,1,0,0,0,1,2,1,1,1,0,2,2,0,0,1,1,1,1,1,0,2,0,1,1,2,"
    "1,1",
    ",0,1,2,0,0,2,1,1,2,2,2,1,1,0,1,2,2,0,2,1,1,0,2,2,1,0,0,1,1,1,1,2,1,1,1,1,1,1,1,2,1,2,1,2,0,0,"
    "2,1",
    ",0,2,0,0,0,0,2,2,2,2,1,1,1,1,0,2,1,2,0,2,2,0,2,1,2,0,0,2,1,1,1,2,0,1,0,0,0,1,2,0,2,0,2,2,2,2,"
    "2,0",
    ",1,2,0,1,0,2,2,2,2,1,0,2,0,0,1,1,0,0,2,1,2,2,2,0,1,2,0,0,2,2,2,0,2,0,0,2,2,1,2,2,1,2,2,0,0,0,"
    "0,2",
    ",0,0,2,0,2,2,2,0,0,2,2,1,2,2,2,2,1,0,1,2,2,1,2,1,1,2,1,1,0,1,1,0,2,2,2,1,1,0,1,0,0,0,0,1,2,2,"
    "1,2",
    ",0,0,2,2,1,1,1,1,1,0,2,2,1,0,0,0,2,0,1,2,1,0,1,1,0,0,1,1,0,2,2,2,1,1,2,0,0,2,2,0,2,0,1,1,0,1,"
    "2,0",
    ",2,2,1,2,2,0,1,0,2,2,0,0,1,0,1,2,1,1,1,0,1,1,1,0,2,0,2,2,2,2,2,2,2,2,2,0,0,1,2,2,0,2,1,0,1,1,"
    "0,1",
    ",0,2,1,1,0,1,1,1,2,2,1,2,0,1,1,1,2,2,1,2,1,0,1,2,0,0,2,1,1,1,1,0,2,2,0,0,0,2,2,2,2,1,0,0,0,0,"
    "2,0",
    ",2,2,2,0,1,2,1,2,2,0,2,0,0,2,2,2,1,0,0,0,2,2,1,1,0,0,1,0,1,0,1,1,1,1,2,2,1,0,1,0,1,2,1,0,2,1,"
    "2,0",
    ",1,0,0,1,1,2,1,1,0,0,2,1,0,1,1,1,0,2,0,1,2,2,0,0,0,2,0,2,0,2,0,0,0,2,2,2,2,2,1,2,2,1,2,2,1,2,"
    "2,2",
    ",2,0,1,1,0,2,0,1,2,2,2,1,0,2,0,2,1,0,0,2,1,2,2,2,0,1,2,2,0,1,2,0,1,1,2,2,1,1,2,0,2,2,2,1,2,0,"
    "0,0",
    ",0,2,2,1,2,1,1,1,0,0,0,0,2,2,0,1,2,1,2,0,2,0,2,2,2,2,2,0,1,2,0,2,0,1,1,1,2,1,1,1,0,0,0,2,0,1,"
    "1,1",
    ",0,0,1,0,2,1,2,0,2,1,0,1,0,0,2,2,2,0,2,0,1,2,1,1,1,0,0,1,0,0,2,0,2,2,2,0,0,0,0,0,2,2,1,1,1,0,"
    "1,0",
    ",1,2,0,1,2,1,2,2,1,0,0,2,0,0,0,2,0,2,2,1,2,2,2,1,0,0,1,2,0,2,1,1,1,1,1,0,1,1,2,1,1,1,0,0,1,0,"
    "0,2",
    ",1,2,2,1,0,2,0,2,0,0,0,2,2,2,1,2,2,0,1,0,2,0,1,2,2,0,1,0,0,1,0,0,2,1,0,1,2,0,2,0,0,1,1,1,0,0,"
    "1,1",
    ",0,2,2,0,2,2,1,2,0,0,1,2,0,2,1,0,0,2,1,0,0,1,0,2,2,1,1,2,1,2,0,0,0,0,2,1,2,1,0,0,0,0,2,2,1,2,"
    "0,2",
    ",0,0,0,2,2,1,1,1,2,2,0,0,2,2,1,2,0,2,2,0,1,2,1,0,0,1,1,1,0,1,0,0,1,0,2,0,2,1,0,0,0,1,1,2,2,2,"
    "1,1",
    ",1,0,2,0,2,1,1,1,2,0,1,0,0,0,1,1,0,0,1,2,1,1,1,2,2,0,1,0,1,1,0,2,2,0,0,0,1,0,1,1,0,2,2,0,1,1,"
    "2,0",
    ",2,2,2,1,0,1,1,2,2,2,2,1,1,0,2,2,1,2,0,0,2,0,1,0,1,2,0,2,1,2,1,0,2,0,1,1,0,1,0,1,2,1,0,1,2,1,"
    "2,1",
    ",1,2,2,1,0,2,1,2,1,2,2,1,1,1,1,0,1,2,0,2,2,2,2,0,1,2,2,1,0,1,1,0,0,1,2,0,1,2,1,2,2,1,2,2,2,1,"
    "2,0",
    ",1,1,2,0,2,2,2,1,0,2,0,0,0,2,1,2,2,1,1,0,2,0,0,2,0,0,0,1,2,2,2,0,0,2,2,2,0,2,1,0,1,2,1,1,0,1,"
    "1,2",
    ",1,1,0,1,2,0,1,1,1,1,1,1,1,2,0,1,1,0,2,2,2,0,2,0,2,0,2,0,1,1,1,1,1,2,0,0,0,0,1,2,0,2,0,0,0,0,"
    "2,1",
    ",1,2,0,2,0,0,2,2,2,1,1,0,2,1,2,2,1,0,0,2,0,2,2,2,1,0,0,2,2,0,1,0,1,0,1,1,0,2,0,2,0,2,1,1,2,1,"
    "0,0",
    ",0,0,1,2,1,1,0,2,2,0,0,0,0,0,0,1,1,1,0,2,2,0,1,0,1,0,2,0,0,0,2,1,0,1,1,0,1,1,1,2,2,0,1,2,1,1,"
    "0,2",
    ",1,1,2,2,0,1,2,1,2,0,2,2,2,1,2,0,0,0,2,2,0,0,1,1,0,2,2,2,1,1,0,2,2,0,2,2,0,0,0,1,2,2,0,0,2,1,"
    "0,0",
    ",1,2,2,1,1,1,1,2,1,1,2,1,1,0,0,1,1,0,2,2,2,1,2,2,1,0,2,0,2,2,0,2,1,1,0,0,0,1,2,2,0,2,2,0,0,0,"
    "1,2",
    ",0,1,2,0,0,2,2,2,2,0,1,1,1,1,1,1,2,1,2,1,1,1,0,0,2,1,1,0,2,2,2,0,2,2,0,0,1,1,2,0,2,0,1,2,2,2,"
    "1,2",
    ",2,0,0,0,1,0,1,1,2,0,0,0,2,0,1,1,0,1,0,0,0,1,2,2,0,2,0,2,0,0,1,2,0,1,0,2,1,2,2,1,1,0,2,0,0,2,"
    "1,0",
    ",1,0,1,0,2,1,0,1,1,1,0,2,1,1,0,1,1,0,2,0,2,2,2,0,0,2,1,2,0,2,0,0,0,2,0,2,1,1,2,0,2,2,2,2,2,0,"
    "0,0",
    ",2,0,1,2,0,2,1,1,2,2,0,2,2,2,2,1,2,2,0,2,0,1,0,0,0,2,1,1,1,2,1,0,2,0,2,0,0,2,0,1,2,2,1,2,1,1,"
    "0,0",
    ",2,0,2,0,0,1,1,2,1,2,0,0,2,2,2,0,0,0,0,0,2,0,2,0,0,0,1,2,2,0,1,0,1,1,1,2,2,1,1,1,2,0,1,1,2,1,"
    "2,2",
    ",1,1,2,0,0,2,0,1,2,0,0,0,0,2,2,0,0,2,0,2,2,1,2,0,2,0,2,2,2,0,1,2,0,1,1,1,0,2,2,1,1,1,1,0,0,0,"
    "2,1",
    ",0,0,1,2,1,0,2,0,1,1,0,2,0,0,0,2,2,0,2,2,1,1,0,1,1,2,1,0,1,1,1,0,1,1,0,1,1,1,0,1,2,2,2,2,2,1,"
    "2,0",
    ",0,2,0,2,2,0,1,0,2,2,0,0,2,0,0,2,0,2,0,0,0,0,0,2,0,1,2,0,1,0,0,0,2,0,1,2,0,0,2,1,1,1,0,1,1,1,"
    "0,0",
    ",0,2,1,2,1,2,2,2,2,1,1,1,1,0,0,0,0,0,1,1,0,2,2,0,1,2,1,2,0,2,2,0,0,1,1,0,0,2,1,0,1,0,1,1,1,2,"
    "0,0",
    ",1,0,2,2,1,1,0,0,2,1,0,2,0,2,1,1,2,1,0,0,1,1,0,1,0,2,2,1,2,2,0,1,2,0,0,2,1,1,2,1,2,1,0,2,0,0,"
    "2,2",
    ",1,1,2,2,2,0,1,2,0,2,0,2,1,1,1,0,1,2,1,1,0,2,0,2,0,0,1,1,0,1,0,2,0,2,0,1,1,0,0,1,0,0,0,2,2,0,"
    "1,0",
    ",0,2,1,0,1,2,2,0,2,1,0,1,1,0,2,2,2,1,0,2,2,0,2,0,1,0,2,0,2,0,2,0,2,0,1,1,2,1,0,1,2,2,1,2,2,1,"
    "0,2",
    ",1,1,0,1,2,0,2,0,1,2,0,2,0,2,1,0,1,2,2,1,0,0,0,0,1,2,1,1,2,2,1,0,0,0,1,2,0,1,2,1,2,1,2,2,1,1,"
    "1,1",
    ",1,0,1,0,2,2,1,1,1,2,2,1,1,0,1,0,1,0,0,2,2,2,2,0,2,2,2,2,0,2,2,1,1,2,2,2,1,1,2,1,2,0,0,1,0,2,"
    "0,2",
    ",0,2,1,2,1,1,1,0,0,2,1,1,0,2,0,1,2,2,2,1,0,1,2,2,1,1,0,2,2,0,2,2,1,0,2,1,1,0,0,2,1,1,2,2,0,2,"
    "0,0",
    ",0,2,2,1,0,0,0,1,2,1,0,2,1,2,1,2,1,1,1,1,0,1,2,2,0,2,1,0,1,2,0,0,1,1,2,2,2,0,0,2,0,2,1,1,2,0,"
    "1,2",
    ",0,1,2,0,1,0,0,0,2,0,2,0,0,0,2,1,2,1,0,0,0,2,0,2,2,0,0,2,2,1,0,2,0,2,2,1,1,1,2,2,0,0,1,1,1,0,"
    "0,2",
    ",2,1,2,1,0,2,1,0,0,1,2,2,1,1,2,0,2,1,0,1,0,2,1,0,1,1,0,1,0,2,2,0,0,2,0,0,1,2,0,2,1,0,1,0,1,0,"
    "0,2",
    ",2,1,2,2,1,2,2,1,0,1,2,2,2,0,2,0,0,2,2,2,1,1,2,2,0,2,2,2,1,1,2,2,1,1,2,1,0,0,0,1,2,0,0,2,1,2,"
    "0,2",
    ",2,0,0,1,0,0,0,1,1,1,0,0,0,1,2,1,2,2,0,2,2,1,0,2,2,1,0,2,1,0,1,0,2,1,0,1,1,1,1,0,2,2,2,1,0,2,"
    "0,2",
    ",1,2,2,0,2,0,1,1,1,1,0,2,1,2,0,1,0,2,2,0,1,2,0,2,0,1,0,0,0,2,0,0,2,0,2,0,2,0,2,2,2,1,0,1,2,0,"
    "1,0",
    ",1,0,1,0,0,0,0,2,2,1,0,0,2,0,0,1,0,0,1,2,2,0,0,0,2,1,2,2,1,1,0,2,1,0,0,2,0,0,1,1,1,0,2,2,0,2,"
    "0,2",
    ",1,1,0,2,2,2,1,1,1,2,2,0,1,1,1,0,0,2,0,2,2,0,1,0,0,1,2,2,0,1,2,2,1,1,0,1,1,2,0,2,1,2,2,2,1,2,"
    "1,0",
    ",0,1,1,1,2,1,2,2,2,1,0,0,2,0,0,1,0,0,2,0,2,0,2,1,0,2,0,1,1,2,2,1,2,2,2,2,2,1,1,0,1,0,0,2,1,1,"
    "0,2",
    ",0,1,0,1,1,0,0,1,2,0,0,0,1,1,1,2,2,1,2,0,1,0,0,1,2,2,2,0,2,2,1,2,1,0,2,0,2,2,0,0,2,0,2,2,1,2,"
    "0,1",
    ",0,0,1,1,2,2,2,1,1,2,2,2,0,2,2,2,0,0,1,1,2,0,2,2,2,2,2,2,1,2,2,0,1,0,0,1,2,1,2,0,0,0,2,0,1,0,"
    "1,0",
    ",0,1,1,1,1,2,2,0,0,1,1,2,0,1,2,0,2,1,0,0,1,1,2,0,0,0,1,2,2,0,2,0,2,2,1,1,0,0,1,2,0,2,0,1,0,0,"
    "0,0",
    ",2,0,0,0,2,0,2,0,0,2,0,2,1,0,1,2,1,1,0,0,1,0,2,2,2,0,0,1,2,0,1,2,1,0,2,0,0,0,1,0,2,2,2,2,1,1,"
    "1,0",
    ",0,0,0,0,1,2,2,0,0,2,2,1,1,0,0,2,2,1,1,0,0,2,0,1,1,1,0,0,2,1,1,0,1,1,2,1,0,0,1,2,2,2,1,2,2,1,"
    "0,0",
    ",2,1,0,1,0,1,2,1,2,1,2,2,0,1,1,0,0,2,0,2,0,2,1,0,0,2,0,2,0,1,2,0,1,1,0,2,0,1,2,2,2,1,0,0,1,0,"
    "0,2",
    ",2,2,2,2,0,1,2,2,0,2,0,0,0,0,1,1,1,1,2,0,1,1,2,0,1,0,1,1,0,0,0,0,1,2,2,1,1,0,0,1,0,2,0,0,0,1,"
    "1,0",
    ",2,2,2,1,2,1,2,0,2,1,0,1,0,0,2,1,2,1,2,2,1,0,1,2,2,0,2,1,0,2,2,1,2,0,2,0,0,0,0,1,2,0,1,1,0,2,"
    "2,2",
    ",2,2,2,2,1,2,2,1,1,2,0,1,2,2,1,0,0,2,1,1,0,1,2,0,2,2,2,2,0,2,1,1,0,1,1,0,2,1,0,1,0,2,2,0,1,1,"
    "0,0",
    ",0,0,1,2,1,1,2,2,1,0,1,0,0,1,0,0,1,1,2,1,2,0,1,1,0,2,1,0,0,0,1,0,0,2,1,2,2,1,0,1,0,1,0,0,1,1,"
    "1,1",
    ",1,0,2,0,0,1,2,0,0,1,2,0,1,0,1,0,0,0,2,0,1,2,2,0,2,0,1,1,2,2,2,1,2,1,0,2,0,0,2,0,0,1,0,2,2,0,"
    "2,0",
    ",1,1,2,1,2,2,2,1,2,2,0,1,1,1,0,2,1,1,0,0,0,2,1,2,1,0,1,1,2,1,2,2,1,0,0,1,2,1,0,0,0,2,2,2,0,2,"
    "2,0",
    ",1,1,1,1,1,1,1,2,1,1,2,2,2,0,1,0,2,0,1,0,1,1,0,1,1,1,2,0,1,1,1,2,2,0,0,0,1,0,2,0,0,2,2,2,0,0,"
    "0,0",
    ",1,0,0,1,1,1,2,2,0,1,2,1,0,2,1,2,1,1,1,0,2,0,2,1,2,1,0,2,1,0,1,0,2,0,1,0,2,0,0,0,0,0,1,1,2,1,"
    "1,2",
    ",2,1,1,0,0,0,2,2,2,0,0,0,0,1,0,2,2,1,2,0,1,2,0,2,0,2,1,2,1,0,2,0,2,0,2,0,1,2,0,2,0,2,1,2,1,1,"
    "2,1",
    ",1,1,0,2,1,1,2,0,0,2,0,1,1,1,1,0,0,1,2,0,2,0,1,2,0,0,1,0,1,0,1,2,1,0,2,0,0,0,2,0,0,0,0,2,1,1,"
    "1,1",
    ",1,0,2,0,0,0,1,1,0,0,0,1,1,2,0,1,0,1,1,2,2,0,2,1,1,1,2,2,1,1,0,1,2,1,2,1,2,0,1,1,1,0,0,1,2,1,"
    "2,0",
    ",2,1,1,2,1,1,0,1,0,0,2,0,1,0,1,2,1,0,0,0,2,0,1,0,0,2,1,0,0,1,0,1,0,2,2,0,2,0,0,2,2,2,2,0,1,0,"
    "1,2",
    ",0,2,2,0,0,0,1,0,1,2,2,2,1,0,2,1,2,0,2,2,0,2,2,1,0,0,0,0,2,0,2,0,1,2,2,2,0,2,0,1,1,0,2,2,0,1,"
    "2,2",
    ",1,2,2,1,2,2,1,1,2,1,0,0,1,1,0,1,1,1,1,1,1,2,2,0,1,0,0,2,0,2,2,0,2,0,2,1,0,2,1,1,0,0,1,2,0,2,"
    "1,2",
    ",2,0,1,2,2,2,0,0,0,2,2,1,2,0,1,0,0,2,2,0,0,2,2,0,2,1,1,2,1,1,1,0,0,0,1,1,1,0,0,2,2,1,1,1,0,1,"
    "2,1",
    ",1,2,2,1,1,2,1,0,2,1,1,1,0,0,1,1,2,0,2,1,0,2,1,0,2,0,2,1,2,0,2,1,2,1,0,1,2,0,1,0,0,1,0,2,0,2,"
    "2,0",
    ",2,0,0,0,0,0,2,1,1,2,1,1,2,2,2,2,2,0,1,1,0,2,0,2,2,1,1,2,0,1,1,1,2,2,2,2,2,1,0,1,0,1,1,1,2,1,"
    "1,1",
    ",1,0,2,2,0,0,0,0,0,2,1,1,1,0,0,2,0,0,0,0,0,2,2,0,2,0,1,1,2,2,1,0,0,2,1,0,1,2,1,2,0,2,2,0,0,0,"
    "2,2",
    ",2,2,1,0,2,2,2,2,0,1,0,2,0,2,2,1,2,2,0,0,2,0,0,2,1,1,1,2,0,0,0,2,1,0,2,2,0,1,1,1,2,2,1,0,0,0,"
    "1,2",
    ",0,1,0,2,1,2,1,2,2,0,1,2,2,0,1,2,0,0,0,2,1,1,1,0,1,2,1,1,2,1,2,0,0,1,1,2,0,2,0,1,1,2,1,0,2,0,"
    "2,0",
    ",1,2,1,0,2,2,2,1,1,1,0,2,1,0,0,2,0,1,1,1,2,2,0,1,2,2,0,0,1,0,0,0,1,1,0,2,1,2,0,2,1,1,2,0,0,0,"
    "1,1",
    ",2,2,2,0,0,2,1,2,1,0,2,0,0,1,1,0,0,0,2,1,0,1,2,0,1,0,2,1,2,0,1,2,1,0,1,0,1,2,1,1,2,0,2,0,1,1,"
    "0,2",
    ",0,2,2,0,1,0,0,0,2,0,2,0,0,0,2,0,1,2,1,1,1,1,0,1,2,2,0,1,2,0,2,0,0,1,1,1,0,1,2,2,0,2,0,1,1,2,"
    "0,0",
    ",1,1,1,2,2,1,0,1,0,1,2,0,1,0,1,2,1,2,0,2,0,1,1,2,1,1,0,0,0,1,1,1,1,0,2,1,2,1,1,0,1,1,0,1,2,2,"
    "1,0",
    ",0,0,2,0,1,0,1,0,1,1,2,2,0,0,2,1,2,0,2,1,0,0,2,0,1,0,1,1,1,0,1,0,0,2,2,0,1,2,1,2,1,2,2,0,2,2,"
    "2,1",
    ",0,1,1,0,0,1,1,1,2,0,1,0,1,0,0,0,2,0,0,0,1,0,1,2,1,1,1,1,1,1,1,1,0,2,1,1,2,1,1,1,0,1,1,1,2,0,"
    "1,1",
    ",0,1,1,2,0,2,2,1,2,2,2,2,0,2,0,2,2,1,2,0,0,1,0,0,1,0,2,1,1,2,1,1,0,1,1,0,1,0,2,1,0,1,0,2,2,0,"
    "2,1",
    ",1,1,2,0,2,2,1,1,2,1,2,0,2,2,2,0,2,2,1,1,2,0,0,2,1,1,1,0,2,2,2,1,2,1,2,1,2,2,1,1,0,1,2,1,0,1,"
    "2,2",
    ",2,0,0,2,2,1,2,0,2,0,2,0,0,2,0,0,1,0,1,1,1,2,2,0,2,0,2,2,1,1,2,2,0,0,2,0,0,2,0,1,0,0,1,2,2,1,"
    "0,1",
    ",2,2,0,1,1,2,2,0,1,1,0,2,0,0,2,1,1,2,1,2,1,1,2,2,2,1,2,1,1,2,0,1,1,2,1,1,1,1,1,0,2,0,0,1,0,0,"
    "2,0",
    ",1,2,2,1,1,2,2,0,2,0,1,2,0,0,0,1,1,2,0,1,1,1,2,1,1,2,1,0,2,0,1,0,0,1,0,1,2,1,1,1,0,2,1,2,1,1,"
    "1,2",
    ",0,1,1,0,0,0,2,0,2,2,1,2,1,1,2,2,1,0,0,2,2,2,0,1,0,2,2,1,1,0,1,2,2,1,0,1,1,0,1,1,0,0,2,1,1,1,"
    "2,0",
    ",0,2,0,0,0,1,2,1,0,1,1,2,2,0,1,2,1,1,1,2,2,1,1,2,2,1,1,1,2,2,0,1,1,1,0,1,2,1,1,0,0,1,1,0,0,0,"
    "2,0",
    ",2,1,0,2,0,2,0,2,0,2,0,2,1,1,1,2,1,2,1,1,0,0,2,0,0,0,0,1,0,0,2,1,2,0,2,2,1,2,2,2,2,0,2,0,0,2,"
    "1,1",
    ",2,0,0,2,2,1,0,1,1,1,1,1,2,2,2,0,0,2,2,2,2,2,0,1,0,1,1,2,1,2,0,2,1,2,2,0,0,2,2,2,1,2,2,0,1,1,"
    "2,1",
    ",2,2,2,1,0,2,2,0,2,2,2,0,0,0,1,2,2,1,1,0,0,2,1,1,2,0,0,1,1,0,1,0,0,2,0,0,0,2,2,0,1,2,0,1,0,1,"
    "1,0",
    ",2,0,1,2,0,0,1,2,1,2,2,0,1,0,2,0,0,0,0,1,0,2,0,1,1,0,2,2,2,1,0,2,2,2,1,2,0,1,2,2,2,2,2,2,0,0,"
    "0,0",
    ",0,0,1,2,1,1,1,2,2,2,1,2,0,2,2,0,0,0,1,2,0,2,2,2,0,0,1,2,1,1,0,2,0,2,1,2,2,1,1,1,0,2,2,0,2,1,"
    "1,1",
    ",1,1,2,2,1,2,2,0,2,2,2,0,0,2,2,1,1,2,0,2,2,1,0,1,0,2,0,2,2,1,1,1,2,1,2,2,2,2,1,2,0,2,2,0,0,0,"
    "1,0",
    ",1,1,1,2,0,1,2,1,0,2,0,1,0,0,2,0,1,2,1,2,2,2,0,1,0,0,1,1,1,0,2,0,0,1,1,2,0,1,0,2,2,2,0,2,2,2,"
    "2,0",
    ",2,0,2,0,2,1,0,1,2,0,1,1,1,1,2,0,0,2,1,0,2,0,2,2,2,0,0,1,2,0,0,2,2,2,1,0,1,0,0,0,2,2,0,1,0,1,"
    "1,0",
    ",0,0,1,2,0,0,1,1,0,1,2,0,2,2,1,0,2,2,0,1,2,1,0,0,2,0,0,2,0,0,2,2,1,0,0,0,2,2,0,0,1,2,1,0,2,2,"
    "1,0",
    ",1,1,1,0,1,0,1,0,2,1,1,1,0,2,1,0,1,2,1,2,1,2,0,2,1,0,0,2,1,2,1,0,0,2,2,2,0,0,0,2,1,0,0,2,1,0,"
    "1,1",
    ",1,0,1,0,0,0,0,1,1,0,0,2,1,1,1,2,2,0,0,0,2,1,0,0,0,1,1,0,0,2,1,2,2,1,1,2,2,1,2,2,2,1,0,0,1,0,"
    "1,1",
    ",1,2,1,0,0,0,2,0,2,0,1,2,0,2,2,1,0,0,1,1,2,1,0,0,0,2,1,0,0,2,2,2,0,0,1,0,2,2,0,2,2,1,1,1,0,0,"
    "2,2",
    ",2,1,2,1,0,1,2,2,0,2,0,2,1,2,1,2,2,1,0,2,2,2,0,0,2,1,0,2,1,2,0,0,1,2,0,2,1,1,2,2,0,2,0,2,0,0,"
    "1,0",
    ",2,2,1,0,2,1,1,1,2,1,1,1,1,2,2,0,0,0,1,0,1,1,0,1,2,1,0,1,1,0,1,0,0,0,2,0,0,2,0,0,1,0,1,1,2,1,"
    "2,0",
    ",0,1,1,1,0,1,1,1,0,1,1,0,2,0,0,0,2,1,1,1,0,0,1,0,2,0,2,1,2,0,2,0,0,1,2,0,0,2,2,0,1,2,0,2,2,2,"
    "0,1",
    ",1,1,1,2,1,1,0,1,1,2,1,1,2,1,0,2,1,2,0,2,0,1,1,0,2,0,1,0,2,0,1,0,2,2,0,0,0,0,0,1,1,2,0,1,2,2,"
    "1,1",
    ",2,1,1,1,2,2,2,1,2,0,1,0,2,0,1,2,0,0,0,0,0,2,1,2,2,0,2,0,2,1,0,1,2,2,2,0,2,0,0,1,1,0,2,0,1,2,"
    "2,1",
    ",2,1,0,2,1,2,2,2,1,2,1,1,0,0,1,0,1,2,1,2,1,2,0,1,2,0,0,2,1,1,1,1,1,2,1,2,0,1,2,1,1,1,2,1,1,1,"
    "1,1",
    ",0,0,2,0,2,0,2,2,0,0,0,0,1,0,1,2,0,2,1,2,2,1,0,2,0,1,2,1,1,0,1,1,2,1,2,1,2,0,0,1,2,2,0,0,1,1,"
    "2,0",
    ",1,2,0,1,1,1,1,1,2,2,1,0,0,0,2,0,1,2,0,2,0,0,2,1,2,1,1,2,2,1,0,0,2,2,0,2,1,1,2,1,2,0,2,1,2,2,"
    "1,0",
    ",0,1,0,0,0,2,1,0,2,2,2,2,0,2,2,2,0,1,0,2,1,2,1,2,1,1,2,0,2,0,2,2,1,1,0,2,1,0,1,0,1,0,1,1,2,0,"
    "0,2",
    ",2,1,2,0,2,0,1,0,1,2,1,1,1,0,0,1,0,2,1,0,2,2,1,2,1,0,0,2,1,0,1,0,0,1,0,0,1,1,0,0,0,2,1,2,1,1,"
    "0,0",
    ",0,1,1,2,2,1,1,2,0,2,1,2,1,2,2,1,1,2,0,0,1,0,2,1,1,2,2,2,1,0,2,2,1,1,0,0,0,1,1,2,1,2,1,0,0,1,"
    "2,1",
    ",0,1,1,2,0,0,2,0,2,0,1,1,0,0,0,2,1,2,0,2,2,2,0,0,2,0,0,0,2,0,2,1,0,0,0,1,1,1,0,0,2,1,2,0,2,1,"
    "1,2",
    ",2,2,0,0,0,0,2,1,1,0,2,0,2,2,1,1,2,2,0,1,1,0,0,2,1,0,0,1,1,1,0,1,0,1,0,0,0,0,2,0,0,2,1,1,0,2,"
    "1,1",
    ",1,2,1,1,2,1,0,1,0,0,0,2,0,0,2,1,0,1,2,1,0,1,2,1,2,1,2,1,1,0,0,1,0,0,2,2,1,0,1,2,2,2,1,0,1,1,"
    "2,0",
    ",1,2,0,0,1,2,0,2,2,0,0,2,2,1,2,0,2,2,0,0,0,1,1,1,0,0,0,0,0,2,1,1,1,0,0,0,2,2,2,2,1,1,0,0,1,0,"
    "2,1",
    ",2,2,2,1,0,1,2,2,0,2,2,1,1,1,2,1,2,1,2,1,0,2,1,1,1,0,0,2,1,2,1,2,0,1,2,2,2,1,0,2,1,0,2,2,1,1,"
    "1,0",
    ",1,1,1,2,2,2,0,2,0,0,2,2,1,1,0,0,0,0,2,2,1,0,2,2,2,0,1,1,2,1,0,2,1,1,1,0,1,0,1,2,2,0,1,2,2,1,"
    "1,1",
    ",0,1,0,2,2,2,0,1,2,2,0,2,2,1,2,0,2,1,1,0,0,1,1,2,2,0,1,2,1,0,1,2,1,0,0,1,0,1,2,1,0,1,2,0,0,1,"
    "2,2",
    ",0,1,0,1,0,0,1,1,2,2,0,2,0,1,1,1,1,2,1,1,1,0,2,0,0,1,2,1,0,2,0,0,2,2,0,1,2,2,1,1,0,2,1,1,0,0,"
    "0,0",
    ",1,2,0,2,0,1,0,1,1,0,2,1,2,1,0,2,0,1,1,0,2,2,1,0,1,2,0,1,1,0,2,0,1,1,2,2,0,2,1,1,0,2,1,1,0,2,"
    "0,2",
    ",1,1,2,0,1,0,2,0,1,1,2,0,0,0,0,2,1,2,0,0,2,1,1,0,1,1,1,2,2,0,0,1,2,0,0,0,0,0,0,2,1,2,2,1,2,2,"
    "0,2",
    ",0,2,0,2,1,0,2,2,0,2,0,0,2,0,2,0,2,1,1,2,0,0,1,0,2,0,0,0,1,1,0,1,2,0,0,1,2,2,2,2,0,2,1,0,2,0,"
    "0,2",
    ",2,2,2,0,0,2,0,1,1,2,0,0,2,2,1,1,1,2,2,1,0,2,0,0,0,0,2,2,0,1,1,2,0,0,2,0,1,2,0,1,2,0,2,2,1,0,"
    "0,0",
    ",1,0,2,2,1,2,0,2,1,1,0,1,0,0,0,0,1,1,1,0,1,1,1,0,1,0,2,2,2,0,1,2,0,1,0,1,1,1,0,1,0,1,1,2,2,1,"
    "2,0",
    ",2,2,2,0,2,0,2,0,1,2,2,1,2,1,2,0,0,0,2,0,2,2,2,2,0,1,1,0,1,1,2,1,1,2,0,1,0,0,0,1,1,2,0,1,1,1,"
    "2,2",
    ",2,0,1,1,0,0,2,0,0,2,0,1,0,0,1,0,2,1,1,0,0,0,1,2,0,2,1,1,2,2,1,1,2,2,1,1,2,2,1,2,1,2,2,1,0,0,"
    "0,0",
    ",0,0,1,0,0,2,0,2,1,1,2,0,0,0,0,2,1,0,0,0,2,1,2,0,0,1,2,1,1,2,1,2,2,0,1,1,0,2,1,1,0,0,1,0,1,1,"
    "0,1",
    ",0,0,0,1,0,1,2,1,0,0,2,2,2,0,2,2,2,1,2,0,0,1,1,0,2,1,2,2,2,0,2,0,0,0,2,2,0,0,1,0,0,2,1,2,1,2,"
    "0,1",
    ",2,1,2,0,1,2,0,1,2,0,1,1,1,2,2,1,1,2,0,1,0,0,2,2,0,1,1,1,0,0,0,1,1,2,0,1,2,1,1,1,0,2,2,2,1,2,"
    "0,0",
    ",1,1,0,1,1,0,2,1,2,2,2,0,0,2,2,0,2,2,2,2,2,0,0,0,0,2,0,2,1,0,0,2,1,2,2,2,1,1,1,1,1,0,2,2,2,2,"
    "2,0",
    ",1,2,2,1,2,1,0,2,1,0,0,2,1,0,2,1,0,2,2,2,1,1,1,0,2,1,2,2,0,1,1,0,1,0,2,0,0,2,2,2,2,0,2,1,1,0,"
    "2,0",
    ",2,0,0,0,0,0,2,1,0,2,0,2,0,2,1,2,0,1,1,1,0,1,0,1,0,0,0,1,0,2,1,2,2,2,0,2,1,1,1,2,1,1,2,2,1,0,"
    "2,0",
    ",1,2,2,0,1,0,1,2,2,1,2,0,2,2,1,0,1,0,0,1,1,1,0,1,0,2,0,0,0,1,2,2,2,1,1,0,2,2,1,1,2,0,2,2,2,1,"
    "1,1",
    ",0,2,0,1,2,1,0,0,2,1,0,0,1,2,1,0,2,1,2,2,1,0,1,2,2,2,0,1,1,1,0,0,0,1,1,1,1,1,1,2,1,0,0,1,2,2,"
    "1,1",
    ",0,1,0,0,2,1,0,0,2,2,1,2,2,0,1,2,2,2,2,1,0,1,0,2,2,2,2,2,0,1,1,0,2,1,2,1,0,0,0,1,2,2,2,2,0,2,"
    "1,2",
    ",0,1,0,0,0,1,1,0,0,1,1,2,2,2,2,2,0,0,0,1,2,2,2,2,0,0,1,2,0,1,2,2,2,0,1,2,0,1,2,0,1,1,0,0,1,0,"
    "2,2",
    ",0,2,2,0,1,2,0,2,0,2,2,0,0,2,0,2,0,1,1,0,0,0,1,2,2,0,1,1,2,0,2,1,0,2,1,1,0,2,0,1,2,1,0,2,0,0,"
    "0,2",
    ",1,0,1,2,2,0,0,2,0,2,1,2,2,0,0,0,0,1,1,1,0,0,1,2,1,1,0,2,0,2,0,0,2,1,0,1,2,0,2,0,1,1,0,1,1,0,"
    "0,1",
    ",1,0,2,1,2,0,1,2,2,1,2,2,2,0,1,1,2,2,2,0,0,2,0,1,2,1,1,1,2,0,1,0,0,2,2,0,2,2,1,1,1,0,0,2,2,0,"
    "1,1",
    ",2,2,1,1,1,2,2,2,0,1,2,1,1,2,2,0,2,0,0,0,1,1,1,0,0,2,0,0,0,2,1,1,1,2,0,0,2,2,1,2,2,1,2,1,2,0,"
    "1,2",
    ",0,2,0,1,0,1,2,0,2,2,0,2,2,2,0,1,2,2,0,0,1,2,1,0,0,2,2,2,0,2,0,0,1,1,2,2,2,1,2,2,2,2,2,2,0,0,"
    "1,1",
    ",2,1,0,0,1,0,2,1,2,1,0,1,0,1,0,1,1,1,0,0,1,0,0,0,1,2,0,1,1,0,2,2,0,1,1,0,1,1,2,2,0,0,0,2,1,0,"
    "1,0",
    ",0,1,0,0,1,0,0,2,0,1,1,2,1,0,0,1,0,1,0,2,2,1,1,0,1,2,0,2,1,0,2,0,2,0,2,1,1,0,0,1,0,2,1,2,1,2,"
    "1,1",
    ",2,0,0,2,0,1,2,1,1,1,0,0,0,0,2,2,1,2,1,2,0,1,1,2,1,1,2,0,2,1,2,0,2,0,2,0,0,2,2,2,2,1,0,2,2,0,"
    "1,0",
    ",1,1,2,1,2,2,1,1,1,1,0,0,2,1,1,1,2,0,1,0,2,1,1,1,2,2,0,1,2,1,1,1,0,0,1,0,0,0,1,1,2,0,1,0,1,2,"
    "1,0",
    ",1,0,1,2,1,1,1,2,0,2,0,0,2,2,1,0,1,0,0,1,0,1,2,2,0,2,2,0,1,2,2,1,0,2,1,1,1,2,2,0,2,1,0,1,2,0,"
    "1,2",
    ",2,0,1,0,1,0,2,0,1,0,1,0,2,1,2,1,2,0,1,1,1,1,2,2,2,1,1,2,2,1,2,2,1,2,0,1,1,1,2,2,2,0,2,2,0,0,"
    "2,1",
    ",0,0,2,0,0,1,2,0,2,2,1,1,2,1,1,2,0,2,2,2,1,1,1,1,2,1,2,2,2,0,2,0,2,1,0,1,2,1,1,0,2,0,1,0,0,1,"
    "2,1",
    ",0,1,0,0,0,0,0,0,0,2,0,1,2,0,0,0,2,2,0,2,1,0,0,2,1,2,2,1,1,1,2,2,2,1,1,0,1,2,1,2,1,2,2,1,1,0,"
    "2,0",
    ",0,0,1,1,2,0,0,2,1,1,1,1,1,0,0,2,2,0,0,1,1,0,2,0,1,0,0,1,0,1,1,1,1,2,2,1,0,0,0,0,2,1,2,2,1,2,"
    "0,0",
    ",2,1,1,2,2,2,0,2,1,1,0,0,1,1,2,2,2,1,2,1,1,1,2,0,0,1,1,1,1,0,0,1,0,1,0,2,2,1,1,2,2,0,2,0,0,2,"
    "1,0",
    ",0,2,2,2,1,1,2,2,0,2,0,0,2,2,2,2,2,0,0,1,2,1,2,1,1,1,2,2,0,0,2,1,0,0,0,2,1,1,0,2,1,2,1,2,0,0,"
    "1,0",
    ",1,0,2,2,1,2,0,1,0,2,0,0,0,1,0,1,1,2,0,0,2,2,2,1,2,1,2,2,1,0,1,2,2,0,1,2,2,1,0,0,1,1,0,0,2,0,"
    "1,2",
    ",1,1,0,1,0,1,1,1,0,0,1,1,1,1,1,1,0,0,1,2,0,1,0,0,0,2,1,1,2,1,1,1,2,1,1,1,1,1,2,1,2,2,2,2,1,0,"
    "0,2",
    ",1,1,0,0,0,1,0,0,0,0,0,0,2,0,0,2,0,0,2,1,2,1,2,1,2,2,1,2,1,1,2,2,1,0,2,0,2,2,2,0,1,0,2,2,2,0,"
    "2,1",
    ",0,1,0,1,0,2,2,0,0,0,1,1,2,2,1,1,2,0,0,1,1,1,0,1,0,0,0,0,1,2,0,0,1,1,0,1,1,2,1,0,0,0,2,2,1,2,"
    "1,2",
    ",2,1,2,1,2,2,1,2,0,0,2,1,1,1,2,2,1,2,1,2,2,1,1,2,0,0,1,0,2,2,2,1,2,1,0,1,2,1,2,0,1,0,2,2,0,0,"
    "2,1",
    ",2,1,0,2,0,1,0,1,1,1,1,2,2,1,0,2,1,2,1,2,1,1,0,1,2,2,1,2,0,0,1,1,2,1,1,2,0,0,2,0,2,1,2,0,2,1,"
    "2,1",
    ",2,0,0,1,0,2,2,0,1,0,0,2,1,2,2,2,0,0,1,0,2,0,0,2,2,1,1,2,0,1,0,1,1,0,1,0,1,1,1,0,2,2,0,1,2,2,"
    "0,2",
    ",1,1,1,2,2,0,1,2,2,0,1,2,2,2,1,0,0,0,1,0,2,0,0,0,2,2,1,0,2,1,1,0,0,1,0,1,0,2,0,1,1,0,1,1,0,1,"
    "0,2",
    ",0,0,1,0,2,0,1,1,1,2,0,0,1,1,2,0,0,2,0,0,0,1,2,0,1,2,2,0,0,1,0,2,1,1,2,2,1,1,2,1,0,2,1,0,2,0,"
    "0,0",
    ",0,2,0,0,0,2,2,2,2,0,1,1,1,0,2,0,1,2,1,0,0,1,2,0,1,0,0,0,0,2,0,0,1,0,2,1,0,0,2,0,2,0,2,0,2,1,"
    "1,1",
    ",2,1,1,1,2,2,1,1,2,1,0,1,0,1,1,0,0,2,0,1,1,1,2,2,0,2,1,0,2,0,0,2,1,2,1,0,1,0,1,0,2,2,1,1,2,0,"
    "1,1",
    ",0,1,2,0,1,0,2,0,2,1,1,1,0,0,2,1,2,0,1,2,1,1,1,1,2,1,0,2,1,1,1,1,0,1,0,1,0,0,1,2,2,2,1,2,1,0,"
    "0,2",
    ",0,2,1,2,0,2,0,2,1,1,1,2,0,0,2,0,1,0,1,1,2,1,2,1,0,1,0,2,1,0,2,0,0,1,0,1,2,1,1,1,2,0,1,2,2,0,"
    "0,0",
    ",1,2,0,1,1,0,1,2,1,1,1,0,0,1,1,2,1,2,1,2,2,1,2,1,1,1,0,1,2,2,2,0,1,1,1,0,1,1,2,1,2,1,1,2,1,2,"
    "1,2",
    ",2,1,1,1,0,0,0,1,2,2,1,2,0,2,0,2,1,0,2,1,2,2,0,2,0,2,1,1,1,1,2,1,0,0,0,2,2,0,0,2,2,0,2,2,0,1,"
    "0,0",
    ",2,2,0,2,1,0,2,2,1,2,2,0,1,1,0,1,2,0,1,1,0,0,1,2,0,1,2,0,1,1,0,2,0,0,2,2,0,1,2,0,1,2,0,2,0,0,"
    "0,1",
    ",0,1,0,1,0,2,1,0,1,1,2,1,0,0,2,0,1,0,1,1,0,0,1,1,1,0,1,2,2,1,0,1,0,2,2,0,2,1,1,1,2,1,0,2,0,1,"
    "0,2",
    ",1,2,2,1,0,1,2,1,2,1,0,1,0,2,1,2,0,2,2,0,1,0,0,2,1,2,0,1,1,1,1,0,1,1,1,0,2,0,1,1,2,0,2,2,2,2,"
    "0,1",
    ",2,0,1,0,0,2,0,1,0,0,1,1,0,2,2,1,1,2,2,2,0,1,2,2,2,1,1,0,2,0,1,1,1,0,2,2,2,1,1,2,1,0,0,2,2,0,"
    "0,2",
    ",0,1,2,1,0,2,1,2,2,0,2,2,0,0,2,1,2,0,2,2,1,0,0,2,0,0,0,2,0,0,1,1,2,1,1,0,2,1,0,1,1,2,2,2,1,0,"
    "0,0",
    ",1,1,2,0,1,2,1,0,2,1,1,1,1,2,2,0,1,0,0,0,1,2,2,2,0,1,2,1,0,2,2,0,0,0,1,1,1,2,0,2,1,0,1,2,0,2,"
    "0,1",
    ",1,1,1,1,1,1,0,0,0,1,0,1,2,0,0,2,0,2,2,2,0,0,2,0,1,2,0,0,2,0,0,2,0,0,1,1,0,1,2,2,2,0,2,1,0,2,"
    "0,0",
    ",2,1,2,1,0,2,0,2,1,0,2,2,2,0,2,1,2,0,0,1,0,1,2,1,0,2,0,0,0,0,2,2,2,0,1,1,0,0,0,1,0,0,1,1,0,2,"
    "1,0",
    ",0,2,1,2,1,1,0,2,2,0,1,1,2,0,0,1,1,1,2,1,0,1,1,1,2,2,2,0,1,1,2,1,0,2,1,1,2,1,1,0,2,1,2,2,2,1,"
    "0,2",
    ",2,2,0,2,1,1,2,0,1,1,0,0,2,0,0,0,1,0,1,2,1,1,2,0,0,2,1,0,1,1,0,2,1,0,0,0,0,1,0,0,2,2,1,0,0,2,"
    "1,1",
    ",1,1,0,1,2,0,1,2,2,0,1,0,2,2,2,2,1,2,2,2,1,2,1,1,1,1,1,2,1,0,2,0,1,1,1,1,1,1,1,0,0,0,1,2,1,0,"
    "1,1",
    ",0,1,2,0,0,1,0,0,2,0,2,1,1,2,2,2,1,2,1,0,2,2,2,0,0,2,0,0,1,0,1,1,1,0,0,0,2,1,1,0,0,2,2,2,1,0,"
    "0,1",
    ",0,2,1,2,2,0,2,2,1,2,0,2,1,1,0,2,0,2,1,1,0,0,0,1,0,1,1,1,2,2,1,1,1,2,0,0,2,1,0,2,0,1,1,2,1,2,"
    "1,1",
    ",2,0,2,2,0,2,0,1,1,0,1,2,2,0,1,1,1,1,2,1,2,1,0,2,1,1,2,2,2,1,2,2,0,2,1,2,0,1,0,0,1,1,1,2,2,2,"
    "0,1",
    ",0,1,2,0,2,0,1,0,2,1,1,2,2,2,1,1,2,0,1,0,2,0,0,0,0,1,2,0,2,0,1,2,1,0,0,2,1,0,1,2,0,2,0,1,0,2,"
    "1,0",
    ",0,2,1,0,1,1,1,0,0,1,2,1,0,1,2,1,1,2,2,2,1,2,1,1,2,1,1,2,2,0,1,2,1,1,0,2,1,2,0,0,2,1,1,2,0,2,"
    "2,0",
    ",1,0,1,0,2,2,0,1,2,1,0,2,1,1,2,1,0,2,2,0,1,0,0,0,2,1,2,2,1,0,0,2,0,1,1,0,0,2,0,1,1,1,2,1,2,0,"
    "1,0",
    ",2,2,1,2,0,2,1,1,0,1,1,2,0,2,2,0,0,2,2,0,2,2,1,0,2,1,0,2,0,1,2,0,1,1,0,2,0,1,1,1,0,1,0,0,2,2,"
    "0,2",
    ",1,2,0,0,1,2,1,2,0,2,0,2,1,0,0,2,1,1,0,1,2,0,0,0,0,2,1,0,0,2,0,1,2,1,2,2,2,2,0,2,1,1,2,1,2,0,"
    "1,0",
    ",1,2,1,1,1,0,1,1,0,2,0,1,1,0,1,1,1,1,2,0,0,2,2,2,1,1,2,1,0,2,0,2,2,2,0,0,1,2,2,2,1,2,2,0,0,2,"
    "2,1",
    ",2,0,1,1,0,1,2,2,2,1,2,2,2,0,1,1,0,0,2,2,2,0,0,0,0,0,0,2,0,0,2,2,0,1,0,1,1,2,2,0,1,1,1,2,1,0,"
    "0,0",
    ",1,2,0,2,1,1,0,1,0,1,2,0,0,2,1,0,1,0,0,0,1,0,1,0,1,2,0,0,0,1,1,2,2,1,2,1,0,1,1,0,1,1,2,0,0,0,"
    "2,1",
    ",1,0,0,0,1,0,0,2,2,2,1,0,0,0,2,1,2,1,0,2,1,1,2,2,0,0,0,1,2,2,0,2,2,2,2,0,0,0,0,1,2,0,1,2,0,2,"
    "0,2",
    ",1,0,1,1,0,1,0,0,2,2,1,2,0,2,2,1,2,2,2,0,2,0,0,0,1,2,2,1,0,1,0,1,1,0,0,2,2,0,1,2,2,1,0,1,1,1,"
    "0,1",
    ",0,2,2,1,2,0,0,2,0,0,0,1,2,1,2,2,1,2,2,2,0,2,2,2,1,2,2,2,1,2,2,2,2,2,1,2,1,2,2,0,0,2,2,1,2,1,"
    "1,0",
    ",2,0,2,2,1,1,0,0,1,1,2,1,2,2,1,1,0,0,1,2,1,1,1,1,2,0,0,1,1,1,0,1,1,1,2,1,0,0,0,2,0,1,1,0,2,2,"
    "1,1",
    ",0,2,1,0,0,1,2,1,0,1,0,2,0,0,2,2,0,2,2,0,2,0,1,0,1,2,0,0,0,1,2,2,1,1,1,2,1,1,2,0,2,0,1,2,0,1,"
    "1,1",
    ",0,1,1,1,2,1,2,2,1,2,0,1,2,2,2,1,1,2,2,0,2,0,2,0,2,2,1,0,1,2,0,1,2,2,0,1,1,0,0,0,2,2,1,1,2,2,"
    "2,1",
    ",1,1,2,1,2,2,1,0,1,0,0,0,1,2,0,0,0,2,0,2,1,2,1,1,2,0,1,0,2,0,0,2,2,2,2,0,2,2,0,2,1,1,0,0,0,2,"
    "1,0",
    ",0,1,0,1,1,1,0,0,1,0,0,2,1,0,2,1,0,1,0,0,0,1,1,2,2,2,1,2,1,0,1,2,0,0,2,1,2,2,2,0,1,1,1,2,0,2,"
    "2,1",
    ",1,2,1,2,0,1,2,1,1,0,1,1,1,0,2,0,2,2,2,0,2,1,1,1,2,0,1,2,1,0,2,0,0,0,1,1,1,0,1,1,1,0,2,1,1,1,"
    "2,2",
    ",2,1,1,0,1,1,0,1,1,2,1,1,2,1,0,0,1,2,0,0,0,1,0,2,1,1,1,2,0,2,2,1,0,2,1,2,2,0,2,2,2,2,2,0,1,0,"
    "1,2",
    ",0,2,2,0,1,1,1,1,1,0,0,2,0,2,0,0,1,2,1,2,2,1,2,1,1,2,0,0,1,0,1,2,2,0,1,0,1,1,0,0,2,0,2,1,2,1,"
    "1,0",
    ",0,1,1,1,2,1,0,2,1,1,1,1,0,2,1,2,0,2,2,2,1,2,2,2,1,0,1,2,0,1,0,1,2,2,0,2,0,1,1,2,1,1,2,0,1,2,"
    "1,0",
    ",0,1,2,1,2,1,2,1,0,2,2,1,2,0,2,2,0,1,1,0,2,0,2,1,1,2,2,1,2,1,2,2,0,1,2,2,1,1,2,1,0,0,0,0,2,1,"
    "2,2",
    ",1,1,0,0,2,0,0,2,1,1,0,1,1,0,0,1,2,1,0,0,1,0,2,0,2,1,1,0,2,1,0,0,1,1,0,0,2,1,0,0,2,2,1,0,0,2,"
    "2,0",
    ",0,1,2,0,2,2,0,0,2,1,2,2,0,2,1,2,2,0,2,0,2,2,2,2,1,2,2,1,2,1,0,0,2,0,2,2,2,2,1,0,2,1,1,1,1,0,"
    "1,1",
    ",0,2,0,0,0,0,1,1,0,2,0,0,1,0,2,2,1,1,1,0,2,2,0,1,1,0,2,0,2,1,2,1,1,0,0,0,2,0,2,1,2,0,1,2,0,1,"
    "2,1",
    ",0,0,2,1,1,2,1,2,1,2,1,2,2,0,0,2,0,0,2,1,0,2,2,1,2,1,2,1,0,2,2,1,1,0,0,1,0,2,1,2,1,1,1,2,2,0,"
    "0,0",
    ",2,2,1,0,0,1,2,1,1,0,0,2,2,1,0,1,0,2,0,0,2,2,1,1,2,0,0,0,1,1,2,1,0,0,2,1,0,1,2,0,0,2,0,2,1,2,"
    "0,2",
    ",2,2,2,2,1,1,0,2,0,1,2,2,2,1,1,0,1,1,2,0,1,0,2,1,0,0,1,0,2,0,0,1,0,0,1,2,1,1,2,0,0,2,0,0,1,1,"
    "0,1",
    ",2,2,0,1,2,2,1,2,0,0,2,2,2,1,1,0,0,2,2,0,2,0,0,1,1,1,0,2,2,2,0,0,0,1,2,1,2,0,1,2,2,2,2,2,0,1,"
    "2,2",
    ",1,2,0,1,1,0,1,0,0,2,1,2,2,1,0,0,2,1,1,1,1,1,0,1,2,2,0,2,0,0,1,2,0,2,0,0,1,1,1,0,0,2,2,2,0,2,"
    "2,0",
    ",1,1,2,0,1,2,2,0,2,0,2,1,1,0,1,0,0,1,0,0,0,2,0,0,0,0,2,1,1,0,0,0,0,2,2,2,2,1,2,0,0,0,1,0,0,2,"
    "2,0",
    ",0,0,2,2,2,2,1,2,1,0,1,0,1,1,0,1,1,2,0,2,1,2,1,2,0,2,0,2,2,2,0,2,2,2,0,0,0,2,1,1,1,2,1,0,1,1,"
    "0,0",
    ",2,2,0,2,0,2,1,0,0,0,1,0,1,1,1,0,1,0,2,2,0,2,1,0,1,1,2,0,0,0,0,2,2,0,2,2,2,2,0,1,0,1,1,0,1,1,"
    "1,2",
    ",1,1,0,0,0,1,1,0,0,2,2,1,0,1,1,2,1,1,1,2,2,1,0,0,2,1,1,1,0,2,1,1,2,1,0,0,0,1,1,0,2,1,1,0,2,0,"
    "2,0",
    ",1,2,1,2,1,2,2,1,1,1,1,2,1,0,2,1,1,0,1,2,2,0,0,0,1,2,0,1,0,1,2,2,0,0,1,2,2,2,2,2,0,0,1,2,0,0,"
    "0,0",
    ",0,1,2,1,1,0,1,0,1,0,1,2,2,2,1,2,0,1,2,2,1,1,0,2,0,1,2,0,2,2,2,2,2,0,2,1,2,0,0,1,2,2,2,0,1,2,"
    "2,0",
    ",1,1,2,0,0,1,0,2,2,1,0,0,2,1,2,0,2,2,2,2,2,1,0,1,0,0,0,2,1,0,2,2,0,1,2,1,2,1,1,2,1,0,2,1,2,2,"
    "2,0",
    ",0,1,0,2,0,2,0,1,0,2,0,0,2,0,1,1,1,0,0,1,0,0,1,0,0,1,2,2,1,0,2,1,0,0,0,2,0,0,2,2,1,2,2,2,0,1,"
    "0,0",
    ",1,0,0,1,2,0,2,0,0,0,2,2,0,2,1,1,2,2,1,2,0,2,2,0,0,0,1,0,2,2,0,1,1,0,1,1,0,2,1,1,2,1,0,0,0,1,"
    "1,1",
    ",1,2,1,2,2,2,2,1,2,1,2,0,1,1,0,0,1,2,2,2,2,0,1,1,2,0,0,2,0,1,1,1,1,2,0,1,1,0,1,0,0,0,1,1,0,1,"
    "0,2",
    ",1,1,0,2,2,2,1,2,0,0,2,2,1,0,1,2,0,2,0,0,2,1,2,0,2,0,1,1,2,0,2,1,0,2,1,2,2,0,1,2,2,0,0,1,0,1,"
    "2,2",
    ",1,0,0,0,2,1,1,1,0,2,0,2,2,0,1,1,0,2,2,2,0,2,1,1,0,1,1,0,2,1,2,0,0,1,2,2,1,2,1,0,2,1,0,0,0,1,"
    "2,2",
    ",0,0,1,2,1,1,2,2,1,2,2,1,0,0,1,2,0,0,1,1,1,0,1,0,1,0,2,2,0,1,2,0,0,2,2,2,2,2,1,1,1,1,0,0,0,0,"
    "2,2",
    ",0,1,0,2,1,2,2,2,1,2,2,0,0,2,0,0,0,0,1,2,2,1,0,2,2,1,2,2,2,1,0,2,0,2,0,2,0,0,0,2,2,2,2,1,1,0,"
    "1,1",
    ",0,1,0,1,0,0,0,2,1,0,2,2,1,2,0,1,1,2,2,1,2,2,0,2,2,1,1,1,1,1,0,1,1,2,2,1,1,1,2,1,1,0,1,1,2,2,"
    "0,0",
    ",0,0,1,1,1,0,1,0,2,2,2,0,0,1,1,0,1,0,2,0,0,2,1,1,1,1,0,1,1,0,2,0,1,2,0,1,2,2,2,2,2,0,0,2,2,0,"
    "0,2",
    ",0,1,0,2,1,0,2,0,1,0,1,2,0,0,0,0,0,2,1,0,1,1,1,2,0,2,0,1,1,0,1,1,1,2,2,0,1,2,1,0,0,2,1,0,1,1,"
    "0,1",
    ",0,2,0,1,0,0,0,0,0,1,0,2,2,2,0,2,1,0,2,1,2,1,2,1,0,0,2,2,1,1,1,1,2,0,2,1,1,2,1,0,0,1,1,0,0,2,"
    "2,2",
    ",0,0,1,0,2,0,0,2,1,1,1,1,0,2,2,2,1,1,0,2,1,2,1,2,2,1,1,2,0,0,0,1,2,0,0,0,1,0,1,0,2,2,1,2,0,2,"
    "0,1",
    ",0,2,2,2,0,2,2,2,1,0,0,1,0,0,0,0,0,0,2,1,1,2,1,2,0,1,0,2,0,0,1,2,2,0,2,0,0,0,0,2,1,1,1,2,1,2,"
    "0,1",
    ",2,1,2,0,0,1,1,2,0,1,2,2,2,0,1,0,2,0,0,2,1,1,1,1,2,2,1,2,1,1,0,0,2,1,1,0,0,1,0,1,0,1,1,2,1,1,"
    "2,1",
    ",2,2,0,1,1,1,0,2,2,0,0,0,2,2,1,2,0,1,2,1,2,2,0,1,2,0,1,0,2,0,0,2,1,1,0,1,0,0,0,1,2,0,2,0,1,0,"
    "2,0",
    ",2,0,0,2,2,2,2,2,2,2,0,1,2,2,1,2,1,2,1,1,2,0,2,2,1,1,0,1,1,1,0,0,2,2,0,1,0,0,1,2,2,0,0,0,2,1,"
    "0,1",
    ",1,1,1,1,2,0,2,2,0,1,1,0,0,2,0,1,2,0,2,2,0,0,0,0,1,1,1,1,1,0,0,0,2,2,2,2,2,0,0,0,0,0,1,1,0,2,"
    "1,0",
    ",1,0,2,0,0,2,0,0,1,0,1,0,2,0,0,2,1,2,1,2,1,2,2,1,2,0,2,2,1,1,1,0,0,1,2,1,1,1,2,1,0,0,2,2,1,1,"
    "0,0",
    ",0,1,1,2,1,0,1,2,2,2,0,0,1,1,1,1,2,0,1,1,2,2,1,1,2,1,0,0,1,2,0,1,2,0,2,2,1,0,1,1,2,1,1,0,0,1,"
    "2,1",
    ",1,2,0,1,2,0,1,2,1,1,1,0,1,2,1,1,1,1,0,1,1,1,0,1,0,2,2,2,2,2,1,0,1,1,1,2,2,1,0,1,0,1,1,1,1,0,"
    "1,0",
    ",2,2,1,0,0,0,2,1,0,0,2,2,1,0,2,0,1,0,0,1,1,2,0,0,2,0,0,0,2,1,1,0,2,1,2,1,2,1,2,2,2,1,2,1,1,1,"
    "2,0",
    ",0,0,2,0,2,2,0,2,1,2,0,2,0,2,2,1,2,0,0,1,1,0,1,0,0,0,1,1,0,1,0,1,1,1,2,1,1,0,2,1,2,1,1,0,2,2,"
    "2,0",
    ",2,0,2,1,0,0,1,1,2,0,2,0,2,1,2,2,2,1,2,2,2,0,2,2,1,2,0,2,2,0,1,2,1,0,0,2,1,1,0,2,2,2,2,2,2,1,"
    "1,0",
    ",2,1,1,1,2,1,2,2,1,2,2,1,2,2,2,0,0,2,2,1,0,2,1,2,2,2,1,2,1,0,1,2,0,1,2,2,1,0,0,1,0,1,2,1,2,1,"
    "2,2",
    ",2,1,0,0,0,2,2,1,0,1,0,2,1,2,2,2,0,2,1,0,1,2,1,0,2,2,0,2,1,0,2,0,0,0,1,1,1,2,0,2,0,2,1,2,2,0,"
    "0,1",
    ",0,0,2,2,0,2,1,0,0,2,2,0,1,0,2,0,0,2,0,0,1,0,2,1,0,2,2,1,2,1,1,2,2,1,2,1,2,0,2,1,2,1,1,1,1,2,"
    "2,0",
    ",2,2,0,0,0,1,2,2,2,1,2,2,2,0,2,2,2,1,2,1,2,2,0,1,0,1,0,1,2,1,0,2,0,2,2,1,0,2,0,2,2,2,1,2,1,1,"
    "1,0",
    ",0,0,2,0,1,1,2,0,1,1,0,0,0,0,0,0,0,1,2,1,0,1,1,2,1,2,2,1,2,0,1,2,1,2,1,0,1,1,0,1,1,0,0,2,2,2,"
    "1,0",
    ",2,1,2,2,2,2,0,2,2,0,2,1,1,2,1,1,0,1,1,2,2,0,1,2,1,0,0,0,1,0,1,0,1,2,2,0,1,1,0,2,1,0,1,0,1,0,"
    "2,2",
    ",0,1,2,0,1,0,2,2,2,2,0,2,1,0,0,0,1,1,1,0,1,2,1,1,0,2,0,0,2,2,0,0,2,0,0,1,2,1,1,2,1,1,1,2,1,0,"
    "1,1",
    ",2,2,0,0,1,2,2,2,1,0,0,1,0,1,1,1,1,1,0,1,1,2,0,1,0,1,2,1,2,1,2,0,1,2,0,0,1,2,0,2,1,0,2,1,2,1,"
    "1,1",
    ",1,0,1,0,1,2,0,1,1,2,2,0,2,2,1,1,2,1,0,1,1,1,1,2,2,0,1,1,2,2,2,2,0,2,0,0,0,2,0,1,1,2,0,0,0,0,"
    "1,0",
    ",2,1,1,2,1,0,0,2,0,0,2,0,1,1,1,1,2,1,2,0,0,1,2,1,2,2,2,2,2,1,2,2,0,0,2,2,0,2,0,0,1,0,0,1,0,2,"
    "0,2",
    ",1,1,2,0,1,1,1,1,2,1,2,0,2,2,0,2,1,1,2,1,2,0,2,1,0,1,0,0,2,2,0,1,2,1,2,1,1,2,0,1,2,0,1,1,1,0,"
    "0,1",
    ",1,1,2,2,0,2,1,0,1,0,2,2,1,0,2,1,2,1,0,0,1,0,2,0,1,0,0,1,2,0,0,0,2,1,2,0,0,1,2,1,1,1,1,1,2,2,"
    "0,1",
    ",0,0,2,1,2,1,0,2,2,0,2,2,0,0,2,2,2,1,0,2,1,2,1,2,2,0,1,0,2,2,0,2,1,1,2,2,1,2,1,0,0,2,0,0,0,1,"
    "2,1",
    ",1,1,1,0,1,1,0,2,1,1,1,2,2,1,0,2,2,2,0,0,0,0,0,2,2,0,0,0,1,2,2,1,2,2,0,0,1,1,1,1,2,2,0,2,2,2,"
    "1,1",
    ",1,1,1,0,0,0,2,0,2,2,2,0,1,1,2,2,2,0,1,2,0,1,2,2,0,0,2,1,0,0,1,2,0,1,0,1,2,1,0,2,0,1,1,0,2,2,"
    "1,1",
    ",1,2,0,1,1,0,0,1,1,0,0,0,1,2,0,1,2,0,0,2,0,0,1,2,0,1,0,2,0,2,1,0,2,1,0,2,1,2,1,1,0,0,1,2,0,1,"
    "0,1",
    ",2,2,2,2,1,0,2,0,0,0,1,0,1,2,0,1,0,1,2,2,2,2,2,0,0,0,0,1,0,1,1,0,1,0,2,1,0,0,0,2,0,0,2,2,0,2,"
    "2,1",
    ",1,0,0,1,1,0,1,0,2,2,1,1,1,0,2,2,0,1,0,2,1,2,0,1,1,0,2,1,2,2,2,1,2,1,0,0,2,1,2,2,2,2,1,1,2,0,"
    "2,2",
    ",2,0,0,1,2,1,1,0,1,1,0,0,1,1,0,1,0,2,0,1,0,2,0,0,0,1,2,1,0,2,0,0,1,1,0,2,1,2,1,0,1,0,0,1,1,2,"
    "0,2",
    ",1,2,2,2,1,1,1,1,0,2,0,2,1,0,1,0,1,1,1,1,1,2,0,2,2,0,0,0,0,2,1,2,0,1,0,2,2,0,0,2,1,0,1,1,1,1,"
    "1,2",
    ",1,1,0,0,1,2,0,2,1,2,0,0,2,2,1,0,1,0,1,2,1,1,1,0,1,2,0,0,2,2,2,0,0,0,1,2,2,2,2,0,1,2,0,2,2,2,"
    "0,2",
    ",2,2,1,0,1,1,0,0,0,2,1,0,2,2,1,0,2,1,1,2,2,1,2,0,2,1,0,0,1,1,2,2,1,1,1,0,0,1,0,1,1,2,1,1,0,0,"
    "0,0",
    ",1,1,0,1,0,0,1,1,1,2,1,1,2,1,1,0,1,2,0,0,0,0,0,0,1,0,1,2,2,2,0,2,0,2,2,2,2,1,0,0,1,0,2,2,2,0,"
    "2,2",
    ",0,0,0,0,1,2,1,1,0,0,0,2,1,1,1,1,0,2,1,2,1,2,2,0,1,0,2,1,2,0,2,2,0,2,0,2,0,1,2,2,1,0,2,0,0,1,"
    "1,1",
    ",2,2,1,1,1,1,1,0,1,2,0,2,2,2,2,1,0,0,2,2,2,1,1,1,2,2,1,0,2,2,2,2,1,2,0,1,2,1,1,2,1,2,1,2,2,1,"
    "0,0",
    ",1,2,1,0,2,1,2,2,1,0,1,2,1,0,2,1,1,2,1,0,1,2,1,2,2,2,2,0,0,2,1,1,2,0,1,1,2,0,1,2,0,2,1,2,1,1,"
    "0,2",
    ",1,2,1,0,0,0,0,1,0,0,2,2,2,2,2,0,2,2,2,2,1,1,2,1,1,0,0,2,2,1,0,2,0,2,2,0,0,0,1,2,0,1,1,1,0,1,"
    "0,1",
    ",2,1,1,1,1,2,1,0,0,1,0,1,2,1,2,1,0,1,1,2,1,2,1,1,1,0,1,2,2,1,1,2,1,2,2,1,0,0,1,0,0,2,1,1,2,2,"
    "2,1",
    ",2,2,1,1,0,2,1,0,0,0,2,1,0,0,0,0,1,1,1,2,0,0,2,0,1,2,0,0,1,0,1,2,2,0,1,2,2,2,1,1,1,1,0,1,1,0,"
    "0,2",
    ",1,2,1,2,2,2,2,0,1,0,2,2,0,0,1,0,2,2,0,0,2,2,1,2,2,2,1,0,1,0,2,0,2,2,2,1,2,1,0,2,0,2,2,1,2,2,"
    "1,0",
    ",0,2,1,0,0,2,0,0,1,1,0,2,2,0,1,0,1,2,1,2,2,2,2,1,2,1,2,2,2,2,0,0,1,1,1,2,1,2,2,0,2,2,1,0,0,2,"
    "0,1",
    ",0,1,0,0,0,0,0,0,1,0,1,2,0,1,2,1,2,0,1,0,2,0,1,0,2,0,2,0,2,1,0,1,0,0,1,0,0,2,1,0,0,0,0,0,2,2,"
    "2,2",
    ",2,1,1,2,2,1,1,0,0,1,2,0,1,1,0,2,1,1,2,2,1,2,1,0,1,0,1,1,1,2,1,1,0,1,0,0,1,2,2,2,2,2,1,1,2,2,"
    "1,2",
    ",2,0,2,1,2,1,0,1,2,0,1,2,0,2,1,1,0,0,1,0,1,2,0,0,1,1,2,2,0,0,1,2,0,2,0,2,2,1,0,2,2,2,0,1,0,0,"
    "1,2",
    ",1,0,0,1,2,2,2,0,2,1,2,0,1,1,2,1,0,2,2,2,0,2,2,1,0,1,0,1,0,1,1,2,0,2,2,1,0,2,2,0,1,2,1,1,0,2,"
    "0,0",
    ",0,1,2,2,2,2,2,1,0,1,2,0,2,2,2,0,1,1,0,2,0,1,0,0,1,0,1,1,0,1,2,1,0,0,1,0,0,1,0,1,1,2,1,1,0,0,"
    "2,0",
    ",2,2,0,2,2,2,0,0,0,0,1,2,1,1,1,2,2,1,1,2,2,2,0,1,1,2,0,1,1,0,1,0,0,2,0,0,0,1,0,0,1,1,2,2,1,0,"
    "2,0",
    ",2,2,1,0,1,0,0,0,0,0,1,0,2,0,1,2,2,1,0,1,1,1,2,2,2,0,1,1,2,1,0,2,1,1,1,2,1,0,1,0,1,2,2,0,1,0,"
    "1,2",
    ",1,2,2,0,0,0,0,0,1,2,2,1,0,0,2,2,0,0,0,1,1,0,1,1,1,1,2,1,1,2,2,1,0,1,1,1,0,2,1,0,0,0,1,0,2,2,"
    "2,0",
    ",2,2,2,0,0,1,0,2,0,2,1,1,1,1,2,1,2,0,0,2,2,0,0,2,1,1,0,1,2,0,2,0,1,1,2,1,0,2,1,1,2,2,1,2,1,1,"
    "2,1",
    ",0,2,1,0,2,1,2,2,0,0,0,1,2,1,2,1,2,0,1,2,0,2,0,2,1,2,0,2,2,1,2,1,1,2,1,1,1,2,0,2,2,1,0,1,1,2,"
    "0,2",
    ",1,0,2,2,0,2,1,0,2,2,0,2,0,0,1,1,1,1,0,0,0,0,0,1,1,1,1,1,0,2,1,1,2,0,0,0,2,2,1,2,0,2,0,0,1,1,"
    "1,0",
    ",2,2,0,0,0,2,1,0,1,0,1,0,0,0,2,2,2,1,0,0,2,2,2,0,1,1,1,1,1,2,0,2,0,1,2,1,2,1,2,0,0,1,0,0,2,0,"
    "0,0",
    ",1,0,1,1,2,0,1,1,2,2,2,0,1,1,0,0,2,0,2,2,1,0,1,1,1,1,0,1,1,0,0,1,1,1,2,2,1,2,2,1,1,0,1,2,0,1,"
    "2,0",
    ",0,0,2,1,1,0,2,0,1,0,2,1,2,2,2,2,0,0,1,0,0,2,0,1,0,1,1,1,2,2,2,2,2,2,1,2,1,2,1,1,2,0,0,2,0,2,"
    "1,1",
    ",0,1,1,2,1,1,2,2,0,2,0,1,1,0,2,1,0,1,0,1,0,1,0,1,2,1,1,1,2,0,0,2,2,2,2,1,0,1,0,2,1,1,0,1,0,1,"
    "0,2",
    ",1,0,2,1,2,1,2,2,0,2,2,0,1,1,2,1,1,1,1,1,1,0,0,1,1,1,0,0,0,2,2,1,1,0,0,1,0,2,0,2,1,0,1,0,2,0,"
    "2,1",
    ",0,0,1,1,0,2,1,2,1,0,2,2,0,2,2,1,1,1,1,0,0,0,0,1,1,0,2,2,2,1,0,0,2,0,2,2,2,1,2,0,2,0,0,1,0,0,"
    "0,1",
    ",0,0,2,0,2,0,2,0,2,0,1,1,1,1,2,2,0,1,2,1,0,0,1,0,0,2,2,1,0,2,0,2,0,0,2,1,2,0,1,1,2,2,2,1,1,1,"
    "2,0",
    ",1,0,2,0,0,0,1,0,2,1,0,1,1,0,1,0,0,0,2,1,2,2,0,1,0,2,0,1,0,1,2,1,0,2,0,2,0,2,0,2,1,1,1,2,2,0,"
    "1,2",
    ",2,0,1,1,1,2,0,2,1,1,1,0,1,2,0,2,0,0,1,1,1,0,2,0,0,1,1,0,1,1,1,2,2,1,0,1,1,1,2,0,1,2,1,0,1,2,"
    "1,0",
    ",1,1,2,0,0,1,2,2,2,0,2,1,1,1,0,0,1,2,0,2,1,2,2,2,1,1,2,0,0,1,1,1,0,2,0,2,2,0,2,1,1,1,1,1,2,2,"
    "1,2",
    ",0,2,1,1,0,1,1,2,1,0,1,0,2,0,1,2,1,2,1,0,2,1,2,1,0,1,1,1,1,0,1,2,2,2,0,0,2,1,1,1,1,2,2,0,1,1,"
    "0,2",
    ",2,1,1,0,2,1,1,0,2,0,1,0,1,1,1,2,1,0,0,1,0,0,2,0,2,1,2,1,1,0,0,2,2,1,1,0,2,2,0,0,0,1,1,1,1,1,"
    "1,2",
    ",0,2,2,2,2,0,0,0,1,0,2,1,2,2,0,2,1,1,1,0,1,0,0,1,0,0,2,0,0,1,1,1,0,1,1,2,1,2,2,2,1,1,2,1,0,2,"
    "2,0",
    ",0,1,1,1,1,0,2,2,0,1,1,1,2,1,0,0,0,2,1,1,2,2,0,1,1,0,0,0,1,2,1,0,2,2,0,1,1,1,0,0,0,0,1,2,2,1,"
    "2,1",
    ",0,2,1,0,0,0,2,0,0,1,1,1,0,1,2,2,2,0,1,0,0,2,0,0,1,1,0,0,1,1,2,1,2,2,0,2,1,0,0,2,1,0,2,1,1,1,"
    "1,2",
    ",1,1,2,2,1,2,1,0,1,0,1,2,2,1,0,2,1,0,1,2,2,2,1,1,2,1,0,1,2,0,2,2,2,0,0,2,0,2,2,2,0,0,2,2,1,0,"
    "2,2",
    ",2,1,1,0,0,1,1,1,2,2,1,1,2,2,1,1,1,1,1,0,2,2,0,0,1,2,0,0,1,0,2,2,1,2,2,1,2,2,1,2,2,0,0,1,0,2,"
    "1,2",
    ",2,1,1,1,2,2,0,0,1,2,2,2,2,1,2,1,2,1,1,1,0,2,2,2,0,1,0,0,0,2,1,1,1,2,1,2,1,1,0,0,0,2,1,2,2,2,"
    "1,2",
    ",2,1,0,1,0,0,2,0,0,1,1,1,1,1,0,1,2,0,0,2,0,1,1,0,1,2,2,0,2,2,2,2,0,1,0,0,1,0,2,1,1,1,1,1,2,0,"
    "1,0",
    ",1,2,1,0,1,2,1,2,1,1,0,1,0,0,1,2,0,2,2,0,1,0,0,0,1,0,0,2,2,1,0,0,0,0,1,1,2,2,2,0,2,0,0,1,1,1,"
    "2,1",
    ",1,1,0,1,2,2,2,2,1,1,2,1,0,2,2,0,2,1,0,2,0,1,1,0,0,0,1,2,1,2,0,1,1,1,0,1,2,0,1,0,2,0,1,1,1,0,"
    "1,1",
    ",1,2,1,2,1,0,1,1,1,2,2,2,2,1,2,0,2,2,0,0,0,2,1,1,0,1,1,1,1,2,0,2,0,0,0,0,2,1,0,0,1,1,2,1,2,2,"
    "0,1",
    ",0,2,2,1,1,2,2,0,0,2,1,2,2,0,0,1,1,1,2,1,2,1,2,1,1,1,0,2,2,1,2,0,2,2,2,2,2,0,0,1,1,1,2,0,0,2,"
    "1,1",
    ",1,1,1,1,1,0,1,1,2,2,0,0,0,0,1,0,0,2,0,1,2,2,1,0,1,2,2,1,1,1,0,1,1,2,0,0,0,1,2,2,2,0,2,0,2,2,"
    "2,1",
    ",0,2,1,0,2,1,1,2,2,2,2,2,1,1,2,1,1,0,0,2,0,2,2,1,2,2,0,1,2,0,2,2,1,2,0,1,0,2,1,2,2,2,2,2,2,0,"
    "1,1",
    ",1,2,2,2,1,2,2,2,0,1,2,0,2,2,0,0,1,1,2,2,1,1,1,0,2,1,0,1,1,0,1,0,2,0,0,0,0,0,2,0,0,0,2,2,1,2,"
    "1,1",
    ",2,2,1,1,0,0,1,1,2,1,0,0,2,2,0,0,0,1,0,2,1,2,0,2,2,0,2,2,1,1,1,1,2,2,2,2,1,1,0,1,1,0,0,1,1,1,"
    "0,0",
    ",1,0,2,0,1,0,1,1,0,1,1,1,2,1,1,2,1,0,1,1,0,0,1,0,1,2,2,1,2,2,2,0,0,1,1,2,2,1,2,0,0,0,2,0,2,0,"
    "2,1",
    ",1,0,2,2,1,2,1,2,0,2,2,2,1,0,1,2,2,0,0,0,2,1,1,1,2,1,0,2,2,0,2,2,1,0,2,1,0,2,1,2,1,2,0,0,2,2,"
    "1,0",
    ",1,0,2,0,2,1,0,2,1,2,0,2,0,1,1,2,0,2,2,2,2,0,0,1,0,2,1,0,1,2,1,0,1,0,0,2,2,0,1,2,1,1,2,1,0,0,"
    "1,0",
    ",2,1,2,1,1,0,2,2,0,2,2,0,1,1,1,1,0,2,0,2,0,2,0,1,1,0,0,2,1,0,0,1,1,2,1,2,0,1,2,0,2,1,0,1,1,2,"
    "0,2",
    ",2,0,0,1,2,0,2,0,1,0,2,0,2,2,2,1,2,2,2,1,0,0,0,0,0,1,1,1,0,2,0,2,1,2,0,1,0,0,2,2,1,2,0,0,1,2,"
    "1,1",
    ",2,1,0,2,1,2,0,1,0,1,2,2,0,2,2,1,2,1,0,0,2,1,2,0,0,0,1,1,2,1,1,1,2,2,1,1,2,2,1,0,0,1,1,0,1,1,"
    "0,1",
    ",1,0,1,1,0,1,0,0,1,0,0,1,1,1,1,0,1,0,0,1,0,1,0,0,0,1,1,1,1,0,0,1,0,0,1,1,0,0,0,0,1,1,1,0,1,1,"
    "1,1",
    ",0,1,1,1,0,0,0,1,1,1,1,1,1,0,0,0,1,0,1,0,0,0,1,1,1,0,0],\"violation_rule\":null,\"details\":"
    "\"re",
    "tried update committed; state matches the new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9649,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9649,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9649,\"fault_model\":\"torn_program\","
    "\"choi",
    "ce_sequence\":[6,1,1,1,0,2,2,0,1,1,1,0,1],\"violation_rule\":null,\"details\":\"retried "
    "update c",
    "ommitted; state matches the new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9650,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9650,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9650,\"fault_model\":\"torn_program\","
    "\"choi",
    "ce_sequence\":[23,0,0,0,2,2,0,2,1],\"violation_rule\":null,\"details\":\"retried update "
    "committe",
    "d; state matches the new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9651,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9651,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9651,\"fault_model\":\"torn_program\","
    "\"choi",
    "ce_sequence\":[3],\"violation_rule\":null,\"details\":\"retried update committed; state "
    "matches ",
    "the new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9652,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9652,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9653,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9653,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9654,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9654,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9654,\"fault_model\":\"torn_program\","
    "\"choi",
    "ce_sequence\":[3],\"violation_rule\":null,\"details\":\"retried update committed; state "
    "matches ",
    "the new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9655,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9655,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9656,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9656,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9657,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[0],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9657,\"fault_model\":\"clean_cut\","
    "\"choice_",
    "sequence\":[1],\"violation_rule\":null,\"details\":\"retried update committed; state matches "
    "the",
    " new state\"}\n",
    NULL,
    "{\"schema_version\":1,\"record_type\":\"scan_preload_retry_result\",\"library\":\"esp_idf_"
    "nvs\",",
    "\"workload_seed\":539365400,\"cut_operation_index\":9657,\"fault_model\":\"torn_program\","
    "\"choi",
    "ce_sequence\":[0,0,0],\"violation_rule\":null,\"details\":\"retried update committed; state "
    "matc",
    "hes the new state\"}\n",
    NULL,
};

/* The plain campaign: 40 records, 3 of them violate a rule. Two are the overwrite's
 * cut_partial_value records, and one is the weak-sector stress record. */
static void test_campaign_finds_the_overwrite_and_the_weak_sector_stress_case(void)
{
    const struct scan_config config = nvs_campaign_config(false, false);
    const struct expected_summary expected = {40U, 30U, 8U, 0U, 1U, 1U, 3U, 15U};
    struct scan_summary summary = {0};
    FILE *output = run_nvs_campaign(&config, &summary);
    expect_record_lines(output, plain_campaign_records, 40U);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    expect_summary(&expected, &summary);
}

/* The retry campaign: 38 records, and the same two cut_partial_value records. */
static void test_retry_campaign_finds_the_overwrite_at_the_same_cuts(void)
{
    const struct scan_config config = nvs_campaign_config(true, false);
    const struct expected_summary expected = {38U, 30U, 8U, 0U, 0U, 0U, 2U, 15U};
    struct scan_summary summary = {0};
    FILE *output = run_nvs_campaign(&config, &summary);
    expect_record_lines(output, retry_campaign_records, 38U);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    expect_summary(&expected, &summary);
}

/* The preload plan is the smallest filler count whose update erases a sector: 628 filler puts. Each
 * put writes three entries, a BLOB_DATA with its data entry and a BLOB_IDX, and a page holds 126
 * entries. The update after 628 puts is 19 operations, and its tenth operation erases sector 1, at
 * address 4096, the page that the store moves to. The trace of 627 puts has no erase. */
static void test_preload_plan_erases_first_after_628_filler_puts(void)
{
    const struct scan_config config = nvs_campaign_config(false, true);
    struct scan_preload_plan plan = {false, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(esp_idf_nvs_scan_target(), &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(628U, plan.filler_put_count);
    struct scan_update_trace before = measure_update_after(627U);
    struct scan_update_trace planned = measure_update_after(628U);
    const size_t erases_before = count_erases(&before);
    const size_t erases_planned = count_erases(&planned);
    free(before.operations);
    free(planned.operations);
    TEST_ASSERT_EQUAL_UINT(0U, erases_before);
    TEST_ASSERT_EQUAL_UINT(1U, erases_planned);
}

/* The preload campaign: 52 records, and one violation, the weak-sector stress record. */
static void test_preload_campaign_finds_only_the_weak_sector_stress_case(void)
{
    const struct scan_config config = nvs_campaign_config(false, true);
    const struct expected_summary expected = {52U, 38U, 11U, 1U, 1U, 1U, 1U, 19U};
    struct scan_summary summary = {0};
    FILE *output = run_nvs_campaign(&config, &summary);
    expect_record_lines(output, preload_campaign_records, 52U);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    expect_summary(&expected, &summary);
}

/* The retry campaign with the preload: 50 records and no violation. */
static void test_retry_preload_campaign_finds_no_violation(void)
{
    const struct scan_config config = nvs_campaign_config(true, true);
    const struct expected_summary expected = {50U, 38U, 11U, 1U, 0U, 0U, 0U, 19U};
    struct scan_summary summary = {0};
    FILE *output = run_nvs_campaign(&config, &summary);
    expect_record_lines(output, retry_preload_campaign_records, 50U);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    expect_summary(&expected, &summary);
}

/* Checks the number-th operation of the trace, counted from 1, against its kind, address and
 * length. */
static void expect_trace_operation(const struct scan_update_trace *trace, size_t number,
                                   enum fsim_trace_operation kind, uint64_t address_bytes,
                                   uint64_t length_bytes)
{
    const struct scan_update_operation *operation = &trace->operations[number - 1U];
    TEST_ASSERT_EQUAL_INT(kind, operation->kind);
    TEST_ASSERT_EQUAL_UINT64(address_bytes, operation->address_bytes);
    TEST_ASSERT_EQUAL_UINT64(length_bytes, operation->length_bytes);
}

/* Plans the preload of seed 0x20261018 on the flash layout with resident keys, and measures the
 * update after the planned filler puts. The caller frees the operations of the trace. */
static struct scan_update_trace measure_resident_update(uint32_t *filler_put_count_out)
{
    struct scan_config config = {.flash_geometry = nvs_layout,
                                 .workload_seed = UINT64_C(0x20261018),
                                 .preload_before_update = true,
                                 .resident_keys = true};
    struct scan_preload_plan plan = {false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(esp_idf_nvs_scan_target(), &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    *filler_put_count_out = plan.filler_put_count;
    const struct scan_campaign campaign = {.target = esp_idf_nvs_scan_target(),
                                           .geometry = nvs_layout,
                                           .filler_put_count = plan.filler_put_count,
                                           .preload_before_update = true,
                                           .resident_keys = true};
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U, false};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_measure_update(&campaign, UINT64_C(0x20261018), &trace));
    return trace;
}

/* With resident keys the plan of seed 0x20261018 is reached with 613 filler puts, where the plain
 * preload needs 628: the first erase of the update then lies in a sector that holds a resident. */
static void test_resident_preload_plan_is_reached_with_613_filler_puts(void)
{
    uint32_t filler_put_count = 0U;
    struct scan_update_trace trace = measure_resident_update(&filler_put_count);

    TEST_ASSERT_EQUAL_UINT32(613U, filler_put_count);
    TEST_ASSERT_TRUE(trace.first_erase_resident);
    free(trace.operations);
}

/* The victim of the first reclaim of the resident update is page 1, at byte 4096, and it holds
 * three residents. Operation 9 is the FREEING write of page 1. Operation 10 writes the header of
 * page 15, the new page. Operations 11 to 19 copy the three residents of page 1 into page 15: each
 * copy reads one entry of page 1 and programs it into page 15, and the bitmap word of page 15 at
 * byte 61472 follows each copy. Operation 20 erases page 1, after the copies. */
static void test_resident_reclaim_copies_its_residents_before_erasing_its_victim(void)
{
    uint32_t filler_put_count = 0U;
    struct scan_update_trace trace = measure_resident_update(&filler_put_count);

    TEST_ASSERT_EQUAL_UINT64(9503U, trace.base_operation_count);
    TEST_ASSERT_EQUAL_size_t(28U, trace.count);
    expect_trace_operation(&trace, 9U, FSIM_TRACE_OPERATION_PROGRAM, 4096U, 4U);
    expect_trace_operation(&trace, 10U, FSIM_TRACE_OPERATION_PROGRAM, 61440U, 32U);
    expect_trace_operation(&trace, 11U, FSIM_TRACE_OPERATION_READ, 4288U, 32U);
    expect_trace_operation(&trace, 12U, FSIM_TRACE_OPERATION_PROGRAM, 61504U, 32U);
    expect_trace_operation(&trace, 13U, FSIM_TRACE_OPERATION_PROGRAM, 61472U, 4U);
    expect_trace_operation(&trace, 14U, FSIM_TRACE_OPERATION_READ, 4320U, 32U);
    expect_trace_operation(&trace, 15U, FSIM_TRACE_OPERATION_PROGRAM, 61536U, 32U);
    expect_trace_operation(&trace, 16U, FSIM_TRACE_OPERATION_PROGRAM, 61472U, 4U);
    expect_trace_operation(&trace, 17U, FSIM_TRACE_OPERATION_READ, 4352U, 32U);
    expect_trace_operation(&trace, 18U, FSIM_TRACE_OPERATION_PROGRAM, 61568U, 32U);
    expect_trace_operation(&trace, 19U, FSIM_TRACE_OPERATION_PROGRAM, 61472U, 4U);
    expect_trace_operation(&trace, 20U, FSIM_TRACE_OPERATION_ERASE, 4096U, 4096U);
    free(trace.operations);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_scan_target_is_named_esp_idf_nvs);
    RUN_TEST(test_scan_target_supports_only_the_flash_layout);
    RUN_TEST(test_scan_target_refuses_the_stm32f407_layouts);
    RUN_TEST(test_campaign_finds_the_overwrite_and_the_weak_sector_stress_case);
    RUN_TEST(test_retry_campaign_finds_the_overwrite_at_the_same_cuts);
    RUN_TEST(test_preload_plan_erases_first_after_628_filler_puts);
    RUN_TEST(test_preload_campaign_finds_only_the_weak_sector_stress_case);
    RUN_TEST(test_retry_preload_campaign_finds_no_violation);
    RUN_TEST(test_resident_preload_plan_is_reached_with_613_filler_puts);
    RUN_TEST(test_resident_reclaim_copies_its_residents_before_erasing_its_victim);
    return UNITY_END();
}
