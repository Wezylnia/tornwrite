/* Statuses that no test returns: NO_MEMORY, from the host allocation of the checker and of its
 * watched bytes. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <choice/choice.h>
#include <double_read/double_read.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <unity.h>

#include "inexact_assertions.h"
#include "input_generator.h"

/* The double-read checker on a device of 2 sectors of 16 bytes, read and programmed one byte at a
 * time, that resolves at first access with a bound of 64 value changes. A torn program of 0xA5 over
 * the erased 0xFF defers the bits 0x5A of its interrupted byte. The first access of that byte
 * draws their state, 0 unchanged, 1 programmed or 2 unstable, and each read of a byte with
 * unstable bits draws one value for them, 0 or 1. The operations of a run go to the checker as
 * the operation watch of a deferred run reports them, through the device's observer. */

static const struct fsim_geometry byte_geometry = {16U, 2U, 1U, 1U};

#define EVENT_CAPACITY 128U

struct checked_run {
    struct fsim_device *device;
    struct double_read_checker *checker;
    uint32_t instance;
    enum double_read_status observe_status;
    struct double_read_event events[EVENT_CAPACITY];
    size_t event_count;
    size_t dropped_events;
};

static struct checked_run run;

void setUp(void)
{
    memset(&run, 0, sizeof(run));
}

void tearDown(void)
{
    double_read_checker_destroy(run.checker);
    fsim_device_destroy(run.device);
    run.checker = NULL;
    run.device = NULL;
}

static void keep_event(void *context, const struct double_read_event *event)
{
    struct checked_run *checked = context;

    if (checked->event_count == EVENT_CAPACITY) {
        ++checked->dropped_events;
        return;
    }
    checked->events[checked->event_count] = *event;
    ++checked->event_count;
}

static void feed_checker(void *context, uint64_t operation_index,
                         enum fsim_trace_operation operation, uint64_t address_bytes,
                         uint64_t length_bytes)
{
    struct checked_run *checked = context;
    const enum double_read_status status =
        double_read_checker_observe(checked->checker, checked->device, operation_index, operation,
                                    address_bytes, length_bytes, checked->instance);

    if (checked->observe_status == DOUBLE_READ_STATUS_OK) {
        checked->observe_status = status;
    }
}

/* Creates the device and a checker whose cut is the operation `cut`, fed by the device's observer.
 * The instance starts at 1. */
static void start_run(uint64_t cut)
{
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_create(&byte_geometry, &fsim_profile_generic_nor, &run.device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(run.device, 64U));
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK,
                          double_read_checker_create(cut, keep_event, &run, &run.checker));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_operation_observer(run.device, feed_checker, &run));
    run.instance = 1U;
}

static struct choice_driver *create_replay(const uint32_t *values, size_t value_count)
{
    struct choice_driver *driver = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(values, value_count, &driver));
    return driver;
}

/* Programs `length` bytes at `address`, torn after `completed_units` units, then reopens the device
 * for instance 2. */
static void tear_program(size_t address, const uint8_t *bytes, size_t length,
                         uint32_t completed_units)
{
    struct choice_driver *torn = create_replay(&completed_units, 1U);
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(run.device, &stats));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_arm_torn_program(run.device, stats.operation_count + 1U, torn));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(run.device, address, bytes, length));
    choice_driver_destroy(torn);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(run.device));
    run.instance = 2U;
}

/* Tears a one-byte program of 0xA5 at `address` with no unit completed. */
static void tear_byte(size_t address)
{
    const uint8_t value = 0xA5U;

    tear_program(address, &value, 1U, 0U);
}

/* Reads `length` bytes at `address`, with the device's draws taken from `values`. */
static void read_bytes(size_t address, size_t length, const uint32_t *values, size_t value_count)
{
    struct choice_driver *choices = create_replay(values, value_count);
    uint8_t buffer[16] = {0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(run.device, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(run.device, address, buffer, length));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(run.device, NULL));
    choice_driver_destroy(choices);
}

