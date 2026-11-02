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

/* Checks that the header of every sector is erased, so that the device holds no series yet. */
static enum fkv_status check_sector_headers_erased(const struct fkv_flash_port *port)
{
    uint8_t header[FKV_SERIES_SECTOR_HEADER_BYTES];

    for (size_t sector = 0U; sector < port->sector_count; ++sector) {
        const enum fkv_status status = status_of_port(
            port->read(port->context, sector * port->sector_size_bytes, header, sizeof(header)));
        if (status != FKV_OK) {
            return status;
        }
        if (!fkv_series_sector_header_is_erased(header)) {
            return FKV_INVALID_ARGUMENT;
        }
    }
    return FKV_OK;
}

enum fkv_status fkv_series_open(struct fkv_series *series, const struct fkv_flash_port *port,
                                const struct fkv_time_port *time_port)
{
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
    status = check_sector_headers_erased(port);
    if (status != FKV_OK) {
        return status;
    }
    series->port = *port;
    series->time = *time_port;
    series->active_sector = 0U;
    series->next_slot = 0U;
    series->active_sector_sequence = 0U;
    series->slots_per_sector = slots_per_sector;
    series->next_record_sequence = 1U;
    series->newest_time_ms = 0U;
    series->has_active_sector = false;
    return FKV_OK;
}

/* Encodes the record into slot and pads the slot with erased bytes to the slot size of the program
 * unit. Writes nothing and returns FKV_INVALID_ARGUMENT when the data is too long. */
static enum fkv_status encode_slot(const struct fkv_series *series, uint64_t time_ms,
                                   const uint8_t *data, size_t data_length, uint8_t *slot)
{
    const struct fkv_series_record record = {.sequence = series->next_record_sequence,
                                             .timestamp_ms = time_ms,
                                             .data = data,
                                             .data_length = data_length};
    enum fkv_status status = fkv_series_record_encode(&record, slot);
    size_t record_bytes = 0U;
    size_t slot_bytes = 0U;

    if (status != FKV_OK) {
        return status;
    }
    record_bytes = fkv_series_record_size_bytes(data_length);
    slot_bytes = fkv_series_slot_bytes(series->port.program_unit_bytes);
    fkv_fill_bytes(&slot[record_bytes], 0xFFU, slot_bytes - record_bytes);
    return FKV_OK;
}

/* Programs the header of the next sector, and makes that sector the active one. */
static enum fkv_status start_sector(struct fkv_series *series)
{
    uint8_t header[FKV_SERIES_HEADER_BUFFER_BYTES];
    const struct fkv_series_sector_header sector = {.sequence =
                                                        series->active_sector_sequence + 1U};
    const size_t header_bytes = programmed_header_bytes(series->port.program_unit_bytes);
    enum fkv_status status = FKV_OK;

    fkv_series_sector_header_encode(&sector, header);
    fkv_fill_bytes(&header[FKV_SERIES_SECTOR_HEADER_BYTES], 0xFFU,
                   header_bytes - FKV_SERIES_SECTOR_HEADER_BYTES);
    status = status_of_port(series->port.program(
        series->port.context, series->active_sector * series->port.sector_size_bytes, header,
        header_bytes));
    if (status != FKV_OK) {
        return status;
    }
    series->active_sector_sequence = sector.sequence;
    series->next_slot = 0U;
    series->has_active_sector = true;
    return FKV_OK;
}

/* Programs the encoded slot at the next slot of the active sector. */
static enum fkv_status program_slot(const struct fkv_series *series, const uint8_t *slot)
{
    const size_t slot_bytes = fkv_series_slot_bytes(series->port.program_unit_bytes);
    const size_t address_bytes = (series->active_sector * series->port.sector_size_bytes) +
                                 programmed_header_bytes(series->port.program_unit_bytes) +
                                 (series->next_slot * slot_bytes);

    return status_of_port(
        series->port.program(series->port.context, address_bytes, slot, slot_bytes));
}

/* Erases the sector after the active one of the ring and makes it the active sector. The erased
 * sector held the oldest records, and its header takes the next sector sequence number when it is
 * started. */
static enum fkv_status rotate_to_next_sector(struct fkv_series *series)
{
    const size_t next_sector = (series->active_sector + 1U) % series->port.sector_count;
    enum fkv_status status = status_of_port(series->port.erase(series->port.context, next_sector));

    if (status != FKV_OK) {
        return status;
    }
    series->active_sector = next_sector;
    series->has_active_sector = false;
    return FKV_OK;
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
    status = encode_slot(series, time_ms, data, data_length, slot);
    if (status != FKV_OK) {
        return status;
    }
    if (series->has_active_sector && series->next_slot == series->slots_per_sector) {
        status = rotate_to_next_sector(series);
        if (status != FKV_OK) {
            return status;
        }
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
