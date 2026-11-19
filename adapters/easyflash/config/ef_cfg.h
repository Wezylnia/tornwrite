/* EasyFlash configuration of the adapter. The vendor includes <ef_cfg.h>, and this directory comes
 * first on its include path, so this header replaces the vendor's template. The environment is the
 * whole device: EASYFLASH_KV_SECTOR_COUNT erase sectors of EASYFLASH_KV_SECTOR_SIZE_BYTES bytes,
 * programmed one byte at a time. */
#ifndef EASYFLASH_KV_EF_CFG_H
#define EASYFLASH_KV_EF_CFG_H

/* Sector size and count of the one geometry that the adapter takes. */
#define EASYFLASH_KV_SECTOR_SIZE_BYTES 4096U
#define EASYFLASH_KV_SECTOR_COUNT      16U

#define EF_USING_ENV

/* The library's debug messages are compiled in, so that its assertion reaches ef_log_debug, where
 * the adapter returns from it. */
#define PRINT_DEBUG

/* Version of the environment format. The adapter writes version 0 and reads nothing older. */
#define EF_ENV_VER_NUM 0

/* The environment starts at the first byte of the device and spans all of it. */
#define EF_START_ADDR 0U
#define ENV_AREA_SIZE (EASYFLASH_KV_SECTOR_SIZE_BYTES * EASYFLASH_KV_SECTOR_COUNT)

/* The erase unit is one sector. */
#define EF_ERASE_MIN_SIZE EASYFLASH_KV_SECTOR_SIZE_BYTES

/* One bit per write unit: each program writes at least one byte. */
#define EF_WRITE_GRAN 8

/* A key of EASYFLASH_KV_MAX_KEY_BYTES bytes is stored as a hexadecimal name of twice that many
 * characters, and the name's terminator takes one more byte. */
#define EF_ENV_NAME_MAX 33

/* Bytes read at a time while the library scans the flash. */
#define EF_READ_BUF_SIZE 32

#endif /* EASYFLASH_KV_EF_CFG_H */