/* Programs `length` bytes of 0x00 at `address`, with the device's draws taken from `values`. */
static void program_zeros(size_t address, size_t length, const uint32_t *values, size_t value_count)
{
    struct choice_driver *choices = create_replay(values, value_count);
    const uint8_t zeros[16] = {0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(run.device, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(run.device, address, zeros, length));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(run.device, NULL));
    choice_driver_destroy(choices);
}

/* Compares every field of two events. */
static void expect_event(const struct double_read_event *expected,
                         const struct double_read_event *actual, const char *message)
{
    TEST_ASSERT_EQUAL_INT_MESSAGE(expected->kind, actual->kind, message);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(expected->operation_index, actual->operation_index, message);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(expected->instance, actual->instance, message);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(expected->byte_address, actual->byte_address, message);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(expected->previous_operation_index,
                                     actual->previous_operation_index, message);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(expected->previous_instance, actual->previous_instance,
                                     message);
}

static void expect_events(const struct double_read_event *expected, size_t count)
{
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK, run.observe_status);
    TEST_ASSERT_EQUAL_UINT(0U, run.dropped_events);
    TEST_ASSERT_EQUAL_UINT(count, run.event_count);
    for (size_t index = 0U; index < count; ++index) {
        char message[32];
        (void)snprintf(message, sizeof(message), "event %u", (unsigned)index);
        expect_event(&expected[index], &run.events[index], message);
    }
}

/* Operation 1 tears byte 3; operation 2 reads it, draws the state 2 and the value 0; operation 3
 * reads it again and draws the value 1. Both reads are instance 2's. */
static void test_checker_reports_a_byte_read_again_by_the_instance_that_read_it(void)
{
    static const uint32_t unstable_then_zero[2] = {2U, 0U};
    static const uint32_t one[1] = {1U};
    static const struct double_read_event expected[1] = {
        {3U, 3U, 2U, DOUBLE_READ_READ_AGAIN_BY_ONE_INSTANCE, 2U, 2U}};

    start_run(1U);
    tear_byte(3U);
    read_bytes(3U, 1U, unstable_then_zero, 2U);
    read_bytes(3U, 1U, one, 1U);
    expect_events(expected, 1U);
}

/* As above, with operation 3 made by instance 3, which then reads the byte once more at 4. */
static void test_checker_reports_a_byte_read_again_by_a_later_instance(void)
{
    static const uint32_t unstable_then_zero[2] = {2U, 0U};
    static const uint32_t one[1] = {1U};
    static const uint32_t zero[1] = {0U};
    static const struct double_read_event expected[2] = {
        {3U, 3U, 2U, DOUBLE_READ_READ_AGAIN_BY_A_LATER_INSTANCE, 3U, 2U},
        {4U, 3U, 3U, DOUBLE_READ_READ_AGAIN_BY_ONE_INSTANCE, 3U, 3U}};

    start_run(1U);
    tear_byte(3U);
    read_bytes(3U, 1U, unstable_then_zero, 2U);
    run.instance = 3U;
    read_bytes(3U, 1U, one, 1U);
    read_bytes(3U, 1U, zero, 1U);
    expect_events(expected, 2U);
}

/* The first read draws the state 1: the deferred bits are programmed and the byte is settled, so
 * the second read draws nothing, and the program after them reports nothing. */
static void test_checker_reports_nothing_for_a_byte_that_its_first_read_settles(void)
{
    static const uint32_t programmed[1] = {1U};

    start_run(1U);
    tear_byte(3U);
    read_bytes(3U, 1U, programmed, 1U);
    read_bytes(3U, 1U, NULL, 0U);
    program_zeros(3U, 1U, NULL, 0U);
    expect_events(NULL, 0U);
}

/* Operation 2 programs byte 3 while its bits are still deferred and before any read; the program
 * draws their state first. */
static void test_checker_reports_a_program_over_deferred_bits_with_no_read(void)
{
    static const uint32_t unchanged[1] = {0U};
    static const struct double_read_event expected[2] = {
        {2U, 3U, 0U, DOUBLE_READ_PROGRAMMED_WHILE_UNSETTLED, 2U, 0U},
        {2U, 3U, 0U, DOUBLE_READ_PROGRAMMED_WITHOUT_A_READ, 2U, 0U}};

    start_run(1U);
    tear_byte(3U);
    program_zeros(3U, 1U, unchanged, 1U);
    expect_events(expected, 2U);
}

