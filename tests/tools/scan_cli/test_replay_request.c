#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <scan/record.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <unity.h>

#include "scan_cli.h"

/* The diagnostics that the parser writes for a refused word go to standard error and are not
 * asserted: each refusal is tested through its return value and the request it leaves. */

void setUp(void)
{
}

void tearDown(void)
{
}

/* Parses the seven words of a replay into `request`, which starts zeroed. */
static bool parse_words(const char *library, const char *geometry, const char *seed,
                        const char *fault_model, const char *cut, const char *choices,
                        struct scan_cli_replay_request *request)
{
    char *arguments[] = {"replay",       (char *)library,     (char *)geometry,
                         (char *)seed,   (char *)fault_model, (char *)cut,
                         (char *)choices};
    *request = (struct scan_cli_replay_request){0};
    return scan_cli_parse_replay_request(arguments, request);
}

static void test_request_reads_every_word_of_a_replay(void)
{
    static const uint32_t expected_choices[4] = {0U, 2U, 0U, 1U};
    struct scan_cli_replay_request request;

    TEST_ASSERT_TRUE(parse_words("flashdb", "16x4096-prog1", "0x20261018", "torn_program", "156",
                                 "0,2,0,1", &request));
    TEST_ASSERT_EQUAL_STRING("flashdb", request.target->name);
    TEST_ASSERT_EQUAL_UINT(4096U, request.config.flash_geometry.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT(16U, request.config.flash_geometry.sector_count);
    TEST_ASSERT_EQUAL_UINT(1U, request.config.flash_geometry.read_unit_bytes);
    TEST_ASSERT_EQUAL_UINT(1U, request.config.flash_geometry.program_unit_bytes);
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0x20261018), request.config.workload_seed);
    TEST_ASSERT_FALSE(request.config.retry_interrupted_update);
    TEST_ASSERT_FALSE(request.config.preload_before_update);
    TEST_ASSERT_EQUAL_INT(SCAN_FAULT_TORN_PROGRAM, request.fault_model);
    TEST_ASSERT_EQUAL_UINT64(156U, request.cut_index);
    TEST_ASSERT_EQUAL_UINT(4U, request.choice_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected_choices, request.choices, 4U);
    free(request.choices);
}

/* Each fault model word reads as its model. */
static void test_request_reads_each_fault_model_word(void)
{
    static const char *const words[] = {"clean_cut", "torn_program", "torn_erase", "weak_sector"};
    static const enum scan_fault_model models[] = {SCAN_FAULT_CLEAN_CUT, SCAN_FAULT_TORN_PROGRAM,
                                                   SCAN_FAULT_TORN_ERASE, SCAN_FAULT_WEAK_SECTOR};

    for (size_t index = 0U; index < sizeof(words) / sizeof(words[0]); ++index) {
        struct scan_cli_replay_request request;
        TEST_ASSERT_TRUE_MESSAGE(
            parse_words("littlefs", "8x256-prog16", "1", words[index], "1", "", &request),
            words[index]);
        TEST_ASSERT_EQUAL_INT_MESSAGE(models[index], request.fault_model, words[index]);
        free(request.choices);
    }
}

/* The empty choice word is the empty sequence, which is no allocation, and the word @file reads a
 * sequence from a file. */
static void test_request_reads_the_empty_sequence_and_a_choice_file(void)
{
    static const char path[] = "scan-cli-request-choices-test.txt";
    static const uint32_t expected[2] = {3U, 1U};
    char argument[sizeof(path) + 1U] = {'@', '\0'};
    struct scan_cli_replay_request request;
    FILE *file = NULL;

    TEST_ASSERT_TRUE(parse_words("spiffs", "8x256-prog16", "5", "clean_cut", "2", "", &request));
    TEST_ASSERT_NULL(request.choices);
    TEST_ASSERT_EQUAL_UINT(0U, request.choice_count);
    file = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(file);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_UINT(4U, fwrite("3,1\n", 1U, 4U, file));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(file));
    for (size_t index = 0U; index < sizeof(path); ++index) {
        argument[index + 1U] = path[index];
    }
    TEST_ASSERT_TRUE(
        parse_words("spiffs", "8x256-prog16", "5", "clean_cut", "2", argument, &request));
    TEST_ASSERT_EQUAL_UINT(2U, request.choice_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, request.choices, 2U);
    free(request.choices);
    TEST_ASSERT_EQUAL_INT(0, remove(path));
}

/* Each word that cannot be read refuses the request and leaves no allocation: the library, the
 * geometry, the seed, the fault model, the cut index and the choices. */
static void test_request_refuses_each_word_that_cannot_be_read(void)
{
    /* The words of a replay with one word that cannot be read, in the order of the arguments. */
    static const char *const refused[][6] = {
        {"nolib", "8x256-prog16", "1", "clean_cut", "1", "0"},
        {"littlefs", "8x256", "1", "clean_cut", "1", "0"},
        {"littlefs", "8x256-prog16", "-1", "clean_cut", "1", "0"},
        {"littlefs", "8x256-prog16", "1", "cut", "1", "0"},
        {"littlefs", "8x256-prog16", "1", "clean_cut", "x", "0"},
        {"littlefs", "8x256-prog16", "1", "clean_cut", "1", "0,,1"},
    };

    for (size_t index = 0U; index < sizeof(refused) / sizeof(refused[0]); ++index) {
        struct scan_cli_replay_request request;
        TEST_ASSERT_FALSE_MESSAGE(parse_words(refused[index][0], refused[index][1],
                                              refused[index][2], refused[index][3],
                                              refused[index][4], refused[index][5], &request),
                                  "a request with a word that cannot be read");
        TEST_ASSERT_NULL(request.choices);
        TEST_ASSERT_EQUAL_UINT(0U, request.choice_count);
    }
}

/* The range line of a replay is one line: the word bytes_at_cut, the address and the length in
 * decimal, and the stored values in lowercase hexadecimal. The 16 bytes are the superblock of the
 * LittleFS device, as test_scan_replay.c pins them. */
static void test_range_bytes_line_is_written_as_one_literal_line(void)
{
    uint8_t stored[16] = {0x01U, 0x00U, 0x00U, 0x00U, 0xf0U, 0x0fU, 0xffU, 0xf7U,
                          0x6cU, 0x69U, 0x74U, 0x74U, 0x6cU, 0x65U, 0x66U, 0x73U};
    struct scan_replay_byte_range range = {
        .address_bytes = 0U, .length_bytes = 16U, .bytes_out = stored, .captured = true};
    const char expected[] =
        "bytes_at_cut address_bytes=0 length_bytes=16 hex=01000000f00ffff76c6974746c656673\n";
    const size_t expected_length = sizeof(expected) - 1U;
    char line[sizeof(expected)] = {0};
    FILE *stream = tmpfile();

    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_TRUE(scan_cli_write_range_bytes(stream, &range));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_EQUAL_UINT(expected_length, fread(line, 1U, expected_length, stream));
    TEST_ASSERT_EQUAL_MEMORY(expected, line, expected_length);
    TEST_ASSERT_EQUAL_INT(EOF, fgetc(stream));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_request_reads_every_word_of_a_replay);
    RUN_TEST(test_request_reads_each_fault_model_word);
    RUN_TEST(test_request_reads_the_empty_sequence_and_a_choice_file);
    RUN_TEST(test_request_refuses_each_word_that_cannot_be_read);
    RUN_TEST(test_range_bytes_line_is_written_as_one_literal_line);
    return UNITY_END();
}
