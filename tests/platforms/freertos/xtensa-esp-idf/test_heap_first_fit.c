#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <heap_first_fit.h>
#include <inexact_assertions.h>
#include <input_generator.h>
#include <sys/mman.h>
#include <unity.h>

/* The first-fit heap of the ESP32 FreeRTOS build, on a region of 256 bytes. The header of a block
 * is 8 bytes and the alignment is 8 bytes, so a request of n bytes takes a block of the next
 * multiple of 8 above n + 8, and a block of 16 bytes is the smallest one. The expected values are
 * derived from that. */

#define REGION_BYTES 256U

static _Alignas(HEAP_FIRST_FIT_ALIGN_BYTES) uint8_t region[REGION_BYTES];
static struct heap_first_fit heap;

static void heap_over_region(void)
{
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_init(&heap, region, REGION_BYTES));
}

/* Writes a block header at address: the size of the block, then the state word of the allocated
 * block whose header is allocated_header. The size word comes first and the state word second, as
 * heap_first_fit.c keeps them. */
static void write_allocated_header(uint8_t *address, uint32_t size_bytes,
                                   const uint8_t *allocated_header)
{
    memcpy(address, &size_bytes, sizeof(size_bytes));
    memcpy(address + sizeof(size_bytes), allocated_header + sizeof(size_bytes), sizeof(uint32_t));
}

void setUp(void)
{
}

void tearDown(void)
{
}

/* A start one byte past an aligned address begins the region at the next aligned address, 7 bytes
 * later, and the region ends at the last aligned address within the 16 bytes that follow the start.
 * That leaves 8 bytes, below the minimum block of 16 bytes. */
void test_heap_init_rejects_region_below_minimum_block_size(void)
{
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_REGION_TOO_SMALL,
                          heap_first_fit_init(&heap, region, HEAP_FIRST_FIT_MIN_BLOCK_BYTES - 1U));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_REGION_TOO_SMALL,
                          heap_first_fit_init(&heap, region + 1, HEAP_FIRST_FIT_MIN_BLOCK_BYTES));
}

void test_heap_init_accepts_region_of_exact_minimum_block_size(void)
{
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK,
                          heap_first_fit_init(&heap, region, HEAP_FIRST_FIT_MIN_BLOCK_BYTES));
    TEST_ASSERT_EQUAL_size_t(HEAP_FIRST_FIT_MIN_BLOCK_BYTES, heap_first_fit_free_bytes(&heap));
}

void test_heap_init_rejects_region_above_uint32_bytes(void)
{
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_REGION_TOO_LARGE,
                          heap_first_fit_init(&heap, region, SIZE_MAX));
}

void test_heap_allocate_zero_bytes_returns_null(void)
{
    heap_over_region();
    TEST_ASSERT_NULL(heap_first_fit_allocate(&heap, 0U));
    TEST_ASSERT_EQUAL_size_t(REGION_BYTES, heap_first_fit_free_bytes(&heap));
}

/* A request of 248 bytes takes the whole region, and a request of 249 bytes needs 264. */
void test_heap_allocate_exact_free_bytes_succeeds_and_one_more_fails(void)
{
    heap_over_region();
    TEST_ASSERT_NULL(heap_first_fit_allocate(&heap, 249U));
    TEST_ASSERT_EQUAL_PTR(region + 8U, heap_first_fit_allocate(&heap, 248U));
    TEST_ASSERT_EQUAL_size_t(0U, heap_first_fit_free_bytes(&heap));
    TEST_ASSERT_NULL(heap_first_fit_allocate(&heap, 1U));
}

/* A request of 1 byte takes a block of 16 bytes at the start of the region, and the rest of the
 * region stays free. A request of 9 bytes takes a block of 24. */
void test_heap_allocate_returns_pointer_after_header_of_first_block(void)
{
    heap_over_region();
    TEST_ASSERT_EQUAL_PTR(region + 8U, heap_first_fit_allocate(&heap, 1U));
    TEST_ASSERT_EQUAL_size_t(240U, heap_first_fit_free_bytes(&heap));
    TEST_ASSERT_EQUAL_PTR(region + 16U + 8U, heap_first_fit_allocate(&heap, 9U));
    TEST_ASSERT_EQUAL_size_t(216U, heap_first_fit_free_bytes(&heap));
}

/* Three blocks of 16 bytes are at offsets 0, 16 and 32. Freeing the middle one, then the first one
 * and then the last one merges them with each other and with the rest of the region. */
