#ifndef OPEN_IMAGE_RUN_H
#define OPEN_IMAGE_RUN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>

/* The corrupted-image run: bytes become the flash image of a small RAM NOR device, and the engine
 * opens it, reads, writes and closes it, and opens it again. The libFuzzer target and the tests
 * call the same run. */

/* The device has four sectors of 4096 bytes and a program unit of four bytes. A sector of 4096
 * bytes holds the full snapshot and the largest transaction of the default capacities. */
#define OPEN_IMAGE_SECTOR_BYTES       4096U
#define OPEN_IMAGE_SECTOR_COUNT       4U
#define OPEN_IMAGE_PROGRAM_UNIT_BYTES 4U
#define OPEN_IMAGE_BYTES              ((size_t)OPEN_IMAGE_SECTOR_BYTES * OPEN_IMAGE_SECTOR_COUNT)

/* The keys that the run looks for, one byte each, and the bit of each in the key masks of an
 * outcome: "a", "b" and "c" and "x" and "y" are the keys of the seeds, and "p" is the probe key
 * that the run puts after it opens an image. */
#define OPEN_IMAGE_KEYS      "abcxyp"
#define OPEN_IMAGE_KEY_COUNT 6U
#define OPEN_IMAGE_KEY_A     0x01U
#define OPEN_IMAGE_KEY_B     0x02U
#define OPEN_IMAGE_KEY_C     0x04U
#define OPEN_IMAGE_KEY_X     0x08U
#define OPEN_IMAGE_KEY_Y     0x10U
#define OPEN_IMAGE_KEY_PROBE 0x20U

/* The value of an outcome field that the run did not reach, outside the range of fkv_status. */
#define OPEN_IMAGE_NOT_RUN 1

/* The image of the device: one byte per flash byte. */
struct open_image_flash {
    uint8_t bytes[OPEN_IMAGE_BYTES];
};

/* The statuses and key masks of one run. A status that the run did not reach holds
 * OPEN_IMAGE_NOT_RUN, and a mask that it did not reach holds 0. */
struct open_image_outcome {
    /* fkv_open on the image. */
    int first_open;
    /* The keys of OPEN_IMAGE_KEYS that fkv_get finds after the first open, as a mask of
     * OPEN_IMAGE_KEY_* bits. */
    unsigned int first_keys;
    /* fkv_put of the probe key. */
    int put;
    /* fkv_close after the put. */
    int close;
    /* fkv_open of a new store on the same flash. */
    int second_open;
    /* The keys that fkv_get finds after the second open. */
    unsigned int second_keys;
};

/* Fills `port` with the flash port of `flash`. The port reads, programs and erases the image with
 * the NOR rules: a program keeps a bit only where the stored bit and the written bit are one, an
 * erase sets a sector to 0xFF, and every call outside the image, a program that is not aligned to
 * the program unit and an erase of a sector that does not exist return FKV_PORT_ERROR. `flash` must
 * outlive the port. */
void open_image_port(struct open_image_flash *flash, struct fkv_flash_port *port);

/* Sets the image to the first `size` bytes of `data`, or to all of `data` when it is shorter, and
 * every byte after them to 0xFF. A NULL `data` is accepted only with a `size` of 0. */
void open_image_load(struct open_image_flash *flash, const uint8_t *data, size_t size);

/* Runs the engine on the image that `data` and `size` give, as open_image_load reads them: opens it
 * and gets each of the keys, puts the probe key, closes the store, and opens a new store on the
 * same flash and gets each of the keys again. The later steps run only when the open before them
 * succeeded. Writes what happened to `outcome_out`. Only the public calls of the engine are used.
 */
void open_image_run(const uint8_t *data, size_t size, struct open_image_outcome *outcome_out);

/* Returns true when `outcome` shows a put that the engine acknowledged and a close that it
 * acknowledged, and the keys after the second open do not hold the probe key, or the second open
 * failed. A run whose put or close did not return FKV_OK, or that did not reach them, returns
 * false. */
bool open_image_put_is_lost(const struct open_image_outcome *outcome);

/* The number of images that open_image_build_seed builds. */
#define OPEN_IMAGE_SEED_COUNT 4U

/* Builds the image of seed `index`, below OPEN_IMAGE_SEED_COUNT, with the engine, and returns the
 * length of the image without its trailing erased bytes, which open_image_load restores. The seeds
 * are, in order: a closed store with the keys "a" and "b"; the same store without the close; a
 * store whose key "a" was put, deleted, and whose key "c" was put; and one transaction that puts
 * "x" and "y" and deletes "x". Returns 0 and leaves `flash` unchanged for an index out of range. */
size_t open_image_build_seed(size_t index, struct open_image_flash *flash);

/* Writes the trimmed image of each seed to the file seed-<index>.bin in `directory`, which must
 * exist. Returns 0 when every file was written and closed, and -1 otherwise. */
int open_image_write_seeds(const char *directory);

#endif
