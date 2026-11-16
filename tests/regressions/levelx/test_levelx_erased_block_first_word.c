#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <explore/explore.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <levelx_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

/* The interrupted erase of block 1 of the LevelX store on 16 sectors of 4096 bytes with one-byte
 * program units, after the preload of seed 0x20261018 (104 filler puts, the erase plan), with a
 * settling program, one mixed byte and one erase deviation.
 *
 * The update's only erase is operation 1163, the reclaim of block 1 at byte 0x1000, a block whose 7
 * sectors are all obsolete. The reclaim first programs the block's first word to 0, the
 * erase-started marker (lx_nor_flash_block_reclaim.c:120-125), so the four bytes of that word are
 * 0x00 when the erase (:139) is interrupted. Each of them becomes deferred, and so does every other
 * byte of the block that is not 0xFF. The torn erase draws its base, 0 erased or 1 unchanged, and
 * the first access of each deferred byte draws its outcome: 0 the base, 1 the other result, 2
 * unstable (docs/fault-model.md, row Interrupted erase). With one deviation allowed, the first byte
 * that does not take its base takes the deviation and every later byte takes the base with no draw.
 *
 * The open of the store reads the first word of every block (lx_nor_flash_open_extended.c:220),
 * which is operation 1165 for block 1 and takes draws 1 to 4, one for each byte of the word in
 * address order. The open calls a block erased or erase-started only when its first word is 0 or
 * has bit 31 set (open_extended.c:372), and takes any other word for an erase count. With the base
 * erased, a deviation of byte 3 leaves the word 0x00FFFFFF. The open then reads the block's
 * free-sector bitmap word at 0x100C, 0xFFFFFFFF after its erase, so it counts 32 free sectors in a
 * block of 7 (open_extended.c:511-531), and used_sectors, an unsigned 32-bit count, wraps
 * (open_extended.c:540). Every all-ones mapping word then looks like an allocated entry that was
 * never written: the first, at 0x1010, is overwritten with zeros (operation 1192,
 * open_extended.c:654-670) and the second, at 0x1014, makes the open fail with LX_ERROR
 * (operation 1193, open_extended.c:643-651). A deviation of any other byte of the first word
 * leaves bit 31 set, so the block counts as erased and is erased again. */

#define ERASE_CUT_OPERATION          1163U
#define BLOCK_ONE_ADDRESS            0x1000U
#define FIRST_WORD_BYTES             4U
#define FIRST_WORD_READ_OPERATION    1165U
#define SECOND_MAPPING_ENTRY_ADDRESS 0x1014U
#define FIRST_MAPPING_ENTRY_ADDRESS  0x1010U
#define LAST_OPERATION_INDEX         1193U
#define MAPPING_ENTRY_BYTES          4U
#define RUN_LIMIT                    100000U
#define MIXED_BYTE_BOUND             1U
#define NO_VALUE_CHANGE              0U
#define ERASED_BYTE                  0xFFU
#define MARKER_BYTE                  0x00U
#define MAX_CHOICES                  6U
#define MAX_RECORDED_RUNS            4U

#define MOUNT_FAILED_RULE    "recovery_mount_failed"
#define MOUNT_FAILED_DETAILS "library did not mount after interruption"
#define NO_VIOLATION_DETAILS "recovered state matches a complete update state"

void setUp(void)
{
}

void tearDown(void)
{
}

static struct scan_config make_config(uint32_t erase_deviations)
{
    return (struct scan_config){.flash_geometry = {.sector_size_bytes = 4096U,
                                                   .sector_count = 16U,
                                                   .read_unit_bytes = 1U,
                                                   .program_unit_bytes = 1U},
                                .workload_seed = UINT64_C(0x20261018),
                                .preload_before_update = true,
                                .program_settles_unstable_bits = true,
                                .max_mixed_bytes = MIXED_BYTE_BOUND,
                                .max_erase_deviations = erase_deviations};
}