void test_heap_free_merges_neighbours_into_whole_region(void)
{
    void *first;
    void *second;
    void *third;

    heap_over_region();
    first = heap_first_fit_allocate(&heap, 8U);
    second = heap_first_fit_allocate(&heap, 8U);
    third = heap_first_fit_allocate(&heap, 8U);
    TEST_ASSERT_EQUAL_PTR(region + 8U, first);
    TEST_ASSERT_EQUAL_PTR(region + 24U, second);
    TEST_ASSERT_EQUAL_PTR(region + 40U, third);
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, second));
    TEST_ASSERT_EQUAL_size_t(224U, heap_first_fit_free_bytes(&heap));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, first));
    TEST_ASSERT_EQUAL_size_t(240U, heap_first_fit_free_bytes(&heap));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, third));
    TEST_ASSERT_EQUAL_size_t(REGION_BYTES, heap_first_fit_free_bytes(&heap));
    TEST_ASSERT_EQUAL_PTR(region + 8U, heap_first_fit_allocate(&heap, REGION_BYTES - 8U));
}

/* The lowest free count of the three allocations is 208, after the third one; freeing the blocks
 * does not raise the record. */
void test_heap_minimum_free_bytes_keeps_lowest_free_count(void)
{
    heap_over_region();
    (void)heap_first_fit_allocate(&heap, 8U);
    (void)heap_first_fit_allocate(&heap, 8U);
    (void)heap_first_fit_allocate(&heap, 8U);
    TEST_ASSERT_EQUAL_size_t(208U, heap_first_fit_minimum_free_bytes(&heap));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, region + 8U));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, region + 24U));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, region + 40U));
    TEST_ASSERT_EQUAL_size_t(REGION_BYTES, heap_first_fit_free_bytes(&heap));
    TEST_ASSERT_EQUAL_size_t(208U, heap_first_fit_minimum_free_bytes(&heap));
}

void test_heap_free_null_is_noop(void)
{
    heap_over_region();
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, NULL));
    TEST_ASSERT_EQUAL_size_t(REGION_BYTES, heap_first_fit_free_bytes(&heap));
}

/* The region starts at region + 0 and ends at region + 256. The first block's header is at region +
 * 0, so a pointer to it, which is region + 0, is outside the payloads. */
void test_heap_free_rejects_pointer_outside_region(void)
{
    heap_over_region();
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_BAD_POINTER, heap_first_fit_free(&heap, region));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_BAD_POINTER,
                          heap_first_fit_free(&heap, region + REGION_BYTES));
    TEST_ASSERT_EQUAL_size_t(REGION_BYTES, heap_first_fit_free_bytes(&heap));
}

void test_heap_free_rejects_misaligned_pointer(void)
{
    heap_over_region();
    TEST_ASSERT_NOT_NULL(heap_first_fit_allocate(&heap, 8U));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_BAD_POINTER,
                          heap_first_fit_free(&heap, region + 9U));
    TEST_ASSERT_EQUAL_size_t(240U, heap_first_fit_free_bytes(&heap));
}

/* A block that is free, such as the one left after a free, is refused, so a second free of the same
 * pointer changes nothing. */
void test_heap_free_rejects_pointer_to_block_that_is_not_allocated(void)
{
    void *pointer;

    heap_over_region();
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_BAD_POINTER,
                          heap_first_fit_free(&heap, region + 8U));
    pointer = heap_first_fit_allocate(&heap, 8U);
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, pointer));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_BAD_POINTER, heap_first_fit_free(&heap, pointer));
    TEST_ASSERT_EQUAL_size_t(REGION_BYTES, heap_first_fit_free_bytes(&heap));
}

/* The tests of the limits assume a 64-bit host, where a size holds more than 32 bits. */
_Static_assert(SIZE_MAX > UINT32_MAX, "the host size holds more than 32 bits");

/* A region of UINT32_MAX bytes is accepted, and its block keeps every byte but the last seven,
 * which alignment drops. The region is mapped without reserving memory, because the heap writes
 * only its first block. A failed mapping fails the test. */
void test_heap_init_accepts_region_of_uint32_max_bytes(void)
{
    void *mapping = mmap(NULL, (size_t)UINT32_MAX, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);

    if (mapping == MAP_FAILED) {
        TEST_FAIL_MESSAGE("the region of UINT32_MAX bytes could not be mapped");
    }
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_init(&heap, mapping, UINT32_MAX));
    TEST_ASSERT_EQUAL_size_t(0xFFFFFFF8U, heap_first_fit_free_bytes(&heap));
    TEST_ASSERT_EQUAL_INT(0, munmap(mapping, (size_t)UINT32_MAX));
}

