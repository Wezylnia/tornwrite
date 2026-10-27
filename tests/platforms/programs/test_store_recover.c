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

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_store_recover_on_a_device_prints_its_pass_line_and_returns_zero);
    RUN_TEST(test_store_recover_whose_first_erase_fails_names_the_erase_step);
    RUN_TEST(test_store_recover_whose_format_fails_names_the_format_step);
    RUN_TEST(test_store_recover_whose_last_flash_call_fails_names_the_close_step);
    return UNITY_END();
}
