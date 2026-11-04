#include <stddef.h>
#include <stdint.h>

#include <FreeRTOS.h>
#include <portable.h>
#include <task.h>

#include "heap_first_fit.h"

/* The heap of the FreeRTOS kernel on the ESP32: the first-fit allocator of heap_first_fit.c over
 * one region, with the scheduler suspended for each operation. */

static struct heap_first_fit kernel_heap;

/* Sets up the kernel heap over the first region of the list. The list must end with a region of
 * size zero, and the heap uses the first region only. */
void vPortDefineHeapRegions(const HeapRegion_t *const regions)
{
    const enum heap_first_fit_status status =
        heap_first_fit_init(&kernel_heap, regions[0].pucStartAddress, regions[0].xSizeInBytes);

    configASSERT(status == HEAP_FIRST_FIT_OK);
}

void *pvPortMalloc(size_t size_bytes)
{
    void *pointer;

    vTaskSuspendAll();
    pointer = heap_first_fit_allocate(&kernel_heap, size_bytes);
    (void)xTaskResumeAll();
    return pointer;
}

void vPortFree(void *pointer)
{
    enum heap_first_fit_status status;

    vTaskSuspendAll();
    status = heap_first_fit_free(&kernel_heap, pointer);
    (void)xTaskResumeAll();
    configASSERT(status == HEAP_FIRST_FIT_OK);
}

size_t xPortGetFreeHeapSize(void)
{
    return heap_first_fit_free_bytes(&kernel_heap);
}

size_t xPortGetMinimumEverFreeHeapSize(void)
{
    return heap_first_fit_minimum_free_bytes(&kernel_heap);
}
