#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <levelx_kv/scan_target.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

/* Replays of the torn erase of a block of the LevelX store on 4 sectors of 16384 bytes, after the
 * preload of seed 0x20261018 (92 filler puts). The update's reclaim marks block 1 for erasing by
 * programming its first word to 0 (operation 1018, lx_nor_flash_block_reclaim.c:124) and then
 * erases the block (operation 1019); the cut interrupts that erase.
 *
 * A torn erase draws one state for each of the 131072 bits of the block in byte order and least
 * significant bit first: 0 erases the bit, 1 leaves it unchanged, 2 leaves it unstable. The block
 * becomes weak, so each eligible bit of a later program into it draws its own state, 0 leaving the
 * bit unchanged (docs/fault-model.md, "Torn erase" and "Weak sector"). The sequences below have
 * 131230 draws: the 131072 of the erase and the 158 that the programs of the recovery and of the
 * probe take; with one draw fewer the replay runs out of choices.
 *
 * With draw 31 at 1, bit 31 of the first word stays 0 while every other bit is erased: the word
 * reads 0x7fffffff. The open takes a first word that is neither 0 nor has bit 31 set for the erase
 * count of a valid block (lx_nor_flash_open_extended.c:372), here the largest count, and reads the
 * block's free-sector bitmap and mapping words as they are. With draw 127 at 1, bit 31 of the
 * bitmap word at 0x400c stays 0 as well, so the bitmap equals the block's mask 0x7fffffff, the
 * block looks freshly formatted, and the store goes on writing into the weak block, where the
 * probe's programs need states other than unchanged. With draw 127 at 0 the bitmap word is
 * 0xffffffff, the open counts one free sector more than the block holds, finds free mapping words
 * where it expects used ones, overwrites the first and fails on the second
 * (open_extended.c:643-655), and the store does not mount. With draw 31 at 0 the first word reads
 * as an erased block, which the open takes for an interrupted erase (open_extended.c:372), and the
 * store recovers.
 */

#define TORN_ERASE_DRAWS    ((size_t)16384U * 8U)
#define PROGRAM_DRAWS       ((size_t)158U)
#define SEQUENCE_DRAWS      (TORN_ERASE_DRAWS + PROGRAM_DRAWS)
#define FIRST_WORD_TOP_BIT  31U
#define BITMAP_WORD_TOP_BIT 127U
#define CUT_OPERATION_INDEX 1019U

static const struct scan_config config = {.flash_geometry = {.sector_size_bytes = 16384U,
                                                             .sector_count = 4U,
                                                             .read_unit_bytes = 1U,
                                                             .program_unit_bytes = 1U},
                                          .workload_seed = UINT64_C(0x20261018),
                                          .preload_before_update = true};

static uint32_t choices[SEQUENCE_DRAWS];

void setUp(void)
{
}

void tearDown(void)
{
}

/* Fills the sequence with 0 except draw 31 and draw 127 as given, and every draw after the erase's
 * with `program_state`. */
static void fill(uint32_t first_word_top_bit, uint32_t bitmap_word_top_bit, uint32_t program_state)
{
    for (size_t index = 0U; index < SEQUENCE_DRAWS; ++index) {
        choices[index] = index < TORN_ERASE_DRAWS ? 0U : program_state;
    }
    choices[FIRST_WORD_TOP_BIT] = first_word_top_bit;
    choices[BITMAP_WORD_TOP_BIT] = bitmap_word_top_bit;
}

/* Replays the torn erase with the first `count` draws and returns whether it ran out of choices
 * and, in `*rule_out` and `*details_out`, its outcome. */
static bool replay(size_t count, const char **rule_out, const char **details_out)
{
    struct scan_replay_result result = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case(levelx_scan_target(), &config, SCAN_FAULT_TORN_ERASE,
                                           CUT_OPERATION_INDEX, choices, count, &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    *rule_out = result.violation_rule;
    *details_out = result.details;
    return result.choices_exhausted;
}

/* Replays all draws and asserts the outcome and that the draws suffice. */
static void expect_outcome(const char *rule, const char *details)
{
    const char *actual_rule = NULL;
    const char *actual_details = NULL;
    TEST_ASSERT_FALSE(replay(SEQUENCE_DRAWS, &actual_rule, &actual_details));
    TEST_ASSERT_EQUAL_STRING(rule, actual_rule);
    TEST_ASSERT_EQUAL_STRING(details, actual_details);
}

static void test_half_erased_first_word_with_a_formatted_bitmap_fails_the_probe(void)
{
    fill(1U, 1U, 0U);
    expect_outcome("recovery_not_writable",
                   "store could not write, read back and remove the probe key");
}

static void test_sequence_is_one_draw_short_of_the_case(void)
{
    const char *rule = NULL;
    const char *details = NULL;
    fill(1U, 1U, 0U);
    TEST_ASSERT_TRUE(replay(SEQUENCE_DRAWS - 1U, &rule, &details));
}

static void test_half_erased_first_word_with_an_erased_bitmap_does_not_mount(void)
{
    fill(1U, 0U, 0U);
    expect_outcome("recovery_mount_failed", "library did not mount after interruption");
}

static void test_erased_first_word_is_recovered_as_an_interrupted_erase(void)
{
    fill(0U, 1U, 0U);
    expect_outcome(NULL, "recovered state matches a complete update state");
    fill(0U, 0U, 0U);
    expect_outcome(NULL, "recovered state matches a complete update state");
}

static void test_programs_into_the_weak_block_that_take_pass(void)
{
    fill(1U, 1U, 1U);
    expect_outcome(NULL, "recovered state matches a complete update state");
}

static void test_programs_into_the_weak_block_that_leave_bits_unstable_fail_the_probe(void)
{
    fill(1U, 1U, 2U);
    expect_outcome("recovery_not_writable",
                   "store could not write, read back and remove the probe key");
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_half_erased_first_word_with_a_formatted_bitmap_fails_the_probe);
    RUN_TEST(test_sequence_is_one_draw_short_of_the_case);
    RUN_TEST(test_half_erased_first_word_with_an_erased_bitmap_does_not_mount);
    RUN_TEST(test_erased_first_word_is_recovered_as_an_interrupted_erase);
    RUN_TEST(test_programs_into_the_weak_block_that_take_pass);
    RUN_TEST(test_programs_into_the_weak_block_that_leave_bits_unstable_fail_the_probe);
    return UNITY_END();
}
