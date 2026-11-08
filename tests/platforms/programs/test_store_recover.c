#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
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
 *
 * No test reaches the error statuses of fkv_iterator_next in holds_only_state_keys.
 * BUFFER_TOO_SMALL needs a key longer than FKV_MAX_KEY_BYTES, or a value longer than the read
 * buffer of STORE_RECOVER_VALUE_BYTES (64 bytes, which equals the default FKV_MAX_VALUE_BYTES).
 * fkv_put refuses both, so no stored entry is that long, unless FKV_MAX_VALUE_BYTES is configured
 * above 64. INVALID_ARGUMENT and NOT_OPEN need a call that the check does not make: a NULL
 * argument, or a store that is closed while the walk runs. The walk reads the store's table in
 * memory and makes no flash call (engine/src/iterator.c), so no failing port reaches it. */

#define OUTPUT_BYTES  128U
#define MESSAGE_BYTES 64U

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
static size_t acknowledgement_count;
static uint32_t acknowledgements[STORE_RECOVER_OPERATION_COUNT];

void setUp(void)
{
    memset(output, 0, sizeof(output));
    output_length = 0U;
    test_device = fixture_create_device();
    test_program.acknowledge = NULL;
    test_program.has_stack_margin = NULL;
    acknowledgement_count = 0U;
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

/* Erases every sector of the device, formats the store, puts the key "a" with the given value and
 * closes the store. The store holds one key, which the check of the workload can match only by its
 * value. */
static void format_and_put_key_a_value(const uint8_t *value)
{
    struct fkv_flash_port device_port = {0};
    static struct fkv_store writer;
    uint8_t key = 'a';

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &device_port));
    for (size_t sector = 0U; sector < device_port.sector_count; ++sector) {
        TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, device_port.erase(device_port.context, sector));
    }
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_format(&writer, &device_port));
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_put(&writer, &key, 1U, value, STORE_RECOVER_VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_close(&writer));
}

/* Formats the store and puts the key "a" with the value of the given round. */
static void format_and_put_key_a(uint8_t round)
{
    uint8_t value[STORE_RECOVER_VALUE_BYTES];

    expected_value(value, (uint8_t)'a', round);
    format_and_put_key_a_value(value);
}

/* The store holds the key "a" with the value of round one, changed in its last byte. No state of
 * the workload holds that value, so the check fails and leaves its count as it was. */
static void test_store_recover_check_rejects_a_value_that_differs_in_its_last_byte(void)
{
    struct fkv_flash_port device_port = {0};
    uint8_t value[STORE_RECOVER_VALUE_BYTES];
    uint32_t matched = 99U;

    expected_value(value, (uint8_t)'a', 1U);
    value[STORE_RECOVER_VALUE_BYTES - 1U] = (uint8_t)(value[STORE_RECOVER_VALUE_BYTES - 1U] + 1U);
    format_and_put_key_a_value(value);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &device_port));
    TEST_ASSERT_EQUAL_UINT32(1U, store_recover_check_prefix(&test_checker, &device_port, &matched));
    TEST_ASSERT_EQUAL_UINT32(99U, matched);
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

/* The operations of the workload as the test writes them: a put of the round's value when is_put is
 * set, and a delete otherwise. */
struct test_step {
    bool is_put;
    uint8_t key;
    uint8_t round;
};

static const struct test_step test_steps[STORE_RECOVER_OPERATION_COUNT] = {
    {true, 'a', 1U},  {true, 'b', 1U}, {true, 'c', 1U}, {true, 'd', 1U},
    {true, 'e', 1U},  {true, 'f', 1U}, {true, 'g', 1U}, {true, 'h', 1U},
    {false, 'c', 0U}, {true, 'i', 2U}, {true, 'z', 3U}, {false, 'b', 0U},
};

/* Erases every sector of the device and formats the store through writer, which stays open. */
static void erase_and_format(struct fkv_store *writer, const struct fkv_flash_port *device_port)
{
    for (size_t sector = 0U; sector < device_port->sector_count; ++sector) {
        TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, device_port->erase(device_port->context, sector));
    }
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_format(writer, device_port));
}

/* Formats the device and performs the first operations of the workload through writer, which stays
 * open. */
static void format_and_write_workload(struct fkv_store *writer, uint32_t operations)
{
    struct fkv_flash_port device_port = {0};
    uint8_t value[STORE_RECOVER_VALUE_BYTES];

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &device_port));
    erase_and_format(writer, &device_port);
    for (uint32_t step = 0U; step < operations; ++step) {
        const struct test_step *next = &test_steps[step];

        if (next->is_put) {
            expected_value(value, next->key, next->round);
            TEST_ASSERT_EQUAL_INT(
                FKV_OK, fkv_put(writer, &next->key, 1U, value, STORE_RECOVER_VALUE_BYTES));
        } else {
            TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_delete(writer, &next->key, 1U));
        }
    }
}

