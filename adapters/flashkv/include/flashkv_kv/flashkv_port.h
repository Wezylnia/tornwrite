#ifndef FLASHKV_KV_FLASHKV_PORT_H
#define FLASHKV_KV_FLASHKV_PORT_H

#include <flashkv/flash_port.h>
#include <flashsim/flashsim.h>

#if defined(__GNUC__) || defined(__clang__)
#define FLASHKV_KV_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define FLASHKV_KV_WARN_UNUSED_RESULT
#endif

/* Result of a flashkv adapter call. */
enum flashkv_kv_status {
    FLASHKV_KV_STATUS_OK = 0,
    FLASHKV_KV_STATUS_INVALID_ARGUMENT = -1,
    FLASHKV_KV_STATUS_NO_MEMORY = -2,
    FLASHKV_KV_STATUS_ENGINE_ERROR = -3
};

/* Binds a flashsim device to the engine's flash port. Reads, programs and erases through the port
 * are the device's own operations, so both paths see the same flash. The engine reads byte ranges
 * at any offset, so the device must read one byte at a time. The port borrows the device, which
 * must outlive every call through it. Returns INVALID_ARGUMENT, leaving port_out unchanged, for a
 * NULL device or output, for a device whose read unit is not one byte, or when the device geometry
 * cannot be read. */
FLASHKV_KV_WARN_UNUSED_RESULT enum flashkv_kv_status
flashkv_port_from_device(struct fsim_device *device, struct fkv_flash_port *port_out);

#endif
