#include <stddef.h>
#include <stdint.h>

#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <zms_kv/scan_target.h>

/* Replays of the shortest choice sequences of the ZMS scan cases for seed 0x20261018, as
 * shrink_choices shortens the recorded ones, and of their neighbours that pass.
 *
 * The workload key is 0x20261018 and each value is 16 bytes: "WLV1" (0x57 0x4C 0x56 0x31), the key
 * id, the generation and the inverted check, so byte 0 of every value is 0x57, with zero bits 3, 5
 * and 7. A torn program draws the number of units that complete, then one choice for each zero bit
 * of the interrupted byte, least significant bit first: 0 leaves the bit erased, 1 programs it and
 * 2 leaves it unstable. Each later read of an unstable bit draws 0 or 1 (docs/fault-model.md, "Torn
 * program" and "Unstable read").
 *
 * Operations 442 and 443 of the plain update program its data at offset 16 and its ATE at 4016, and
 * operation 964 of the preloaded update programs its data at offset 4096 of sector 1, as
 * tests/adapters/zms/test_zms_scan.c derives them from zms.c. ZMS sets the data write address from
 * the last valid ATE (zms_recover_last_ate, zms.c:651-653) and never checks the data area
 * (zms.c:1331-1372), so a put after the recovery programs over the update's data. */

static const struct scan_config plain_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

static const struct scan_config retry_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .retry_interrupted_update = true,
};

static const struct scan_config preload_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .preload_before_update = true,
};

static const struct scan_config retry_preload_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .retry_interrupted_update = true,
    .preload_before_update = true,
};

static const struct scan_config preload_collection_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .preload_before_update = true,
    .preload_collection = true,
};

static const struct scan_config preload_resident_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .preload_before_update = true,
    .resident_keys = true,
};

#define NOT_WRITABLE_DETAILS "store could not write, read back and remove the probe key"
#define RECOVERED_DETAILS    "recovered state matches a complete update state"
#define RETRIED_DETAILS      "retried update committed; state matches the new state"

void setUp(void)
{
}

void tearDown(void)
{
}

