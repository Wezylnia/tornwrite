#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <call_stack/call_stack.h>

/* Prints the offsets of one call stack captured in probe_inner, which probe_outer calls from main,
 * one per line in hexadecimal. tests/scripts/analysis/test_call_sites.py resolves them. Each caller
 * does work after its call, so that no call becomes a jump and every frame stays on the stack. */

#if defined(__GNUC__) || defined(__clang__)
#define PROBE_NOINLINE __attribute__((noinline))
#else
#define PROBE_NOINLINE
#endif

PROBE_NOINLINE static int probe_inner(void)
{
    uint64_t offsets[CALL_STACK_MAX_FRAMES];
    size_t count = 0U;

    if (call_stack_capture(0U, offsets, CALL_STACK_MAX_FRAMES, &count) != CALL_STACK_STATUS_OK) {
        return EXIT_FAILURE;
    }
    for (size_t index = 0U; index < count; ++index) {
        if (printf("0x%" PRIx64 "\n", offsets[index]) < 0) {
            return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
}

PROBE_NOINLINE static int probe_outer(void)
{
    const int status = probe_inner();
    return fflush(stdout) == 0 ? status : EXIT_FAILURE;
}

int main(void)
{
    const int status = probe_outer();
    return fflush(stdout) == 0 ? status : EXIT_FAILURE;
}
