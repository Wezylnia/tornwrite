#ifndef FLASHDB_KV_FAL_CFG_H
#define FLASHDB_KV_FAL_CFG_H

/* Flash partitions of the adapter. The library takes the size of a database from its partition, and
 * the Flash Abstraction Layer reads the compiled-in partition table once per process, so the table
 * holds one partition per database size, each at the start of the device: 65,536 bytes for the
 * layouts of 16 sectors of 4096 bytes and of 4 sectors of 16,384 bytes, and 917,504 bytes for the
 * layout of 7 sectors of 131,072 bytes. The device spans the largest partition. Its block is the
 * smallest sector, 4096 bytes, of which every sector size of the layouts is a multiple; the adapter
 * sets the database's sector size to the sector of the device. The partition table is compiled in,
 * so the Flash Abstraction Layer never searches the flash for it. */
#define FLASHDB_KV_FLASH_DEVICE_NAME            "flashsim"
#define FLASHDB_KV_PARTITION_NAME               "kvdb"
#define FLASHDB_KV_LARGE_PARTITION_NAME         "kvdb_896k"
#define FLASHDB_KV_BLOCK_SIZE_BYTES             4096U
#define FLASHDB_KV_PARTITION_LENGTH_BYTES       65536U
#define FLASHDB_KV_LARGE_PARTITION_LENGTH_BYTES 917504U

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
        {FAL_PART_MAGIC_WORD, FLASHDB_KV_LARGE_PARTITION_NAME, FLASHDB_KV_FLASH_DEVICE_NAME, 0,    \
         FLASHDB_KV_LARGE_PARTITION_LENGTH_BYTES, 0},                                              \
    }

#endif /* FLASHDB_KV_FAL_CFG_H */
