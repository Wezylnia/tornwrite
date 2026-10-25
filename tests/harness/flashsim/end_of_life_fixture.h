#ifndef END_OF_LIFE_FIXTURE_H
#define END_OF_LIFE_FIXTURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <unity.h>

/* The device of the end-of-life tests has two sectors of four bytes, byte-sized read and program
 * units, an endurance chosen by the test, and the timing 1 ns per read byte, 2 ns per program byte
 * and 10 ns per erase. A sector has reached its endurance when its erase count is at least the
 * endurance. */
#define EOL_SECTOR_BYTES 4U
#define EOL_DEVICE_BYTES 8U

/* The outcomes of the end-of-life choice. */
#define EOL_COMPLETES 0U
#define EOL_FAILS     1U

/* The states of the 32 bits of one sector in a failed or torn erase, byte by byte and least
 * significant bit first: byte 0 erased (0); byte 1 unchanged (1); byte 2 erased and unchanged in
 * turn from bit 0; byte 3 unstable (2) at bit 0 and erased (0) at the other bits. */
#define EOL_ERASE_STATES                                                                           \
    0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 0U, 1U, 0U, 1U, 0U, 1U, 0U,    \
        1U, 2U, 0U, 0U, 0U, 0U, 0U, 0U, 0U

/* The upper bound of each of the 32 states of EOL_ERASE_STATES: three states per bit. */
#define EOL_ERASE_BOUNDS                                                                           \
    3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U,    \
        3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U

/* The states of the 8 bits of the byte that a failed program of zero bytes leaves partial, least
 * significant bit first: programmed (1) at bits 0, 2 and 7, unchanged (0) at bits 1, 3 and 6,
 * unstable (2) at bits 4 and 5. The byte holds 0x7A, and a read of it that draws 0 for bit 4 and 1
 * for bit 5 returns 0x6A. */
#define EOL_PROGRAM_STATES 1U, 0U, 1U, 0U, 2U, 2U, 0U, 1U

/* The upper bound of each of the 8 states of EOL_PROGRAM_STATES. */
#define EOL_PROGRAM_BOUNDS 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U

struct end_of_life_fixture {
    struct fsim_device *device;
    /* Attached to the device. */
    struct choice_driver *driver;
    /* Passed to the arming of a clean cut or a torn operation. */
    struct choice_driver *fault_driver;
    /* A device of the generic profile with the geometry and timing of `device`, or NULL. */
    struct fsim_device *reference;
};

static inline void eol_release(struct end_of_life_fixture *fixture)
{
    fsim_device_destroy(fixture->device);
    fsim_device_destroy(fixture->reference);
    choice_driver_destroy(fixture->driver);
    choice_driver_destroy(fixture->fault_driver);
    fixture->device = NULL;
    fixture->reference = NULL;
    fixture->driver = NULL;
    fixture->fault_driver = NULL;
}

/* Creates the device with `endurance_erases` and fails the test when it cannot. */
static inline void eol_create(struct end_of_life_fixture *fixture, uint64_t endurance_erases)
{
    static const struct fsim_geometry geometry = {.sector_size_bytes = EOL_SECTOR_BYTES,
                                                  .sector_count = 2U,
                                                  .read_unit_bytes = 1U,
                                                  .program_unit_bytes = 1U};
    static const struct fsim_timing timing = {
        .read_ns_per_byte = 1U, .program_ns_per_byte = 2U, .erase_ns_per_sector = 10U};
    struct fsim_profile profile = fsim_profile_generic_nor;

    profile.endurance_erases = endurance_erases;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &profile, &fixture->device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_timing(fixture->device, &timing));
}