/* Writes the first operations of the workload into a freshly formatted store and closes it. */
static void write_workload_prefix(uint32_t operations)
{
    static struct fkv_store writer;

    format_and_write_workload(&writer, operations);
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_close(&writer));
}

/* Writes the first operations of the workload and leaves the store open, so that its last record is
 * not a seal: the flash is unsealed, as a run that stops before its close leaves it. */
static void leave_workload_unsealed(uint32_t operations)
{
    static struct fkv_store writer;

    format_and_write_workload(&writer, operations);
}

/* A formatted store with no key holds the state after no operation. */
static void test_store_recover_check_matches_the_formatted_empty_store_as_zero_operations(void)
{
    struct fkv_flash_port device_port = {0};
    uint32_t matched = 99U;

    write_workload_prefix(0U);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &device_port));
    TEST_ASSERT_EQUAL_UINT32(0U, store_recover_check_prefix(&test_checker, &device_port, &matched));
    TEST_ASSERT_EQUAL_UINT32(0U, matched);
}

/* After nine operations the eight puts have run and "c" is deleted: the store holds a, b and d to
 * h, and no "c" and no "i". */
static void test_store_recover_check_matches_a_state_where_a_key_was_deleted(void)
{
    struct fkv_flash_port device_port = {0};
    uint32_t matched = 99U;

    write_workload_prefix(9U);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &device_port));
    TEST_ASSERT_EQUAL_UINT32(0U, store_recover_check_prefix(&test_checker, &device_port, &matched));
    TEST_ASSERT_EQUAL_UINT32(9U, matched);
}

/* The engine refuses a port without a read function, so the store does not open and the check
 * fails. */
static void test_store_recover_check_fails_when_the_store_does_not_open(void)
{
    struct fkv_flash_port device_port = {0};
    uint32_t matched = 99U;

    write_workload_prefix(STORE_RECOVER_OPERATION_COUNT);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &device_port));
    device_port.read = NULL;
    TEST_ASSERT_EQUAL_UINT32(1U, store_recover_check_prefix(&test_checker, &device_port, &matched));
    TEST_ASSERT_EQUAL_UINT32(99U, matched);
}

/* A store that holds the key "x" holds a key that the workload never writes, so no state matches.
 */
static void test_store_recover_check_fails_on_a_key_outside_the_workload(void)
{
    struct fkv_flash_port device_port = {0};
    static struct fkv_store extra;
    uint8_t key = 'x';
    uint8_t value[STORE_RECOVER_VALUE_BYTES];
    uint32_t matched = 99U;

    write_workload_prefix(0U);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &device_port));
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_open(&extra, &device_port));
    expected_value(value, key, 1U);
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_put(&extra, &key, 1U, value, STORE_RECOVER_VALUE_BYTES));
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_close(&extra));
    TEST_ASSERT_EQUAL_UINT32(1U, store_recover_check_prefix(&test_checker, &device_port, &matched));
    TEST_ASSERT_EQUAL_UINT32(99U, matched);
}

/* The check of an unsealed store makes one erase and five program calls, as a port that counts them
 * shows. The open erases the sector of its snapshot and programs the sector header, one operations
 * record with the eight live keys (eight entries of the largest size fill the payload cap of one
 * record, so the keys fit in one record), the commit of that record, and the anchor of the
 * snapshot. The close of the unsealed store programs its seal. When every program fails, the open
 * cannot write, the check fails, and it writes no count. */
static void test_store_recover_check_fails_when_the_open_cannot_write(void)
{
    struct failing_port_state counting = {0};
    struct failing_port_state failing = {0};
    struct fkv_flash_port device_port = {0};
    struct fkv_flash_port counting_port;
    struct fkv_flash_port failing_view;
    uint32_t matched = 99U;

    leave_workload_unsealed(STORE_RECOVER_OPERATION_COUNT);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &device_port));
    counting_port = failing_port_wrap(&counting, &device_port);
    TEST_ASSERT_EQUAL_UINT32(0U,
                             store_recover_check_prefix(&test_checker, &counting_port, &matched));
    TEST_ASSERT_EQUAL_UINT32(STORE_RECOVER_OPERATION_COUNT, matched);
    TEST_ASSERT_EQUAL_size_t(1U, counting.cost.erase_count);
    TEST_ASSERT_EQUAL_size_t(5U, counting.cost.program_count);

    matched = 99U;
    leave_workload_unsealed(STORE_RECOVER_OPERATION_COUNT);
    failing_view = failing_port_wrap(&failing, &device_port);
    /* failing_port_wrap clears the failure settings, so the sector limit is set after the wrap. */
    failing.programs_fail_below_sector = device_port.sector_count;
    TEST_ASSERT_EQUAL_UINT32(1U,
                             store_recover_check_prefix(&test_checker, &failing_view, &matched));
    TEST_ASSERT_EQUAL_UINT32(99U, matched);
}

