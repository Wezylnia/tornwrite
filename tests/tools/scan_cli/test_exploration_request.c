#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <explore/explore.h>
#include <scan/scan.h>
#include <unity.h>

#include "scan_cli.h"

/* The diagnostics that the parser writes for a refused word go to standard error and are not
 * asserted: each refusal is tested through its return value and the cleared request. */

void setUp(void)
{
}

void tearDown(void)
{
}

/* Parses the seven words of an exploration into `request`, which starts filled with 0xA5 bytes. */
static bool parse_words(const char *library, const char *geometry, const char *output,
                        const char *seed, const char *value_changes, const char *run_limit,
                        const char *pruning, struct scan_cli_exploration_request *request)
{
    char *arguments[] = {"explore",    (char *)library,       (char *)geometry,  (char *)output,
                         (char *)seed, (char *)value_changes, (char *)run_limit, (char *)pruning};
    memset(request, 0xA5, sizeof(*request));
    return scan_cli_parse_exploration_request(arguments, request);
}

/* Checks that a refused request is cleared. */
static void expect_cleared(const struct scan_cli_exploration_request *request)
{
    TEST_ASSERT_NULL(request->target);
    TEST_ASSERT_NULL(request->output_path);
    TEST_ASSERT_EQUAL_UINT(0U, request->config.flash_geometry.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT64(0U, request->config.workload_seed);
    TEST_ASSERT_EQUAL_UINT32(0U, request->limits.max_value_changes);
    TEST_ASSERT_EQUAL_UINT64(0U, request->limits.max_runs_per_case);
    TEST_ASSERT_FALSE(request->limits.prune_states);
}

static void test_request_reads_every_word_of_an_exploration(void)
{
    static const char output[] = "explore.jsonl";
    struct scan_cli_exploration_request request;

    TEST_ASSERT_TRUE(
        parse_words("flashdb", "16x4096-prog1", output, "0x20261018", "2", "4096", "on", &request));
    TEST_ASSERT_EQUAL_STRING("flashdb", request.target->name);
    TEST_ASSERT_EQUAL_UINT(4096U, request.config.flash_geometry.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT(16U, request.config.flash_geometry.sector_count);
    TEST_ASSERT_EQUAL_UINT(1U, request.config.flash_geometry.read_unit_bytes);
    TEST_ASSERT_EQUAL_UINT(1U, request.config.flash_geometry.program_unit_bytes);
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0x20261018), request.config.workload_seed);
    TEST_ASSERT_FALSE(request.config.retry_interrupted_update);
    TEST_ASSERT_FALSE(request.config.preload_before_update);
    TEST_ASSERT_FALSE(request.config.choose_completed_units);
    TEST_ASSERT_EQUAL_PTR(output, request.output_path);
    TEST_ASSERT_EQUAL_UINT32(2U, request.limits.max_value_changes);
    TEST_ASSERT_EQUAL_UINT64(4096U, request.limits.max_runs_per_case);
    TEST_ASSERT_TRUE(request.limits.prune_states);
}

static void test_request_reads_pruning_off(void)
{
    struct scan_cli_exploration_request request;

    TEST_ASSERT_TRUE(
        parse_words("littlefs", "8x256-prog16", "out.jsonl", "1", "0", "1", "off", &request));
    TEST_ASSERT_FALSE(request.limits.prune_states);
}

/* The value-change bound takes every 32-bit value, from 0 to 4294967295, and refuses 4294967296. */
static void test_request_takes_the_value_change_bound_at_both_ends(void)
{
    struct scan_cli_exploration_request request;

    TEST_ASSERT_TRUE(
        parse_words("littlefs", "8x256-prog16", "out.jsonl", "1", "0", "1", "on", &request));
    TEST_ASSERT_EQUAL_UINT32(0U, request.limits.max_value_changes);
    TEST_ASSERT_TRUE(parse_words("littlefs", "8x256-prog16", "out.jsonl", "1", "4294967295", "1",
                                 "on", &request));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, request.limits.max_value_changes);
    TEST_ASSERT_FALSE(parse_words("littlefs", "8x256-prog16", "out.jsonl", "1", "4294967296", "1",
                                  "on", &request));
    expect_cleared(&request);
}

/* The run limit takes every 64-bit value from 1 to 18446744073709551615, and refuses 0 and
 * 18446744073709551616. */
static void test_request_takes_the_run_limit_from_one_to_the_largest(void)
{
    struct scan_cli_exploration_request request;

    TEST_ASSERT_FALSE(
        parse_words("littlefs", "8x256-prog16", "out.jsonl", "1", "0", "0", "on", &request));
    expect_cleared(&request);
    TEST_ASSERT_TRUE(
        parse_words("littlefs", "8x256-prog16", "out.jsonl", "1", "0", "1", "on", &request));
    TEST_ASSERT_EQUAL_UINT64(1U, request.limits.max_runs_per_case);
    TEST_ASSERT_TRUE(parse_words("littlefs", "8x256-prog16", "out.jsonl", "1", "0",
                                 "18446744073709551615", "on", &request));
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, request.limits.max_runs_per_case);
    TEST_ASSERT_FALSE(parse_words("littlefs", "8x256-prog16", "out.jsonl", "1", "0",
                                  "18446744073709551616", "on", &request));
    expect_cleared(&request);
}

/* An unknown library, an unknown geometry, a seed, a bound and a pruning word that are not
 * numbers or switches are each refused, and the request is cleared. */
static void test_request_refuses_each_invalid_word(void)
{
    struct scan_cli_exploration_request request;

    TEST_ASSERT_FALSE(
        parse_words("ext4", "8x256-prog16", "out.jsonl", "1", "0", "1", "on", &request));
    expect_cleared(&request);
    TEST_ASSERT_FALSE(
        parse_words("littlefs", "8x255-prog16", "out.jsonl", "1", "0", "1", "on", &request));
    expect_cleared(&request);
    TEST_ASSERT_FALSE(
        parse_words("littlefs", "8x256-prog16", "out.jsonl", "seed", "0", "1", "on", &request));
    expect_cleared(&request);
    TEST_ASSERT_FALSE(
        parse_words("littlefs", "8x256-prog16", "out.jsonl", "1", "-1", "1", "on", &request));
    expect_cleared(&request);
    TEST_ASSERT_FALSE(
        parse_words("littlefs", "8x256-prog16", "out.jsonl", "1", "0", "1", "yes", &request));
    expect_cleared(&request);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_request_reads_every_word_of_an_exploration);
    RUN_TEST(test_request_reads_pruning_off);
    RUN_TEST(test_request_takes_the_value_change_bound_at_both_ends);
    RUN_TEST(test_request_takes_the_run_limit_from_one_to_the_largest);
    RUN_TEST(test_request_refuses_each_invalid_word);
    return UNITY_END();
}
