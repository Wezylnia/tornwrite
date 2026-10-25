#include <stddef.h>
#include <stdint.h>

#include "board.h"

/* The symbols that the linker script places: the top of the stack, the initial values and the
 * destination of the data section, and the bounds of the zero-initialised section. */
extern uint32_t stack_top;
extern uint32_t data_load_start;
extern uint32_t data_start;
extern uint32_t data_end;
extern uint32_t bss_start;
extern uint32_t bss_end;

/* The handlers of the FreeRTOS port for the system exceptions it uses. The port defines them with
 * these names, so the naming check does not apply to them. */
// NOLINTBEGIN(readability-identifier-naming)
void vPortSVCHandler(void);
void xPortPendSVHandler(void);
void xPortSysTickHandler(void);
// NOLINTEND(readability-identifier-naming)

void reset_handler(void);
static void default_handler(void);

/* The vector table of a Cortex-M3: the initial stack pointer, and then the handlers of the reset,
 * the system exceptions and the reserved entries in the order of their vectors, from 1 to 15. */
struct vector_table {
    const void *initial_stack_pointer;
    void (*handlers[15])(void);
};

__attribute__((section(".isr_vector"), used)) const struct vector_table vectors = {
    .initial_stack_pointer = &stack_top,
    .handlers =
        {
            reset_handler,
            default_handler,
            default_handler,
            default_handler,
            default_handler,
            default_handler,
            NULL,
            NULL,
            NULL,
            NULL,
            vPortSVCHandler,
            default_handler,
            NULL,
            xPortPendSVHandler,
            xPortSysTickHandler,
        },
};

static void default_handler(void)
{
    for (;;) {
    }
}

/* Copies the initial values of the data section into RAM, clears the zero-initialised section, and
 * calls main. A return from main ends the run as a failure. The bounds are addresses that the
 * linker script defines, so they are compared as addresses. */
void reset_handler(void)
{
    const uint32_t *source = &data_load_start;
    uint32_t *destination = &data_start;

    // cppcheck-suppress comparePointers
    while (destination < &data_end) {
        *destination = *source;
        ++destination;
        ++source;
    }
    // cppcheck-suppress comparePointers
    for (destination = &bss_start; destination < &bss_end; ++destination) {
        *destination = 0U;
    }
    (void)main();
    semihosting_exit(1U);
}
