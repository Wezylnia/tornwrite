#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include <double_read/double_read.h>

/* What the checker keeps for one byte of the torn program. */
struct watched_byte {
    /* The unstable and deferred bits after the last operation that covered the byte. */
    uint8_t unsettled_mask;
    bool erased;
    bool read_since_cut;
    /* The instance and the operation of the byte's last read with unstable bits; the instance is 0
     * before the first such read. */
    uint32_t read_instance;
    uint64_t read_operation_index;
};

struct double_read_checker {
    uint64_t cut_operation_index;
    double_read_report report;
    void *context;
    uint64_t last_operation_index;
    /* The torn program's bytes, from `first_address`; `byte_count` is 0 until the cut. */
    uint64_t first_address;
    size_t byte_count;
    struct watched_byte *bytes;
};

/* One operation after the cut, with the watched bytes it covers: indices `first` to `end - 1`. */
struct checked_operation {
    const struct fsim_device *device;
    uint64_t index;
    enum fsim_trace_operation kind;
    uint32_t instance;
    size_t first;
    size_t end;
};

enum double_read_status double_read_checker_create(uint64_t cut_operation_index,
                                                   double_read_report report, void *context,
                                                   struct double_read_checker **checker_out)
{
    if (checker_out == NULL) {
        return DOUBLE_READ_STATUS_INVALID_ARGUMENT;
    }
    *checker_out = NULL;
    if (report == NULL || cut_operation_index == 0U) {
        return DOUBLE_READ_STATUS_INVALID_ARGUMENT;
    }
    struct double_read_checker *checker = calloc(1U, sizeof(*checker));
    if (checker == NULL) {
        return DOUBLE_READ_STATUS_NO_MEMORY;
    }
    checker->cut_operation_index = cut_operation_index;
    checker->report = report;
    checker->context = context;
    *checker_out = checker;
    return DOUBLE_READ_STATUS_OK;
}

void double_read_checker_destroy(struct double_read_checker *checker)
{
    if (checker != NULL) {
        free(checker->bytes);
        free(checker);
    }
}

/* Reads the unstable and deferred bits of the byte at `address` into `*mask_out`. */
static enum double_read_status read_unsettled_mask(const struct fsim_device *device,
                                                   uint64_t address, uint8_t *mask_out)
{
    struct fsim_byte_state state;
    if (fsim_device_get_byte_state(device, (size_t)address, &state) != FSIM_STATUS_OK) {
        return DOUBLE_READ_STATUS_DEVICE_ERROR;
    }
    *mask_out = (uint8_t)(state.unstable_mask | state.deferred_mask);
    return DOUBLE_READ_STATUS_OK;
}

/* Starts watching the `length_bytes` bytes of the torn program at `address_bytes`, each with its
 * unsettled bits after the program. Leaves the checker unchanged on failure. */
static enum double_read_status start_watching(struct double_read_checker *checker,
                                              const struct fsim_device *device,
                                              uint64_t address_bytes, uint64_t length_bytes)
{
    if (length_bytes > SIZE_MAX / sizeof(struct watched_byte)) {
        return DOUBLE_READ_STATUS_NO_MEMORY;
    }
    const size_t count = (size_t)length_bytes;
    struct watched_byte *bytes = calloc(count == 0U ? 1U : count, sizeof(*bytes));
    if (bytes == NULL) {
        return DOUBLE_READ_STATUS_NO_MEMORY;
    }
    for (size_t index = 0U; index < count; ++index) {
        const enum double_read_status status =
            read_unsettled_mask(device, address_bytes + index, &bytes[index].unsettled_mask);
        if (status != DOUBLE_READ_STATUS_OK) {
            free(bytes);
            return status;
        }
    }
    free(checker->bytes);
    checker->bytes = bytes;
    checker->byte_count = count;
    checker->first_address = address_bytes;
    return DOUBLE_READ_STATUS_OK;
}

static void report_event(const struct double_read_checker *checker,
                         const struct checked_operation *operation, size_t byte,
                         enum double_read_event_kind kind)
{
    const struct watched_byte *watched = &checker->bytes[byte];
    const bool read_again = kind == DOUBLE_READ_READ_AGAIN_BY_ONE_INSTANCE ||
                            kind == DOUBLE_READ_READ_AGAIN_BY_A_LATER_INSTANCE;
    const struct double_read_event event = {
        .kind = kind,
        .operation_index = operation->index,
        .instance = operation->instance,
        .byte_address = checker->first_address + byte,
        .previous_operation_index = read_again ? watched->read_operation_index : 0U,
        .previous_instance = read_again ? watched->read_instance : 0U};
    checker->report(checker->context, &event);
}

/* Records a read of the watched byte `byte`, whose unstable bits after the read are
 * `unstable_after`, and reports a read again of a byte with unstable bits. */
static void check_read(struct double_read_checker *checker,
                       const struct checked_operation *operation, size_t byte,
                       uint8_t unstable_after)
{
    struct watched_byte *watched = &checker->bytes[byte];
    watched->read_since_cut = true;
    if (unstable_after == 0U) {
        return;
    }
    if (watched->read_instance != 0U) {
        report_event(checker, operation, byte,
                     watched->read_instance == operation->instance
                         ? DOUBLE_READ_READ_AGAIN_BY_ONE_INSTANCE
                         : DOUBLE_READ_READ_AGAIN_BY_A_LATER_INSTANCE);
    }
    watched->read_instance = operation->instance;
    watched->read_operation_index = operation->index;
}

