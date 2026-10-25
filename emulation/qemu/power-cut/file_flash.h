#ifndef POWER_CUT_FILE_FLASH_H
#define POWER_CUT_FILE_FLASH_H

#include <stddef.h>
#include <stdint.h>

#include <flashkv/flash_port.h>

/* Opens the file flash.img of the working directory of QEMU as the flash of the program. The file
 * is created by the host run, and holds four sectors of 4096 bytes. Returns 0 on success. */
int file_flash_open(void);

/* The flash port over the file opened by file_flash_open. */
struct fkv_flash_port file_flash_port(void);

/* Creates or truncates a file of the working directory of QEMU and stores its handle. Returns 0 on
 * success. */
int host_file_create(const char *name, uint32_t *handle_out);

/* Writes length bytes of buffer to the file of handle. Returns 0 when every byte is written. */
int host_file_write(uint32_t handle, const uint8_t *buffer, size_t length);

#endif /* POWER_CUT_FILE_FLASH_H */