static struct scan_preload_plan plan_of(const struct scan_config *config)
{
    struct scan_preload_plan plan = {false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(levelx_scan_target(), config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    return plan;
}

/* The violating runs of a walk, in the order of their numbers. */
struct violating_run {
    uint64_t number;
    size_t choice_count;
    uint32_t choices[MAX_CHOICES];
};

struct run_recorder {
    const char *pending_rule;
    size_t violating_count;
    struct violating_run runs[MAX_RECORDED_RUNS];
};

static enum scan_status recorder_begin_run(void *context, uint64_t run_number)
{
    struct run_recorder *recorder = context;
    (void)run_number;
    recorder->pending_rule = NULL;
    return SCAN_STATUS_OK;
}

static void recorder_run_outcome(void *context, uint64_t run_number, bool pruned,
                                 const char *violation_rule)
{
    struct run_recorder *recorder = context;
    (void)run_number;
    (void)pruned;
    recorder->pending_rule = violation_rule;
}

static enum scan_status recorder_end_run(void *context, uint64_t run_number,
                                         const uint32_t *choices, size_t choice_count)
{
    struct run_recorder *recorder = context;
    if (recorder->pending_rule != NULL) {
        if (recorder->violating_count < MAX_RECORDED_RUNS && choice_count <= MAX_CHOICES) {
            struct violating_run *run = &recorder->runs[recorder->violating_count];
            run->number = run_number;
            run->choice_count = choice_count;
            for (size_t index = 0U; index < choice_count; ++index) {
                run->choices[index] = choices[index];
            }
        }
        ++recorder->violating_count;
    }
    return SCAN_STATUS_OK;
}

static void recorder_operation(void *context, const struct fsim_device *device,
                               uint64_t operation_index, enum fsim_trace_operation operation,
                               uint64_t address_bytes, uint64_t length_bytes, uint32_t instance)
{
    (void)context;
    (void)device;
    (void)operation_index;
    (void)operation;
    (void)address_bytes;
    (void)length_bytes;
    (void)instance;
}

/* Walks the erase cut as run_exploration walks it, with `erase_deviations` and no value change. */
static struct explore_case_result walk_the_erase(uint32_t erase_deviations,
                                                 struct run_recorder *recorder)
{
    const struct scan_config config = make_config(erase_deviations);
    const struct scan_preload_plan plan = plan_of(&config);
    const struct explore_limits limits = {NO_VALUE_CHANGE,  RUN_LIMIT,        true, true,
                                          MIXED_BYTE_BOUND, erase_deviations, false};
    const struct explore_run_watch watch = {.begin_run = recorder_begin_run,
                                            .operation = recorder_operation,
                                            .end_run = recorder_end_run,
                                            .run_outcome = recorder_run_outcome,
                                            .context = recorder};
    struct explore_case_result result = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_erase_case_watched(levelx_scan_target(), &config,
                                                                     &plan, ERASE_CUT_OPERATION,
                                                                     &limits, &watch, &result));
    return result;
}

/* The state of the first word of block 1 after the open's read of it, and the end of the run. */
struct replay_probe {
    struct fsim_byte_state first_word[FIRST_WORD_BYTES];
    bool first_word_captured;
    uint64_t last_operation_index;
    enum fsim_trace_operation last_operation;
    uint64_t last_address_bytes;
    uint64_t last_length_bytes;
    uint32_t program_count_after_cut;
    uint64_t first_program_address_bytes;
};

static void capture_first_word(struct replay_probe *probe, const struct fsim_device *device)
{
    probe->first_word_captured = true;
    for (size_t offset = 0U; offset < FIRST_WORD_BYTES; ++offset) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                              fsim_device_get_byte_state(device, BLOCK_ONE_ADDRESS + offset,
                                                         &probe->first_word[offset]));
    }
}

static void probe_operation(void *context, const struct fsim_device *device,
                            uint64_t operation_index, enum fsim_trace_operation operation,
                            uint64_t address_bytes, uint64_t length_bytes, uint32_t instance)
{
    struct replay_probe *probe = context;
    (void)instance;
    if (operation_index == FIRST_WORD_READ_OPERATION) {
        capture_first_word(probe, device);
    }
    if (operation_index <= ERASE_CUT_OPERATION) {
        return;
    }
    probe->last_operation_index = operation_index;
    probe->last_operation = operation;
    probe->last_address_bytes = address_bytes;
    probe->last_length_bytes = length_bytes;
    if (operation == FSIM_TRACE_OPERATION_PROGRAM) {
        if (probe->program_count_after_cut == 0U) {
            probe->first_program_address_bytes = address_bytes;
        }
        ++probe->program_count_after_cut;
    }
}

/* Replays one sequence of choices through the erase cut and returns the outcome in `result`. */
static void replay_the_erase(const uint32_t *choices, size_t choice_count,
                             struct replay_probe *probe, struct scan_deferred_result *result)
{
    const struct scan_config config = make_config(1U);
    const struct scan_preload_plan plan = plan_of(&config);
    const struct scan_operation_watch watch = {.operation = probe_operation, .context = probe};
    struct choice_driver *driver = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(choices, choice_count, &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_erase_case_watched(levelx_scan_target(), &config, &plan,
                                                               ERASE_CUT_OPERATION, NO_VALUE_CHANGE,
                                                               driver, NULL, &watch, result));
    choice_driver_destroy(driver);
}