/* Replays one case and returns its result; the cut happens and the choices do not run out. */
static struct scan_replay_result replay(const struct scan_config *config,
                                        enum scan_fault_model fault_model,
                                        uint64_t cut_operation_index, const uint32_t *choices,
                                        size_t choice_count)
{
    struct scan_replay_result result = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case(zms_scan_target(), config, fault_model,
                                           cut_operation_index, choices, choice_count, &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    return result;
}

/* Replays one case and asserts that it violates `rule` with `details`. */
static void expect_violation(const struct scan_config *config, enum scan_fault_model fault_model,
                             uint64_t cut_operation_index, const uint32_t *choices,
                             size_t choice_count, const char *rule, const char *details)
{
    const struct scan_replay_result result =
        replay(config, fault_model, cut_operation_index, choices, choice_count);
    TEST_ASSERT_EQUAL_STRING(rule, result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(details, result.details);
}

/* Replays one case and asserts that it violates no rule and ends with `details`. */
static void expect_pass(const struct scan_config *config, enum scan_fault_model fault_model,
                        uint64_t cut_operation_index, const uint32_t *choices, size_t choice_count,
                        const char *details)
{
    const struct scan_replay_result result =
        replay(config, fault_model, cut_operation_index, choices, choice_count);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(details, result.details);
}

/* The clean cut before the update's ATE (operation 443, choice 0) leaves the update's data at
 * offset 16 with no ATE; the write probe programs its data there and reads back other bytes. */
static void test_clean_cut_before_the_update_ate_fails_the_write_probe(void)
{
    static const uint32_t choices[] = {0U};
    expect_violation(&plain_config, SCAN_FAULT_CLEAN_CUT, 443U, choices, 1U,
                     "recovery_not_writable", NOT_WRITABLE_DETAILS);
}

/* The clean cut before the update's data (operation 442, choice 0) leaves offset 16 erased, and the
 * clean cut after its ATE (operation 443, choice 1) leaves an ATE that names the data, so the probe
 * programs erased bytes in both. */
static void test_clean_cuts_on_either_side_of_the_unnamed_data_pass(void)
{
    static const uint32_t before[] = {0U};
    static const uint32_t after[] = {1U};
    expect_pass(&plain_config, SCAN_FAULT_CLEAN_CUT, 442U, before, 1U, RECOVERED_DETAILS);
    expect_pass(&plain_config, SCAN_FAULT_CLEAN_CUT, 443U, after, 1U, RECOVERED_DETAILS);
}

/* The torn data program at 442 completes no byte (choice 0); of the zero bits 3, 5 and 7 of byte 0,
 * bits 3 and 5 stay erased and bit 7 is unstable (choices 0, 0, 2). The retried put programs the
 * same data at offset 16 again, which does not settle bit 7, and the check of the retried update
 * reads it as 1 (choice 1): byte 0 reads 0xD7, not 0x57. */
static void test_unstable_bit_of_a_torn_data_program_loses_the_retried_update(void)
{
    static const uint32_t choices[] = {0U, 0U, 0U, 2U, 1U};
    expect_violation(&retry_config, SCAN_FAULT_TORN_PROGRAM, 442U, choices, 5U,
                     "confirmed_write_missing", "retried update does not hold the new value");
}

/* With bit 7 of byte 0 left erased (choice 0) or programmed (choice 1) instead of unstable, the
 * torn program leaves no unstable bit, the retried put programs byte 0 to 0x57, and no read draws a
 * choice. */
static void test_torn_data_program_without_an_unstable_bit_keeps_the_retried_update(void)
{
    static const uint32_t erased_bit[] = {0U, 0U, 0U, 0U};
    static const uint32_t programmed_bit[] = {0U, 0U, 0U, 1U};
    expect_pass(&retry_config, SCAN_FAULT_TORN_PROGRAM, 442U, erased_bit, 4U, RETRIED_DETAILS);
    expect_pass(&retry_config, SCAN_FAULT_TORN_PROGRAM, 442U, programmed_bit, 4U, RETRIED_DETAILS);
}

/* The torn data program at 964 completes no byte (choice 0); of the zero bits 3, 5 and 7 of byte 0,
 * bits 3 and 5 stay erased and bit 7 is unstable (choices 0, 0, 2). The retried put programs its
 * data at offset 4096 again, which does not settle bit 7. The check of the retried update reads it
 * as 0 (0x57, the value), the copy of the first mount as 1 (0xD7) and the second cold mount as 0
 * (0x57), so the two mounts differ. */
static void test_unstable_data_bit_read_differently_by_two_mounts_diverges(void)
{
    static const uint32_t choices[] = {0U, 0U, 0U, 2U, 0U, 1U, 0U};
    expect_violation(&retry_preload_config, SCAN_FAULT_TORN_PROGRAM, 964U, choices, 7U,
                     "mount_divergence", "second cold mount differs from the first");
}

/* The same unstable bit read as 0 by all three reads gives byte 0 its value, 0x57, every time. */
static void test_unstable_data_bit_read_as_programmed_by_every_read_passes(void)
{
    static const uint32_t choices[] = {0U, 0U, 0U, 2U, 0U, 0U, 0U};
    expect_pass(&retry_preload_config, SCAN_FAULT_TORN_PROGRAM, 964U, choices, 7U, RETRIED_DETAILS);
}

/* The clean cut after the close ATE of sector 0 (operation 693, choice 1) leaves sector 0 closed
 * and sector 1 without a valid empty ATE. The mount takes sector 1 as the open sector and its cycle
 * from that empty ATE (zms.c:1235-1249), a lookup checks each ATE against cycle 0 (zms.c:469-481,
 * 901-907, 974), and the write probe is not found. */
static void test_clean_cut_after_the_close_ate_fails_the_write_probe(void)
{
    static const uint32_t choices[] = {1U};
    expect_violation(&preload_config, SCAN_FAULT_CLEAN_CUT, 693U, choices, 1U,
                     "recovery_not_writable", NOT_WRITABLE_DETAILS);
}

/* The clean cut before the close ATE (operation 693, choice 0) leaves sector 0 open, and the clean
 * cut after the empty ATE of sector 1 (operation 827, choice 1) leaves sector 1 with a valid empty
 * ATE, so the probe is found in both. */
static void test_clean_cuts_outside_the_sector_change_pass(void)
{
    static const uint32_t before[] = {0U};
    static const uint32_t after[] = {1U};
    expect_pass(&preload_config, SCAN_FAULT_CLEAN_CUT, 693U, before, 1U, RECOVERED_DETAILS);
    expect_pass(&preload_config, SCAN_FAULT_CLEAN_CUT, 827U, after, 1U, RECOVERED_DETAILS);
}

/* The range of a replay is read at the cut, before recovery mounts (replay.h). At the clean cut
 * 6300 with choice 1 the close ATE of sector 14 is complete, and sector 15 is erased: it was erased
 * at operation 5915, and no program reaches its first 16 bytes before the cut. The read therefore
 * gives erased bytes. A read after the recovery would give the AND of the probe value and the
 * record that the reopen copies to that address, as the probe's read-back shows. The violation of
 * the cut is unchanged. */
static void test_range_bytes_are_read_before_recovery_writes_them(void)
{
    static const uint32_t choices[] = {1U};
    static const uint8_t erased[16] = {0xffU, 0xffU, 0xffU, 0xffU, 0xffU, 0xffU, 0xffU, 0xffU,
                                       0xffU, 0xffU, 0xffU, 0xffU, 0xffU, 0xffU, 0xffU, 0xffU};
    uint8_t stored[16] = {0U};
    struct scan_replay_byte_range range = {.address_bytes = UINT64_C(61440),
                                           .length_bytes = 16U,
                                           .bytes_out = stored,
                                           .captured = false};
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case_with_range(zms_scan_target(), &preload_collection_config,
                                                      SCAN_FAULT_CLEAN_CUT, 6300U, choices, 1U,
                                                      &range, &result));
    TEST_ASSERT_TRUE(range.captured);
    TEST_ASSERT_EQUAL_MEMORY(erased, stored, sizeof(erased));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_EQUAL_STRING("recovery_not_writable", result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(NOT_WRITABLE_DETAILS, result.details);
}

/* The clean cut after the data program of operation 11065 (choice 1) leaves 16 programmed bytes at
 * 61472 with no ATE for them. Recovery sets the write address to 61472, the end of the newest ATE's
 * data (zms.c:641, 651-653), and the write probe programs over the unrecorded bytes (zms.c:195-232,
 * 265-276). The range read before recovery shows the programmed bytes, and the probe reads back a
 * value that is not its own. */
static void test_unrecorded_data_program_fails_the_next_write(void)
{
    static const uint32_t choices[] = {1U};
    static const uint8_t programmed[16] = {0x57U, 0x4cU, 0x56U, 0x31U, 0x18U, 0x10U, 0x26U, 0x20U,
                                           0x02U, 0x00U, 0x00U, 0x00U, 0xe5U, 0xefU, 0xd9U, 0xdfU};
    uint8_t stored[16] = {0U};
    struct scan_replay_byte_range range = {.address_bytes = UINT64_C(61472),
                                           .length_bytes = 16U,
                                           .bytes_out = stored,
                                           .captured = false};
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case_with_range(zms_scan_target(), &preload_resident_config,
                                                      SCAN_FAULT_CLEAN_CUT, 11065U, choices, 1U,
                                                      &range, &result));
    TEST_ASSERT_TRUE(range.captured);
    TEST_ASSERT_EQUAL_MEMORY(programmed, stored, sizeof(programmed));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_EQUAL_STRING("recovery_not_writable", result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(NOT_WRITABLE_DETAILS, result.details);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_clean_cut_before_the_update_ate_fails_the_write_probe);
    RUN_TEST(test_clean_cuts_on_either_side_of_the_unnamed_data_pass);
    RUN_TEST(test_unstable_bit_of_a_torn_data_program_loses_the_retried_update);
    RUN_TEST(test_torn_data_program_without_an_unstable_bit_keeps_the_retried_update);
    RUN_TEST(test_unstable_data_bit_read_differently_by_two_mounts_diverges);
    RUN_TEST(test_unstable_data_bit_read_as_programmed_by_every_read_passes);
    RUN_TEST(test_clean_cut_after_the_close_ate_fails_the_write_probe);
    RUN_TEST(test_clean_cuts_outside_the_sector_change_pass);
    RUN_TEST(test_range_bytes_are_read_before_recovery_writes_them);
    RUN_TEST(test_unrecorded_data_program_fails_the_next_write);
    return UNITY_END();
}
