#ifndef DOUBLE_READ_DOUBLE_READ_H
#define DOUBLE_READ_DOUBLE_READ_H

#include <stdint.h>

#include <flashsim/flashsim.h>
#include <flashsim/trace.h>

#if defined(__GNUC__) || defined(__clang__)
#define DOUBLE_READ_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define DOUBLE_READ_WARN_UNUSED_RESULT
#endif

enum double_read_status {
    DOUBLE_READ_STATUS_OK = 0,
    DOUBLE_READ_STATUS_INVALID_ARGUMENT = -1,
    DOUBLE_READ_STATUS_NO_MEMORY = -2,
    DOUBLE_READ_STATUS_DEVICE_ERROR = -3,
    DOUBLE_READ_STATUS_IO_ERROR = -4,
    DOUBLE_READ_STATUS_COUNTER_OVERFLOW = -5
};

/* The events on the bytes of an interrupted program. A byte has unstable bits at a read when its
 * unstable mask is not zero after the read, and it is unsettled before a program when its unstable
 * or deferred mask is not zero before the program. */
enum double_read_event_kind {
    /* A byte with unstable bits is read again by the instance that read it last. */
    DOUBLE_READ_READ_AGAIN_BY_ONE_INSTANCE = 0,
    /* A byte with unstable bits that an earlier instance read is read by a later one. */
    DOUBLE_READ_READ_AGAIN_BY_A_LATER_INSTANCE = 1,
    /* A program covers an unsettled byte. */
    DOUBLE_READ_PROGRAMMED_WHILE_UNSETTLED = 2,
    /* A program covers a byte that no read has covered since the cut. */
    DOUBLE_READ_PROGRAMMED_WITHOUT_A_READ = 3
};

/* The number of event kinds. */
#define DOUBLE_READ_EVENT_KIND_COUNT 4U

/* One event. For the read-again events, `previous_operation_index` and `previous_instance` name the
 * byte's last read with unstable bits before this one; for the program events both are 0. */
struct double_read_event {
    uint64_t operation_index;
    uint64_t byte_address;
    uint64_t previous_operation_index;
    enum double_read_event_kind kind;
    uint32_t instance;
    uint32_t previous_instance;
};

/* Receives each event when the checker finds it. The event lives only for the call. */
typedef void (*double_read_report)(void *context, const struct double_read_event *event);

struct double_read_checker;

/* Creates a checker of the run whose torn program is the operation `cut_operation_index`. Events go
 * to `report`, with `context`, in the order of the operations and, within one operation, in
 * increasing byte address; for one byte, a program reports an unsettled byte before a byte with no
 * read. The caller owns the checker and destroys it with double_read_checker_destroy. Returns
 * INVALID_ARGUMENT for a NULL report or output and a cut index of 0, and NO_MEMORY; on failure
 * `*checker_out` is NULL. */
DOUBLE_READ_WARN_UNUSED_RESULT enum double_read_status
double_read_checker_create(uint64_t cut_operation_index, double_read_report report, void *context,
                           struct double_read_checker **checker_out);

/* Releases a checker. Accepts NULL. */
void double_read_checker_destroy(struct double_read_checker *checker);

/* Takes one completed operation of the run, as the operation watch of a deferred run reports it,
 * and reports its events. Operations before the cut are ignored. The operation at the cut must be a
 * program; its bytes are the watched bytes. After it, each read, program or erase that covers a
 * watched byte is checked: a read records the bytes it covers and reports the read-again events, a
 * program reports the program events, and an erase stops watching the bytes it covers. Returns
 * INVALID_ARGUMENT for a NULL checker or device, an operation index not above the last one taken,
 * an operation that is not a read, a program or an erase, an operation whose end does not fit in
 * 64 bits, and a cut operation that is not a program; DEVICE_ERROR when the device cannot report
 * the state of a byte that the operation covers; NO_MEMORY when the watched bytes cannot be
 * allocated. A refused operation changes nothing. */
DOUBLE_READ_WARN_UNUSED_RESULT enum double_read_status
double_read_checker_observe(struct double_read_checker *checker, const struct fsim_device *device,
                            uint64_t operation_index, enum fsim_trace_operation operation,
                            uint64_t address_bytes, uint64_t length_bytes, uint32_t instance);

#endif
