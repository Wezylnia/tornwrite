#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <unity.h>

#include "inexact_assertions.h"
#include "input_generator.h"

/* Generated sequences of erases and programs on a device of three sectors of eight bytes with
 * byte-sized units, an endurance of 1 to 3 erases, and the timing 1 ns per read byte, 2 ns per
 * program byte and 10 ns per erase.
 *
 * The model written below the geometry follows the rules of docs/fault-model.md. It tracks the
 * stored bytes, the unstable bits, the weak sectors, the erase counts, the operation count and the
 * clock, and it makes every draw that the rules call for from the generator, in the order of the
 * rules. The device then runs the same operations with a replay driver of those draws. A device
 * that draws in another order, another bound or another number of times returns another status,
 * another byte or another draw record, and the test fails at the first difference.
 *
 * Statuses that no test returns: NO_MEMORY and COUNTER_OVERFLOW, which these paths share with the
 * operations whose tests (flashsim.core, flashsim.torn_ops) reach them. */

#define SECTOR_BYTES        8U
#define SECTOR_COUNT        3U
#define DEVICE_BYTES        ((size_t)SECTOR_BYTES * (size_t)SECTOR_COUNT)
#define CASES_PER_SEED      96U
#define OPERATIONS_PER_CASE 20U
#define MAX_DRAWS           4096U
#define ERASE_NS            10U
#define PROGRAM_NS_PER_BYTE 2U
#define READ_NS_PER_BYTE    1U
#define ERASE_PERCENT       40U
#define PERCENT             100U
#define ENDURANCE_CHOICES   3U
#define OUTCOME_FAILS       1U
#define STATE_PROGRAMMED    1U
#define STATE_UNSTABLE      2U
#define STATE_COUNT         3U
#define STATE_ERASED        0U

static const uint64_t seeds[] = {UINT64_C(0x20261024), UINT64_C(0), UINT64_C(0xFFFFFFFFFFFFFFFF)};

void setUp(void)
{
}

void tearDown(void)
{
}

struct model {
    uint8_t stored[DEVICE_BYTES];
    uint8_t unstable[DEVICE_BYTES];
    uint8_t weak[SECTOR_COUNT];
    uint64_t erase_counts[SECTOR_COUNT];
    uint64_t operations;
    uint64_t time_ns;
    uint64_t endurance;
};

/* The draws that the model made, with the bound of each. */
struct script {
    uint32_t values[MAX_DRAWS];
    uint32_t bounds[MAX_DRAWS];
    size_t count;
};

/* The classes that the cases must reach. */
struct classes {
    size_t operations_below_the_endurance;
    size_t erases_completed_at_the_endurance;
    size_t erases_failed;
    size_t programs_completed_at_the_endurance;
    size_t programs_failed;
    size_t programs_across_sectors_with_a_worn_sector;
    size_t programs_that_drew_weak_states;
};

struct operation {
    size_t address;
    size_t length;
    enum fsim_status expected;
    bool is_erase;
    uint8_t data[SECTOR_BYTES];
};

struct generation {
    struct model model;
    struct script script;
    struct input_generator *generator;
    struct classes *classes;
};

/* Makes one draw in [0, bound) and records it. */
static uint32_t draw(struct generation *generation, uint32_t bound)
{
    struct script *script = &generation->script;
    const uint32_t value = (uint32_t)input_generator_below(generation->generator, bound);

    if (script->count == MAX_DRAWS) {
        TEST_FAIL_MESSAGE("the script holds more draws than the case allows");
    }
    script->values[script->count] = value;
    script->bounds[script->count] = bound;
    ++script->count;
    return value;
}

static bool is_worn(const struct model *model, size_t sector)
{
    return model->erase_counts[sector] >= model->endurance;
}

static bool range_has_worn_sector(const struct model *model, size_t address, size_t length)
{
    for (size_t sector = address / SECTOR_BYTES; sector <= (address + length - 1U) / SECTOR_BYTES;
         ++sector) {
        if (is_worn(model, sector)) {
            return true;
        }
    }
    return false;
}

static void complete_erase(struct model *model, size_t sector)
{
    for (size_t index = sector * SECTOR_BYTES; index < (sector + 1U) * SECTOR_BYTES; ++index) {
        model->stored[index] = 0xFFU;
        model->unstable[index] = 0U;
    }
    model->weak[sector] = 0U;
}

