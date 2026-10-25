#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <unity.h>

#include "inexact_assertions.h"
#include "input_generator.h"
#include "open_image_run.h"

/* The port of the RAM flash, the loading of an image, the run, and the seed images.
 *
 * The run needs no status that its RAM port cannot produce: FKV_FLASH_ERROR, which only a failing
 * port call gives, is reached by the tests of engine.power_cut and engine.failing_port. */

void setUp(void)
{
}

void tearDown(void)
{
}

/* The status of a get or put that the tests expect, as the int of an outcome. */
#define STATUS(name) ((int)(name))

static void assert_outcome(const struct open_image_outcome *outcome, int first_open,
                           unsigned int first_keys, int put, int close, int second_open,
                           unsigned int second_keys)
{
    TEST_ASSERT_EQUAL_INT_MESSAGE(first_open, outcome->first_open, "first open");
    TEST_ASSERT_EQUAL_HEX32_MESSAGE(first_keys, outcome->first_keys, "first keys");
    TEST_ASSERT_EQUAL_INT_MESSAGE(put, outcome->put, "put");
    TEST_ASSERT_EQUAL_INT_MESSAGE(close, outcome->close, "close");
    TEST_ASSERT_EQUAL_INT_MESSAGE(second_open, outcome->second_open, "second open");
    TEST_ASSERT_EQUAL_HEX32_MESSAGE(second_keys, outcome->second_keys, "second keys");
}

/* The outcome of a run that opens an image whose keys are `keys` and not the probe key, puts the
 * probe key and closes, and finds the keys and the probe key after the second open. */
static void assert_probe_run(const struct open_image_outcome *outcome, unsigned int keys)
{
    assert_outcome(outcome, STATUS(FKV_OK), keys, STATUS(FKV_OK), STATUS(FKV_OK), STATUS(FKV_OK),
                   keys | OPEN_IMAGE_KEY_PROBE);
}

static void test_port_describes_the_device_and_keeps_the_image_as_its_context(void)
{
    struct open_image_flash flash;
    struct fkv_flash_port port;

    memset(&port, 0, sizeof(port));
    open_image_port(&flash, &port);
    TEST_ASSERT_EQUAL_UINT64(4096U, port.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT64(4U, port.sector_count);
    TEST_ASSERT_EQUAL_UINT64(4U, port.program_unit_bytes);
    TEST_ASSERT_TRUE(port.context == &flash);
    TEST_ASSERT_NOT_NULL(port.read);
    TEST_ASSERT_NOT_NULL(port.program);
    TEST_ASSERT_NOT_NULL(port.erase);
}

/* A read returns the bytes of the image and refuses a range that leaves it: the last byte, the last
 * four bytes and the empty range at the end are inside; five bytes from the last four, a start at
 * the end and a start past it are not. */
static void test_port_read_refuses_a_range_outside_the_image(void)
{
    struct open_image_flash flash;
    struct fkv_flash_port port;
    uint8_t bytes[8] = {0U};

    open_image_load(&flash, NULL, 0U);
    flash.bytes[OPEN_IMAGE_BYTES - 1U] = 0x5AU;
    open_image_port(&flash, &port);
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.read(port.context, OPEN_IMAGE_BYTES - 1U, bytes, 1U));
    TEST_ASSERT_EQUAL_UINT8(0x5AU, bytes[0]);
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.read(port.context, OPEN_IMAGE_BYTES - 4U, bytes, 4U));
    TEST_ASSERT_EQUAL_UINT8(0x5AU, bytes[3]);
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.read(port.context, OPEN_IMAGE_BYTES, bytes, 0U));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_ERROR,
                          port.read(port.context, OPEN_IMAGE_BYTES - 4U, bytes, 5U));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_ERROR, port.read(port.context, OPEN_IMAGE_BYTES, bytes, 1U));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_ERROR,
                          port.read(port.context, OPEN_IMAGE_BYTES + 1U, bytes, 0U));
}

/* A program keeps a bit only where the stored and the written bit are one: 0x0F over 0xFF gives
 * 0x0F, and 0xF0 over that gives 0x00. */
