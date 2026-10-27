#include <stdint.h>

#include <flashkv/flash_port.h>
#include <flashkv_zephyr/flash_area_port.h>
#include <store_recover.h>
#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/printk.h>

#include "posix_board_if.h"

/* Runs the store-and-recover program of platforms/programs on the "flashkv" partition of the
 * simulated flash, prints its result on the console, and ends the process with its status. */

static struct store_recover program;
static struct flashkv_zephyr_port port_state;

static void print(const char *text)
{
    printk("%s", text);
}

int main(void)
{
    const struct flash_area *area = NULL;
    struct fkv_flash_port port;
    uint32_t status = 1U;

    if (flash_area_open(PARTITION_ID(flashkv_partition), &area) != 0 ||
        flashkv_zephyr_port_from_area(&port_state, area, &port) != FLASHKV_ZEPHYR_OK) {
        print("store-and-recover: FAIL flash area\n");
    } else {
        status = store_recover_run(&program, &port, print);
    }
    posix_exit((int)status);
    return 0;
}