/* One byte more than UINT32_MAX is refused before the heap writes anything to the region. */
void test_heap_init_rejects_region_of_uint32_max_plus_one_byte(void)
{
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_REGION_TOO_LARGE,
                          heap_first_fit_init(&heap, region, (size_t)UINT32_MAX + 1U));
}

/* The region starts 16 bytes below the top of the address space and claims 64 bytes, so it runs
 * past the top. It is refused before anything is written, so the address is never dereferenced. */
void test_heap_init_rejects_region_that_runs_past_the_address_space(void)
{
    // The address is never dereferenced: the heap refuses the region before it writes to it.
    // NOLINTNEXTLINE(performance-no-int-to-ptr)
    void *start_near_top = (void *)(UINTPTR_MAX - 15U);

    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_REGION_TOO_LARGE,
                          heap_first_fit_init(&heap, start_near_top, 64U));
}

/* A request whose header and alignment would overflow a size, and one that needs 2^32 bytes, are
 * refused without changing the heap. */
void test_heap_allocate_request_that_overflows_returns_null(void)
{
    heap_over_region();
    TEST_ASSERT_NULL(heap_first_fit_allocate(&heap, SIZE_MAX));
    TEST_ASSERT_NULL(heap_first_fit_allocate(&heap, (size_t)UINT32_MAX + 1U));
    TEST_ASSERT_EQUAL_size_t(REGION_BYTES, heap_first_fit_free_bytes(&heap));
}

/* The first block of 16 bytes is freed, leaving a hole at the start of the region. The free tail
 * after the second block also fits the next request, but the hole is the first free block that
 * fits, so the request takes the hole and the tail keeps its size. */
void test_heap_allocate_reuses_the_first_hole_that_fits(void)
{
    void *first;
    void *second;

    heap_over_region();
    first = heap_first_fit_allocate(&heap, 8U);
    second = heap_first_fit_allocate(&heap, 8U);
    TEST_ASSERT_EQUAL_PTR(region + 8U, first);
    TEST_ASSERT_EQUAL_PTR(region + 24U, second);
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, first));
    TEST_ASSERT_EQUAL_PTR(region + 8U, heap_first_fit_allocate(&heap, 8U));
    /* Two blocks of 16 bytes are in use, the second request and the reused first block. */
    TEST_ASSERT_EQUAL_size_t(224U, heap_first_fit_free_bytes(&heap));
}

/* The seeded model check. The model keeps one entry for each unit of the region, a unit being
 * HEAP_FIRST_FIT_ALIGN_BYTES long. It applies the rules of heap_first_fit.h in its own code: a
 * request takes the first run of free units that holds its header and payload, rounded up to whole
 * units; the block is split off when the rest of the run holds a block of its own, and takes the
 * whole run otherwise; a freed block joins the free units beside it. */
#define SEEDED_RUN_COUNT 3U
#define CASES_PER_SEED   1000U
#define UNIT_BYTES       HEAP_FIRST_FIT_ALIGN_BYTES
#define UNIT_COUNT       (REGION_BYTES / UNIT_BYTES)
#define MESSAGE_BYTES    64U

_Static_assert(HEAP_FIRST_FIT_HEADER_BYTES == UNIT_BYTES,
               "the model holds a block header in one unit");

enum model_unit {
    MODEL_FREE,
    MODEL_HEADER,
    MODEL_PAYLOAD,
};

struct model {
    enum model_unit unit[UNIT_COUNT];
    /* The units of the block whose header is at the index, or zero where no block starts. */
    size_t block_units[UNIT_COUNT];
    size_t free_bytes;
    size_t minimum_free_bytes;
};

/* How many times each case of an allocation or a free was reached. */
struct case_counts {
    size_t split;
    size_t exact_fit;
    size_t whole_run_with_remainder;
    size_t refusal;
    size_t merge_previous;
    size_t merge_next;
    size_t merge_both;
};

/* A block that the test holds: the index of its header unit and the pointer that the heap gave out.
 */
struct live_block {
    size_t header_unit;
    void *pointer;
};

/* The heap, the model, the blocks that the test holds, and the counts of the cases. */
struct model_check {
    struct heap_first_fit heap;
    struct model model;
    struct live_block live[UNIT_COUNT];
    size_t live_count;
    struct case_counts counts;
};