/* Operation 2 reads byte 3 and draws the state 2; operation 3 programs it while it is unstable. */
static void test_checker_reports_a_program_over_unstable_bits_after_a_read(void)
{
    static const uint32_t unstable_then_zero[2] = {2U, 0U};
    static const struct double_read_event expected[1] = {
        {3U, 3U, 0U, DOUBLE_READ_PROGRAMMED_WHILE_UNSETTLED, 2U, 0U}};

    start_run(1U);
    tear_byte(3U);
    read_bytes(3U, 1U, unstable_then_zero, 2U);
    program_zeros(3U, 1U, NULL, 0U);
    expect_events(expected, 1U);
}

/* A torn program of 4 bytes of 0x00 at bytes 28 to 31, the last of the device, completes 2 units:
 * bytes 28 and 29 hold 0x00, byte 30 is deferred with 0xFF, and byte 31 is untouched. A program of
 * the same 4 bytes, which draws the state 0 for byte 30, reports each byte in address order. */
static void test_checker_watches_every_byte_of_the_torn_program_in_address_order(void)
{
    static const uint8_t zeros[4] = {0U, 0U, 0U, 0U};
    static const uint32_t unchanged[1] = {0U};
    static const struct double_read_event expected[5] = {
        {2U, 28U, 0U, DOUBLE_READ_PROGRAMMED_WITHOUT_A_READ, 2U, 0U},
        {2U, 29U, 0U, DOUBLE_READ_PROGRAMMED_WITHOUT_A_READ, 2U, 0U},
        {2U, 30U, 0U, DOUBLE_READ_PROGRAMMED_WHILE_UNSETTLED, 2U, 0U},
        {2U, 30U, 0U, DOUBLE_READ_PROGRAMMED_WITHOUT_A_READ, 2U, 0U},
        {2U, 31U, 0U, DOUBLE_READ_PROGRAMMED_WITHOUT_A_READ, 2U, 0U}};

    start_run(1U);
    tear_program(28U, zeros, 4U, 2U);
    program_zeros(28U, 4U, unchanged, 1U);
    expect_events(expected, 5U);
}

/* Operation 2 erases sector 0, which holds the torn byte 3, so the program of byte 3 that follows
 * with no read, and the read after it, report nothing. */
static void test_checker_stops_watching_the_bytes_that_an_erase_covers(void)
{
    start_run(1U);
    tear_byte(3U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(run.device, 0U));
    program_zeros(3U, 1U, NULL, 0U);
    read_bytes(3U, 1U, NULL, 0U);
    expect_events(NULL, 0U);
}

/* The cut is operation 4. Operations 1 to 3, a program and a read of byte 3 and the erase of its
 * sector, come before it. After the torn byte 3, reads of bytes 0 to 2 and 4 to 6 and a program of
 * byte 4 do not cover it. The reads of bytes 2 to 4 at operations 8 and 9 cover it from both sides
 * of the byte. */
static void test_checker_ignores_operations_before_the_cut_and_beside_the_torn_bytes(void)
{
    static const uint32_t unstable_then_zero[2] = {2U, 0U};
    static const uint32_t one[1] = {1U};
    static const struct double_read_event expected[1] = {
        {9U, 3U, 8U, DOUBLE_READ_READ_AGAIN_BY_ONE_INSTANCE, 2U, 2U}};

    start_run(4U);
    program_zeros(3U, 1U, NULL, 0U);
    read_bytes(3U, 1U, NULL, 0U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(run.device, 0U));
    tear_byte(3U);
    read_bytes(0U, 3U, NULL, 0U);
    read_bytes(4U, 3U, NULL, 0U);
    program_zeros(4U, 1U, NULL, 0U);
    read_bytes(2U, 3U, unstable_then_zero, 2U);
    read_bytes(2U, 3U, one, 1U);
    expect_events(expected, 1U);
}

