#include <flashkv_zephyr/zephyr_lock.h>
#include <zephyr/kernel.h>

/* The lock port over a k_mutex. acquire waits until the calling thread holds the mutex, and release
 * gives it up. */

static void mutex_take(void *context)
{
    /* K_FOREVER returns 0 once the thread holds the mutex, so a call that returns otherwise is
     * repeated. */
    while (k_mutex_lock((struct k_mutex *)context, K_FOREVER) != 0) {
    }
}

static void mutex_give(void *context)
{
    /* An unlock fails only in a thread that does not hold the mutex, and the engine gives only a
     * mutex that it took. */
    (void)k_mutex_unlock((struct k_mutex *)context);
}

void flashkv_zephyr_lock_port(struct k_mutex *mutex, struct fkv_lock_port *lock_out)
{
    lock_out->context = mutex;
    lock_out->acquire = mutex_take;
    lock_out->release = mutex_give;
}
