#ifndef ZEPHYR_SETTINGS_COMPAT_ZEPHYR_KERNEL_H
#define ZEPHYR_SETTINGS_COMPAT_ZEPHYR_KERNEL_H

/* The parts of Zephyr's kernel header that FCB uses: its mutex, and the headers that the kernel
 * header pulls in. The host runs the store from one thread, so the mutex only counts how often it
 * is held and asserts that every unlock matches a lock. */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/sys/__assert.h>
#include <zephyr/sys/util.h>
#include <zephyr/toolchain.h>

typedef int k_timeout_t;

#define K_FOREVER (-1)

struct k_mutex {
    unsigned int lock_count;
};

static inline int k_mutex_init(struct k_mutex *mutex)
{
    mutex->lock_count = 0U;
    return 0;
}

static inline int k_mutex_lock(struct k_mutex *mutex, k_timeout_t timeout)
{
    (void)timeout;
    mutex->lock_count += 1U;
    return 0;
}

static inline int k_mutex_unlock(struct k_mutex *mutex)
{
    __ASSERT_NO_MSG(mutex->lock_count > 0U);
    mutex->lock_count -= 1U;
    return 0;
}

#endif
