#ifndef ZEPHYR_SETTINGS_KV_SETTINGS_FLASH_H
#define ZEPHYR_SETTINGS_KV_SETTINGS_FLASH_H

#include <stdbool.h>
#include <stddef.h>

#include <flashsim/flashsim.h>
#include <setjmp.h>
#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>

/* The flash device of the adapter: the simulated flash, its layout, the driver parameters that FCB
 * reads, and the one flash area of the device, which covers all of it. The adapter embeds one and
 * never copies it, because the flash area refers back to it. */
struct device {
    struct fsim_device *flash;
    size_t sector_size_bytes;
    size_t sector_count;
    struct flash_parameters parameters;
    struct flash_area area;
    /* The reads of the library call in progress, where a read past the budget returns, and whether
     * that read stopped the call with its address and length. `call_return` is NULL between calls.
     */
    size_t reads_in_call;
    jmp_buf *call_return;
    bool stalled;
    size_t stalled_address_bytes;
    size_t stalled_length_bytes;
};

/* The reads that one library call of the adapter may make. A call that makes more reads has not
 * ended in the model: the walks of FCB then loop on a read that is refused, so the call is stopped
 * at the read that exceeds this bound. The bound is about thirteen times the largest number of
 * reads that one call makes in the adapter's tests, which is 1181895 reads, a put into a full
 * store. */
#define SETTINGS_FLASH_READ_BUDGET_PER_CALL 16000000U

enum settings_flash_call_status {
    SETTINGS_FLASH_CALL_OK = 0,
    SETTINGS_FLASH_CALL_BUDGET_EXCEEDED = -1
};

/* Fills `device_out` for `flash`, which the device borrows, and returns true. Returns false, and
 * leaves `device_out` unchanged, for a NULL argument, a flash whose read unit is not one byte, or a
 * geometry that cannot be read. */
bool settings_flash_device_init(struct fsim_device *flash, struct device *device_out);

/* Makes `device` the flash that the flash areas open. Returns false, and binds nothing, while
 * another device is bound. */
bool settings_flash_bind(struct device *device);

/* Releases the binding when `device` is the bound device; otherwise does nothing. */
void settings_flash_unbind(const struct device *device);

/* Runs `call(context)` on `device` with the read budget of one library call. Returns OK when the
 * call returns. Returns BUDGET_EXCEEDED when a read of the call would be past the budget: that read
 * is not made, the call is abandoned at it, and the device keeps the address and length of the
 * read. Reads outside a call are not counted. */
enum settings_flash_call_status settings_flash_run_call(struct device *device,
                                                        void (*call)(void *context), void *context);

#endif
