#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <flashsim/flashsim.h>
#include <unity.h>

#include "inexact_assertions.h"
#include "input_generator.h"

#define NOR_SECTOR_BYTES 64U
#define NOR_SECTOR_COUNT 2U
#define NOR_DEVICE_BYTES ((size_t)NOR_SECTOR_BYTES * (size_t)NOR_SECTOR_COUNT)
#define NOR_UNIT_BYTES   4U
#define NOR_CASES        128U
#define NOR_KIND_COUNT   3U

static const struct fsim_geometry nor_geometry = {
    .sector_size_bytes = NOR_SECTOR_BYTES,
    .sector_count = NOR_SECTOR_COUNT,
    .read_unit_bytes = NOR_UNIT_BYTES,
    .program_unit_bytes = NOR_UNIT_BYTES,
};

static const uint64_t nor_seeds[] = {UINT64_C(0x20261018), UINT64_C(0),
                                     UINT64_C(0xFFFFFFFFFFFFFFFF)};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Stops the test, naming the seed and the case index of a check that failed. */
static void fail_nor_case(uint64_t seed, size_t index)
{
    char message[64];
    (void)snprintf(message, sizeof(message), "seed %llu, case %zu", (unsigned long long)seed,
                   index);
    TEST_FAIL_MESSAGE(message);
}

/* The model of NOR flash: a program keeps a bit only when both the stored bit and the programmed
 * bit are set, and an erase sets every bit of its sector. */
static void model_program(uint8_t *model, size_t address, const uint8_t *data, size_t length)
{
    for (size_t offset = 0U; offset < length; ++offset) {
        model[address + offset] = (uint8_t)(model[address + offset] & data[offset]);
    }
}

static void model_erase(uint8_t *model, size_t sector)
{
    for (size_t offset = 0U; offset < NOR_SECTOR_BYTES; ++offset) {
        model[(sector * NOR_SECTOR_BYTES) + offset] = 0xFFU;
    }
}

/* Chooses an aligned span of whole units inside the device, by its address and its length. */
static void choose_span(struct input_generator *generator, size_t *address_out, size_t *length_out)
{
    const size_t unit_count = NOR_DEVICE_BYTES / NOR_UNIT_BYTES;
    const size_t first_unit = (size_t)input_generator_below(generator, unit_count);
    const size_t units = 1U + (size_t)input_generator_below(generator, unit_count - first_unit);
    *address_out = first_unit * NOR_UNIT_BYTES;
    *length_out = units * NOR_UNIT_BYTES;
}

static void run_nor_program(struct fsim_device *device, uint8_t *model,
                            struct input_generator *generator)
{
    uint8_t data[NOR_DEVICE_BYTES] = {0U};
    size_t address = 0U;
    size_t length = 0U;
    choose_span(generator, &address, &length);
    for (size_t offset = 0U; offset < length; ++offset) {
        data[offset] = (uint8_t)input_generator_below(generator, 256U);
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, address, data, length));
    model_program(model, address, data, length);
}

static void check_nor_read(struct fsim_device *device, const uint8_t *model,
                           struct input_generator *generator, uint64_t seed, size_t index)
{
    uint8_t buffer[NOR_DEVICE_BYTES] = {0U};
    size_t address = 0U;
    size_t length = 0U;
    choose_span(generator, &address, &length);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, address, buffer, length));
    for (size_t offset = 0U; offset < length; ++offset) {
        if (buffer[offset] != model[address + offset]) {
            fail_nor_case(seed, index);
        }
    }
}

static void expect_nor_model_holds_for_seed(uint64_t seed)
{
    struct input_generator generator = {seed};
    uint8_t model[NOR_DEVICE_BYTES];
    size_t kind_counts[NOR_KIND_COUNT] = {0U};
    struct fsim_device *device = NULL;
    for (size_t offset = 0U; offset < NOR_DEVICE_BYTES; ++offset) {
        model[offset] = 0xFFU;
    }
    if (fsim_device_create(&nor_geometry, &fsim_profile_generic_nor, &device) != FSIM_STATUS_OK) {
        TEST_FAIL_MESSAGE("the NOR device cannot be created");
    }
    for (size_t index = 0U; index < NOR_CASES; ++index) {
        const size_t kind = (size_t)input_generator_below(&generator, NOR_KIND_COUNT);
        kind_counts[kind] += 1U;
        if (kind == 0U) {
            check_nor_read(device, model, &generator, seed, index);
        } else if (kind == 1U) {
            run_nor_program(device, model, &generator);
        } else {
            const size_t sector = (size_t)input_generator_below(&generator, NOR_SECTOR_COUNT);
            TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, sector));
            model_erase(model, sector);
        }
    }
    check_nor_read(device, model, &generator, seed, NOR_CASES);
    for (size_t kind = 0U; kind < NOR_KIND_COUNT; ++kind) {
        ASSERT_CLASS_REACHED(kind_counts[kind]);
    }
    fsim_device_destroy(device);
}

static void test_nor_program_and_erase_match_the_model_for_three_seeds(void)
{
    for (size_t seed_index = 0U; seed_index < sizeof(nor_seeds) / sizeof(nor_seeds[0]);
         ++seed_index) {
        expect_nor_model_holds_for_seed(nor_seeds[seed_index]);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_nor_program_and_erase_match_the_model_for_three_seeds);
    return UNITY_END();
}
