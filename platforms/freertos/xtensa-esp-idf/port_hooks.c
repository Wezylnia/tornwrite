/* Platform functions of the ESP32 FreeRTOS build, for the functions the ESP-IDF port calls: the
 * console ROM, the abort, the clock, the spinlock failure and the tick hook. */
#include <stdbool.h>
#include <stdint.h>

#include <FreeRTOS.h>

#include "esp_rom_sys.h"
#include "esp_system.h"
#include "spinlock.h"

uint32_t esp_clk_cpu_freq(void)
{
    return 240000000U;
}

void esp_system_abort(const char *details)
{
    esp_rom_printf("abort: %s\n", details);
    for (;;) {
    }
}

void spinlock_deadlock(void)
{
    esp_rom_printf("spinlock: a held lock was taken again on one core\n");
    for (;;) {
    }
}

void esp_vApplicationTickHook(void)
{
}

void esp_vApplicationIdleHook(void)
{
}

/* The port's solicited task switch spills the register windows of the task it leaves. That spill is
 * not implemented, so the run stops here. */
void window_spill_from_switch_unsupported(void)
{
    esp_rom_printf("panic: a solicited task switch is not supported\n");
    for (;;) {
    }
}

/* The port asks for a yield of the core that makes the call. On one core that is the core that runs
 * the tasks, and the synchronous yield of the port performs the switch. */
void esp_crosscore_int_send_yield(int core_id)
{
    configASSERT(core_id == 0);
    vPortYield();
}

/* The task control blocks and the stacks live in data RAM. */
static bool in_data_ram(const void *pointer)
{
    const uintptr_t address = (uintptr_t)pointer;

    return (address >= 0x3FFB0000U) && (address < 0x40000000U);
}

bool xPortCheckValidTCBMem(const void *pointer)
{
    return in_data_ram(pointer);
}

bool xPortcheckValidStackMem(const void *pointer)
{
    return in_data_ram(pointer);
}

void _xt_panic(void *frame)
{
    (void)frame;
    esp_rom_printf("panic: exception\n");
    for (;;) {
    }
}

void xt_unhandled_exception(void *frame)
{
    (void)frame;
    esp_rom_printf("panic: unhandled exception\n");
    for (;;) {
    }
}

void __assert_func(const char *file, int line, const char *function, const char *expression)
{
    esp_rom_printf("assert: %s:%d %s: %s\n", file, line, function, expression);
    for (;;) {
    }
}