static void model_reset(struct model *model)
{
    for (size_t index = 0U; index < UNIT_COUNT; ++index) {
        model->unit[index] = MODEL_FREE;
        model->block_units[index] = 0U;
    }
    model->free_bytes = REGION_BYTES;
    model->minimum_free_bytes = REGION_BYTES;
}

/* Returns the units that a request of size_bytes takes: its header and payload, rounded up to whole
 * units. */
static size_t units_for_request(size_t size_bytes)
{
    return (size_bytes + HEAP_FIRST_FIT_HEADER_BYTES + UNIT_BYTES - 1U) / UNIT_BYTES;
}

/* Returns the unit after the free run that starts at start, or start when that unit is in use. */
static size_t free_run_end(const struct model *model, size_t start)
{
    size_t end = start;

    while ((end < UNIT_COUNT) && (model->unit[end] == MODEL_FREE)) {
        end += 1U;
    }
    return end;
}

/* Takes the block of a request out of the free run that starts at start_unit and holds run_units
 * units. The block is split off when the rest of the run holds a block of its own, and it takes the
 * whole run otherwise. Returns the header unit of the block. */
static size_t take_run(struct model *model, size_t start_unit, size_t run_units,
                       size_t needed_units, struct case_counts *counts)
{
    const size_t rest_bytes = (run_units - needed_units) * UNIT_BYTES;
    size_t block_units = run_units;

    if (rest_bytes >= HEAP_FIRST_FIT_MIN_BLOCK_BYTES) {
        block_units = needed_units;
        counts->split += 1U;
    } else if (rest_bytes == 0U) {
        counts->exact_fit += 1U;
    } else {
        counts->whole_run_with_remainder += 1U;
    }
    model->unit[start_unit] = MODEL_HEADER;
    model->block_units[start_unit] = block_units;
    for (size_t index = 1U; index < block_units; ++index) {
        model->unit[start_unit + index] = MODEL_PAYLOAD;
    }
    model->free_bytes -= block_units * UNIT_BYTES;
    if (model->free_bytes < model->minimum_free_bytes) {
        model->minimum_free_bytes = model->free_bytes;
    }
    return start_unit;
}

/* Allocates a request in the model: the first free run that holds it gives the block. Returns the
 * header unit of the block, or UNIT_COUNT when no run holds it. */
static size_t model_allocate(struct model *model, size_t size_bytes, struct case_counts *counts)
{
    const size_t needed_units = units_for_request(size_bytes);
    size_t index = 0U;

    while (index < UNIT_COUNT) {
        const size_t run_end = free_run_end(model, index);

        if (run_end == index) {
            index += 1U;
        } else if ((run_end - index) >= needed_units) {
            return take_run(model, index, run_end - index, needed_units, counts);
        } else {
            index = run_end;
        }
    }
    counts->refusal += 1U;
    return UNIT_COUNT;
}

/* Frees the block whose header is at header_unit, and joins its units to the free units beside it.
 */
static void model_free(struct model *model, size_t header_unit, struct case_counts *counts)
{
    const size_t block_units = model->block_units[header_unit];
    const size_t end_unit = header_unit + block_units;
    const bool previous_free = (header_unit > 0U) && (model->unit[header_unit - 1U] == MODEL_FREE);
    const bool next_free = (end_unit < UNIT_COUNT) && (model->unit[end_unit] == MODEL_FREE);

    for (size_t index = header_unit; index < end_unit; ++index) {
        model->unit[index] = MODEL_FREE;
    }
    model->block_units[header_unit] = 0U;
    model->free_bytes += block_units * UNIT_BYTES;
    if (previous_free && next_free) {
        counts->merge_both += 1U;
    } else if (previous_free) {
        counts->merge_previous += 1U;
    } else if (next_free) {
        counts->merge_next += 1U;
    }
}

/* Returns the size of the next request of a seeded run: one to 120 bytes, 121 to 200 bytes, or the
 * size of exactly k units, which is 8 * k - 8 bytes for k from 2 to 16. */
static size_t next_request_bytes(struct input_generator *generator)
{
    const uint64_t kind = input_generator_below(generator, 4U);

    if (kind == 0U) {
        return 121U + (size_t)input_generator_below(generator, 80U);
    }
    if (kind == 1U) {
        const uint64_t units = 2U + input_generator_below(generator, 15U);

        return (size_t)((units * UNIT_BYTES) - HEAP_FIRST_FIT_HEADER_BYTES);
    }
    return 1U + (size_t)input_generator_below(generator, 120U);
}

