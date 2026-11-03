#include "flashkv/series.h"

#include "codec.h"
#include "format.h"
#include "series_format.h"
#include "series_time.h"

/* The largest program unit that the series accepts, in bytes. */
#define FKV_SERIES_MAX_PROGRAM_UNIT_BYTES 16U
/* Bytes of the buffer for a sector header as it is programmed: the header rounded up to the program
 * unit, which adds less than one unit. */
#define FKV_SERIES_HEADER_BUFFER_BYTES                                                             \
    (FKV_SERIES_SECTOR_HEADER_BYTES + FKV_SERIES_MAX_PROGRAM_UNIT_BYTES - 1U)
/* Bytes of the buffer for a record slot as it is programmed: the slot rounded up to the program
 * unit, which adds less than one unit. */
#define FKV_SERIES_SLOT_BUFFER_BYTES                                                               \
    (FKV_SERIES_RECORD_HEADER_BYTES + FKV_SERIES_MAX_DATA_BYTES +                                  \
     FKV_SERIES_MAX_PROGRAM_UNIT_BYTES - 1U)
/* The value of an erased flash byte. */
#define FKV_SERIES_ERASED_BYTE 0xFFU

/* How a sector header reads: erased, a valid header, or bytes that do not parse. */
enum series_header_kind { SERIES_HEADER_ERASED, SERIES_HEADER_VALID, SERIES_HEADER_TORN };

/* What the open learns from the flash. The last non-empty slot of the active sector is kept with
 * its bytes, so that its record can be copied without reading the slot again. */
struct series_scan {
    size_t active_sector;
    uint64_t newest_time_ms;
    size_t last_slot;
    uint64_t last_time_ms;
    size_t last_data_length;
    /* The sector before the active one, the newest valid record of the active sector before its
     * last non-empty slot, and the newest valid record of the sector before the active one. */
    size_t previous_sector;
    uint32_t active_sector_sequence;
    uint32_t newest_sequence;
    uint32_t last_sequence;
    uint32_t valid_before_last_sequence;
    uint32_t previous_newest_sequence;
    bool has_valid_sector;
    bool has_records;
    bool has_last_slot;
    bool last_slot_valid;
    bool has_valid_before_last;
    bool has_previous_sector;
    bool previous_has_records;
    uint8_t last_slot_bytes[FKV_SERIES_SLOT_BUFFER_BYTES];
};

/* Maps the result of a port call to the status of the engine. */
static enum fkv_status status_of_port(enum fkv_port_status port_status)
{
    return port_status == FKV_PORT_OK ? FKV_OK : FKV_FLASH_ERROR;
}

/* Returns the bytes that a sector header occupies on flash: the header rounded up to the program
 * unit. */
static size_t programmed_header_bytes(size_t program_unit_bytes)
{
    return fkv_round_up(FKV_SERIES_SECTOR_HEADER_BYTES, program_unit_bytes);
}

/* Returns the byte address of record slot index of sector on the device of port. */
static size_t slot_address_bytes(const struct fkv_flash_port *port, size_t sector, size_t index)
{
    return (sector * port->sector_size_bytes) + programmed_header_bytes(port->program_unit_bytes) +
           (index * fkv_series_slot_bytes(port->program_unit_bytes));
}

/* Returns true when the slot_bytes bytes at slot are all erased. */
static bool series_slot_is_erased(const uint8_t *slot, size_t slot_bytes)
{
    for (size_t index = 0U; index < slot_bytes; ++index) {
        if (slot[index] != FKV_SERIES_ERASED_BYTE) {
            return false;
        }
    }
    return true;
}

/* Reads the header of sector and classifies it. sequence_out is set only for a valid header. */
static enum fkv_status read_sector_header(const struct fkv_flash_port *port, size_t sector,
                                          enum series_header_kind *kind_out, uint32_t *sequence_out)
{
    uint8_t header[FKV_SERIES_SECTOR_HEADER_BYTES];
    struct fkv_series_sector_header parsed = {0U};
    const enum fkv_status status = status_of_port(
        port->read(port->context, sector * port->sector_size_bytes, header, sizeof(header)));

