#ifndef FLASHKV_SERIES_H
#define FLASHKV_SERIES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flashkv/flash_port.h"
#include "flashkv/status.h"
#include "flashkv/time_port.h"

/* The state of a time-series store on flash. The caller provides the storage. The store keeps its
 * flash port and its clock by value, so the context of each must outlive the store. */
struct fkv_series {
    struct fkv_flash_port port;
    struct fkv_time_port time;
    size_t slots_per_sector;
    size_t active_sector;
    size_t next_slot;
    uint32_t active_sector_sequence;
    uint32_t next_record_sequence;
    uint64_t newest_time_ms;
    bool has_active_sector;
};

/* Opens the series on the flash of port, stamped by the clock of time_port, and resumes it after
 * its last record. A sector whose header is torn is erased. The next append skips one slot after
 * the last non-empty slot of the active sector, and a valid last record is copied past the skipped
 * slot. When the active sector has no room for both, the next sector is started first. The
 * arguments must not be NULL. Returns FKV_INVALID_ARGUMENT when the program unit is 0 or above 16
 * bytes, or when the device has fewer than two sectors with a record slot. Returns FKV_FLASH_ERROR
 * when a read, an erase or a program fails. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_series_open(struct fkv_series *series,
                                                       const struct fkv_flash_port *port,
                                                       const struct fkv_time_port *time_port);

/* Appends a record of data_length bytes of data, stamped with the time that the clock reports. The
 * record goes into the next slot of the active sector, and the first sector starts when no sector
 * is active. Returns FKV_INVALID_ARGUMENT, and writes nothing, when data_length is above 64 bytes.
 * Returns the clock's error, and writes nothing, when the clock fails. Returns FKV_OUT_OF_ORDER,
 * and writes nothing, when the time is below the time of the newest record. When the active sector
 * has no free slot, the next sector of the ring is erased and becomes the active sector. Returns
 * FKV_FLASH_ERROR when a program or that erase fails; the programs before the failed one stay on
 * flash. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_series_append(struct fkv_series *series,
                                                         const uint8_t *data, size_t data_length);

#endif
