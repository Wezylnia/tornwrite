#include <errno.h>
#include <stdbool.h>

#include <flashkv/lock_port.h>
#include <flashkv_zephyr/zephyr_lock.h>
#include <unity.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "posix_board_if.h"

/* The lock port of the Zephyr module on native_sim. The port takes and gives a k_mutex, which the
 * test initialises statically. A helper thread tries the mutex without waiting, which shows whether
 * the port holds it. A second helper holds the mutex for a while, which shows that the port waits
 * for it. The run ends with the status of the tests. */

#define HELPER_STACK_BYTES 2048U
#define HOLD_MS            50
#define HOLDER_START_MS    10

K_THREAD_STACK_DEFINE(helper_stack, HELPER_STACK_BYTES);
static struct k_thread helper_thread;
static K_MUTEX_DEFINE(shared_mutex);
static struct fkv_lock_port lock;
static volatile int helper_try_result;
static volatile bool helper_released;

void setUp(void)
{
    flashkv_zephyr_lock_port(&shared_mutex, &lock);
}

void tearDown(void)
{
}

/* Tries the mutex without waiting, and gives it up when the try succeeds. */
static void try_mutex_from_helper(void *first, void *second, void *third)
{
    ARG_UNUSED(first);
    ARG_UNUSED(second);
    ARG_UNUSED(third);
    helper_try_result = k_mutex_lock(&shared_mutex, K_NO_WAIT);
    if (helper_try_result == 0) {
        (void)k_mutex_unlock(&shared_mutex);
    }
}

/* Holds the mutex for HOLD_MS, records that it is released, and then gives the mutex up. */
static void hold_mutex_from_helper(void *first, void *second, void *third)
{
    ARG_UNUSED(first);
    ARG_UNUSED(second);
    ARG_UNUSED(third);
    (void)k_mutex_lock(&shared_mutex, K_FOREVER);
    k_msleep(HOLD_MS);
    helper_released = true;
    (void)k_mutex_unlock(&shared_mutex);
}

static void start_helper(k_thread_entry_t entry)
{
    (void)k_thread_create(&helper_thread, helper_stack, HELPER_STACK_BYTES, entry, NULL, NULL, NULL,
                          K_PRIO_PREEMPT(0), 0, K_NO_WAIT);
}

static void test_lock_port_acquire_keeps_another_thread_out_until_release(void)
{
    lock.acquire(lock.context);
    start_helper(try_mutex_from_helper);
    (void)k_thread_join(&helper_thread, K_FOREVER);
    TEST_ASSERT_EQUAL_INT(-EBUSY, helper_try_result);

    lock.release(lock.context);
    start_helper(try_mutex_from_helper);
    (void)k_thread_join(&helper_thread, K_FOREVER);
    TEST_ASSERT_EQUAL_INT(0, helper_try_result);
}

/* The helper holds the mutex when the port starts to wait, so the port returns only after the
 * helper has released it. */
static void test_lock_port_acquire_waits_for_the_thread_that_holds_the_mutex(void)
{
    helper_released = false;
    start_helper(hold_mutex_from_helper);
    k_msleep(HOLDER_START_MS);
    lock.acquire(lock.context);
    TEST_ASSERT_TRUE(helper_released);
    lock.release(lock.context);
    (void)k_thread_join(&helper_thread, K_FOREVER);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_lock_port_acquire_keeps_another_thread_out_until_release);
    RUN_TEST(test_lock_port_acquire_waits_for_the_thread_that_holds_the_mutex);
    const int failures = UNITY_END();
    printk(failures == 0 ? "lock-port: PASS\n" : "lock-port: FAIL tests\n");
    posix_exit(failures == 0 ? 0 : 1);
    return 0;
}