static void test_checker_create_refuses_a_null_report_a_null_output_and_a_cut_of_zero(void)
{
    struct double_read_checker *checker = (struct double_read_checker *)&run;

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_checker_create(1U, NULL, &run, &checker));
    TEST_ASSERT_NULL(checker);
    checker = (struct double_read_checker *)&run;
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_checker_create(0U, keep_event, &run, &checker));
    TEST_ASSERT_NULL(checker);
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_checker_create(1U, keep_event, &run, NULL));
}

/* The checker is fed by hand here: a NULL checker or device, an operation that is none of the
 * three, a cut that is a read, an index that is not above the last one, and an end past 2^64 - 1
 * are refused, and a later operation is still taken. A cut program whose second byte is past the
 * 32 bytes of the device fails the byte-state query. */
static void test_checker_observe_refuses_bad_operations_and_reports_device_errors(void)
{
    struct double_read_checker *other = NULL;

    start_run(2U);
    TEST_ASSERT_EQUAL_INT(
        DOUBLE_READ_STATUS_INVALID_ARGUMENT,
        double_read_checker_observe(NULL, run.device, 1U, FSIM_TRACE_OPERATION_READ, 0U, 1U, 1U));
    TEST_ASSERT_EQUAL_INT(
        DOUBLE_READ_STATUS_INVALID_ARGUMENT,
        double_read_checker_observe(run.checker, NULL, 1U, FSIM_TRACE_OPERATION_READ, 0U, 1U, 1U));
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_checker_observe(run.checker, run.device, 1U,
                                                      FSIM_TRACE_OPERATION_INVALID, 0U, 1U, 1U));
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK,
                          double_read_checker_observe(run.checker, run.device, 1U,
                                                      FSIM_TRACE_OPERATION_READ, 0U, 1U, 1U));
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_checker_observe(run.checker, run.device, 1U,
                                                      FSIM_TRACE_OPERATION_READ, 0U, 1U, 1U));
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_checker_observe(run.checker, run.device, 2U,
                                                      FSIM_TRACE_OPERATION_READ, 3U, 1U, 1U));
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_checker_observe(run.checker, run.device, 2U,
                                                      FSIM_TRACE_OPERATION_PROGRAM, UINT64_MAX, 2U,
                                                      1U));
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK,
                          double_read_checker_observe(run.checker, run.device, 2U,
                                                      FSIM_TRACE_OPERATION_PROGRAM, 3U, 1U, 1U));
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK,
                          double_read_checker_create(1U, keep_event, &run, &other));
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_DEVICE_ERROR,
                          double_read_checker_observe(other, run.device, 1U,
                                                      FSIM_TRACE_OPERATION_PROGRAM, 31U, 2U, 1U));
    double_read_checker_destroy(other);
    expect_events(NULL, 0U);
}

/* The reference: the events of one operation, from the states of the watched bytes before and
 * after it, read from the device by the test. */
struct reference_byte {
    bool watched;
    bool read_since_cut;
    uint32_t read_instance;
    uint64_t read_operation;
};

struct reference {
    size_t first;
    size_t count;
    struct reference_byte bytes[4];
    struct fsim_byte_state before[4];
    struct double_read_event events[16];
    size_t event_count;
};

static void reference_add(struct reference *reference, enum double_read_event_kind kind,
                          uint64_t operation, uint32_t instance, size_t address,
                          uint64_t previous_operation, uint32_t previous_instance)
{
    const struct double_read_event event = {.operation_index = operation,
                                            .byte_address = address,
                                            .previous_operation_index = previous_operation,
                                            .kind = kind,
                                            .instance = instance,
                                            .previous_instance = previous_instance};

    reference->events[reference->event_count] = event;
    ++reference->event_count;
}

static void reference_take_states(const struct reference *reference, struct fsim_byte_state *out)
{
    for (size_t index = 0U; index < reference->count; ++index) {
        TEST_ASSERT_EQUAL_INT(
            FSIM_STATUS_OK,
            fsim_device_get_byte_state(run.device, reference->first + index, &out[index]));
    }
}