static void test_port_program_applies_the_nor_rule(void)
{
    static const uint8_t low_nibbles[4] = {0x0FU, 0x0FU, 0x0FU, 0x0FU};
    static const uint8_t high_nibbles[4] = {0xF0U, 0xF0U, 0xF0U, 0xF0U};
    static const uint8_t zeros[4] = {0x00U, 0x00U, 0x00U, 0x00U};
    struct open_image_flash flash;
    struct fkv_flash_port port;
    uint8_t bytes[4];

    open_image_load(&flash, NULL, 0U);
    open_image_port(&flash, &port);
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.program(port.context, 8U, low_nibbles, 4U));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.read(port.context, 8U, bytes, 4U));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(low_nibbles, bytes, 4U);
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.program(port.context, 8U, high_nibbles, 4U));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.read(port.context, 8U, bytes, 4U));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(zeros, bytes, 4U);
}

/* A program that is not aligned to the unit of four bytes, or that leaves the image, returns the
 * error and changes nothing; the last unit is accepted. */
static void test_port_program_refuses_a_misaligned_or_outside_range_and_changes_nothing(void)
{
    static const uint8_t zeros[8] = {0U};
    struct open_image_flash flash;
    struct fkv_flash_port port;

    open_image_load(&flash, NULL, 0U);
    open_image_port(&flash, &port);
    TEST_ASSERT_EQUAL_INT(FKV_PORT_ERROR, port.program(port.context, 2U, zeros, 4U));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_ERROR, port.program(port.context, 4U, zeros, 3U));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_ERROR, port.program(port.context, OPEN_IMAGE_BYTES, zeros, 4U));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_ERROR,
                          port.program(port.context, OPEN_IMAGE_BYTES - 4U, zeros, 8U));
    TEST_ASSERT_EQUAL_UINT8(0xFFU, flash.bytes[2]);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, flash.bytes[6]);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, flash.bytes[OPEN_IMAGE_BYTES - 1U]);
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK,
                          port.program(port.context, OPEN_IMAGE_BYTES - 4U, zeros, 4U));
    TEST_ASSERT_EQUAL_UINT8(0x00U, flash.bytes[OPEN_IMAGE_BYTES - 1U]);
}

/* An erase sets the bytes of its sector to 0xFF and no other byte, and refuses a sector that does
 * not exist: sector 3 is the last one, sector 4 is not. */
static void test_port_erase_sets_one_sector_and_refuses_a_missing_sector(void)
{
    struct open_image_flash flash;
    struct fkv_flash_port port;

    memset(flash.bytes, 0x00, sizeof(flash.bytes));
    open_image_port(&flash, &port);
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.erase(port.context, 1U));
    TEST_ASSERT_EQUAL_UINT8(0x00U, flash.bytes[4095]);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, flash.bytes[4096]);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, flash.bytes[8191]);
    TEST_ASSERT_EQUAL_UINT8(0x00U, flash.bytes[8192]);
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.erase(port.context, 3U));
    TEST_ASSERT_EQUAL_UINT8(0xFFU, flash.bytes[OPEN_IMAGE_BYTES - 1U]);
    TEST_ASSERT_EQUAL_INT(FKV_PORT_ERROR, port.erase(port.context, 4U));
}

/* Loading copies the bytes it is given and sets every byte after them to 0xFF, also when the image
 * held other bytes before. */
static void test_load_copies_the_bytes_and_erases_the_rest(void)
{
    static const uint8_t data[3] = {0x01U, 0x02U, 0x03U};
    struct open_image_flash flash;

    memset(flash.bytes, 0x00, sizeof(flash.bytes));
    open_image_load(&flash, data, sizeof(data));
    TEST_ASSERT_EQUAL_UINT8(0x01U, flash.bytes[0]);
    TEST_ASSERT_EQUAL_UINT8(0x02U, flash.bytes[1]);
    TEST_ASSERT_EQUAL_UINT8(0x03U, flash.bytes[2]);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, flash.bytes[3]);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, flash.bytes[OPEN_IMAGE_BYTES - 1U]);
}

/* Loading ignores the bytes past the end of the image, takes a whole image, and takes the empty
 * input with no data at all. */