/* Applies the state drawn for one bit of a sector that fails to erase. */
static void apply_erase_state(struct model *model, size_t index, uint8_t mask, uint32_t state)
{
    if (state == STATE_ERASED) {
        model->stored[index] |= mask;
        model->unstable[index] &= (uint8_t)~mask;
    } else if (state == STATE_UNSTABLE) {
        model->unstable[index] |= mask;
    }
}

static void fail_erase(struct generation *generation, size_t sector)
{
    struct model *model = &generation->model;

    for (size_t index = sector * SECTOR_BYTES; index < (sector + 1U) * SECTOR_BYTES; ++index) {
        for (uint32_t bit = 0U; bit < 8U; ++bit) {
            apply_erase_state(model, index, (uint8_t)(1U << bit), draw(generation, STATE_COUNT));
        }
    }
    model->weak[sector] = 1U;
}

/* Runs the model of an erase of `sector` and returns the status that the device must return. */
static enum fsim_status model_erase(struct generation *generation, size_t sector)
{
    struct model *model = &generation->model;
    struct classes *classes = generation->classes;
    const bool worn = is_worn(model, sector);
    const bool fails = worn && draw(generation, 2U) == OUTCOME_FAILS;

    if (fails) {
        fail_erase(generation, sector);
        ++classes->erases_failed;
    } else {
        complete_erase(model, sector);
        classes->erases_completed_at_the_endurance += worn ? 1U : 0U;
        classes->operations_below_the_endurance += worn ? 0U : 1U;
    }
    ++model->erase_counts[sector];
    ++model->operations;
    model->time_ns += ERASE_NS;
    return fails ? FSIM_STATUS_OPERATION_FAILED : FSIM_STATUS_OK;
}

/* Programs one byte of a weak sector: each bit that the request would clear draws unchanged (0),
 * programmed (1) or unstable (2). */
static bool program_weak_byte(struct generation *generation, size_t index, uint8_t requested)
{
    struct model *model = &generation->model;
    const uint8_t old_byte = model->stored[index];
    uint8_t result = (uint8_t)(old_byte & requested);
    bool drew = false;

    for (uint32_t bit = 0U; bit < 8U; ++bit) {
        const uint8_t mask = (uint8_t)(1U << bit);
        if ((old_byte & (uint8_t)~requested & mask) == 0U) {
            continue;
        }
        const uint32_t state = draw(generation, STATE_COUNT);
        drew = true;
        result |= state == STATE_PROGRAMMED ? 0U : mask;
        model->unstable[index] |= state == STATE_UNSTABLE ? mask : 0U;
    }
    model->stored[index] = result;
    return drew;
}

/* Programs one byte, drawing when its sector is weak. Returns true when it drew. */
static bool program_byte(struct generation *generation, size_t index, uint8_t requested)
{
    struct model *model = &generation->model;

    if (model->weak[index / SECTOR_BYTES] != 0U) {
        return program_weak_byte(generation, index, requested);
    }
    model->stored[index] = (uint8_t)(model->stored[index] & requested);
    return false;
}

/* Fails a program: the units before `completed` are programmed, the unit at `completed` is
 * partial, and the rest is unchanged. Returns true when a draw of a weak state was made. */
static bool fail_program(struct generation *generation, const struct operation *operation)
{
    bool drew = false;
    const size_t completed = draw(generation, (uint32_t)operation->length);

    for (size_t offset = 0U; offset < completed; ++offset) {
        drew =
            program_byte(generation, operation->address + offset, operation->data[offset]) || drew;
    }
    return program_weak_byte(generation, operation->address + completed,
                             operation->data[completed]) ||
           drew;
}

/* Marks weak each worn sector that the program touches. */
static void mark_worn_sectors_weak(struct model *model, size_t address, size_t length)
{
    for (size_t sector = address / SECTOR_BYTES; sector <= (address + length - 1U) / SECTOR_BYTES;
         ++sector) {
        model->weak[sector] |= is_worn(model, sector) ? 1U : 0U;
    }
}

static void count_program_classes(struct classes *classes, bool worn, bool failed, bool across,
                                  bool drew)
{
    classes->operations_below_the_endurance += worn ? 0U : 1U;
    classes->programs_completed_at_the_endurance += worn && !failed ? 1U : 0U;
    classes->programs_failed += failed ? 1U : 0U;
    classes->programs_across_sectors_with_a_worn_sector += worn && across ? 1U : 0U;
    classes->programs_that_drew_weak_states += drew ? 1U : 0U;
}