/* The program events of the watched byte `index`, from its state before the program. */
static void reference_program_byte(struct reference *reference, size_t index, uint64_t operation)
{
    const size_t byte_address = reference->first + index;

    if ((reference->before[index].unstable_mask | reference->before[index].deferred_mask) != 0U) {
        reference_add(reference, DOUBLE_READ_PROGRAMMED_WHILE_UNSETTLED, operation, run.instance,
                      byte_address, 0U, 0U);
    }
    if (!reference->bytes[index].read_since_cut) {
        reference_add(reference, DOUBLE_READ_PROGRAMMED_WITHOUT_A_READ, operation, run.instance,
                      byte_address, 0U, 0U);
    }
}

/* The read events of the watched byte `index`, from its unstable mask after the read. */
static void reference_read_byte(struct reference *reference, size_t index, uint64_t operation,
                                uint8_t unstable_after)
{
    struct reference_byte *byte = &reference->bytes[index];

    byte->read_since_cut = true;
    if (unstable_after == 0U) {
        return;
    }
    if (byte->read_instance != 0U) {
        reference_add(reference,
                      byte->read_instance == run.instance
                          ? DOUBLE_READ_READ_AGAIN_BY_ONE_INSTANCE
                          : DOUBLE_READ_READ_AGAIN_BY_A_LATER_INSTANCE,
                      operation, run.instance, reference->first + index, byte->read_operation,
                      byte->read_instance);
    }
    byte->read_instance = run.instance;
    byte->read_operation = operation;
}

/* Applies one operation of `kind` over [address, address + length) to the reference. */
static void reference_apply(struct reference *reference, enum fsim_trace_operation kind,
                            uint64_t operation, size_t address, size_t length)
{
    struct fsim_byte_state after[4];

    reference->event_count = 0U;
    reference_take_states(reference, after);
    for (size_t index = 0U; index < reference->count; ++index) {
        const size_t byte_address = reference->first + index;
        if (!reference->bytes[index].watched || byte_address < address ||
            byte_address >= address + length) {
            continue;
        }
        if (kind == FSIM_TRACE_OPERATION_ERASE) {
            reference->bytes[index].watched = false;
        } else if (kind == FSIM_TRACE_OPERATION_PROGRAM) {
            reference_program_byte(reference, index, operation);
        } else {
            reference_read_byte(reference, index, operation, after[index].unstable_mask);
        }
    }
}

/* Runs one generated operation on the device and checks the checker's events against the
 * reference. */
static void run_generated_operation(struct input_generator *generator, struct reference *reference,
                                    uint64_t seed, uint64_t *counts)
{
    const uint64_t draw = input_generator_below(generator, 10U);
    const size_t address =
        input_generator_below(generator, 2U) == 0U
            ? (size_t)input_generator_below(generator, 32U)
            : reference->first + (size_t)input_generator_below(generator, reference->count);
    const size_t length =
        1U + (size_t)input_generator_below(generator, 32U - address < 4U ? 32U - address : 4U);
    uint8_t bytes[4] = {0U};
    struct fsim_stats stats = {0U, 0U};
    enum fsim_trace_operation kind = FSIM_TRACE_OPERATION_READ;
    char message[64];

    reference_take_states(reference, reference->before);
    run.event_count = 0U;
    if (draw == 0U) {
        ++run.instance;
        return;
    }
    if (draw == 1U) {
        kind = FSIM_TRACE_OPERATION_ERASE;
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(run.device, address / 16U));
    } else if (draw <= 4U) {
        kind = FSIM_TRACE_OPERATION_PROGRAM;
        for (size_t index = 0U; index < length; ++index) {
            bytes[index] = (uint8_t)input_generator_below(generator, 256U);
        }
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(run.device, address, bytes, length));
    } else {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(run.device, address, bytes, length));
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(run.device, &stats));
    reference_apply(reference, kind, stats.operation_count,
                    kind == FSIM_TRACE_OPERATION_ERASE ? (address / 16U) * 16U : address,
                    kind == FSIM_TRACE_OPERATION_ERASE ? 16U : length);
    (void)snprintf(message, sizeof(message), "seed %llx operation %llu", (unsigned long long)seed,
                   (unsigned long long)stats.operation_count);
    TEST_ASSERT_EQUAL_INT_MESSAGE(DOUBLE_READ_STATUS_OK, run.observe_status, message);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(reference->event_count, run.event_count, message);
    for (size_t index = 0U; index < reference->event_count; ++index) {
        expect_event(&reference->events[index], &run.events[index], message);
        ++counts[reference->events[index].kind];
    }
}

