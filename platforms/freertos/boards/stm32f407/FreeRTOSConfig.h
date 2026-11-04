#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

/* FreeRTOS for the STM32F407: a Cortex-M4 on its 16 MHz internal oscillator, the clock after reset,
 * with 4 priority bits, a tick of 1 kHz, and a heap of 32 KiB managed by heap_4. */

#include <stddef.h>

/* FreeRTOS names its configuration macros in lower camel case, so the naming check does not apply
 * to the definitions in this file. */
// NOLINTBEGIN(readability-identifier-naming)
#define configUSE_PREEMPTION                1
#define configUSE_IDLE_HOOK                 0
#define configUSE_TICK_HOOK                 0
#define configCPU_CLOCK_HZ                  (16000000UL)
#define configTICK_RATE_HZ                  (1000U)
#define configMAX_PRIORITIES                (5U)
#define configMINIMAL_STACK_SIZE            (128U)
#define configMAX_TASK_NAME_LEN             (12U)
#define configUSE_16_BIT_TICKS              0
#define configIDLE_SHOULD_YIELD             1
#define configUSE_MUTEXES                   1
#define configUSE_COUNTING_SEMAPHORES       0
#define configCHECK_FOR_STACK_OVERFLOW      0
#define INCLUDE_uxTaskGetStackHighWaterMark 1
#define configSUPPORT_STATIC_ALLOCATION     0
#define configSUPPORT_DYNAMIC_ALLOCATION    1
#define configTOTAL_HEAP_SIZE               ((size_t)(32U * 1024U))

/* Four priority bits: the kernel's interrupt priority is 15 and the highest priority that may call
 * the kernel from an interrupt is 5, both shifted into the top four bits of the priority byte. */
#define configPRIO_BITS                      4
#define configKERNEL_INTERRUPT_PRIORITY      240
#define configMAX_SYSCALL_INTERRUPT_PRIORITY 80

#define configASSERT(x)                                                                            \
    if ((x) == 0) {                                                                                \
        for (;;) {                                                                                 \
        }                                                                                          \
    }

#define INCLUDE_vTaskDelete 1
#define INCLUDE_vTaskDelay  1
// NOLINTEND(readability-identifier-naming)

#endif /* FREERTOS_CONFIG_H */
