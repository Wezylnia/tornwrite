#include <stdio.h>
#include <string.h>

#include <littlefs_kv/scan_target.h>
#include <scan/scan.h>
#include <unity.h>

void setUp(void)
{
}

void tearDown(void)
{
}

static int stream_contains(FILE *stream, const char *needle)
{
    char buffer[4352];
    const size_t needle_length = strlen(needle);
    size_t carry_length = 0U;
    if (stream == NULL || fseek(stream, 0L, SEEK_SET) != 0 ||
        needle_length >= sizeof(buffer) - 4096U) {
        return 0;
    }
    for (;;) {
        const size_t read_length = fread(&buffer[carry_length], 1U, 4096U, stream);
        buffer[carry_length + read_length] = '\0';
        if (strstr(buffer, needle) != NULL) {
            return 1;
        }
        if (read_length == 0U) {
            return 0;
        }
        const size_t total_length = carry_length + read_length;
        size_t next_carry_length = needle_length > 1U ? needle_length - 1U : 0U;
        if (next_carry_length > total_length) {
            next_carry_length = total_length;
        }
        memmove(buffer, &buffer[total_length - next_carry_length], next_carry_length);
        carry_length = next_carry_length;
    }
}

static int streams_equal(FILE *left, FILE *right)
{
    unsigned char left_buffer[4096];
    unsigned char right_buffer[4096];
    if (left == NULL || right == NULL || fseek(left, 0L, SEEK_SET) != 0 ||
        fseek(right, 0L, SEEK_SET) != 0) {
        return 0;
    }
    for (;;) {
        const size_t left_count = fread(left_buffer, 1U, sizeof(left_buffer), left);
        const size_t right_count = fread(right_buffer, 1U, sizeof(right_buffer), right);
        if (left_count != right_count || memcmp(left_buffer, right_buffer, left_count) != 0) {
            return 0;
        }
        if (left_count == 0U) {
            return ferror(left) == 0 && ferror(right) == 0;
        }
    }
}

static int stream_line_count(FILE *stream, unsigned long *count_out)
{
    int character = 0;
    int last_character = '\n';
    unsigned long count = 0UL;
    if (stream == NULL || fseek(stream, 0L, SEEK_SET) != 0) {
        return 0;
    }
    while ((character = fgetc(stream)) != EOF) {
        if (character == '\n') {
            ++count;
        }
        last_character = character;
    }
    if (ferror(stream) != 0 || last_character != '\n') {
        return 0;
    }
    *count_out = count;
    return 1;
}

static int campaign_counts_are_valid(const struct scan_summary *summary, FILE *output)
{
    unsigned long line_count = 0UL;
    return summary->violation_count == 0U && summary->clean_cut_cases > 0U &&
           summary->torn_program_cases > 0U && summary->torn_erase_cases > 0U &&
           summary->weak_sector_cases == 1U && summary->nested_recovery_cases == 1U &&
           stream_line_count(output, &line_count) && summary->record_count == line_count;
}

static int campaign_records_cover_fault_models(FILE *output)
{
    return stream_contains(output, "\"fault_model\":\"clean_cut\"") &&
           stream_contains(output, "\"fault_model\":\"torn_program\"") &&
           stream_contains(output, "\"fault_model\":\"torn_erase\"") &&
           stream_contains(output, "\"fault_model\":\"weak_sector\"") &&
           stream_contains(output, "\"choice_sequence\":") &&
           stream_contains(output, "nested recovery");
}

static void test_campaign_writes_deterministic_replayable_jsonl(void)
{
    struct scan_summary first_summary = {0};
    struct scan_summary second_summary = {0};
    FILE *first_output = tmpfile();
    FILE *second_output = tmpfile();
    if (first_output == NULL || second_output == NULL) {
        if (first_output != NULL) {
            (void)fclose(first_output);
        }
        if (second_output != NULL) {
            (void)fclose(second_output);
        }
        TEST_FAIL_MESSAGE("tmpfile failed");
        return;
    }
    const enum scan_status first_status =
        scan_run_campaign(lfs_kv_scan_target(), first_output, UINT64_C(0xA11CE), &first_summary);
    const enum scan_status second_status =
        scan_run_campaign(lfs_kv_scan_target(), second_output, UINT64_C(0xA11CE), &second_summary);
    const int first_summary_valid = campaign_counts_are_valid(&first_summary, first_output);
    const int records_valid = campaign_records_cover_fault_models(first_output);
    const int outputs_equal = streams_equal(first_output, second_output);
    const int second_close_status = fclose(second_output);
    const int first_close_status = fclose(first_output);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, first_status);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, second_status);
    TEST_ASSERT_EQUAL_UINT64(first_summary.record_count, second_summary.record_count);
    TEST_ASSERT_TRUE(first_summary_valid);
    TEST_ASSERT_TRUE(records_valid);
    TEST_ASSERT_TRUE(outputs_equal);
    TEST_ASSERT_EQUAL_INT(0, second_close_status);
    TEST_ASSERT_EQUAL_INT(0, first_close_status);
}

static void test_campaign_rejects_missing_arguments(void)
{
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    if (output == NULL) {
        TEST_FAIL_MESSAGE("tmpfile failed");
        return;
    }
    const enum scan_status null_stream_status =
        scan_run_campaign(lfs_kv_scan_target(), NULL, 1U, &summary);
    const enum scan_status null_summary_status =
        scan_run_campaign(lfs_kv_scan_target(), output, 1U, NULL);
    const enum scan_status null_target_status = scan_run_campaign(NULL, output, 1U, &summary);
    const int close_status = fclose(output);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, null_stream_status);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, null_summary_status);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, null_target_status);
    TEST_ASSERT_EQUAL_INT(0, close_status);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_campaign_writes_deterministic_replayable_jsonl);
    RUN_TEST(test_campaign_rejects_missing_arguments);
    return UNITY_END();
}