    if (status != FKV_OK) {
        return status;
    }
    if (fkv_series_sector_header_is_erased(header)) {
        *kind_out = SERIES_HEADER_ERASED;
    } else if (fkv_series_sector_header_parse(header, &parsed)) {
        *kind_out = SERIES_HEADER_VALID;
        *sequence_out = parsed.sequence;
    } else {
        *kind_out = SERIES_HEADER_TORN;
    }
    return FKV_OK;
}

/* Returns true when a valid sector with sector_sequence is newer than the active sector of scan. */
static bool is_newer_valid_sector(const struct series_scan *scan, uint32_t sector_sequence)
{
    return !scan->has_valid_sector || sector_sequence > scan->active_sector_sequence;
}

/* Erases the sector when its header is torn. Records the sector as the active one when its header
 * is valid and newer than the active sector of scan. */
static enum fkv_status repair_sector(const struct fkv_flash_port *port, size_t sector,
                                     struct series_scan *scan)
{
    enum series_header_kind kind = SERIES_HEADER_ERASED;
    uint32_t sequence = 0U;
    const enum fkv_status status = read_sector_header(port, sector, &kind, &sequence);

    if (status != FKV_OK) {
        return status;
    }
    if (kind == SERIES_HEADER_TORN) {
        return status_of_port(port->erase(port->context, sector));
    }
    if (kind == SERIES_HEADER_VALID && is_newer_valid_sector(scan, sequence)) {
        scan->has_valid_sector = true;
        scan->active_sector = sector;
        scan->active_sector_sequence = sequence;
    }
    return FKV_OK;
}

/* Erases every sector whose header is torn, and records the valid sector with the newest sector
 * sequence number as the active sector. */
static enum fkv_status repair_sectors(const struct fkv_flash_port *port, struct series_scan *scan)
{
    for (size_t sector = 0U; sector < port->sector_count; ++sector) {
        const enum fkv_status status = repair_sector(port, sector, scan);

        if (status != FKV_OK) {
            return status;
        }
    }
    return FKV_OK;
}

/* Folds one slot of a valid sector into scan. An erased slot is empty. A slot that parses is valid,
 * and any other slot is torn and counts as used. */
static void note_slot(struct series_scan *scan, size_t sector, size_t index, const uint8_t *slot,
                      size_t slot_bytes)
{
    struct fkv_series_record record = {0};
    bool valid = false;

    if (series_slot_is_erased(slot, slot_bytes)) {
        return;
    }
    valid = fkv_series_record_parse(slot, slot_bytes, &record);
    if (valid && (!scan->has_records || record.sequence > scan->newest_sequence)) {
        scan->has_records = true;
        scan->newest_sequence = record.sequence;
        scan->newest_time_ms = record.timestamp_ms;
    }
    if (sector == scan->active_sector) {
        if (scan->has_last_slot && scan->last_slot_valid) {
            scan->has_valid_before_last = true;
            scan->valid_before_last_sequence = scan->last_sequence;
        }
        scan->has_last_slot = true;
        scan->last_slot = index;
        scan->last_slot_valid = valid;
        scan->last_sequence = record.sequence;
        scan->last_time_ms = record.timestamp_ms;
        scan->last_data_length = record.data_length;
        fkv_copy_bytes(scan->last_slot_bytes, slot, slot_bytes);
    }
    if (valid && scan->has_previous_sector && sector == scan->previous_sector &&
        (!scan->previous_has_records || record.sequence > scan->previous_newest_sequence)) {
        scan->previous_has_records = true;
        scan->previous_newest_sequence = record.sequence;
    }
}

/* Reads every slot of the sector once and folds each slot into scan. */
static enum fkv_status scan_sector_slots(const struct fkv_series *series, size_t sector,
                                         struct series_scan *scan)
{
    uint8_t slot[FKV_SERIES_SLOT_BUFFER_BYTES];
    const size_t slot_bytes = fkv_series_slot_bytes(series->port.program_unit_bytes);

