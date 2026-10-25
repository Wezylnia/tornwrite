#include "open_image_run.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#define OPEN_IMAGE_ERASED_BYTE 0xFFU
/* The longest path of a seed file, with its terminating NUL. */
#define OPEN_IMAGE_PATH_BYTES 512U

static bool range_is_inside_image(size_t address_bytes, size_t length_bytes)
{
    return address_bytes <= OPEN_IMAGE_BYTES && length_bytes <= OPEN_IMAGE_BYTES - address_bytes;
}

static enum fkv_port_status image_read(void *context, size_t address_bytes, uint8_t *buffer,
                                       size_t length_bytes)
{
    const struct open_image_flash *flash = context;

    if (!range_is_inside_image(address_bytes, length_bytes)) {
        return FKV_PORT_ERROR;
    }
    for (size_t index = 0U; index < length_bytes; ++index) {
        buffer[index] = flash->bytes[address_bytes + index];
    }
    return FKV_PORT_OK;
}

static enum fkv_port_status image_program(void *context, size_t address_bytes,
                                          const uint8_t *buffer, size_t length_bytes)
{
    struct open_image_flash *flash = context;

    if (!range_is_inside_image(address_bytes, length_bytes) ||
        address_bytes % OPEN_IMAGE_PROGRAM_UNIT_BYTES != 0U ||
        length_bytes % OPEN_IMAGE_PROGRAM_UNIT_BYTES != 0U) {
        return FKV_PORT_ERROR;
    }
    for (size_t index = 0U; index < length_bytes; ++index) {
        flash->bytes[address_bytes + index] &= buffer[index];
    }
    return FKV_PORT_OK;
}

static enum fkv_port_status image_erase(void *context, size_t sector_index)
{
    struct open_image_flash *flash = context;

    if (sector_index >= OPEN_IMAGE_SECTOR_COUNT) {
        return FKV_PORT_ERROR;
    }
    memset(&flash->bytes[sector_index * OPEN_IMAGE_SECTOR_BYTES], OPEN_IMAGE_ERASED_BYTE,
           OPEN_IMAGE_SECTOR_BYTES);
    return FKV_PORT_OK;
}

void open_image_port(struct open_image_flash *flash, struct fkv_flash_port *port)
{
    port->context = flash;
    port->sector_size_bytes = OPEN_IMAGE_SECTOR_BYTES;
    port->sector_count = OPEN_IMAGE_SECTOR_COUNT;
    port->program_unit_bytes = OPEN_IMAGE_PROGRAM_UNIT_BYTES;
    port->read = image_read;
    port->program = image_program;
    port->erase = image_erase;
}

void open_image_load(struct open_image_flash *flash, const uint8_t *data, size_t size)
{
    size_t copied = 0U;

    if (data != NULL) {
        copied = size < OPEN_IMAGE_BYTES ? size : OPEN_IMAGE_BYTES;
    }
    for (size_t index = 0U; index < copied; ++index) {
        flash->bytes[index] = data[index];
    }
    memset(&flash->bytes[copied], OPEN_IMAGE_ERASED_BYTE, OPEN_IMAGE_BYTES - copied);
}

/* Returns the mask of the keys of OPEN_IMAGE_KEYS that the open store holds. */
static unsigned int find_keys(const struct fkv_store *store)
{
    uint8_t value[FKV_MAX_VALUE_BYTES];
    unsigned int keys = 0U;

    for (size_t index = 0U; index < OPEN_IMAGE_KEY_COUNT; ++index) {
        const uint8_t key = (uint8_t)OPEN_IMAGE_KEYS[index];
        size_t length = 0U;
        if (fkv_get(store, &key, 1U, value, sizeof(value), &length) == FKV_OK) {
            keys |= 1U << index;
        }
    }
    return keys;
}

/* Opens a new store on the flash behind `port` and records the status and the keys. */
static void run_second_open(const struct fkv_flash_port *port,
                            struct open_image_outcome *outcome_out)
{
    struct fkv_store store;

    memset(&store, 0, sizeof(store));
    outcome_out->second_open = (int)fkv_open(&store, port);
    if (outcome_out->second_open == FKV_OK) {
        outcome_out->second_keys = find_keys(&store);
    }
}

void open_image_run(const uint8_t *data, size_t size, struct open_image_outcome *outcome_out)
{
    static const uint8_t probe_key[1] = {(uint8_t)'p'};
    static const uint8_t probe_value[1] = {0x31U};
    struct open_image_flash flash;
    struct fkv_flash_port port;
    struct fkv_store store;

    *outcome_out = (struct open_image_outcome){
        OPEN_IMAGE_NOT_RUN, 0U, OPEN_IMAGE_NOT_RUN, OPEN_IMAGE_NOT_RUN, OPEN_IMAGE_NOT_RUN, 0U};
    open_image_load(&flash, data, size);
    open_image_port(&flash, &port);
    memset(&store, 0, sizeof(store));
    outcome_out->first_open = (int)fkv_open(&store, &port);
    if (outcome_out->first_open != FKV_OK) {
        return;
    }
    outcome_out->first_keys = find_keys(&store);
    outcome_out->put =
        (int)fkv_put(&store, probe_key, sizeof(probe_key), probe_value, sizeof(probe_value));
    outcome_out->close = (int)fkv_close(&store);
    run_second_open(&port, outcome_out);
}

