#ifndef PLATFORM_PROGRAMS_STACK_MARGIN_H
#define PLATFORM_PROGRAMS_STACK_MARGIN_H

#include <stdbool.h>
#include <stddef.h>

/* A task keeps its margin when a quarter of its stack stays free. */
#define STACK_MARGIN_FREE_DIVISOR 4U

/* Returns true when free_bytes, the least free space that a task's stack had, is at least
 * stack_bytes / STACK_MARGIN_FREE_DIVISOR, rounded down. stack_bytes is the size of the stack in
 * bytes. */
bool stack_margin_holds(size_t free_bytes, size_t stack_bytes);

#endif
