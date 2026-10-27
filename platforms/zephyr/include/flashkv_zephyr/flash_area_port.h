#ifndef FLASHKV_ZEPHYR_FLASH_AREA_PORT_H
#define FLASHKV_ZEPHYR_FLASH_AREA_PORT_H

#include <flashkv/flash_port.h>
#include <zephyr/storage/flash_map.h>

/* The flash port of the flashkv engine over a flash area of Zephyr's flash map: each erase page of
 * the area is one sector of the store, and the write block of the area's device is the program
 * unit. Reads, programs and erases go through flash_area_read, flash_area_write and
 * flash_area_erase, which refuse any call outside the area. */

enum flashkv_zephyr_status {
    FLASHKV_ZEPHYR_OK = 0,
    FLASHKV_ZEPHYR_INVALID_ARGUMENT = -1,
    /* The area's pages differ in size, the area does not end at a page boundary, or the device
     * reports no page at an offset of the area. */
    FLASHKV_ZEPHYR_UNSUPPORTED_GEOMETRY = -2
};

/* The context of a port: the area that it reads and writes. */
struct flashkv_zephyr_port {
    const struct flash_area *area;
};

/* Fills port_out with a port over area, whose context is state. state and the open area must
 * outlive every store that uses the port. Returns INVALID_ARGUMENT for a NULL argument and
 * UNSUPPORTED_GEOMETRY for an area that is not a whole number of pages of one size; port_out and
 * state are then unchanged. */
enum flashkv_zephyr_status flashkv_zephyr_port_from_area(struct flashkv_zephyr_port *state,
                                                         const struct flash_area *area,
                                                         struct fkv_flash_port *port_out);

#endif