/* The last flash call of the check belongs to its close, which writes the seal of the unsealed
 * store. Every flash call from that one on fails, so the close cannot finish its seal. The check
 * then returns 1 and leaves matched_operations as it was. */
static void test_store_recover_check_fails_when_flash_fails_from_the_final_call(void)
{
    struct failing_port_state counting = {0};
    struct failing_port_state failing = {0};
    struct fkv_flash_port device_port = {0};
    struct fkv_flash_port counting_port;
    struct fkv_flash_port failing_view;
    uint32_t matched = 99U;

    leave_workload_unsealed(STORE_RECOVER_OPERATION_COUNT);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &device_port));
    counting_port = failing_port_wrap(&counting, &device_port);
    TEST_ASSERT_EQUAL_UINT32(0U,
                             store_recover_check_prefix(&test_checker, &counting_port, &matched));
    TEST_ASSERT_EQUAL_UINT32(STORE_RECOVER_OPERATION_COUNT, matched);

    matched = 99U;
    leave_workload_unsealed(STORE_RECOVER_OPERATION_COUNT);
    failing_view = failing_port_wrap(&failing, &device_port);
    failing.fail_from_call_number = counting.calls;
    TEST_ASSERT_EQUAL_UINT32(1U,
                             store_recover_check_prefix(&test_checker, &failing_view, &matched));
    TEST_ASSERT_EQUAL_UINT32(99U, matched);
}

/* Checks the store on the flash, sealed or unsealed, after the first operations of the workload,
 * and requires the check to find that number of operations. */
static void check_finds_prefix(uint32_t operations, bool sealed)
{
    struct fkv_flash_port device_port = {0};
    uint32_t matched = 99U;
    char message[MESSAGE_BYTES];

    if (sealed) {
        write_workload_prefix(operations);
    } else {
        leave_workload_unsealed(operations);
    }
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &device_port));
    /* The message fits its buffer, so the return value is not needed. */
    (void)snprintf(message, sizeof(message), "%s store, %u operations",
                   sealed ? "sealed" : "unsealed", (unsigned)operations);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(
        0U, store_recover_check_prefix(&test_checker, &device_port, &matched), message);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(operations, matched, message);
}

/* The check finds each of the thirteen prefixes of the workload on a sealed store, from none of the
 * operations to all twelve. */
static void test_store_recover_check_finds_every_sealed_prefix_of_the_workload(void)
{
    for (uint32_t operations = 0U; operations <= STORE_RECOVER_OPERATION_COUNT; ++operations) {
        check_finds_prefix(operations, true);
    }
}

/* The check finds each of the thirteen prefixes of the workload on an unsealed store. */
static void test_store_recover_check_finds_every_unsealed_prefix_of_the_workload(void)
{
    for (uint32_t operations = 0U; operations <= STORE_RECOVER_OPERATION_COUNT; ++operations) {
        check_finds_prefix(operations, false);
    }
}

/* Writes the flash of a store that holds the given number of operations of the workload. */
typedef void (*write_flash_function)(uint32_t operations);

/* Runs the check on the flash that write_flash makes for the operations: first with a counting
 * port, which learns the flash calls of the check, and then once for each of those calls. Each of
 * these runs fails its call and every call after it, so the check cannot match a state through a
 * later prefix. Each failing check returns 1 and leaves matched_operations as it was. */
static void check_fails_from_each_flash_call(write_flash_function write_flash, uint32_t operations)
{
    struct failing_port_state counting = {0};
    struct failing_port_state failing = {0};
    struct fkv_flash_port device_port = {0};
    struct fkv_flash_port counting_port;
    struct fkv_flash_port failing_view;
    uint32_t matched = 99U;
    size_t call_number;
    char message[MESSAGE_BYTES];

    write_flash(operations);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK,
                          flashkv_port_from_device(test_device, &device_port));
    counting_port = failing_port_wrap(&counting, &device_port);
    TEST_ASSERT_EQUAL_UINT32(0U,
                             store_recover_check_prefix(&test_checker, &counting_port, &matched));
    TEST_ASSERT_EQUAL_UINT32(operations, matched);
    for (call_number = 1U; call_number <= counting.calls; ++call_number) {
        /* The message fits its buffer, so the return value is not needed. */
        (void)snprintf(message, sizeof(message), "check fails from flash call %u of %u",
                       (unsigned)call_number, (unsigned)counting.calls);
        write_flash(operations);
        failing_view = failing_port_wrap(&failing, &device_port);
        failing.fail_from_call_number = call_number;
        matched = 99U;
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(
            1U, store_recover_check_prefix(&test_checker, &failing_view, &matched), message);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(99U, matched, message);
    }
}