/* Runs the model of a program and returns the status that the device must return. */
static enum fsim_status model_program(struct generation *generation,
                                      const struct operation *operation)
{
    struct model *model = &generation->model;
    const bool worn = range_has_worn_sector(model, operation->address, operation->length);
    const bool failed = worn && draw(generation, 2U) == OUTCOME_FAILS;
    const bool across = operation->address / SECTOR_BYTES !=
                        (operation->address + operation->length - 1U) / SECTOR_BYTES;
    bool drew = false;

    if (failed) {
        drew = fail_program(generation, operation);
        mark_worn_sectors_weak(model, operation->address, operation->length);
    } else {
        for (size_t offset = 0U; offset < operation->length; ++offset) {
            drew = program_byte(generation, operation->address + offset, operation->data[offset]) ||
                   drew;
        }
    }
    count_program_classes(generation->classes, worn, failed, across, drew);
    ++model->operations;
    model->time_ns += (uint64_t)operation->length * PROGRAM_NS_PER_BYTE;
    return failed ? FSIM_STATUS_OPERATION_FAILED : FSIM_STATUS_OK;
}

/* Chooses the next operation, runs its model and stores its expected status. */
static void generate_operation(struct generation *generation, struct operation *operation)
{
    struct input_generator *generator = generation->generator;

    operation->is_erase = input_generator_below(generator, PERCENT) < ERASE_PERCENT;
    if (operation->is_erase) {
        operation->address = (size_t)input_generator_below(generator, SECTOR_COUNT);
        operation->length = SECTOR_BYTES;
        operation->expected = model_erase(generation, operation->address);
        return;
    }
    operation->address = (size_t)input_generator_below(generator, DEVICE_BYTES);
    const size_t room = DEVICE_BYTES - operation->address;
    operation->length =
        1U + (size_t)input_generator_below(generator, room < SECTOR_BYTES ? room : SECTOR_BYTES);
    for (size_t offset = 0U; offset < operation->length; ++offset) {
        operation->data[offset] = (uint8_t)input_generator_below(generator, 256U);
    }
    operation->expected = model_program(generation, operation);
}

static void create_device(uint64_t endurance, struct fsim_device **device_out)
{
    static const struct fsim_geometry geometry = {.sector_size_bytes = SECTOR_BYTES,
                                                  .sector_count = SECTOR_COUNT,
                                                  .read_unit_bytes = 1U,
                                                  .program_unit_bytes = 1U};
    static const struct fsim_timing timing = {.read_ns_per_byte = READ_NS_PER_BYTE,
                                              .program_ns_per_byte = PROGRAM_NS_PER_BYTE,
                                              .erase_ns_per_sector = ERASE_NS};
    struct fsim_profile profile = fsim_profile_generic_nor;

    profile.endurance_erases = endurance;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_create(&geometry, &profile, device_out));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_timing(*device_out, &timing));
}

/* Runs the operations on the device and checks each status. */
static void run_operations(struct fsim_device *device, const struct operation *operations,
                           const char *message)
{
    for (size_t index = 0U; index < OPERATIONS_PER_CASE; ++index) {
        const struct operation *operation = &operations[index];
        const enum fsim_status status =
            operation->is_erase
                ? fsim_erase_sector(device, operation->address)
                : fsim_program(device, operation->address, operation->data, operation->length);
        TEST_ASSERT_EQUAL_INT_MESSAGE(operation->expected, status, message);
    }
}

static void check_counters(const struct fsim_device *device, const struct model *model,
                           const char *message)
{
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT_MESSAGE(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats), message);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(model->operations, stats.operation_count, message);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(model->time_ns, stats.simulated_time_ns, message);
    for (size_t sector = 0U; sector < SECTOR_COUNT; ++sector) {
        uint64_t erase_count = UINT64_MAX;
        TEST_ASSERT_EQUAL_INT_MESSAGE(FSIM_STATUS_OK,
                                      fsim_get_erase_count(device, sector, &erase_count), message);
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(model->erase_counts[sector], erase_count, message);
    }
}

