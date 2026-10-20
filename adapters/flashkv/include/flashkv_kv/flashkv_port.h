#ifndef FLASHKV_KV_FLASHKV_PORT_H
#define FLASHKV_KV_FLASHKV_PORT_H

#include <stdbool.h>

#include <flashkv/flash_port.h>
#include <flashsim/flashsim.h>

/* Binds a flashsim device to the engine's flash port. Reads, programs and erases through the port
 * are the device's own operations, so both paths see the same flash. The port borrows the device,
 * which must outlive every call through it. Returns false for a NULL device or output, or when the
 * device geometry cannot be read. */
bool flashkv_port_from_device(struct fsim_device *device, struct fkv_flash_port *port_out);

#endif