/* Allocates a request in the heap and in the model, and requires them to give the same pointer. */
static void allocate_in_both(struct model_check *check, size_t size_bytes, const char *message)
{
    const size_t header_unit = model_allocate(&check->model, size_bytes, &check->counts);
    void *expected = NULL;
    void *actual = heap_first_fit_allocate(&check->heap, size_bytes);

    if (header_unit != UNIT_COUNT) {
        expected = &region[(header_unit * UNIT_BYTES) + HEAP_FIRST_FIT_HEADER_BYTES];
        check->live[check->live_count].header_unit = header_unit;
        check->live[check->live_count].pointer = actual;
        check->live_count += 1U;
    }
    TEST_ASSERT_EQUAL_PTR_MESSAGE(expected, actual, message);
}

/* Frees the live block at index pick in the heap and in the model. */
static void free_in_both(struct model_check *check, size_t pick, const char *message)
{
    const struct live_block block = check->live[pick];

    check->live[pick] = check->live[check->live_count - 1U];
    check->live_count -= 1U;
    model_free(&check->model, block.header_unit, &check->counts);
    TEST_ASSERT_EQUAL_INT_MESSAGE(HEAP_FIRST_FIT_OK,
                                  heap_first_fit_free(&check->heap, block.pointer), message);
}

/* Runs one case: a request, or a free of a live block, as the generator chooses. Then the free and
 * minimum counts of the heap are compared with those of the model. */
static void run_case(struct model_check *check, struct input_generator *generator,
                     const char *message)
{
    const bool allocate =
        (check->live_count == 0U) || (input_generator_below(generator, 100U) < 55U);

    if (allocate) {
        allocate_in_both(check, next_request_bytes(generator), message);
    } else {
        free_in_both(check, (size_t)input_generator_below(generator, check->live_count), message);
    }
    TEST_ASSERT_EQUAL_size_t_MESSAGE(check->model.free_bytes,
                                     heap_first_fit_free_bytes(&check->heap), message);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(check->model.minimum_free_bytes,
                                     heap_first_fit_minimum_free_bytes(&check->heap), message);
}

/* Runs CASES_PER_SEED cases from one seed, on a heap and a model that start empty. */
static void run_seeded_cases(struct model_check *check, uint64_t seed)
{
    struct input_generator generator = {seed};
    char message[MESSAGE_BYTES];

    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK,
                          heap_first_fit_init(&check->heap, region, REGION_BYTES));
    model_reset(&check->model);
    check->live_count = 0U;
    for (size_t case_index = 0U; case_index < CASES_PER_SEED; ++case_index) {
        /* The message fits its buffer, so the return value is not needed. */
        (void)snprintf(message, sizeof(message), "seed %llu, case %zu", (unsigned long long)seed,
                       case_index);
        run_case(check, &generator, message);
    }
}

/* The heap agrees with the model on every pointer and on both free counts across three seeded runs
 * of requests and frees, and every case of an allocation and of a free is reached. */
void test_heap_matches_first_fit_model_over_seeded_requests(void)
{
    static const uint64_t seeds[SEEDED_RUN_COUNT] = {UINT64_C(1), UINT64_C(7), UINT64_C(2026)};
    struct model_check check = {0};

    for (size_t index = 0U; index < SEEDED_RUN_COUNT; ++index) {
        run_seeded_cases(&check, seeds[index]);
    }
    ASSERT_CLASS_REACHED(check.counts.split);
    ASSERT_CLASS_REACHED(check.counts.exact_fit);
    ASSERT_CLASS_REACHED(check.counts.whole_run_with_remainder);
    ASSERT_CLASS_REACHED(check.counts.refusal);
    ASSERT_CLASS_REACHED(check.counts.merge_previous);
    ASSERT_CLASS_REACHED(check.counts.merge_next);
    ASSERT_CLASS_REACHED(check.counts.merge_both);
}

/* The region of 3 bytes at region + 1 begins its first block at region + 8 and ends at region + 0,
 * 8 bytes before that start. The rejected region leaves the heap as it was. */
void test_heap_init_rejects_region_whose_aligned_start_lies_past_its_end(void)
{
    heap_over_region();
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_REGION_TOO_SMALL,
                          heap_first_fit_init(&heap, region + 1, 3U));
    TEST_ASSERT_EQUAL_size_t(REGION_BYTES, heap_first_fit_free_bytes(&heap));
}

/* The region ends at region + 256. Its last block is allocated and takes the whole region, and the
 * eight bytes before the end hold a block header of 8 bytes, which the free refuses at the end. */