static void check_draws(const struct choice_driver *driver, const struct script *script,
                        const char *message)
{
    const uint32_t *values = NULL;
    const uint32_t *bounds = NULL;
    size_t value_count = 0U;
    size_t bound_count = 0U;

    TEST_ASSERT_EQUAL_INT_MESSAGE(CHOICE_STATUS_OK,
                                  choice_get_recorded(driver, &values, &value_count), message);
    TEST_ASSERT_EQUAL_INT_MESSAGE(CHOICE_STATUS_OK,
                                  choice_get_bounds(driver, &bounds, &bound_count), message);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(script->count, value_count, message);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(script->count, bound_count, message);
    if (script->count != 0U) {
        TEST_ASSERT_EQUAL_UINT32_ARRAY_MESSAGE(script->values, values, script->count, message);
        TEST_ASSERT_EQUAL_UINT32_ARRAY_MESSAGE(script->bounds, bounds, script->count, message);
    }
}

/* Reads the device with a driver that gives every unstable bit the value 0 and compares the bytes
 * with the model: the stored bytes with the unstable bits cleared. */
static void check_bytes(struct fsim_device *device, const struct model *model, const char *message)
{
    struct choice_driver *zeros = NULL;
    uint8_t bytes[DEVICE_BYTES];
    uint8_t expected[DEVICE_BYTES];

    TEST_ASSERT_EQUAL_INT_MESSAGE(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &zeros),
                                  message);
    TEST_ASSERT_EQUAL_INT_MESSAGE(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, zeros),
                                  message);
    TEST_ASSERT_EQUAL_INT_MESSAGE(FSIM_STATUS_OK, fsim_read(device, 0U, bytes, DEVICE_BYTES),
                                  message);
    TEST_ASSERT_EQUAL_INT_MESSAGE(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL),
                                  message);
    choice_driver_destroy(zeros);
    for (size_t index = 0U; index < DEVICE_BYTES; ++index) {
        expected[index] = (uint8_t)(model->stored[index] & (uint8_t)~model->unstable[index]);
    }
    TEST_ASSERT_EQUAL_UINT8_ARRAY_MESSAGE(expected, bytes, DEVICE_BYTES, message);
}

/* Generates the operations and the draws of one case, then runs them on a device whose driver
 * replays the draws. */
static void run_case(struct input_generator *generator, struct classes *classes, uint64_t seed,
                     size_t case_index)
{
    static struct generation generation;
    struct operation operations[OPERATIONS_PER_CASE];
    struct fsim_device *device = NULL;
    struct choice_driver *driver = NULL;
    char message[64];

    (void)snprintf(message, sizeof(message), "seed %llu, case %zu", (unsigned long long)seed,
                   case_index);
    generation = (struct generation){0};
    generation.generator = generator;
    generation.classes = classes;
    generation.model.endurance = 1U + input_generator_below(generator, ENDURANCE_CHOICES);
    for (size_t index = 0U; index < DEVICE_BYTES; ++index) {
        generation.model.stored[index] = 0xFFU;
    }
    for (size_t index = 0U; index < OPERATIONS_PER_CASE; ++index) {
        generate_operation(&generation, &operations[index]);
    }
    create_device(generation.model.endurance, &device);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        CHOICE_STATUS_OK,
        choice_create_replay(generation.script.values, generation.script.count, &driver), message);
    TEST_ASSERT_EQUAL_INT_MESSAGE(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, driver),
                                  message);
    run_operations(device, operations, message);
    check_counters(device, &generation.model, message);
    check_draws(driver, &generation.script, message);
    check_bytes(device, &generation.model, message);
    fsim_device_destroy(device);
    choice_driver_destroy(driver);
}

/* Each case of each seed matches the model in its statuses, counters, draws and bytes. */
static void test_generated_sequences_match_the_model_of_the_end_of_life_rules(void)
{
    struct classes classes = {0};

    for (size_t seed_index = 0U; seed_index < sizeof(seeds) / sizeof(seeds[0]); ++seed_index) {
        struct input_generator generator = {.state = seeds[seed_index]};
        for (size_t case_index = 0U; case_index < CASES_PER_SEED; ++case_index) {
            run_case(&generator, &classes, seeds[seed_index], case_index);
        }
    }
    ASSERT_CLASS_REACHED(classes.operations_below_the_endurance);
    ASSERT_CLASS_REACHED(classes.erases_completed_at_the_endurance);
    ASSERT_CLASS_REACHED(classes.erases_failed);
    ASSERT_CLASS_REACHED(classes.programs_completed_at_the_endurance);
    ASSERT_CLASS_REACHED(classes.programs_failed);
    ASSERT_CLASS_REACHED(classes.programs_across_sectors_with_a_worn_sector);
    ASSERT_CLASS_REACHED(classes.programs_that_drew_weak_states);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_generated_sequences_match_the_model_of_the_end_of_life_rules);
    return UNITY_END();
}