    for (size_t index = 0U; index < series->slots_per_sector; ++index) {
        const enum fkv_status status = status_of_port(
            series->port.read(series->port.context,
                              slot_address_bytes(&series->port, sector, index), slot, slot_bytes));

        if (status != FKV_OK) {
            return status;
        }
        note_slot(scan, sector, index, slot, slot_bytes);
    }
    return FKV_OK;
}

/* Reads the header of the sector and, when it is valid, folds every slot of the sector into scan.
 */
static enum fkv_status scan_sector_at_open(const struct fkv_series *series, size_t sector,
                                           struct series_scan *scan)
{
    enum series_header_kind kind = SERIES_HEADER_ERASED;
    uint32_t sequence = 0U;
    const enum fkv_status status = read_sector_header(&series->port, sector, &kind, &sequence);

    if (status != FKV_OK || kind != SERIES_HEADER_VALID) {
        return status;
    }
    if (scan->has_valid_sector && sector != scan->active_sector &&
        sequence + 1U == scan->active_sector_sequence) {
        scan->has_previous_sector = true;
        scan->previous_sector = sector;
    }
    return scan_sector_slots(series, sector, scan);
}

/* Reads every slot of every valid sector once and folds each slot into scan. */
static enum fkv_status scan_valid_sectors(const struct fkv_series *series, struct series_scan *scan)
{
    for (size_t sector = 0U; sector < series->port.sector_count; ++sector) {
        const enum fkv_status status = scan_sector_at_open(series, sector, scan);

        if (status != FKV_OK) {
            return status;
        }
    }
    return FKV_OK;
}

/* Encodes a record with the given sequence number, timestamp and data into slot, and pads the slot
 * with erased bytes to the slot size of the program unit. Writes nothing and returns
 * FKV_INVALID_ARGUMENT when the data is too long. */
static enum fkv_status encode_slot(const struct fkv_series *series, uint32_t sequence,
                                   uint64_t time_ms, const uint8_t *data, size_t data_length,
                                   uint8_t *slot)
{
    const struct fkv_series_record record = {
        .sequence = sequence, .timestamp_ms = time_ms, .data = data, .data_length = data_length};
    enum fkv_status status = fkv_series_record_encode(&record, slot);
    size_t record_bytes = 0U;
    size_t slot_bytes = 0U;

    if (status != FKV_OK) {
        return status;
    }
    record_bytes = fkv_series_record_size_bytes(data_length);
    slot_bytes = fkv_series_slot_bytes(series->port.program_unit_bytes);
    fkv_fill_bytes(&slot[record_bytes], FKV_SERIES_ERASED_BYTE, slot_bytes - record_bytes);
    return FKV_OK;
}

/* Erases the active sector, then programs its header with sequence. The erase comes first, so the
 * header never programs over bits that a torn program left. */
static enum fkv_status erase_and_program_header(const struct fkv_series *series, uint32_t sequence)
{
    uint8_t header[FKV_SERIES_HEADER_BUFFER_BYTES];
    const struct fkv_series_sector_header sector = {.sequence = sequence};
    const size_t header_bytes = programmed_header_bytes(series->port.program_unit_bytes);
    enum fkv_status status =
        status_of_port(series->port.erase(series->port.context, series->active_sector));

    if (status != FKV_OK) {
        return status;
    }
    fkv_series_sector_header_encode(&sector, header);
    fkv_fill_bytes(&header[FKV_SERIES_SECTOR_HEADER_BYTES], FKV_SERIES_ERASED_BYTE,
                   header_bytes - FKV_SERIES_SECTOR_HEADER_BYTES);
    return status_of_port(series->port.program(
        series->port.context, series->active_sector * series->port.sector_size_bytes, header,
        header_bytes));
}

/* Starts the next sector: erases the active sector, programs its header with the next sector
 * sequence number, and makes that sector the active one. */
static enum fkv_status start_sector(struct fkv_series *series)
{
    const enum fkv_status status =
        erase_and_program_header(series, series->active_sector_sequence + 1U);

    if (status != FKV_OK) {
        return status;
    }
    series->active_sector_sequence += 1U;
    series->next_slot = 0U;
    series->has_active_sector = true;
    return FKV_OK;
}

