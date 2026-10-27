#ifndef CALL_STACK_CALL_STACK_H
#define CALL_STACK_CALL_STACK_H

#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#define CALL_STACK_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define CALL_STACK_WARN_UNUSED_RESULT
#endif

enum call_stack_status { CALL_STACK_STATUS_OK = 0, CALL_STACK_STATUS_INVALID_ARGUMENT = -1 };

/* The most frames that call_stack_capture reads from the stack, its own included. */
#define CALL_STACK_MAX_FRAMES 64U

/* Writes into `offsets_out` the return addresses of the calling thread's stack that lie in the code
 * of the executable, innermost first, each as its offset from the start of the executable's image,
 * and their number into `*count_out`. The first is the return address into the caller of
 * call_stack_capture; the first `skip` of them are left out, and at most `capacity` are written.
 * Return addresses in shared libraries, and the frames past CALL_STACK_MAX_FRAMES, are not
 * counted; a stack whose frames do not hold the caller's return address writes none. addr2line
 * resolves an offset with the executable, which is built for the GNU C library as
 * position-independent code and linked by a linker that defines the image bounds
 * `__executable_start` and `etext`. Returns INVALID_ARGUMENT for a NULL count, and for a NULL array
 * with a capacity above 0. */
CALL_STACK_WARN_UNUSED_RESULT enum call_stack_status
call_stack_capture(size_t skip, uint64_t *offsets_out, size_t capacity, size_t *count_out);

#endif
