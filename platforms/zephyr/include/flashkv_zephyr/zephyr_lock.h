#ifndef FLASHKV_ZEPHYR_LOCK_H
#define FLASHKV_ZEPHYR_LOCK_H

#include <flashkv/lock_port.h>
#include <zephyr/kernel.h>

/* Fills lock_out with a lock port over mutex. The port's acquire waits until the calling thread
 * holds mutex, and its release gives mutex up. The caller initialises mutex before the first
 * acquire, and mutex must outlive the port, and neither argument may be NULL. */
void flashkv_zephyr_lock_port(struct k_mutex *mutex, struct fkv_lock_port *lock_out);

#endif