/* A check of a sealed store fails from each of its flash calls and leaves its count as it was. */
static void test_store_recover_check_fails_from_each_flash_call_of_a_sealed_store(void)
{
    check_fails_from_each_flash_call(write_workload_prefix, STORE_RECOVER_OPERATION_COUNT);
}

/* A check of an unsealed store fails from each of its flash calls, the calls of its open included,
 * and leaves its count as it was. */
static void test_store_recover_check_fails_from_each_flash_call_of_an_unsealed_store(void)
{
    check_fails_from_each_flash_call(leave_workload_unsealed, STORE_RECOVER_OPERATION_COUNT);
}

/* A margin check that reports a short stack. */
static bool stack_margin_is_short(void)
{
    return false;
}

/* A margin check that reports enough stack. */
static bool stack_margin_is_ample(void)
{
    return true;
}

/* A run whose margin check fails after its steps pass prints the stack margin as its failed step.
 */
static void test_store_recover_run_fails_on_a_short_stack_margin(void)
{
    struct failing_port_state state = {0};

    test_program.has_stack_margin = stack_margin_is_short;
    TEST_ASSERT_EQUAL_UINT32(1U, run_through(&state, &no_failure));
    test_program.has_stack_margin = NULL;
    TEST_ASSERT_EQUAL_STRING("store-and-recover: FAIL stack margin\n", output);
}

/* A run whose margin check passes prints its pass line. */
static void test_store_recover_run_passes_with_an_ample_stack_margin(void)
{
    struct failing_port_state state = {0};

    test_program.has_stack_margin = stack_margin_is_ample;
    TEST_ASSERT_EQUAL_UINT32(0U, run_through(&state, &no_failure));
    test_program.has_stack_margin = NULL;
    TEST_ASSERT_EQUAL_STRING("store-and-recover: PASS\n", output);
}

static void record_acknowledgement(uint32_t operations_acknowledged)
{
    acknowledgements[acknowledgement_count] = operations_acknowledged;
    acknowledgement_count += 1U;
}

/* A run that passes acknowledges each of the twelve operations once, and the counts are 1 to 12 in
 * order. */
static void test_store_recover_acknowledges_each_operation_in_order(void)
{
    struct failing_port_state state = {0};

    test_program.acknowledge = record_acknowledgement;
    TEST_ASSERT_EQUAL_UINT32(0U, run_through(&state, &no_failure));
    test_program.acknowledge = NULL;
    TEST_ASSERT_EQUAL_size_t(STORE_RECOVER_OPERATION_COUNT, acknowledgement_count);
    for (size_t index = 0U; index < STORE_RECOVER_OPERATION_COUNT; ++index) {
        TEST_ASSERT_EQUAL_UINT32((uint32_t)index + 1U, acknowledgements[index]);
    }
    TEST_ASSERT_EQUAL_UINT32(STORE_RECOVER_OPERATION_COUNT, test_program.operations_acknowledged);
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
    RUN_TEST(test_store_recover_check_matches_the_formatted_empty_store_as_zero_operations);
    RUN_TEST(test_store_recover_check_matches_a_state_where_a_key_was_deleted);
    RUN_TEST(test_store_recover_check_fails_when_the_store_does_not_open);
    RUN_TEST(test_store_recover_check_fails_on_a_key_outside_the_workload);
    RUN_TEST(test_store_recover_check_fails_when_the_open_cannot_write);
    RUN_TEST(test_store_recover_check_fails_when_flash_fails_from_the_final_call);
    RUN_TEST(test_store_recover_check_finds_every_sealed_prefix_of_the_workload);
    RUN_TEST(test_store_recover_check_finds_every_unsealed_prefix_of_the_workload);
    RUN_TEST(test_store_recover_check_fails_from_each_flash_call_of_a_sealed_store);
    RUN_TEST(test_store_recover_check_fails_from_each_flash_call_of_an_unsealed_store);
    RUN_TEST(test_store_recover_check_rejects_a_value_that_differs_in_its_last_byte);
    RUN_TEST(test_store_recover_acknowledges_each_operation_in_order);
    RUN_TEST(test_store_recover_run_fails_on_a_short_stack_margin);
    RUN_TEST(test_store_recover_run_passes_with_an_ample_stack_margin);
    return UNITY_END();
}