void test_heap_free_rejects_pointer_at_the_region_end(void)
{
    heap_over_region();
    TEST_ASSERT_EQUAL_PTR(
        region + 8U, heap_first_fit_allocate(&heap, REGION_BYTES - HEAP_FIRST_FIT_HEADER_BYTES));
    write_allocated_header(region + REGION_BYTES - HEAP_FIRST_FIT_HEADER_BYTES, 8U, region);
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_BAD_POINTER,
                          heap_first_fit_free(&heap, region + REGION_BYTES));
    TEST_ASSERT_EQUAL_size_t(0U, heap_first_fit_free_bytes(&heap));
}

/* The region starts one header after the start of an aligned array. Its first block is allocated,
 * and the eight bytes before the region hold a block header of 8 bytes, which the free refuses at
 * the start of the region. */
void test_heap_free_rejects_pointer_before_the_region_start(void)
{
    static _Alignas(HEAP_FIRST_FIT_ALIGN_BYTES)
        uint8_t bordered[HEAP_FIRST_FIT_HEADER_BYTES + REGION_BYTES];
    uint8_t *const bordered_region = bordered + HEAP_FIRST_FIT_HEADER_BYTES;

    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK,
                          heap_first_fit_init(&heap, bordered_region, REGION_BYTES));
    TEST_ASSERT_NOT_NULL(heap_first_fit_allocate(&heap, 8U));
    write_allocated_header(bordered, 8U, bordered_region);
    TEST_ASSERT_EQUAL_size_t(240U, heap_first_fit_free_bytes(&heap));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_BAD_POINTER,
                          heap_first_fit_free(&heap, bordered_region));
    TEST_ASSERT_EQUAL_size_t(240U, heap_first_fit_free_bytes(&heap));
}

/* The allocated block has 16 bytes of payload, from region + 8 to region + 24. The pointer
 * region + 17 is misaligned, and the eight bytes before it, from region + 9, lie in that payload,
 * where a block header of 8 bytes is written. The free refuses the misaligned pointer. */
void test_heap_free_rejects_misaligned_pointer_inside_an_allocated_block(void)
{
    heap_over_region();
    TEST_ASSERT_EQUAL_PTR(region + 8U, heap_first_fit_allocate(&heap, 16U));
    TEST_ASSERT_EQUAL_size_t(232U, heap_first_fit_free_bytes(&heap));
    write_allocated_header(region + 9U, 8U, region);
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_BAD_POINTER,
                          heap_first_fit_free(&heap, region + 17U));
    TEST_ASSERT_EQUAL_size_t(232U, heap_first_fit_free_bytes(&heap));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_heap_init_rejects_region_whose_aligned_start_lies_past_its_end);
    RUN_TEST(test_heap_free_rejects_pointer_at_the_region_end);
    RUN_TEST(test_heap_free_rejects_pointer_before_the_region_start);
    RUN_TEST(test_heap_free_rejects_misaligned_pointer_inside_an_allocated_block);
    RUN_TEST(test_heap_init_rejects_region_below_minimum_block_size);
    RUN_TEST(test_heap_init_accepts_region_of_exact_minimum_block_size);
    RUN_TEST(test_heap_init_rejects_region_above_uint32_bytes);
    RUN_TEST(test_heap_allocate_zero_bytes_returns_null);
    RUN_TEST(test_heap_allocate_exact_free_bytes_succeeds_and_one_more_fails);
    RUN_TEST(test_heap_allocate_returns_pointer_after_header_of_first_block);
    RUN_TEST(test_heap_free_merges_neighbours_into_whole_region);
    RUN_TEST(test_heap_minimum_free_bytes_keeps_lowest_free_count);
    RUN_TEST(test_heap_free_null_is_noop);
    RUN_TEST(test_heap_free_rejects_pointer_outside_region);
    RUN_TEST(test_heap_free_rejects_misaligned_pointer);
    RUN_TEST(test_heap_free_rejects_pointer_to_block_that_is_not_allocated);
    RUN_TEST(test_heap_init_accepts_region_of_uint32_max_bytes);
    RUN_TEST(test_heap_init_rejects_region_of_uint32_max_plus_one_byte);
    RUN_TEST(test_heap_init_rejects_region_that_runs_past_the_address_space);
    RUN_TEST(test_heap_allocate_request_that_overflows_returns_null);
    RUN_TEST(test_heap_allocate_reuses_the_first_hole_that_fits);
    RUN_TEST(test_heap_matches_first_fit_model_over_seeded_requests);
    return UNITY_END();
}