static void test_load_ignores_bytes_past_the_image_and_takes_an_empty_input(void)
{
    static uint8_t data[OPEN_IMAGE_BYTES + 10U];
    struct open_image_flash flash;

    memset(data, 0x11, sizeof(data));
    data[OPEN_IMAGE_BYTES - 1U] = 0x22U;
    data[OPEN_IMAGE_BYTES] = 0x33U;
    open_image_load(&flash, data, sizeof(data));
    TEST_ASSERT_EQUAL_UINT8(0x11U, flash.bytes[0]);
    TEST_ASSERT_EQUAL_UINT8(0x22U, flash.bytes[OPEN_IMAGE_BYTES - 1U]);
    open_image_load(&flash, data, OPEN_IMAGE_BYTES);
    TEST_ASSERT_EQUAL_UINT8(0x22U, flash.bytes[OPEN_IMAGE_BYTES - 1U]);
    open_image_load(&flash, NULL, 0U);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, flash.bytes[0]);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, flash.bytes[OPEN_IMAGE_BYTES - 1U]);
}

/* An empty input is an erased device: no sector has a valid header, so the store opens empty (open
 * point 8 of docs/disk-format.md). The put writes a snapshot sector and the transaction, the close
 * seals the sector, and the second open finds one key. */
static void test_run_of_an_empty_input_opens_an_empty_store_and_finds_the_probe_key(void)
{
    struct open_image_outcome outcome;

    open_image_run(NULL, 0U, &outcome);
    assert_probe_run(&outcome, 0U);
}

/* Each seed is a store that holds the keys that the seed's description names, and its bytes are
 * those that the engine writes: the lengths are derived from docs/disk-format.md with the program
 * unit of four bytes, and the bytes after them are erased.
 * - Seed 0, "a" and "b" put and the store closed: a header of 16, the snapshot COMMIT of 16, the
 * PUT "a"="alpha" of 18 rounded to 20 and its COMMIT of 16, the PUT "b"="beta" of 17 rounded to 20
 * and its COMMIT of 16, and the SEAL of 12: 116.
 * - Seed 1, the same without the close: 104.
 * - Seed 2, "a"="1" put and deleted, "c"="3" put, closed: 16 + 16, then PUT 14 rounded to 16 and
 *   COMMIT 16, DELETE 13 rounded to 16 and COMMIT 16, PUT 16 and COMMIT 16, and the SEAL 12: 140.
 * - Seed 3, one transaction that puts "x" and "y" and deletes "x", closed: 16 + 16, then PUT 16,
 * PUT 16, DELETE 16 and COMMIT 16, and the SEAL 12: 108. */
/* The length in bytes of each seed image. */
static const size_t seed_lengths_bytes[OPEN_IMAGE_SEED_COUNT] = {116U, 104U, 140U, 108U};

static void test_seeds_have_the_lengths_that_the_format_gives_and_erased_remainders(void)
{
    struct open_image_flash flash;

    for (size_t index = 0U; index < OPEN_IMAGE_SEED_COUNT; ++index) {
        memset(flash.bytes, 0x00, sizeof(flash.bytes));
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(seed_lengths_bytes[index],
                                         open_image_build_seed(index, &flash), "seed length");
        ASSERT_INVARIANT(flash.bytes[seed_lengths_bytes[index] - 1U] != 0xFFU,
                         "a seed ends in a programmed byte");
        TEST_ASSERT_EQUAL_UINT8(0xFFU, flash.bytes[seed_lengths_bytes[index]]);
        TEST_ASSERT_EQUAL_UINT8(0xFFU, flash.bytes[OPEN_IMAGE_BYTES - 1U]);
    }
}

static void test_seed_out_of_range_builds_nothing_and_leaves_the_image(void)
{
    struct open_image_flash flash;

    memset(flash.bytes, 0x5A, sizeof(flash.bytes));
    TEST_ASSERT_EQUAL_UINT64(0U, open_image_build_seed(OPEN_IMAGE_SEED_COUNT, &flash));
    TEST_ASSERT_EQUAL_UINT8(0x5AU, flash.bytes[0]);
    TEST_ASSERT_EQUAL_UINT8(0x5AU, flash.bytes[OPEN_IMAGE_BYTES - 1U]);
}

/* Runs the trimmed image of seed `index`. */
static void run_seed(size_t index, struct open_image_outcome *outcome_out)
{
    struct open_image_flash flash;
    const size_t length = open_image_build_seed(index, &flash);

    open_image_run(flash.bytes, length, outcome_out);
}

/* The seeds recover the keys that they hold, and a closed and an unclosed store give the same keys
 * (seed 1 makes the first open write a snapshot first):
 * - seed 0 and seed 1: "a" and "b";
 * - seed 2: "a" was deleted, so "c" alone is left;
 * - seed 3: "x" was deleted in the transaction, so "y" alone is left. */