/* Programs the encoded slot at the next slot of the active sector. */
static enum fkv_status program_slot(const struct fkv_series *series, const uint8_t *slot)
{
    const size_t slot_bytes = fkv_series_slot_bytes(series->port.program_unit_bytes);

    return status_of_port(series->port.program(
        series->port.context,
        slot_address_bytes(&series->port, series->active_sector, series->next_slot), slot,
        slot_bytes));
}

/* Makes the sector after the active one of the ring the active sector. That sector held the oldest
 * records. It is erased when its header is started. */
static void rotate_to_next_sector(struct fkv_series *series)
{
    series->active_sector = (series->active_sector + 1U) % series->port.sector_count;
    series->has_active_sector = false;
}

/* Writes a copy of the last valid record of the active sector into the next slot, with its sequence
 * number and timestamp. */
static enum fkv_status copy_last_record(struct fkv_series *series, const struct series_scan *scan)
{
    uint8_t slot[FKV_SERIES_SLOT_BUFFER_BYTES];
    const uint8_t *data = &scan->last_slot_bytes[FKV_SERIES_RECORD_HEADER_BYTES];
    enum fkv_status status = encode_slot(series, scan->last_sequence, scan->last_time_ms, data,
                                         scan->last_data_length, slot);

    if (status != FKV_OK) {
        return status;
    }
    status = program_slot(series, slot);
    if (status != FKV_OK) {
        return status;
    }
    series->next_slot += 1U;
    return FKV_OK;
}

/* Starts the next sector, because the active sector has no room for the skipped slot and the copy.
 * The copy of the last valid record, if there is one, goes into slot 0 of that sector. */
static enum fkv_status start_next_sector_at_open(struct fkv_series *series,
                                                 const struct series_scan *scan)
{
    enum fkv_status status = FKV_OK;

    rotate_to_next_sector(series);
    status = start_sector(series);
    if (status != FKV_OK) {
        return status;
    }
    if (scan->last_slot_valid) {
        return copy_last_record(series, scan);
    }
    return FKV_OK;
}

/* Returns true when the last non-empty slot of the active sector is a copy that an earlier open
 * wrote: a valid record whose sequence number equals that of the newest valid record before it in
 * the active sector, with the torn slots between them skipped. When the last slot is slot 0, the
 * newest valid record of the sector before the active one is compared instead. */
static bool last_slot_is_copy(const struct series_scan *scan)
{
    if (!scan->has_last_slot || !scan->last_slot_valid) {
        return false;
    }
    if (scan->last_slot > 0U) {
        return scan->has_valid_before_last &&
               scan->valid_before_last_sequence == scan->last_sequence;
    }
    return scan->has_previous_sector && scan->previous_has_records &&
           scan->previous_newest_sequence == scan->last_sequence;
}

/* Sets the state of the series from the scan. A last record that is a copy is kept, and the next
 * append skips one slot after it. Otherwise the next append skips one slot after the last non-empty
 * slot of the active sector, and a valid last record is copied past the skipped slot. A valid
 * active sector with no non-empty slot is erased and its header is programmed again, so its appends
 * start at slot 0. */
static enum fkv_status restore_state(struct fkv_series *series, const struct series_scan *scan)
{
    enum fkv_status status = FKV_OK;

    series->active_sector = scan->active_sector;
    series->active_sector_sequence = scan->active_sector_sequence;
    series->has_active_sector = scan->has_valid_sector;
    series->next_slot = 0U;
    series->next_record_sequence = scan->has_records ? scan->newest_sequence + 1U : 1U;
    series->newest_time_ms = scan->has_records ? scan->newest_time_ms : 0U;
    if (!scan->has_last_slot) {
        if (!scan->has_valid_sector) {
            return FKV_OK;
        }
        return erase_and_program_header(series, scan->active_sector_sequence);
    }
    if (last_slot_is_copy(scan)) {
        series->next_slot = scan->last_slot + 2U < series->slots_per_sector
                                ? scan->last_slot + 2U
                                : series->slots_per_sector;
        return FKV_OK;
    }
    if (scan->last_slot + 1U >= series->slots_per_sector ||
        (scan->last_slot_valid && scan->last_slot + 2U >= series->slots_per_sector)) {
        return start_next_sector_at_open(series, scan);
    }
    series->next_slot = scan->last_slot + 2U;
    if (scan->last_slot_valid) {
        status = copy_last_record(series, scan);
    }
    return status;
}