/* The counts of the walk, derived from its tree and the first-access rules. Two inputs are read
 * from the run and not derived: the state of block 1 at the cut and the programs that the open
 * makes after it.
 *
 * Runs: 686 = 2 + 3 * (184 + 44). The torn erase draws its base (0 erased, 1 unchanged), and each
 * deferred byte draws its outcome (0 base, 1 other result, 2 unstable) at its first access until
 * the one deviation is spent. An unstable byte draws its value, 0 or 1, at its first read, and with
 * no value change later reads repeat it. On a path whose outcome draws are all 0, the number of
 * draws is the number of deferred bytes that the open reads: E on the erased base, U on the
 * unchanged base. A deviation at one of those draws is outcome 1 (one leaf: no draw follows) or
 * outcome 2 with value 0 or 1 (two leaves), so each draw adds 3 runs and each base adds its
 * all-base run. E = 184 and U = 44 follow from the 184 deferred bytes at the cut (read): the
 * 11-word header holds 44 bytes that are not 0xFF (erase count word, two logical-sector words,
 * one bitmap word, 7 mapping words: lx_api.h:679-684, open_extended.c:130-147), and each of the 7
 * data sectors holds 20 (a 4-byte length and the 16-byte value: levelx_kv.h:30-33,
 * workload.h:9), 140 in all. On the erased base the first word reads 0xFFFFFFFF, so the open
 * verifies the block (open_extended.c:372, :395), which reads it in eight reads of 512 bytes
 * and passes (flash_driver.c:107-124): 4 draws for the first word and 180 for the rest, 184. On
 * the unchanged base the first word stays 0, the verify finds a byte that is not 0xFF in the
 * first read of 512 bytes, and the open erases the block again (open_extended.c:417-420), so the
 * draws end with that read: 4 + 40, 44.
 *
 * Order: runs are depth first with the last draw varying fastest. Run 1 is the erased all-base
 * path, and each of the draws 184 down to 5 takes 3 runs, 180 * 3 = 540, runs 2 to 541. Draw 4
 * is byte 3 of the first word: run 542 is its outcome 1 (choices 0, 0, 0, 0, 1, which end after
 * the fifth draw because the deviation is spent) and run 543 its outcome 2 with value 0.
 *
 * States: 684 runs reach the checkpoint, and the 2 violating runs fail the open before it.
 * A run stops there when its state key (flash, unstable and deferred masks, last read values,
 * deviation count) was reached before, so 496 = 684 - 188 stop. The 188 states are:
 *  - 1 + 1: the all-base path of each base.
 *  - 1: block 1 erased again by the open with the deviation spent. A byte that is not 0xFF
 *    fails the verify (outcome 1 keeps the stored byte, and an unstable byte that reads 0 reads
 *    the stored byte) or the first word is the marker 0, and a complete erase clears every
 *    marker, so the state does not depend on the byte. 492 runs reach it: 183 + 183 on the
 *    erased base (outcome 1, and outcome 2 with value 0, at every draw but draw 4) and
 *    41 + 44 + 41 on the unchanged base (outcome 1, outcome 2 with value 0, outcome 2 with
 *    value 1; outcomes 1 and value 1 at the draws 1 to 3 are the next item).
 *  - 6: unchanged base, byte 0, 1 or 2 of the first word erased (outcome 1) or unstable
 *    reading 1 (outcome 2). The word is not 0 and bit 31 is clear, so the open keeps the
 *    block (open_extended.c:235, :372): 3 bytes * 2 outcomes.
 *  - 179: erased base, one byte unstable reading 1. The verify passes, the block is not
 *    erased again, and the byte keeps its unstable marker, so the state differs with the byte.
 *    A later program settles the bits for which it requests 0 (docs/fault-model.md, row
 *    Settling program). The open programs the bitmap word 0x100C to 0x0000007F
 *    (open_extended.c:437) and the erase count word 0x1000 to 0x80000001, then 0x00000001
 *    (:452, :466), read from the run. So bytes 0x1001 to 0x1003 and 0x100D to 0x100F lose their
 *    markers and share one state, and the other 178 bytes (0x1000 and 0x100C keep a marker on
 *    their 1-bits) have one state each. */
