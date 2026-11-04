#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <store_recover.h>
#include <unity.h>

#include "engine_fixture.h"
#include "failing_port.h"

/* The store-and-recover program that every RTOS platform runs, on the host: on a flashsim device of
 * 16 sectors of 4096 bytes through a counting port, with its output captured. A run that passes
 * prints its pass line and returns 0; a run whose flash fails prints the failed step and returns 1.
 */

#define OUTPUT_BYTES 128U

/* The failures of a run, as the fields of the same names of struct failing_port_state. */
struct run_failures {
    size_t fail_call_number;
    size_t fail_from_call_number;
    size_t failing_sector;
};

static const struct run_failures no_failure = {0U, 0U, FAILING_PORT_NO_SECTOR};

static struct fsim_device *test_device;
static struct store_recover test_program;
static struct store_recover test_checker;
static char output[OUTPUT_BYTES];
static size_t output_length;

void setUp(void)
{
    memset(output, 0, sizeof(output));
    output_length = 0U;
    test_device = fixture_create_device();
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Appends text and its terminator to the captured output, which holds at most OUTPUT_BYTES - 1
 * characters. */
static void capture(const char *text)
{
    const size_t length = strlen(text);

    if (length >= OUTPUT_BYTES - output_length) {
        TEST_FAIL_MESSAGE("the program printed more than the captured output holds");
    }
    memcpy(&output[output_length], text, length + 1U);
    output_length += length;
}

/* Runs the program on the device through state, which counts the calls and fails the calls that
 * failures names. */
static uint32_t run_through(struct failing_port_state *state, const struct run_failures *failures)
{
    struct fkv_flash_port device = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &device));
    const struct fkv_flash_port port = failing_port_wrap(state, &device);
    state->fail_call_number = failures->fail_call_number;
    state->fail_from_call_number = failures->fail_from_call_number;
    state->failing_sector = failures->failing_sector;
    return store_recover_run(&test_program, &port, capture);
}

static void test_store_recover_on_a_device_prints_its_pass_line_and_returns_zero(void)
{
    struct failing_port_state state = {0};

    TEST_ASSERT_EQUAL_UINT32(0U, run_through(&state, &no_failure));
    TEST_ASSERT_EQUAL_STRING("store-and-recover: PASS\n", output);
}

/* The program erases every sector first, and the erase of sector 0, the first call, fails. */
static void test_store_recover_whose_first_erase_fails_names_the_erase_step(void)
{
    static const struct run_failures sector_zero = {0U, 0U, 0U};
    struct failing_port_state state = {0};

    TEST_ASSERT_EQUAL_UINT32(1U, run_through(&state, &sector_zero));
    TEST_ASSERT_EQUAL_STRING("store-and-recover: FAIL erase\n", output);
    TEST_ASSERT_EQUAL_UINT(1U, state.calls);
}

/* The program's erases of the 16 sectors are calls 1 to 16; call 17 is the first erase of
 * fkv_format, which then returns FLASH_ERROR. */
static void test_store_recover_whose_format_fails_names_the_format_step(void)
{
    static const struct run_failures call_seventeen = {17U, 0U, FAILING_PORT_NO_SECTOR};
    struct failing_port_state state = {0};

    TEST_ASSERT_EQUAL_UINT32(1U, run_through(&state, &call_seventeen));
    TEST_ASSERT_EQUAL_STRING("store-and-recover: FAIL format\n", output);
    TEST_ASSERT_EQUAL_UINT(17U, state.calls);
}

/* The last flash call of a run that passes is the seal of the close of the second store. When
 * every call from it on fails, the close writes its seal in no sector and fails. */
static void test_store_recover_whose_last_flash_call_fails_names_the_close_step(void)
{
    struct failing_port_state state = {0};
    struct run_failures from_the_last_call = no_failure;

    TEST_ASSERT_EQUAL_UINT32(0U, run_through(&state, &no_failure));
    from_the_last_call.fail_from_call_number = state.calls;
    fsim_device_destroy(test_device);
    test_device = fixture_create_device();
    memset(output, 0, sizeof(output));
    output_length = 0U;
    TEST_ASSERT_EQUAL_UINT32(1U, run_through(&state, &from_the_last_call));
    TEST_ASSERT_EQUAL_STRING("store-and-recover: FAIL close\n", output);
}

/* The value of a key in a round, by the formula of store_recover.c: the key byte, the round and the
 * index of the byte are added. */
static void expected_value(uint8_t *value, uint8_t key, uint8_t round)
{
    for (size_t index = 0U; index < STORE_RECOVER_VALUE_BYTES; ++index) {
        value[index] = (uint8_t)(key + round + index);
    }
}

/* Erases every sector of the device, formats the store and puts the key "a" with the given round,
 * then closes the store. The store holds one key, which the check of the workload can match only by
 * round. */
static void format_and_put_key_a(uint8_t round)
{
    struct fkv_flash_port device_port = {0};
    static struct fkv_store writer;
    uint8_t key = 'a';
    uint8_t value[STORE_RECOVER_VALUE_BYTES];

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &device_port));
    for (size_t sector = 0U; sector < device_port.sector_count; ++sector) {
        TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, device_port.erase(device_port.context, sector));
    }
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_format(&writer, &device_port));
    expected_value(value, key, round);
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_put(&writer, &key, 1U, value, STORE_RECOVER_VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_close(&writer));
}

/* The whole workload has run, and the store holds the state after all its operations. */
static void test_store_recover_check_matches_the_state_after_the_whole_workload(void)
{
    struct failing_port_state state = {0};
    struct fkv_flash_port device_port = {0};
    uint32_t matched = 0U;

    TEST_ASSERT_EQUAL_UINT32(0U, run_through(&state, &no_failure));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &device_port));
    TEST_ASSERT_EQUAL_UINT32(0U, store_recover_check_prefix(&test_checker, &device_port, &matched));
    TEST_ASSERT_EQUAL_UINT32(STORE_RECOVER_OPERATION_COUNT, matched);
}

/* A store that holds only the put of "a" in round 1 holds the state after the first operation. */
static void test_store_recover_check_matches_the_state_after_one_operation(void)
{
    struct fkv_flash_port device_port = {0};
    uint32_t matched = 99U;

    format_and_put_key_a(1U);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &device_port));
    TEST_ASSERT_EQUAL_UINT32(0U, store_recover_check_prefix(&test_checker, &device_port, &matched));
    TEST_ASSERT_EQUAL_UINT32(1U, matched);
}

/* The value of "a" in round 5 belongs to no state of the workload, so the check fails and writes no
 * count. */
static void test_store_recover_check_rejects_a_value_of_no_state(void)
{
    struct fkv_flash_port device_port = {0};
    uint32_t matched = 99U;

    format_and_put_key_a(5U);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &device_port));
    TEST_ASSERT_EQUAL_UINT32(1U, store_recover_check_prefix(&test_checker, &device_port, &matched));
    TEST_ASSERT_EQUAL_UINT32(99U, matched);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_store_recover_on_a_device_prints_its_pass_line_and_returns_zero);
    RUN_TEST(test_store_recover_whose_first_erase_fails_names_the_erase_step);
    RUN_TEST(test_store_recover_whose_format_fails_names_the_format_step);
    RUN_TEST(test_store_recover_whose_last_flash_call_fails_names_the_close_step);
    RUN_TEST(test_store_recover_check_matches_the_state_after_the_whole_workload);
    RUN_TEST(test_store_recover_check_matches_the_state_after_one_operation);
    RUN_TEST(test_store_recover_check_rejects_a_value_of_no_state);
    return UNITY_END();
}