static void test_run_of_each_seed_recovers_its_keys_and_finds_the_probe_key(void)
{
    static const unsigned int keys[OPEN_IMAGE_SEED_COUNT] = {OPEN_IMAGE_KEY_A | OPEN_IMAGE_KEY_B,
                                                             OPEN_IMAGE_KEY_A | OPEN_IMAGE_KEY_B,
                                                             OPEN_IMAGE_KEY_C, OPEN_IMAGE_KEY_Y};
    struct open_image_outcome outcome;

    for (size_t index = 0U; index < OPEN_IMAGE_SEED_COUNT; ++index) {
        run_seed(index, &outcome);
        assert_probe_run(&outcome, keys[index]);
    }
}

/* Bytes past the image do not change the run: seed 0 and ten bytes of 0x00 after the whole image.
 */
static void test_run_ignores_the_bytes_past_the_image(void)
{
    static uint8_t data[OPEN_IMAGE_BYTES + 10U];
    struct open_image_flash flash;
    struct open_image_outcome outcome;

    memset(data, 0x00, sizeof(data));
    (void)open_image_build_seed(0U, &flash);
    memcpy(data, flash.bytes, OPEN_IMAGE_BYTES);
    open_image_run(data, sizeof(data), &outcome);
    assert_probe_run(&outcome, OPEN_IMAGE_KEY_A | OPEN_IMAGE_KEY_B);
}

/* A flipped bit in the CRC of the only valid sector header makes the sector garbage, so no sector
 * is valid and the store opens empty. The put then reuses the garbage sector (open point 8). */
static void test_run_of_a_seed_with_a_corrupt_sector_header_opens_empty(void)
{
    struct open_image_flash flash;
    struct open_image_outcome outcome;
    const size_t length = open_image_build_seed(0U, &flash);

    flash.bytes[12] ^= 0x01U;
    open_image_run(flash.bytes, length, &outcome);
    assert_probe_run(&outcome, 0U);
}

/* A seed cut off after its sector header and four bytes of its first record has a valid header and
 * a torn first slot, so the snapshot is not acknowledged and the store opens empty. */
static void test_run_of_a_seed_cut_off_inside_its_first_record_opens_empty(void)
{
    struct open_image_flash flash;
    struct open_image_outcome outcome;

    (void)open_image_build_seed(0U, &flash);
    open_image_run(flash.bytes, 20U, &outcome);
    assert_probe_run(&outcome, 0U);
}

/* A device of zero bytes in every sector has only garbage sectors, so it opens empty. */
static void test_run_of_an_image_of_zero_bytes_opens_empty(void)
{
    static uint8_t data[OPEN_IMAGE_BYTES];
    struct open_image_outcome outcome;

    memset(data, 0x00, sizeof(data));
    open_image_run(data, sizeof(data), &outcome);
    assert_probe_run(&outcome, 0U);
}

/* Reads the file `path` into `bytes`, which holds `capacity` bytes, and returns its length. */
static size_t read_file(const char *path, uint8_t *bytes, size_t capacity)
{
    FILE *file = fopen(path, "rb");
    size_t length = 0U;

    if (file == NULL) {
        TEST_FAIL_MESSAGE(path);
    }
    length = fread(bytes, 1U, capacity, file);
    if (fclose(file) != 0) {
        TEST_FAIL_MESSAGE("a seed file did not close");
    }
    return length;
}

/* Writing the seeds into the current directory makes one file for each seed, with the trimmed
 * image of that seed. */
static void test_write_seeds_writes_the_trimmed_image_of_each_seed_to_its_file(void)
{
    static const char *const names[OPEN_IMAGE_SEED_COUNT] = {"./seed-0.bin", "./seed-1.bin",
                                                             "./seed-2.bin", "./seed-3.bin"};
    static uint8_t bytes[OPEN_IMAGE_BYTES];
    struct open_image_flash flash;

    TEST_ASSERT_EQUAL_INT(0, open_image_write_seeds("."));
    for (size_t index = 0U; index < OPEN_IMAGE_SEED_COUNT; ++index) {
        const size_t length = open_image_build_seed(index, &flash);
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(seed_lengths_bytes[index], length, "seed length");
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(
            seed_lengths_bytes[index], read_file(names[index], bytes, sizeof(bytes)), names[index]);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(flash.bytes, bytes, length);
        TEST_ASSERT_EQUAL_INT(0, remove(names[index]));
    }
}

