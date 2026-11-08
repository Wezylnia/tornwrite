/* Platform functions of the ESP32 FreeRTOS build, which the ESP-IDF port and the kernel call: the
 * clock, the abort and the assertion handler, the exception handlers, the spinlock failure, the
 * cross-core yield, the idle and tick hooks, the stack and task memory checks, and the failure of
 * an unsupported task switch. */
#include <stdbool.h>
#include <stdint.h>

#include <FreeRTOS.h>

#include "esp_rom_sys.h"
#include "esp_system.h"
#include "sdkconfig.h"
#include "spinlock.h"

#define HERTZ_PER_MEGAHERTZ          1000000U
#define ESP32_DATA_RAM_START_ADDRESS 0x3FFB0000U
#define ESP32_DATA_RAM_END_ADDRESS   0x40000000U
/* The word index of the saved a1 in an exception frame, which starts with XT_STK_EXIT, PC, PS and
 * A0. */
#define EXCEPTION_FRAME_A1_WORD 4U

/* Implements the clock interface of ESP-IDF, so it keeps the name that the port calls. */
uint32_t esp_clk_cpu_freq(void)
{
    return (uint32_t)CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ * HERTZ_PER_MEGAHERTZ;
}

/* Implements the abort interface of ESP-IDF, so it keeps the name that the port calls. */
void esp_system_abort(const char *details)
{
    esp_rom_printf("abort: %s\n", details);
    for (;;) {
    }
}

/* Implements the ESP-IDF spinlock failure interface, so it keeps the name the port calls. */
void spinlock_deadlock(void)
{
    esp_rom_printf("spinlock: a held lock was taken again on one core\n");
    for (;;) {
    }
}

/* Implements the kernel's tick hook under the name that the kernel configuration sets. */
// NOLINTNEXTLINE(readability-identifier-naming)
void esp_vApplicationTickHook(void)
{
}

/* Implements the kernel's idle hook under the name that the kernel configuration sets. */
// NOLINTNEXTLINE(readability-identifier-naming)
void esp_vApplicationIdleHook(void)
{
}

/* Called by core_hal.S under this name, so it keeps the name of that call. */
void window_spill_from_switch_unsupported(void)
{
    esp_rom_printf("panic: a solicited task switch is not supported\n");
    for (;;) {
    }
}

/* Implements the ESP-IDF cross-core yield interface, so it keeps the name the port calls. */
void esp_crosscore_int_send_yield(int core_id)
{
    configASSERT(core_id == 0);
    vPortYield();
}

/* The task control blocks and the stacks live in data RAM. */
static bool in_data_ram(const void *pointer)
{
    const uintptr_t address = (uintptr_t)pointer;

    return (address >= ESP32_DATA_RAM_START_ADDRESS) && (address < ESP32_DATA_RAM_END_ADDRESS);
}

/* Implements the kernel's TCB memory check, so it keeps the name that the kernel calls. */
bool xPortCheckValidTCBMem(const void *pointer)
{
    return in_data_ram(pointer);
}

/* Implements the kernel's stack memory check, so it keeps the name that the kernel calls. */
bool xPortcheckValidStackMem(const void *pointer)
{
    return in_data_ram(pointer);
}

/* The vectors call _xt_panic, a reserved C name, so the C name is exception_panic. */
void exception_panic(void *frame) __asm__("_xt_panic");
void exception_panic(void *frame)
{
    (void)frame;
    esp_rom_printf("panic: exception\n");
    for (;;) {
    }
}

/* The Xtensa exception table refers to this function by name, so it keeps that name. It prints the
 * cause, the address and the stack pointer of the exception: the cause and the address are read
 * from EXCCAUSE and EPC1, and the stack pointer is the saved a1 of the frame. */
void xt_unhandled_exception(const void *frame)
{
    const uint32_t *saved = (const uint32_t *)frame;
    uint32_t cause = 0U;
    uint32_t pc = 0U;

    __asm__ volatile("rsr %0, exccause" : "=a"(cause));
    __asm__ volatile("rsr %0, epc1" : "=a"(pc));
    esp_rom_printf("panic: unhandled exception %u at 0x%08x, stack pointer 0x%08x\n",
                   (unsigned)cause, (unsigned)pc, (unsigned)saved[EXCEPTION_FRAME_A1_WORD]);
    for (;;) {
    }
}

/* The reserved name __assert_func is the asm label of assert_failure, the C name. */
void assert_failure(const char *file, int line, const char *function,
                    const char *expression) __asm__("__assert_func");
void assert_failure(const char *file, int line, const char *function, const char *expression)
{
    esp_rom_printf("assert: %s:%d %s: %s\n", file, line, function, expression);
    for (;;) {
    }
}
