#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <levelx_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

/* Replays of the LevelX update of the workload key (seed 0x20261018, logical sector 0x00261018) on
 * 16 sectors of 4096 bytes with 4-byte program units, whose power cut interrupts one of the last
 * programs of the update.
 *
 * LevelX keeps one mapping word per physical sector at 0x10 + 4 * sector of block 0. Bit 31 is
 * valid, bit 30 is clear when the entry is superseded, bit 29 is set while the mapping is not yet
 * valid, and bits 0 to 28 are the logical sector (lx_api.h:230-233). The update's last four
 * programs, operations 76 to 79 of the plain update and 1172 to 1175 after the preload, change two
 * of these words:
 * - cut 76 (1172): word 0x10 of the old entry, bit 30 goes from 1 to 0 (0xC0261018 to 0x80261018);
 * - cut 77 (1173): word 0x14 of the new entry is written as 0xE0261018;
 * - cut 78 (1174): word 0x14, bit 29 goes from 1 to 0 (0xE0261018 to 0xC0261018);
 * - cut 79 (1175): word 0x10, bit 31 goes from 1 to 0 (0x80261018 to 0x00261018).
 * Cuts 76, 78 and 79 each interrupt a program with one eligible bit.
 *
 * An eager torn program draws the number of completed units (0, since the word is one unit), the
 * state of that bit (0 stays, 1 programmed, 2 unstable), and then the value, 0 or 1, of every later
 * read of the unstable bit (docs/fault-model.md, "Torn program" and "Unstable read"). A deferred
 * run with chosen completed units draws the units, then the state at the first access, then the
 * values of the later reads.
 *
 * The open of the store sweeps the mapping words of every block (lx_nor_flash_open_extended.c:552).
 * A word with bit 31 set and bit 30 clear is an entry about to become obsolete; the open searches
 * for a successor with bits 31 and 30 set (open_extended.c:578-593) and clears bit 31 of the old
 * entry when it finds one (open_extended.c:603). A word with bit 29 set is an interrupted mapping
 * write, which the open overwrites with zeros (open_extended.c:682-695). The search for a logical
 * sector returns the first entry in block order with bit 31 set and bit 29 clear
 * (lx_nor_flash_logical_sector_find.c:420-436), and the search with the successor check accepts an
 * entry whose bit 30 is set (find.c:474). Each decision reads the word again, so an unstable bit
 * can decide differently at each of them. */

#define PLAIN_CUT_OLD_ENTRY_SUPERSEDED   76U
#define PLAIN_CUT_NEW_ENTRY_VALID        78U
#define PLAIN_CUT_OLD_ENTRY_OBSOLETE     79U
#define PRELOAD_CUT_OLD_ENTRY_SUPERSEDED 1172U
#define PRELOAD_CUT_NEW_ENTRY_VALID      1174U
#define PRELOAD_CUT_OLD_ENTRY_OBSOLETE   1175U
#define COLLECTION_CUT_BITMAP_WORD       1164U

#define NO_VIOLATION_DETAILS "recovered state matches a complete update state"
#define PARTIAL_DETAILS      "recovered state is neither complete update state"
#define DIVERGED_DETAILS     "second cold mount differs from the first"
#define MOUNT_LOST_DETAILS   "second cold mount failed after the first one succeeded"

#define LEVELX_FLASH_GEOMETRY                                                                      \
    {.sector_size_bytes = 4096U,                                                                   \
     .sector_count = 16U,                                                                          \
     .read_unit_bytes = 1U,                                                                        \
     .program_unit_bytes = 4U}

static const struct scan_config plain_config = {.flash_geometry = LEVELX_FLASH_GEOMETRY,
                                                .workload_seed = UINT64_C(0x20261018)};
static const struct scan_config preload_config = {.flash_geometry = LEVELX_FLASH_GEOMETRY,
                                                  .workload_seed = UINT64_C(0x20261018),
                                                  .preload_before_update = true};
