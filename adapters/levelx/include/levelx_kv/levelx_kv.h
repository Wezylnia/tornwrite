#ifndef LEVELX_KV_LEVELX_KV_H
#define LEVELX_KV_LEVELX_KV_H

#include <stddef.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>

#if defined(__GNUC__) || defined(__clang__)
#define LEVELX_KV_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define LEVELX_KV_WARN_UNUSED_RESULT
#endif

/* Result of a LevelX adapter call. */
enum levelx_kv_status {
    LEVELX_KV_STATUS_OK = 0,
    LEVELX_KV_STATUS_INVALID_ARGUMENT = -1,
    LEVELX_KV_STATUS_NO_MEMORY = -2,
    LEVELX_KV_STATUS_LIBRARY_ERROR = -3
};

/* A key is four bytes, a little-endian number, and names one logical sector of LevelX. LevelX keeps
 * a logical sector number in 29 bits and reserves the all-ones number, so a key above
 * LEVELX_KV_MAX_KEY_NUMBER is refused. */
#define LEVELX_KV_KEY_BYTES      4U
#define LEVELX_KV_MAX_KEY_NUMBER 0x1FFFFFFEU

/* A logical sector is 512 bytes: a four-byte little-endian length, then the value, then 0xFF
 * bytes. The longest value fills the sector. */
#define LEVELX_KV_SECTOR_BYTES    512U
#define LEVELX_KV_LENGTH_BYTES    4U
#define LEVELX_KV_MAX_VALUE_BYTES (LEVELX_KV_SECTOR_BYTES - LEVELX_KV_LENGTH_BYTES)

/* The smallest flash that the adapter accepts: a sector of at least three logical sectors (one is
 * the block header of LevelX, two hold data), and two sectors. */
#define LEVELX_KV_MIN_SECTOR_BYTES ((size_t)3U * LEVELX_KV_SECTOR_BYTES)
#define LEVELX_KV_MIN_SECTOR_COUNT 2U

struct levelx_kv;

/* Creates an adapter that runs the LevelX NOR flash manager on `device`, one LevelX block per flash
 * sector. LevelX reads and writes 32-bit words, so the read and program units of the device must
 * divide 4 bytes, and its sectors must be a multiple of 4 bytes of at least
 * LEVELX_KV_MIN_SECTOR_BYTES. Returns INVALID_ARGUMENT for a NULL argument or a device outside
 * these limits, and NO_MEMORY; `adapter_out` is cleared on failure. The caller owns the device and
 * keeps it alive until the adapter is destroyed. */
LEVELX_KV_WARN_UNUSED_RESULT enum levelx_kv_status levelx_kv_create(struct fsim_device *device,
                                                                    struct levelx_kv **adapter_out);

/* Erases every sector and opens LevelX on the erased flash, which formats it. Returns
 * INVALID_ARGUMENT for a NULL adapter and LIBRARY_ERROR when an erase or the open fails. */
LEVELX_KV_WARN_UNUSED_RESULT enum levelx_kv_status levelx_kv_format(struct levelx_kv *adapter);

/* Opens LevelX on the flash as it is (`lx_nor_flash_open_extended`), after closing an instance that
 * is open. The open recovers an interrupted block erase or sector write. Returns INVALID_ARGUMENT
 * for a NULL adapter and LIBRARY_ERROR when LevelX refuses the flash. */
LEVELX_KV_WARN_UNUSED_RESULT enum levelx_kv_status levelx_kv_mount(struct levelx_kv *adapter);

/* Closes LevelX and releases the adapter. The flash is not touched. Accepts NULL. Never owns the
 * device. */
void levelx_kv_destroy(struct levelx_kv *adapter);

/* Returns the key-value callbacks backed by this adapter. `put` writes the key's logical sector
 * (`lx_nor_flash_sector_write`) and reports a flash with no free physical sector as NO_SPACE.
 * `get` looks the sector up with the library's own search first, because
 * `lx_nor_flash_sector_read` maps a free physical sector to a logical sector that has none and
 * returns erased bytes; an unmapped sector is NOT_FOUND. `remove` releases the sector
 * (`lx_nor_flash_sector_release`). The maintenance member `collect` calls
 * `lx_nor_flash_defragment`. `sync` returns at once: LevelX writes each sector before its call
 * returns. `reopen` clears a power cut on the device and opens LevelX again. A library call that
 * ran while the device was interrupted reports IO_ERROR, because LevelX does not report every
 * failure of its flash driver. The returned store does not own the adapter. Over a NULL adapter
 * every callback returns INVALID_ARGUMENT. */
struct kv_store levelx_kv_as_store(struct levelx_kv *adapter);

#endif
