/* Platform functions of the ESP32 FreeRTOS build, for the functions the ESP-IDF port calls: the
 * console ROM, the abort, the clock, the spinlock failure and the tick hook. */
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

uint32_t esp_clk_cpu_freq(void)
{
    return (uint32_t)CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ * HERTZ_PER_MEGAHERTZ;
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

/* The kernel calls the two hooks under the names that its configuration sets, so the asm labels of
 * the definitions give them those names. */
void tick_hook(void) __asm__("esp_vApplicationTickHook");
void tick_hook(void)
{
}

void idle_hook(void) __asm__("esp_vApplicationIdleHook");
void idle_hook(void)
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

    return (address >= ESP32_DATA_RAM_START_ADDRESS) && (address < ESP32_DATA_RAM_END_ADDRESS);
}

bool xPortCheckValidTCBMem(const void *pointer)
{
    return in_data_ram(pointer);
}

bool xPortcheckValidStackMem(const void *pointer)
{
    return in_data_ram(pointer);
}

/* The exception vectors of the Xtensa port call this panic under its own name. */
void exception_panic(void *frame) __asm__("_xt_panic");
void exception_panic(void *frame)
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
