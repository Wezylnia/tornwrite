/* Spinlock of the ESP32 FreeRTOS build. The build runs on one core, where the port masks the
 * interrupts around every critical section, so a spinlock is a flag that its holder sets and
 * clears. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    volatile uint32_t holder;
} spinlock_t;

#define SPINLOCK_FREE         0U
#define SPINLOCK_INITIALIZER  {.holder = SPINLOCK_FREE}
#define SPINLOCK_WAIT_FOREVER ((int32_t)-1)
#define SPINLOCK_NO_WAIT      ((int32_t)0)

/* Set when a task takes a lock that it already holds, which on one core could never be released. */
void spinlock_deadlock(void);

static inline void spinlock_initialize(spinlock_t *lock)
{
    lock->holder = SPINLOCK_FREE;
}

/* Takes the lock and returns true, or returns false when the lock is held and the timeout is zero.
 * A wait with no timeout on a held lock is a deadlock on one core, so it does not return. */
static inline bool spinlock_acquire(spinlock_t *lock, int32_t timeout_cycles)
{
    if (lock->holder != SPINLOCK_FREE) {
        if (timeout_cycles == SPINLOCK_WAIT_FOREVER) {
            spinlock_deadlock();
        }
        return false;
    }
    lock->holder = 1U;
    return true;
}

static inline void spinlock_release(spinlock_t *lock)
{
    lock->holder = SPINLOCK_FREE;
}
