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
 * its last record. The open writes only these: it erases a sector whose header is torn; it erases a
 * valid active sector that holds no record, and programs its header again with the same sequence
 * number; it copies the last valid record past the skipped slot, and when the active sector has no
 * room for both, it starts the next sector first and copies into that sector's slot 0. When the
 * last record is a copy that an earlier open wrote, the open writes nothing, and the next append
 * skips one slot after that copy. The arguments must not be NULL. Returns FKV_INVALID_ARGUMENT, and
 * writes nothing, when the program unit is 0 or above 16 bytes, when the device has fewer than two
 * sectors with a record slot, or when the clock port has no clock function. Returns FKV_FLASH_ERROR
 * when a read, an erase or a program fails. */
FKV_WARN_UNUSED_RESULT enum fkv_status fkv_series_open(struct fkv_series *series,
                                                       const struct fkv_flash_port *port,
                                                       const struct fkv_time_port *time_port);

/* Returns the time of the newest record of the series: the time that the newest record was appended
 * with, or the time that an open read from flash. Returns 0 when the series holds no record. The
 * series must not be NULL. */
uint64_t fkv_series_newest_time_ms(const struct fkv_series *series);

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

/* A reader's place in a series: the sector sequence number and the slot where the next read starts,
 * and the sequence number of the last record that a read returned. A cursor with zeros starts at
 * the oldest record. */
struct fkv_series_cursor {
    uint32_t sector_sequence;
    size_t slot;
    uint32_t last_sequence;
    bool has_last;
};

/* A record that fkv_series_read_next returns. Its data is copied into the caller's buffer. */
struct fkv_series_entry {
    uint32_t sequence;
    uint64_t timestamp_ms;
    size_t data_length;
};

/* Reads the next record after the cursor whose timestamp is at least cutoff_ms, and moves the
 * cursor past it. cutoff_ms is the retention cutoff of the read, from
 * fkv_series_time_retention_cutoff, and zero keeps every record. The data of the record is copied
 * into data_out, which holds data_capacity bytes. Records come in sequence order, and a record
 * whose sequence number the cursor has passed is not returned again. Returns FKV_OK with the record
 * in entry_out. Returns FKV_NOT_FOUND when no record after the cursor is left, and leaves the
 * cursor unchanged, so a record appended later is returned. Returns FKV_BUFFER_TOO_SMALL, and
 * leaves the cursor unchanged, when data_capacity is below the data length of the next record.
 * Returns FKV_FLASH_ERROR when a read fails. */
FKV_WARN_UNUSED_RESULT enum fkv_status
fkv_series_read_next(const struct fkv_series *series, struct fkv_series_cursor *cursor,
                     uint64_t cutoff_ms, struct fkv_series_entry *entry_out, uint8_t *data_out,
                     size_t data_capacity);

/* Returns the retention cutoff for a read at now_ms with a retention period of retention_ms. A read
 * keeps a record when its timestamp is at least the cutoff, so the caller passes the cutoff as
 * cutoff_ms of fkv_series_read_next. Returns 0, which keeps every record, when retention_ms is 0
 * and when the period reaches back past time 0. */
uint64_t fkv_series_time_retention_cutoff(uint64_t now_ms, uint64_t retention_ms);

#endif