bool open_image_put_is_lost(const struct open_image_outcome *outcome)
{
    const bool acknowledged = outcome->put == FKV_OK && outcome->close == FKV_OK;
    const bool found =
        outcome->second_open == FKV_OK && (outcome->second_keys & OPEN_IMAGE_KEY_PROBE) != 0U;

    return acknowledged && !found;
}

/* Puts the value `text` under the one-byte key `key`. */
static bool put_text(struct fkv_store *store, char key, const char *text)
{
    const uint8_t key_byte = (uint8_t)key;

    return fkv_put(store, &key_byte, 1U, (const uint8_t *)text, strlen(text)) == FKV_OK;
}

static bool delete_key(struct fkv_store *store, char key)
{
    const uint8_t key_byte = (uint8_t)key;

    return fkv_delete(store, &key_byte, 1U) == FKV_OK;
}

/* Seed 0 and seed 1: the keys "a" and "b", with the store closed for seed 0 only. */
static bool write_two_keys(struct fkv_store *store, bool close)
{
    return put_text(store, 'a', "alpha") && put_text(store, 'b', "beta") &&
           (!close || fkv_close(store) == FKV_OK);
}

/* Seed 2: "a" put and deleted, then "c" put, and the store closed. */
static bool write_a_delete(struct fkv_store *store)
{
    return put_text(store, 'a', "1") && delete_key(store, 'a') && put_text(store, 'c', "3") &&
           fkv_close(store) == FKV_OK;
}

/* Seed 3: one transaction that puts "x" and "y" and deletes "x", and the store closed. */
static bool write_one_transaction(struct fkv_store *store)
{
    const uint8_t x = (uint8_t)'x';
    const uint8_t y = (uint8_t)'y';
    const uint8_t one = (uint8_t)'1';
    const uint8_t two = (uint8_t)'2';

    return fkv_transaction_begin(store) == FKV_OK &&
           fkv_transaction_put(store, &x, 1U, &one, 1U) == FKV_OK &&
           fkv_transaction_put(store, &y, 1U, &two, 1U) == FKV_OK &&
           fkv_transaction_delete(store, &x, 1U) == FKV_OK &&
           fkv_transaction_commit(store) == FKV_OK && fkv_close(store) == FKV_OK;
}

static bool write_seed(size_t index, struct fkv_store *store)
{
    switch (index) {
    case 0U:
        return write_two_keys(store, true);
    case 1U:
        return write_two_keys(store, false);
    case 2U:
        return write_a_delete(store);
    default:
        return write_one_transaction(store);
    }
}

size_t open_image_build_seed(size_t index, struct open_image_flash *flash)
{
    struct fkv_flash_port port;
    struct fkv_store store;
    size_t length = OPEN_IMAGE_BYTES;

    if (index >= OPEN_IMAGE_SEED_COUNT) {
        return 0U;
    }
    open_image_load(flash, NULL, 0U);
    open_image_port(flash, &port);
    memset(&store, 0, sizeof(store));
    if (fkv_format(&store, &port) != FKV_OK || !write_seed(index, &store)) {
        return 0U;
    }
    while (length > 0U && flash->bytes[length - 1U] == OPEN_IMAGE_ERASED_BYTE) {
        --length;
    }
    return length;
}

/* Writes `length` bytes of `bytes` to the file `path`. Returns true when the file was written and
 * closed. */
static bool write_file(const char *path, const uint8_t *bytes, size_t length)
{
    FILE *file = fopen(path, "wb");
    bool written = false;

    if (file == NULL) {
        return false;
    }
    written = fwrite(bytes, 1U, length, file) == length;
    return fclose(file) == 0 && written;
}

int open_image_write_seeds(const char *directory)
{
    struct open_image_flash flash;
    char path[OPEN_IMAGE_PATH_BYTES];

    if (directory == NULL) {
        return -1;
    }
    for (size_t index = 0U; index < OPEN_IMAGE_SEED_COUNT; ++index) {
        const size_t length = open_image_build_seed(index, &flash);
        const int path_length = snprintf(path, sizeof(path), "%s/seed-%zu.bin", directory, index);
        if (length == 0U || path_length < 0 || (size_t)path_length >= sizeof(path) ||
            !write_file(path, flash.bytes, length)) {
            return -1;
        }
    }
    return 0;
}