enum fkv_status fkv_series_open(struct fkv_series *series, const struct fkv_flash_port *port,
                                const struct fkv_time_port *time_port)
{
    struct series_scan scan = {0};
    size_t slots_per_sector = 0U;
    enum fkv_status status = FKV_OK;

    if (port->program_unit_bytes == 0U ||
        port->program_unit_bytes > FKV_SERIES_MAX_PROGRAM_UNIT_BYTES) {
        return FKV_INVALID_ARGUMENT;
    }
    slots_per_sector =
        fkv_series_slots_per_sector(port->sector_size_bytes, port->program_unit_bytes);
    if (fkv_series_guaranteed_capacity(port->sector_count, slots_per_sector) == 0U) {
        return FKV_INVALID_ARGUMENT;
    }
    if (time_port->now_ms == NULL) {
        return FKV_INVALID_ARGUMENT;
    }
    series->port = *port;
    series->time = *time_port;
    series->slots_per_sector = slots_per_sector;
    status = repair_sectors(&series->port, &scan);
    if (status != FKV_OK) {
        return status;
    }
    status = scan_valid_sectors(series, &scan);
    if (status != FKV_OK) {
        return status;
    }
    return restore_state(series, &scan);
}

enum fkv_status fkv_series_append(struct fkv_series *series, const uint8_t *data,
                                  size_t data_length)
{
    uint8_t slot[FKV_SERIES_SLOT_BUFFER_BYTES];
    uint64_t time_ms = 0U;
    enum fkv_status status = fkv_series_time_now(&series->time, &time_ms);

    if (status != FKV_OK) {
        return status;
    }
    status = fkv_series_time_check_append(series->newest_time_ms, time_ms);
    if (status != FKV_OK) {
        return status;
    }
    status = encode_slot(series, series->next_record_sequence, time_ms, data, data_length, slot);
    if (status != FKV_OK) {
        return status;
    }
    if (series->has_active_sector && series->next_slot == series->slots_per_sector) {
        rotate_to_next_sector(series);
    }
    if (!series->has_active_sector) {
        status = start_sector(series);
        if (status != FKV_OK) {
            return status;
        }
    }
    status = program_slot(series, slot);
    if (status != FKV_OK) {
        return status;
    }
    series->next_slot += 1U;
    series->next_record_sequence += 1U;
    series->newest_time_ms = time_ms;
    return FKV_OK;
}

uint64_t fkv_series_newest_time_ms(const struct fkv_series *series)
{
    return series->newest_time_ms;
}

/* Returns true when a valid sector with sequence is at least min_sequence, and is a closer
 * candidate than the best sector found so far. */
static bool is_closer_sector(bool found, uint32_t sequence, uint32_t best_sequence,
                             uint32_t min_sequence)
{
    return sequence >= min_sequence && (!found || sequence < best_sequence);
}

/* Finds the valid sector with the smallest sector sequence number that is at least min_sequence. */
static enum fkv_status find_next_valid_sector(const struct fkv_series *series,
                                              uint32_t min_sequence, size_t *sector_out,
                                              uint32_t *sequence_out, bool *found_out)
{
    enum series_header_kind kind = SERIES_HEADER_ERASED;
    uint32_t sequence = 0U;

    *found_out = false;
    for (size_t sector = 0U; sector < series->port.sector_count; ++sector) {
        const enum fkv_status status = read_sector_header(&series->port, sector, &kind, &sequence);

        if (status != FKV_OK) {
            return status;
        }
        if (kind == SERIES_HEADER_VALID &&
            is_closer_sector(*found_out, sequence, *sequence_out, min_sequence)) {
            *found_out = true;
            *sector_out = sector;
            *sequence_out = sequence;
        }
    }
    return FKV_OK;
}

/* Parameters of a read: the retention cutoff, and where the record and its data go. */
struct series_read_request {
    uint64_t cutoff_ms;
    struct fkv_series_entry *entry_out;
    uint8_t *data_out;
    size_t data_capacity;
};