static void test_walk_with_one_deviation_has_two_violating_runs_that_deviate_the_top_byte(void)
{
    static const uint32_t unchanged_top_byte[5] = {0U, 0U, 0U, 0U, 1U};
    static const uint32_t unstable_top_byte[6] = {0U, 0U, 0U, 0U, 2U, 0U};
    struct run_recorder recorder = {0};
    struct explore_case_result result = walk_the_erase(1U, &recorder);

    TEST_ASSERT_TRUE(result.complete);
    TEST_ASSERT_EQUAL_UINT64(686U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(496U, result.pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(188U, result.state_count);
    TEST_ASSERT_EQUAL_UINT64(2U, result.violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(542U, result.first_violation_run);
    TEST_ASSERT_EQUAL_STRING(MOUNT_FAILED_RULE, result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(MOUNT_FAILED_DETAILS, result.details);
    TEST_ASSERT_EQUAL_UINT(5U, result.violation_choice_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(unchanged_top_byte, result.violation_choices, 5U);

    TEST_ASSERT_EQUAL_UINT(2U, recorder.violating_count);
    TEST_ASSERT_EQUAL_UINT64(542U, recorder.runs[0].number);
    TEST_ASSERT_EQUAL_UINT(5U, recorder.runs[0].choice_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(unchanged_top_byte, recorder.runs[0].choices, 5U);
    TEST_ASSERT_EQUAL_UINT64(543U, recorder.runs[1].number);
    TEST_ASSERT_EQUAL_UINT(6U, recorder.runs[1].choice_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(unstable_top_byte, recorder.runs[1].choices, 6U);
    explore_case_result_destroy(&result);
}

/* With no deviation allowed every byte takes its base without a draw, so the only draw is the base
 * of the torn erase, which has two values: two runs, erased and unchanged. Neither violates. Their
 * states differ, so there are 2 states and no pruned run: the unchanged base leaves the first word
 * 0, which makes the open erase block 1 again, and the erased base does not (open_extended.c:372,
 * :395, :417-420). */
static void test_walk_without_a_deviation_has_two_runs_and_no_violation(void)
{
    struct run_recorder recorder = {0};
    struct explore_case_result result = walk_the_erase(0U, &recorder);

    TEST_ASSERT_TRUE(result.complete);
    TEST_ASSERT_EQUAL_UINT64(2U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(2U, result.state_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.first_violation_run);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_NULL(result.violation_choices);
    TEST_ASSERT_EQUAL_UINT(0U, recorder.violating_count);
    explore_case_result_destroy(&result);
}

/* Draws 1 to 3 erase bytes 0 to 2 and draw 4 leaves byte 3 at 0x00, so the word the open reads is
 * 0x00FFFFFF. The run ends in the open: its last operation is operation 1193, the read of the
 * second mapping word at 0x1014, after one program, operation 1192, that overwrote the first
 * mapping word at 0x1010. */
static void test_open_fails_on_a_first_word_whose_top_byte_stays_the_erase_marker(void)
{
    static const uint32_t choices[5] = {0U, 0U, 0U, 0U, 1U};
    struct replay_probe probe = {0};
    struct scan_deferred_result result = {0};

    replay_the_erase(choices, 5U, &probe, &result);

    TEST_ASSERT_TRUE(probe.first_word_captured);
    TEST_ASSERT_EQUAL_UINT8(ERASED_BYTE, probe.first_word[0].stored_value);
    TEST_ASSERT_EQUAL_UINT8(ERASED_BYTE, probe.first_word[1].stored_value);
    TEST_ASSERT_EQUAL_UINT8(ERASED_BYTE, probe.first_word[2].stored_value);
    TEST_ASSERT_EQUAL_UINT8(MARKER_BYTE, probe.first_word[3].stored_value);
    TEST_ASSERT_EQUAL_UINT8(0U, probe.first_word[3].unstable_mask);
    TEST_ASSERT_EQUAL_UINT8(0U, probe.first_word[3].deferred_mask);
    TEST_ASSERT_EQUAL_UINT32(1U, probe.program_count_after_cut);
    TEST_ASSERT_EQUAL_UINT64(FIRST_MAPPING_ENTRY_ADDRESS, probe.first_program_address_bytes);
    TEST_ASSERT_EQUAL_UINT64(LAST_OPERATION_INDEX, probe.last_operation_index);
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_READ, probe.last_operation);
    TEST_ASSERT_EQUAL_UINT64(SECOND_MAPPING_ENTRY_ADDRESS, probe.last_address_bytes);
    TEST_ASSERT_EQUAL_UINT64(MAPPING_ENTRY_BYTES, probe.last_length_bytes);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_EQUAL_STRING(MOUNT_FAILED_RULE, result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(MOUNT_FAILED_DETAILS, result.details);
}

/* The unstable outcome of byte 3 marks all 8 of its bits, and its first read draws the value:
 * 0 gives the same word 0x00FFFFFF as the unchanged outcome and the same failure, and 1 gives
 * 0xFFFFFFFF, an erased block, which the open erases again. */
static void test_unstable_top_byte_fails_the_open_only_when_its_first_read_is_zero(void)
{
    static const uint32_t reads_zero[6] = {0U, 0U, 0U, 0U, 2U, 0U};
    static const uint32_t reads_one[6] = {0U, 0U, 0U, 0U, 2U, 1U};
    struct replay_probe probe = {0};
    struct scan_deferred_result result = {0};

    replay_the_erase(reads_zero, 6U, &probe, &result);
    TEST_ASSERT_EQUAL_UINT8(MARKER_BYTE, probe.first_word[3].stored_value);
    TEST_ASSERT_EQUAL_UINT8(ERASED_BYTE, probe.first_word[3].unstable_mask);
    TEST_ASSERT_EQUAL_INT(FSIM_LAST_READ_ZERO, probe.first_word[3].last_read);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_EQUAL_STRING(MOUNT_FAILED_RULE, result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(MOUNT_FAILED_DETAILS, result.details);

    probe = (struct replay_probe){0};
    result = (struct scan_deferred_result){0};
    replay_the_erase(reads_one, 6U, &probe, &result);
    TEST_ASSERT_EQUAL_UINT8(ERASED_BYTE, probe.first_word[3].unstable_mask);
    TEST_ASSERT_EQUAL_INT(FSIM_LAST_READ_ONE, probe.first_word[3].last_read);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(NO_VIOLATION_DETAILS, result.details);
}

/* A deviation of byte 0, 1 or 2 with the base erased leaves 0xFFFFFF00, 0xFFFF00FF or 0xFF00FFFF,
 * and the base unchanged with a deviation of byte 3 leaves 0xFF000000: bit 31 is set in each, so
 * the open takes the block for an interrupted erase and the store recovers. */
struct neighbour {
    uint32_t choices[5];
    uint8_t first_word[FIRST_WORD_BYTES];
};

/* Replays the neighbour and asserts the first word that the open read and that the store recovers.
 */
static void expect_neighbour_recovers(const struct neighbour *neighbour)
{
    struct replay_probe probe = {0};
    struct scan_deferred_result result = {0};
    replay_the_erase(neighbour->choices, 5U, &probe, &result);

    TEST_ASSERT_TRUE_MESSAGE(probe.first_word_captured, "first word not read");
    for (size_t offset = 0U; offset < FIRST_WORD_BYTES; ++offset) {
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(neighbour->first_word[offset],
                                        probe.first_word[offset].stored_value, "first word byte");
    }
    TEST_ASSERT_FALSE_MESSAGE(result.choices_exhausted, "choices exhausted");
    TEST_ASSERT_NULL_MESSAGE(result.violation_rule, "violation rule");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(NO_VIOLATION_DETAILS, result.details, "details");
}

static void test_open_recovers_when_a_deviation_leaves_bit_31_of_the_first_word_set(void)
{
    static const struct neighbour neighbours[4] = {
        {{0U, 1U, 0U, 0U, 0U}, {MARKER_BYTE, ERASED_BYTE, ERASED_BYTE, ERASED_BYTE}},
        {{0U, 0U, 1U, 0U, 0U}, {ERASED_BYTE, MARKER_BYTE, ERASED_BYTE, ERASED_BYTE}},
        {{0U, 0U, 0U, 1U, 0U}, {ERASED_BYTE, ERASED_BYTE, MARKER_BYTE, ERASED_BYTE}},
        {{1U, 0U, 0U, 0U, 1U}, {MARKER_BYTE, MARKER_BYTE, MARKER_BYTE, ERASED_BYTE}},
    };
    for (size_t index = 0U; index < 4U; ++index) {
        expect_neighbour_recovers(&neighbours[index]);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_walk_with_one_deviation_has_two_violating_runs_that_deviate_the_top_byte);
    RUN_TEST(test_walk_without_a_deviation_has_two_runs_and_no_violation);
    RUN_TEST(test_open_fails_on_a_first_word_whose_top_byte_stays_the_erase_marker);
    RUN_TEST(test_unstable_top_byte_fails_the_open_only_when_its_first_read_is_zero);
    RUN_TEST(test_open_recovers_when_a_deviation_leaves_bit_31_of_the_first_word_set);
    return UNITY_END();
}
