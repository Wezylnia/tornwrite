#include <stdint.h>

#include "board.h"

/* The semihosting operation that exits the program, and the reason that ends it as an application
 * exit. QEMU exits with status 0 when the program ends with this reason. */
#define SEMIHOSTING_SYS_EXIT         0x18U
#define SEMIHOSTING_APPLICATION_EXIT 0x20026U
#define SEMIHOSTING_RUN_TIME_ERROR   0x20000U

void semihosting_exit(uint32_t status)
{
    const uint32_t reason =
        status == 0U ? SEMIHOSTING_APPLICATION_EXIT : SEMIHOSTING_RUN_TIME_ERROR;

    /* On Cortex-M3 the SYS_EXIT operation takes its reason in r1 itself, not a pointer to it. */
    __asm volatile("mov r0, %0\n"
                   "mov r1, %1\n"
                   "bkpt 0xAB\n"
                   :
                   : "r"(SEMIHOSTING_SYS_EXIT), "r"(reason)
                   : "r0", "r1", "memory");
    for (;;) {
    }
}