static void test_write_seeds_to_a_missing_directory_returns_the_error(void)
{
    TEST_ASSERT_EQUAL_INT(-1, open_image_write_seeds("./no-such-directory-for-seeds"));
    TEST_ASSERT_EQUAL_INT(-1, open_image_write_seeds(NULL));
}

/* An outcome of a run that opened an image, put the probe key and closed. */
static struct open_image_outcome acknowledged_put(int second_open, unsigned int second_keys)
{
    return (struct open_image_outcome){STATUS(FKV_OK), 0U,          STATUS(FKV_OK),
                                       STATUS(FKV_OK), second_open, second_keys};
}

static void test_put_is_lost_when_the_second_open_does_not_hold_the_probe_key(void)
{
    const struct open_image_outcome without_probe = acknowledged_put(STATUS(FKV_OK), 0x1FU);
    const struct open_image_outcome no_keys = acknowledged_put(STATUS(FKV_OK), 0U);

    TEST_ASSERT_TRUE(open_image_put_is_lost(&without_probe));
    TEST_ASSERT_TRUE(open_image_put_is_lost(&no_keys));
}

static void test_put_is_lost_when_the_second_open_fails(void)
{
    const struct open_image_outcome failed = acknowledged_put(STATUS(FKV_FLASH_ERROR), 0U);
    const struct open_image_outcome failed_with_probe_bit =
        acknowledged_put(STATUS(FKV_FLASH_ERROR), OPEN_IMAGE_KEY_PROBE);

    TEST_ASSERT_TRUE(open_image_put_is_lost(&failed));
    TEST_ASSERT_TRUE(open_image_put_is_lost(&failed_with_probe_bit));
}

static void test_put_is_not_lost_when_the_second_open_holds_the_probe_key(void)
{
    const struct open_image_outcome probe_only =
        acknowledged_put(STATUS(FKV_OK), OPEN_IMAGE_KEY_PROBE);
    const struct open_image_outcome all_keys = acknowledged_put(STATUS(FKV_OK), 0x3FU);

    TEST_ASSERT_FALSE(open_image_put_is_lost(&probe_only));
    TEST_ASSERT_FALSE(open_image_put_is_lost(&all_keys));
}

static void test_put_is_not_lost_when_it_or_the_close_was_not_acknowledged(void)
{
    struct open_image_outcome put_refused = acknowledged_put(STATUS(FKV_OK), 0U);
    struct open_image_outcome close_refused = acknowledged_put(STATUS(FKV_OK), 0U);
    struct open_image_outcome not_reached = {STATUS(FKV_FLASH_ERROR), 0U,
                                             OPEN_IMAGE_NOT_RUN,      OPEN_IMAGE_NOT_RUN,
                                             OPEN_IMAGE_NOT_RUN,      0U};

    put_refused.put = STATUS(FKV_NO_SPACE);
    close_refused.close = STATUS(FKV_FLASH_ERROR);
    TEST_ASSERT_FALSE(open_image_put_is_lost(&put_refused));
    TEST_ASSERT_FALSE(open_image_put_is_lost(&close_refused));
    TEST_ASSERT_FALSE(open_image_put_is_lost(&not_reached));
}

#define MUTATED_CASES_PER_SEED 64U
#define MUTATED_MAX_FLIPS      3U
#define BITS_PER_BYTE          8U

static const uint64_t mutation_seeds[] = {UINT64_C(0x20261024), UINT64_C(1),
                                          UINT64_C(0xFFFFFFFFFFFFFFFF)};

struct mutation_classes {
    size_t same_keys;
    size_t fewer_keys;
};

/* Returns the number of bits that are set in `mask`. */
static size_t bit_count(unsigned int mask)
{
    size_t count = 0U;

    for (; mask != 0U; mask >>= 1U) {
        count += mask & 1U;
    }
    return count;
}

/* Runs seed `index` with one to three flipped bits, at positions the generator chooses inside the
 * seed's bytes. The invariants of the engine's contract: an open that fails leaves nothing else
 * run; an open that succeeds finds the probe key absent; and a put that was acknowledged and
 * closed is found after the second open. */