/* Creates the reference device and fails the test when it cannot. */
static inline void eol_create_reference(struct end_of_life_fixture *fixture)
{
    static const struct fsim_geometry geometry = {.sector_size_bytes = EOL_SECTOR_BYTES,
                                                  .sector_count = 2U,
                                                  .read_unit_bytes = 1U,
                                                  .program_unit_bytes = 1U};
    static const struct fsim_timing timing = {
        .read_ns_per_byte = 1U, .program_ns_per_byte = 2U, .erase_ns_per_sector = 10U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_create(&geometry, &fsim_profile_generic_nor,
                                                             &fixture->reference));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_timing(fixture->reference, &timing));
}

/* Replaces the driver of the device with a replay driver of `values`. */
static inline void eol_drive(struct end_of_life_fixture *fixture, const uint32_t *values,
                             size_t count)
{
    choice_driver_destroy(fixture->driver);
    fixture->driver = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(values, count, &fixture->driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_choice_driver(fixture->device, fixture->driver));
}

/* Creates a replay driver of `values` for the arming of a fault and returns it. */
static inline struct choice_driver *eol_fault_driver(struct end_of_life_fixture *fixture,
                                                     const uint32_t *values, size_t count)
{
    choice_driver_destroy(fixture->fault_driver);
    fixture->fault_driver = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(values, count, &fixture->fault_driver));
    return fixture->fault_driver;
}

/* Erases `sector` `count` times; the sector must be below its endurance for all of them. */
static inline void eol_erase_times(struct end_of_life_fixture *fixture, size_t sector, size_t count)
{
    for (size_t erase = 0U; erase < count; ++erase) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(fixture->device, sector));
    }
}

static inline void eol_assert_stats(const struct end_of_life_fixture *fixture, uint64_t operations,
                                    uint64_t time_ns)
{
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(fixture->device, &stats));
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(operations, stats.operation_count, "operation count");
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(time_ns, stats.simulated_time_ns, "simulated time");
}

static inline void eol_assert_erase_count(const struct end_of_life_fixture *fixture, size_t sector,
                                          uint64_t expected)
{
    uint64_t erase_count = UINT64_MAX;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_get_erase_count(fixture->device, sector, &erase_count));
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(expected, erase_count, "erase count");
}

static inline void eol_assert_interrupted(const struct end_of_life_fixture *fixture, bool expected)
{
    bool interrupted = !expected;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_is_interrupted(fixture->device, &interrupted));
    TEST_ASSERT_EQUAL_INT(expected ? 1 : 0, interrupted ? 1 : 0);
}

static inline uint64_t eol_digest(const struct fsim_device *device)
{
    uint64_t digest = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_state_digest(device, &digest));
    return digest;
}

/* Reads the eight bytes of the device into `bytes`. The read counts as one operation. */
static inline void eol_read_all(struct end_of_life_fixture *fixture, uint8_t *bytes)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(fixture->device, 0U, bytes, EOL_DEVICE_BYTES));
}

/* Asserts the values and the bounds of the draws that the device driver has made, in order. */
static inline void eol_assert_draws(const struct end_of_life_fixture *fixture,
                                    const uint32_t *values, const uint32_t *bounds, size_t count)
{
    const uint32_t *recorded_values = NULL;
    const uint32_t *recorded_bounds = NULL;
    size_t value_count = 0U;
    size_t bound_count = 0U;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(fixture->driver, &recorded_values, &value_count));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_bounds(fixture->driver, &recorded_bounds, &bound_count));
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(count, value_count, "draw count");
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(count, bound_count, "bound count");
    if (count != 0U) {
        TEST_ASSERT_EQUAL_UINT32_ARRAY_MESSAGE(values, recorded_values, count, "draw values");
        TEST_ASSERT_EQUAL_UINT32_ARRAY_MESSAGE(bounds, recorded_bounds, count, "draw bounds");
    }
}

/* Asserts that the device driver has made `count` draws. */
static inline void eol_assert_draw_count(const struct end_of_life_fixture *fixture, size_t count)
{
    const uint32_t *recorded_values = NULL;
    size_t value_count = 0U;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(fixture->driver, &recorded_values, &value_count));
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(count, value_count, "draw count");
}

#endif
