#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <scan/scan.h>
#include <unity.h>

#include "scan_cli.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* The arguments of a plan search of littlefs on 8 sectors of 256 bytes with the seed 0x20261018,
 * and the exploration word preload. */
static char *plan_arguments[] = {"find_preload_plan", "littlefs", "8x256-prog16", "0x20261018",
                                 "preload"};

/* Parses the first `count` of `arguments` into `request`, which starts filled with 0xA5 bytes, and
 * returns the parser's result. */
static bool parse_plan_request(char **arguments, int count, struct scan_cli_plan_request *request)
{
    memset(request, 0xA5, sizeof(*request));
    return scan_cli_parse_plan_request(count, arguments, request);
}

/* Checks that a refused request is left as it was: it still holds the 0xA5 bytes it started with.
 */
static void expect_request_unchanged(const struct scan_cli_plan_request *request)
{
    struct scan_cli_plan_request untouched;
    memset(&untouched, 0xA5, sizeof(untouched));
    TEST_ASSERT_EQUAL_MEMORY(&untouched, request, sizeof(untouched));
}

/* The request names the library's target, the geometry and the seed of its arguments. */
static void test_plan_request_takes_the_target_geometry_and_seed(void)
{
    struct scan_cli_plan_request request;

    TEST_ASSERT_TRUE(parse_plan_request(plan_arguments, 5, &request));
    TEST_ASSERT_EQUAL_PTR(scan_cli_find_target("littlefs"), request.target);
    TEST_ASSERT_EQUAL_MEMORY(scan_cli_find_geometry("8x256-prog16"), &request.config.flash_geometry,
                             sizeof(request.config.flash_geometry));
    TEST_ASSERT_EQUAL_UINT64(0x20261018U, request.config.workload_seed);
}

/* The word preload is applied to the configuration, and without it the configuration has no
 * preload. */
static void test_plan_request_applies_the_preload_word(void)
{
    struct scan_cli_plan_request request;

    TEST_ASSERT_TRUE(parse_plan_request(plan_arguments, 5, &request));
    TEST_ASSERT_TRUE(request.config.preload_before_update);
    TEST_ASSERT_TRUE(parse_plan_request(plan_arguments, 4, &request));
    TEST_ASSERT_FALSE(request.config.preload_before_update);
}

/* An unknown library is a usage error, and the request is left as it was. */
static void test_plan_request_refuses_an_unknown_library(void)
{
    struct scan_cli_plan_request request;
    char *arguments[] = {"find_preload_plan", "nolib", "8x256-prog16", "0x20261018"};

    TEST_ASSERT_FALSE(parse_plan_request(arguments, 4, &request));
    expect_request_unchanged(&request);
}

/* An unknown geometry is a usage error, and the request is left as it was. */
static void test_plan_request_refuses_an_unknown_geometry(void)
{
    struct scan_cli_plan_request request;
    char *arguments[] = {"find_preload_plan", "littlefs", "9x9", "0x20261018"};

    TEST_ASSERT_FALSE(parse_plan_request(arguments, 4, &request));
    expect_request_unchanged(&request);
}

/* A seed that is not a number is a usage error, and the request is left as it was. */
static void test_plan_request_refuses_a_malformed_seed(void)
{
    struct scan_cli_plan_request request;
    char *arguments[] = {"find_preload_plan", "littlefs", "8x256-prog16", "0xzz"};

    TEST_ASSERT_FALSE(parse_plan_request(arguments, 4, &request));
    expect_request_unchanged(&request);
}

/* A plan word is not an exploration word of a plan search, so it is a usage error. */
static void test_plan_request_refuses_a_plan_word(void)
{
    struct scan_cli_plan_request request;
    char *arguments[] = {"find_preload_plan", "littlefs", "8x256-prog16", "0x20261018", "plan=7"};

    TEST_ASSERT_FALSE(parse_plan_request(arguments, 5, &request));
    expect_request_unchanged(&request);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_plan_request_takes_the_target_geometry_and_seed);
    RUN_TEST(test_plan_request_applies_the_preload_word);
    RUN_TEST(test_plan_request_refuses_an_unknown_library);
    RUN_TEST(test_plan_request_refuses_an_unknown_geometry);
    RUN_TEST(test_plan_request_refuses_a_malformed_seed);
    RUN_TEST(test_plan_request_refuses_a_plan_word);
    return UNITY_END();
}
