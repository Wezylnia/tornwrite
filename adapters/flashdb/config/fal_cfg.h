#ifndef FLASHDB_KV_FAL_CFG_H
#define FLASHDB_KV_FAL_CFG_H

/* Flash layout of the adapter: one device of 16 sectors of 4096 bytes, programmed one byte at a
 * time, with one partition covering the whole device. The partition table is compiled in, so the
 * Flash Abstraction Layer never searches the flash for it. */
#define FLASHDB_KV_FLASH_DEVICE_NAME      "flashsim"
#define FLASHDB_KV_PARTITION_NAME         "kvdb"
#define FLASHDB_KV_SECTOR_SIZE_BYTES      4096U
#define FLASHDB_KV_SECTOR_COUNT           16U
#define FLASHDB_KV_PARTITION_LENGTH_BYTES (FLASHDB_KV_SECTOR_SIZE_BYTES * FLASHDB_KV_SECTOR_COUNT)

/* The single flash device, defined by the adapter and bound to the active simulated device. */
extern struct fal_flash_dev flashdb_fal_flash_device;

#define FAL_FLASH_DEV_TABLE                                                                        \
    {                                                                                              \
        &flashdb_fal_flash_device,                                                                 \
    }

/* Library diagnostics are not printed. Callers check every result through the key-value interface.
 */
#define FAL_PRINTF(...) ((void)0)

/* FAL_PART_MAGIC_WORD is defined in the library's fal_partition.c, the only file that expands the
 * partition table. */
#define FAL_PART_HAS_TABLE_CFG
#define FAL_PART_TABLE                                                                             \
    {                                                                                              \
        {FAL_PART_MAGIC_WORD, FLASHDB_KV_PARTITION_NAME, FLASHDB_KV_FLASH_DEVICE_NAME, 0,          \
         FLASHDB_KV_PARTITION_LENGTH_BYTES, 0},                                                    \
    }

#endif /* FLASHDB_KV_FAL_CFG_H */