/* Reports the program events of the watched byte `byte`, from its bits before the program. */
static void check_program(const struct double_read_checker *checker,
                          const struct checked_operation *operation, size_t byte)
{
    const struct watched_byte *watched = &checker->bytes[byte];
    if (watched->unsettled_mask != 0U) {
        report_event(checker, operation, byte, DOUBLE_READ_PROGRAMMED_WHILE_UNSETTLED);
    }
    if (!watched->read_since_cut) {
        report_event(checker, operation, byte, DOUBLE_READ_PROGRAMMED_WITHOUT_A_READ);
    }
}

/* Returns true when the device holds the bytes from `address` to `address + count - 1`. */
static bool device_holds(const struct fsim_device *device, uint64_t address, uint64_t count)
{
    struct fsim_geometry geometry;
    if (fsim_device_get_geometry(device, &geometry) != FSIM_STATUS_OK) {
        return false;
    }
    const uint64_t size = (uint64_t)geometry.sector_size_bytes * geometry.sector_count;
    return address <= size && count <= size - address;
}

/* Checks one watched byte that `operation` covers, whose state after the operation is `state`, and
 * keeps its unsettled bits. */
static void check_byte(struct double_read_checker *checker,
                       const struct checked_operation *operation, size_t byte,
                       const struct fsim_byte_state *state)
{
    struct watched_byte *watched = &checker->bytes[byte];
    if (operation->kind == FSIM_TRACE_OPERATION_ERASE) {
        watched->erased = true;
    } else if (operation->kind == FSIM_TRACE_OPERATION_PROGRAM) {
        check_program(checker, operation, byte);
    } else {
        check_read(checker, operation, byte, state->unstable_mask);
    }
    watched->unsettled_mask = (uint8_t)(state->unstable_mask | state->deferred_mask);
}

/* Checks the watched bytes that `operation` covers, in increasing address order. A device that does
 * not hold them all changes nothing. */
static enum double_read_status check_operation(struct double_read_checker *checker,
                                               const struct checked_operation *operation)
{
    const uint64_t first_address = checker->first_address + operation->first;
    if (!device_holds(operation->device, first_address, operation->end - operation->first)) {
        return DOUBLE_READ_STATUS_DEVICE_ERROR;
    }
    for (size_t byte = operation->first; byte < operation->end; ++byte) {
        struct fsim_byte_state state;
        if (checker->bytes[byte].erased) {
            continue;
        }
        if (fsim_device_get_byte_state(operation->device, (size_t)(checker->first_address + byte),
                                       &state) != FSIM_STATUS_OK) {
            return DOUBLE_READ_STATUS_DEVICE_ERROR;
        }
        check_byte(checker, operation, byte, &state);
    }
    return DOUBLE_READ_STATUS_OK;
}

/* Returns true when `kind` is a read, a program or an erase. */
static bool is_flash_operation(enum fsim_trace_operation kind)
{
    return kind == FSIM_TRACE_OPERATION_READ || kind == FSIM_TRACE_OPERATION_PROGRAM ||
           kind == FSIM_TRACE_OPERATION_ERASE;
}

/* Checks an operation after the cut against the watched bytes that it covers. */
static enum double_read_status observe_after_cut(struct double_read_checker *checker,
                                                 struct checked_operation *operation,
                                                 uint64_t address_bytes, uint64_t length_bytes)
{
    const uint64_t watched_end = checker->first_address + checker->byte_count;
    const uint64_t start =
        address_bytes > checker->first_address ? address_bytes : checker->first_address;
    const uint64_t end =
        address_bytes + length_bytes < watched_end ? address_bytes + length_bytes : watched_end;
    if (start >= end) {
        return DOUBLE_READ_STATUS_OK;
    }
    operation->first = (size_t)(start - checker->first_address);
    operation->end = (size_t)(end - checker->first_address);
    return check_operation(checker, operation);
}

enum double_read_status
double_read_checker_observe(struct double_read_checker *checker, const struct fsim_device *device,
                            uint64_t operation_index, enum fsim_trace_operation operation,
                            uint64_t address_bytes, uint64_t length_bytes, uint32_t instance)
{
    if (checker == NULL || device == NULL || operation_index <= checker->last_operation_index ||
        length_bytes > UINT64_MAX - address_bytes || !is_flash_operation(operation)) {
        return DOUBLE_READ_STATUS_INVALID_ARGUMENT;
    }
    enum double_read_status status = DOUBLE_READ_STATUS_OK;
    if (operation_index == checker->cut_operation_index) {
        status = operation == FSIM_TRACE_OPERATION_PROGRAM
                     ? start_watching(checker, device, address_bytes, length_bytes)
                     : DOUBLE_READ_STATUS_INVALID_ARGUMENT;
    } else if (operation_index > checker->cut_operation_index) {
        struct checked_operation checked = {device, operation_index, operation, instance, 0U, 0U};
        status = observe_after_cut(checker, &checked, address_bytes, length_bytes);
    }
    if (status == DOUBLE_READ_STATUS_OK) {
        checker->last_operation_index = operation_index;
    }
    return status;
}