/* Returns true when the record is after the cursor and at least as new as the cutoff. */
static bool is_unread_and_retained(const struct fkv_series_cursor *cursor,
                                   const struct fkv_series_record *record, uint64_t cutoff_ms)
{
    const bool passed = cursor->has_last && record->sequence <= cursor->last_sequence;

    return !passed && record->timestamp_ms >= cutoff_ms;
}

/* Reads the slot at index of sector, and tells whether it holds a record that parses. */
static enum fkv_status read_slot_record(const struct fkv_series *series, size_t sector,
                                        size_t index, uint8_t *slot,
                                        struct fkv_series_record *record, bool *valid_out)
{
    const size_t slot_bytes = fkv_series_slot_bytes(series->port.program_unit_bytes);
    const enum fkv_status status = status_of_port(series->port.read(
        series->port.context, slot_address_bytes(&series->port, sector, index), slot, slot_bytes));

    if (status != FKV_OK) {
        return status;
    }
    *valid_out = !series_slot_is_erased(slot, slot_bytes) &&
                 fkv_series_record_parse(slot, slot_bytes, record);
    return FKV_OK;
}

/* Returns the first record of the sector, from the cursor's slot when the cursor is in this sector,
 * that is after the cursor and at least as new as the cutoff. The cursor moves past it. found_out
 * is false when the sector holds no such record. */
static enum fkv_status read_next_in_sector(const struct fkv_series *series, size_t sector,
                                           uint32_t sector_sequence,
                                           const struct series_read_request *request,
                                           struct fkv_series_cursor *cursor, bool *found_out)
{
    const size_t start_slot = sector_sequence == cursor->sector_sequence ? cursor->slot : 0U;
    uint8_t slot[FKV_SERIES_SLOT_BUFFER_BYTES];
    struct fkv_series_record record = {0};
    bool valid = false;

    *found_out = false;
    for (size_t index = start_slot; index < series->slots_per_sector; ++index) {
        const enum fkv_status status =
            read_slot_record(series, sector, index, slot, &record, &valid);

        if (status != FKV_OK) {
            return status;
        }
        if (!valid || !is_unread_and_retained(cursor, &record, request->cutoff_ms)) {
            continue;
        }
        if (record.data_length > request->data_capacity) {
            return FKV_BUFFER_TOO_SMALL;
        }
        fkv_copy_bytes(request->data_out, record.data, record.data_length);
        request->entry_out->sequence = record.sequence;
        request->entry_out->timestamp_ms = record.timestamp_ms;
        request->entry_out->data_length = record.data_length;
        cursor->sector_sequence = sector_sequence;
        cursor->slot = index + 1U;
        cursor->last_sequence = record.sequence;
        cursor->has_last = true;
        *found_out = true;
        return FKV_OK;
    }
    return FKV_OK;
}

enum fkv_status fkv_series_read_next(const struct fkv_series *series,
                                     struct fkv_series_cursor *cursor, uint64_t cutoff_ms,
                                     struct fkv_series_entry *entry_out, uint8_t *data_out,
                                     size_t data_capacity)
{
    const struct series_read_request request = {.cutoff_ms = cutoff_ms,
                                                .entry_out = entry_out,
                                                .data_out = data_out,
                                                .data_capacity = data_capacity};
    uint32_t min_sequence = cursor->sector_sequence;
    bool sector_found = false;
    bool record_found = false;
    size_t sector = 0U;
    uint32_t sector_sequence = 0U;
    enum fkv_status status =
        find_next_valid_sector(series, min_sequence, &sector, &sector_sequence, &sector_found);

    while (status == FKV_OK && sector_found) {
        status =
            read_next_in_sector(series, sector, sector_sequence, &request, cursor, &record_found);
        if (status != FKV_OK || record_found) {
            return status;
        }
        min_sequence = sector_sequence + 1U;
        status =
            find_next_valid_sector(series, min_sequence, &sector, &sector_sequence, &sector_found);
    }
    return status == FKV_OK ? FKV_NOT_FOUND : status;
}