/* Tears a program of 1 to 4 generated bytes at a generated address, then runs 80 generated
 * operations: reads, programs and erases of 1 to 4 bytes, half of them starting in the torn bytes,
 * and changes of instance. The device's draws come from the random choice driver seeded with the
 * test's seed. */
static void run_generated_case(uint64_t seed, uint64_t *counts)
{
    struct input_generator generator = {seed};
    struct choice_driver *draws = NULL;
    struct reference reference;
    uint8_t torn[4] = {0U};
    const size_t length = 1U + (size_t)input_generator_below(&generator, 4U);
    const size_t address = (size_t)input_generator_below(&generator, 33U - length);

    memset(&reference, 0, sizeof(reference));
    memset(&run, 0, sizeof(run));
    start_run(1U);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(seed, &draws));
    for (size_t index = 0U; index < length; ++index) {
        torn[index] = (uint8_t)input_generator_below(&generator, 256U);
    }
    tear_program(address, torn, length, (uint32_t)input_generator_below(&generator, length));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(run.device, draws));
    reference.first = address;
    reference.count = length;
    for (size_t index = 0U; index < length; ++index) {
        reference.bytes[index].watched = true;
    }
    for (size_t step = 0U; step < 80U; ++step) {
        run_generated_operation(&generator, &reference, seed, counts);
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(run.device, NULL));
    choice_driver_destroy(draws);
    tearDown();
}

static void test_checker_events_match_the_reference_on_generated_operations(void)
{
    static const uint64_t seeds[6] = {UINT64_C(0x5EED0001), UINT64_C(0x5EED0002),
                                      UINT64_C(0x5EED0003), UINT64_C(0x5EED0004),
                                      UINT64_C(0x5EED0005), UINT64_C(0x5EED0006)};
    uint64_t counts[DOUBLE_READ_EVENT_KIND_COUNT] = {0U};

    for (size_t index = 0U; index < 6U; ++index) {
        run_generated_case(seeds[index], counts);
    }
    ASSERT_CLASS_REACHED(counts[DOUBLE_READ_READ_AGAIN_BY_ONE_INSTANCE]);
    ASSERT_CLASS_REACHED(counts[DOUBLE_READ_READ_AGAIN_BY_A_LATER_INSTANCE]);
    ASSERT_CLASS_REACHED(counts[DOUBLE_READ_PROGRAMMED_WHILE_UNSETTLED]);
    ASSERT_CLASS_REACHED(counts[DOUBLE_READ_PROGRAMMED_WITHOUT_A_READ]);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_checker_reports_a_byte_read_again_by_the_instance_that_read_it);
    RUN_TEST(test_checker_reports_a_byte_read_again_by_a_later_instance);
    RUN_TEST(test_checker_reports_nothing_for_a_byte_that_its_first_read_settles);
    RUN_TEST(test_checker_reports_a_program_over_deferred_bits_with_no_read);
    RUN_TEST(test_checker_reports_a_program_over_unstable_bits_after_a_read);
    RUN_TEST(test_checker_watches_every_byte_of_the_torn_program_in_address_order);
    RUN_TEST(test_checker_stops_watching_the_bytes_that_an_erase_covers);
    RUN_TEST(test_checker_ignores_operations_before_the_cut_and_beside_the_torn_bytes);
    RUN_TEST(test_checker_create_refuses_a_null_report_a_null_output_and_a_cut_of_zero);
    RUN_TEST(test_checker_observe_refuses_bad_operations_and_reports_device_errors);
    RUN_TEST(test_checker_events_match_the_reference_on_generated_operations);
    return UNITY_END();
}