static const struct scan_config settling_config = {.flash_geometry = LEVELX_FLASH_GEOMETRY,
                                                   .workload_seed = UINT64_C(0x20261018),
                                                   .choose_completed_units = true,
                                                   .program_settles_unstable_bits = true};
static const struct scan_config collection_config = {.flash_geometry = LEVELX_FLASH_GEOMETRY,
                                                     .workload_seed = UINT64_C(0x20261018),
                                                     .preload_before_update = true,
                                                     .preload_collection = true,
                                                     .choose_completed_units = true};
static const struct scan_config settling_collection_config = {
    .flash_geometry = LEVELX_FLASH_GEOMETRY,
    .workload_seed = UINT64_C(0x20261018),
    .preload_before_update = true,
    .preload_collection = true,
    .choose_completed_units = true,
    .program_settles_unstable_bits = true};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Replays one eager torn program and asserts its outcome; the cut happens and the choices suffice.
 */
static void expect_eager(const struct scan_config *config, uint64_t cut_operation_index,
                         const uint32_t *choices, size_t choice_count, const char *rule,
                         const char *details)
{
    struct scan_replay_result result = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case(levelx_scan_target(), config, SCAN_FAULT_TORN_PROGRAM,
                                           cut_operation_index, choices, choice_count, &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_EQUAL_STRING(rule, result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(details, result.details);
}

/* Replays one deferred case and asserts its outcome and that it completed no unit. */
static void expect_deferred(const struct scan_config *config, uint64_t cut_operation_index,
                            uint32_t max_value_changes, const uint32_t *choices,
                            size_t choice_count, const char *rule, const char *details)
{
    struct choice_driver *driver = NULL;
    struct scan_deferred_result result = {0};
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(choices, choice_count, &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(levelx_scan_target(), config, cut_operation_index,
                                                 max_value_changes, driver, NULL, &result));
    choice_driver_destroy(driver);
    TEST_ASSERT_EQUAL_STRING(rule, result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(details, result.details);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_EQUAL_UINT64(0U, result.completed_unit_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.operations_after_checkpoint);
}

/* Bit 30 of the old entry is unstable. The open reads word 0x10 as 0 (operation 95), so the entry
 * is about to become obsolete; the search for its successor reads the same word again (operation
 * 97), gets 1, and accepts the entry itself. The open clears bit 31 of the old entry (operation
 * 98), and the new entry, which the cut left unwritten, is a free word that the open overwrites
 * (operation 100). The key is then absent. With every read 0 the entry is superseded, the search
 * finds no successor, and the old value stays. */
static void test_old_entry_read_as_superseded_then_current_loses_the_key(void)
{
    static const uint32_t loses_key[] = {0U, 2U, 0U, 1U};
    static const uint32_t keeps_old_value[] = {0U, 2U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    expect_eager(&plain_config, PLAIN_CUT_OLD_ENTRY_SUPERSEDED, loses_key, 4U, "cut_partial_value",
                 PARTIAL_DETAILS);
    expect_eager(&plain_config, PLAIN_CUT_OLD_ENTRY_SUPERSEDED, keeps_old_value, 10U, NULL,
                 NO_VIOLATION_DETAILS);
}

/* Bit 29 of the new entry is unstable. The search for the successor reads word 0x14 as 0 (operation
 * 100), so the open clears bit 31 of the old entry (operation 101). The sweep reaches word 0x14
 * next and reads it again (operation 102); with 1 it is an interrupted mapping write, and the open
 * overwrites it with zeros (operation 103). Both entries are gone and the key is absent.
 * When the sweep reads 0, the first mount keeps the new value, and a second mount whose sweep
 * reads 1 (operation 267) overwrites the new entry (operation 268): the first mount returns the
 * new value, the second mount none. With every read 0 the new value stays. */
static void test_new_entry_read_as_valid_then_not_valid_loses_the_key(void)
{
    static const uint32_t loses_key[] = {0U, 2U, 0U, 1U};
    static const uint32_t loses_key_at_second_mount[] = {0U, 2U, 0U, 0U, 0U, 1U};
    static const uint32_t keeps_new_value[] = {0U, 2U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    expect_eager(&plain_config, PLAIN_CUT_NEW_ENTRY_VALID, loses_key, 4U, "cut_partial_value",
                 PARTIAL_DETAILS);
    expect_eager(&plain_config, PLAIN_CUT_NEW_ENTRY_VALID, loses_key_at_second_mount, 6U,
                 "mount_divergence", DIVERGED_DETAILS);
    expect_eager(&plain_config, PLAIN_CUT_NEW_ENTRY_VALID, keeps_new_value, 9U, NULL,
                 NO_VIOLATION_DETAILS);
}

/* Bit 31 of the old entry is unstable. The first mount reads word 0x10 as 0 in its sweep (operation
 * 98) and in its search for the key (operation 241), skips the old entry and returns the new value.
 * The second mount reads 0 in its sweep (operation 263) and 1 in its search for the key (operation
 * 406); the search takes the old entry, which comes first in block order, and returns the old
 * value. No program follows the cut, so no later program has to settle the bit. With every read 0
 * both mounts return the new value. */
static void test_old_entry_read_as_obsolete_then_valid_returns_the_old_value(void)
{
    static const uint32_t returns_old_value[] = {0U, 2U, 0U, 0U, 0U, 1U};
    static const uint32_t returns_new_value[] = {0U, 2U, 0U, 0U, 0U, 0U, 0U, 0U};
    expect_eager(&plain_config, PLAIN_CUT_OLD_ENTRY_OBSOLETE, returns_old_value, 6U,
                 "mount_divergence", DIVERGED_DETAILS);
    expect_eager(&plain_config, PLAIN_CUT_OLD_ENTRY_OBSOLETE, returns_new_value, 8U, NULL,
                 NO_VIOLATION_DETAILS);
}

/* The same three interruptions after the 104 filler puts of the preload, with the unstable bit read
 * as in the plain update: the same words, and the same outcomes. */
static void test_the_three_interruptions_repeat_after_the_preload(void)
{
    static const uint32_t superseded_loses_key[] = {0U, 2U, 0U, 1U, 0U};
    static const uint32_t superseded_keeps_old_value[] = {0U, 2U, 0U, 0U, 0U, 0U,
                                                          0U, 0U, 0U, 0U, 0U, 0U};
    static const uint32_t valid_loses_key[] = {0U, 2U, 0U, 0U, 1U};
    static const uint32_t valid_keeps_new_value[] = {0U, 2U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    static const uint32_t obsolete_returns_old_value[] = {0U, 2U, 0U, 1U, 0U, 0U};
    static const uint32_t obsolete_returns_new_value[] = {0U, 2U, 0U, 0U, 0U};
    expect_eager(&preload_config, PRELOAD_CUT_OLD_ENTRY_SUPERSEDED, superseded_loses_key, 5U,
                 "cut_partial_value", PARTIAL_DETAILS);
    expect_eager(&preload_config, PRELOAD_CUT_OLD_ENTRY_SUPERSEDED, superseded_keeps_old_value, 12U,
                 NULL, NO_VIOLATION_DETAILS);
    expect_eager(&preload_config, PRELOAD_CUT_NEW_ENTRY_VALID, valid_loses_key, 5U,
                 "cut_partial_value", PARTIAL_DETAILS);
    expect_eager(&preload_config, PRELOAD_CUT_NEW_ENTRY_VALID, valid_keeps_new_value, 11U, NULL,
                 NO_VIOLATION_DETAILS);
    expect_eager(&preload_config, PRELOAD_CUT_OLD_ENTRY_OBSOLETE, obsolete_returns_old_value, 6U,
                 "mount_divergence", DIVERGED_DETAILS);
    expect_eager(&preload_config, PRELOAD_CUT_OLD_ENTRY_OBSOLETE, obsolete_returns_new_value, 5U,
                 NULL, NO_VIOLATION_DETAILS);
}

/* The three interruptions in the lazy exploration with a program that settles the unstable bits it
 * reaches, at the bound of one value change: each still ends in a second mount that differs from
 * the first, plain and after the preload with the collection plan. */
static void test_the_three_interruptions_persist_when_programs_settle_unstable_bits(void)
{
    static const uint32_t superseded[] = {0U, 2U, 0U, 0U, 0U, 0U, 1U};
    static const uint32_t valid[] = {0U, 2U, 0U, 0U, 0U, 0U, 1U};
    static const uint32_t obsolete[] = {0U, 2U, 0U, 0U, 0U, 1U};
    static const uint32_t collection_superseded[] = {0U, 2U, 0U, 0U, 0U, 0U, 0U, 1U};
    static const uint32_t collection_valid[] = {0U, 2U, 0U, 0U, 0U, 0U, 0U, 1U};
    static const uint32_t collection_obsolete[] = {0U, 2U, 0U, 1U};
    expect_deferred(&settling_config, PLAIN_CUT_OLD_ENTRY_SUPERSEDED, 1U, superseded, 7U,
                    "mount_divergence", DIVERGED_DETAILS);
    expect_deferred(&settling_config, PLAIN_CUT_NEW_ENTRY_VALID, 1U, valid, 7U, "mount_divergence",
                    DIVERGED_DETAILS);
    expect_deferred(&settling_config, PLAIN_CUT_OLD_ENTRY_OBSOLETE, 1U, obsolete, 6U,
                    "mount_divergence", DIVERGED_DETAILS);
    expect_deferred(&settling_collection_config, PRELOAD_CUT_OLD_ENTRY_SUPERSEDED, 1U,
                    collection_superseded, 8U, "mount_divergence", DIVERGED_DETAILS);
    expect_deferred(&settling_collection_config, PRELOAD_CUT_NEW_ENTRY_VALID, 1U, collection_valid,
                    8U, "mount_divergence", DIVERGED_DETAILS);
    expect_deferred(&settling_collection_config, PRELOAD_CUT_OLD_ENTRY_OBSOLETE, 1U,
                    collection_obsolete, 4U, "mount_divergence", DIVERGED_DETAILS);
}

/* The program at cut 1164 of the collection plan writes the free-sector mask word of the block that
 * the update's reclaim has just erased (0x100c; the 25 bits 7 to 31 go from 1 to 0). The bytes 0 to
 * 2 of the word stay as they were (draws 0), byte 3 is unstable (draw 2), and its first read gives
 * 1. The open's check of the erased block reads 0xff everywhere and passes, and its program of the
 * mask word does not settle byte 3 under the default rule: the second mount reads that byte as 1
 * again, a read that rests on the model's non-settling program, and fails after the first mount
 * succeeded. With programs that settle the bits they reach, the same sequence reports no
 * violation. */
static void test_unsettled_mask_word_fails_only_the_second_mount(void)
{
    static const uint32_t choices[] = {0U, 0U, 0U, 0U, 2U, 1U};
    expect_deferred(&collection_config, COLLECTION_CUT_BITMAP_WORD, 0U, choices, 6U,
                    "mount_divergence", MOUNT_LOST_DETAILS);
    expect_deferred(&settling_collection_config, COLLECTION_CUT_BITMAP_WORD, 0U, choices, 6U, NULL,
                    NO_VIOLATION_DETAILS);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_old_entry_read_as_superseded_then_current_loses_the_key);
    RUN_TEST(test_new_entry_read_as_valid_then_not_valid_loses_the_key);
    RUN_TEST(test_old_entry_read_as_obsolete_then_valid_returns_the_old_value);
    RUN_TEST(test_the_three_interruptions_repeat_after_the_preload);
    RUN_TEST(test_the_three_interruptions_persist_when_programs_settle_unstable_bits);
    RUN_TEST(test_unsettled_mask_word_fails_only_the_second_mount);
    return UNITY_END();
}