static void run_mutated_case(struct input_generator *generator, struct mutation_classes *classes,
                             uint64_t seed, size_t case_index)
{
    struct open_image_flash flash;
    struct open_image_outcome plain;
    struct open_image_outcome mutated;
    char message[64];
    const size_t index = case_index % OPEN_IMAGE_SEED_COUNT;
    const size_t length = open_image_build_seed(index, &flash);
    const size_t flips = 1U + (size_t)input_generator_below(generator, MUTATED_MAX_FLIPS);

    (void)snprintf(message, sizeof(message), "seed %llu, case %zu", (unsigned long long)seed,
                   case_index);
    open_image_run(flash.bytes, length, &plain);
    for (size_t flip = 0U; flip < flips; ++flip) {
        const size_t position = (size_t)input_generator_below(generator, length);
        flash.bytes[position] ^=
            (uint8_t)(1U << (unsigned int)input_generator_below(generator, BITS_PER_BYTE));
    }
    open_image_run(flash.bytes, length, &mutated);
    if (mutated.first_open != STATUS(FKV_OK)) {
        ASSERT_INVARIANT(mutated.first_keys == 0U && mutated.put == OPEN_IMAGE_NOT_RUN &&
                             mutated.second_open == OPEN_IMAGE_NOT_RUN,
                         message);
        return;
    }
    ASSERT_INVARIANT((mutated.first_keys & OPEN_IMAGE_KEY_PROBE) == 0U, message);
    ASSERT_INVARIANT(!open_image_put_is_lost(&mutated), message);
    classes->same_keys += mutated.first_keys == plain.first_keys ? 1U : 0U;
    classes->fewer_keys += bit_count(mutated.first_keys) < bit_count(plain.first_keys) ? 1U : 0U;
}

/* Seeds with flipped bits keep the contract of the engine, and the cases reach both a store that
 * recovers every key of its seed and one that loses keys to the damage. */
static void test_run_of_mutated_seeds_keeps_the_contract_of_the_engine(void)
{
    struct mutation_classes classes = {0U, 0U};

    for (size_t seed_index = 0U; seed_index < sizeof(mutation_seeds) / sizeof(mutation_seeds[0]);
         ++seed_index) {
        struct input_generator generator = {.state = mutation_seeds[seed_index]};
        for (size_t case_index = 0U; case_index < MUTATED_CASES_PER_SEED; ++case_index) {
            run_mutated_case(&generator, &classes, mutation_seeds[seed_index], case_index);
        }
    }
    ASSERT_CLASS_REACHED(classes.same_keys);
    ASSERT_CLASS_REACHED(classes.fewer_keys);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_port_describes_the_device_and_keeps_the_image_as_its_context);
    RUN_TEST(test_port_read_refuses_a_range_outside_the_image);
    RUN_TEST(test_port_program_applies_the_nor_rule);
    RUN_TEST(test_port_program_refuses_a_misaligned_or_outside_range_and_changes_nothing);
    RUN_TEST(test_port_erase_sets_one_sector_and_refuses_a_missing_sector);
    RUN_TEST(test_load_copies_the_bytes_and_erases_the_rest);
    RUN_TEST(test_load_ignores_bytes_past_the_image_and_takes_an_empty_input);
    RUN_TEST(test_run_of_an_empty_input_opens_an_empty_store_and_finds_the_probe_key);
    RUN_TEST(test_seeds_have_the_lengths_that_the_format_gives_and_erased_remainders);
    RUN_TEST(test_seed_out_of_range_builds_nothing_and_leaves_the_image);
    RUN_TEST(test_write_seeds_writes_the_trimmed_image_of_each_seed_to_its_file);
    RUN_TEST(test_write_seeds_to_a_missing_directory_returns_the_error);
    RUN_TEST(test_run_of_each_seed_recovers_its_keys_and_finds_the_probe_key);
    RUN_TEST(test_run_ignores_the_bytes_past_the_image);
    RUN_TEST(test_run_of_a_seed_with_a_corrupt_sector_header_opens_empty);
    RUN_TEST(test_run_of_a_seed_cut_off_inside_its_first_record_opens_empty);
    RUN_TEST(test_run_of_an_image_of_zero_bytes_opens_empty);
    RUN_TEST(test_put_is_lost_when_the_second_open_does_not_hold_the_probe_key);
    RUN_TEST(test_put_is_lost_when_the_second_open_fails);
    RUN_TEST(test_put_is_not_lost_when_the_second_open_holds_the_probe_key);
    RUN_TEST(test_put_is_not_lost_when_it_or_the_close_was_not_acknowledged);
    RUN_TEST(test_run_of_mutated_seeds_keeps_the_contract_of_the_engine);
    return UNITY_END();
}
