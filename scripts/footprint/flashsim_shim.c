/* Device interface of the static footprint build. The ports of the libraries call the flashsim
 * functions; the build links these stubs in their place, so each library links without the host
 * simulator. Every request succeeds and nothing is stored. The stubs are linked into the footprint
 * build but are not counted in any measured size. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flashsim/flashsim.h"

enum fsim_status fsim_read(struct fsim_device *device, size_t address_bytes, uint8_t *buffer,
                           size_t length_bytes)
{
    (void)device;
    (void)address_bytes;
    (void)buffer;
    (void)length_bytes;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_program(struct fsim_device *device, size_t address_bytes,
                              const uint8_t *buffer, size_t length_bytes)
{
    (void)device;
    (void)address_bytes;
    (void)buffer;
    (void)length_bytes;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_erase_sector(struct fsim_device *device, size_t sector_index)
{
    (void)device;
    (void)sector_index;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_reopen(struct fsim_device *device)
{
    (void)device;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_get_geometry(const struct fsim_device *device,
                                          struct fsim_geometry *geometry_out)
{
    (void)device;
    (void)geometry_out;
    return FSIM_STATUS_OK;
}

size_t fsim_device_get_program_page_bytes(const struct fsim_device *device)
{
    (void)device;
    return 0U;
}

enum fsim_status fsim_device_is_interrupted(const struct fsim_device *device, bool *interrupted_out)
{
    (void)device;
    *interrupted_out = false;
    return FSIM_STATUS_OK;
}
