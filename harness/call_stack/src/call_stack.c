#include <stddef.h>
#include <stdint.h>

#include <call_stack/call_stack.h>
#include <execinfo.h>

/* The first byte of the executable's image and the end of its code, which the GNU linker and
 * compatible linkers define. */
/* NOLINTNEXTLINE(*-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,*-identifier-naming) */
extern const char __executable_start[];
extern const char etext[];

/* Returns the index of the frame that holds `caller`, the return address into the caller of
 * call_stack_capture, or `frame_count` when no frame holds it. The frames before it are this
 * function's own and those that a sanitizer's interception of backtrace adds. */
static size_t find_caller_frame(void *const *frames, size_t frame_count, uintptr_t caller)
{
    for (size_t index = 0U; index < frame_count; ++index) {
        if ((uintptr_t)frames[index] == caller) {
            return index;
        }
    }
    return frame_count;
}

enum call_stack_status call_stack_capture(size_t skip, uint64_t *offsets_out, size_t capacity,
                                          size_t *count_out)
{
    if (count_out == NULL || (offsets_out == NULL && capacity > 0U)) {
        return CALL_STACK_STATUS_INVALID_ARGUMENT;
    }
    void *frames[CALL_STACK_MAX_FRAMES];
    const int read = backtrace(frames, (int)CALL_STACK_MAX_FRAMES);
    const size_t frame_count = read > 0 ? (size_t)read : 0U;
    const uintptr_t start = (uintptr_t)__executable_start;
    const uintptr_t end = (uintptr_t)etext;
    size_t count = 0U;
    size_t skipped = 0U;
    for (size_t index =
             find_caller_frame(frames, frame_count, (uintptr_t)__builtin_return_address(0));
         index < frame_count && count < capacity; ++index) {
        const uintptr_t address = (uintptr_t)frames[index];
        if (address < start || address >= end) {
            continue;
        }
        if (skipped < skip) {
            ++skipped;
        } else {
            offsets_out[count] = (uint64_t)(address - start);
            ++count;
        }
    }
    *count_out = count;
    return CALL_STACK_STATUS_OK;
}
