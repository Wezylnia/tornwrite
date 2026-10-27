#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashkv/flash_port.h>
#include <flashkv_zephyr/flash_area_port.h>
#include <unity.h>
#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>

#include "posix_board_if.h"

/* The flash area port of the Zephyr module on native_sim. The application's devicetree overlay
 * gives the simulated flash, whose pages are 4096 bytes and whose write block is 1 byte, two
 * partitions: "flashkv", 16 pages at 0x100000, and "partial", one page and a half at 0x110000.
 * The port reads, programs and erases through Zephyr's flash map; the run ends with the status of
 * the tests. */

#define PAGE_BYTES 4096U

static const struct flash_area *store_area;
static const struct flash_area *partial_area;
static struct flashkv_zephyr_port port_state;
static struct fkv_flash_port port;

void setUp(void)
{
    memset(&port, 0, sizeof(port));
    memset(&port_state, 0, sizeof(port_state));
}

void tearDown(void)
{
}

static void open_store_port(void)
{
    TEST_ASSERT_EQUAL(FLASHKV_ZEPHYR_OK,
                      flashkv_zephyr_port_from_area(&port_state, store_area, &port));
}

static void test_port_of_the_store_partition_has_sixteen_pages_of_one_byte_units(void)
{
    open_store_port();
    TEST_ASSERT_EQUAL_size_t(4096U, port.sector_size_bytes);
    TEST_ASSERT_EQUAL_size_t(16U, port.sector_count);
    TEST_ASSERT_EQUAL_size_t(1U, port.program_unit_bytes);
    TEST_ASSERT_EQUAL_PTR(&port_state, port.context);
}

/* The last sector is erased, three bytes are programmed at its last three addresses, and the
 * first erased byte before them and the three bytes read back. */
static void test_port_programs_and_reads_the_last_bytes_of_its_last_sector(void)
{
    static const uint8_t written[3] = {0x12U, 0x34U, 0x56U};
    static const uint8_t expected[4] = {0xFFU, 0x12U, 0x34U, 0x56U};
    uint8_t read[4] = {0U};
    const size_t end = (size_t)16U * PAGE_BYTES;

    open_store_port();
    TEST_ASSERT_EQUAL(FKV_PORT_OK, port.erase(port.context, 15U));
    TEST_ASSERT_EQUAL(FKV_PORT_OK, port.program(port.context, end - 3U, written, 3U));
    TEST_ASSERT_EQUAL(FKV_PORT_OK, port.read(port.context, end - 4U, read, 4U));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, read, 4U);
}

/* An erase of sector 0 sets its first and last bytes to 0xFF after a program of both. */
static void test_port_erase_restores_the_erased_value_of_its_first_sector(void)
{
    static const uint8_t zero = 0x00U;
    uint8_t first = 0U;
    uint8_t last = 0U;

    open_store_port();
    TEST_ASSERT_EQUAL(FKV_PORT_OK, port.erase(port.context, 0U));
    TEST_ASSERT_EQUAL(FKV_PORT_OK, port.program(port.context, 0U, &zero, 1U));
    TEST_ASSERT_EQUAL(FKV_PORT_OK, port.program(port.context, PAGE_BYTES - 1U, &zero, 1U));
    TEST_ASSERT_EQUAL(FKV_PORT_OK, port.erase(port.context, 0U));
    TEST_ASSERT_EQUAL(FKV_PORT_OK, port.read(port.context, 0U, &first, 1U));
    TEST_ASSERT_EQUAL(FKV_PORT_OK, port.read(port.context, PAGE_BYTES - 1U, &last, 1U));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, first);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, last);
}

/* Sector 16 and a read or a program that ends one byte past the area are refused by the flash map,
 * and the port reports them as errors. */
static void test_port_reports_calls_past_the_area_as_errors(void)
{
    static const uint8_t data[2] = {0x00U, 0x00U};
    uint8_t read[2] = {0U};
    const size_t end = (size_t)16U * PAGE_BYTES;

    open_store_port();
    TEST_ASSERT_EQUAL(FKV_PORT_ERROR, port.erase(port.context, 16U));
    TEST_ASSERT_EQUAL(FKV_PORT_ERROR, port.read(port.context, end - 1U, read, 2U));
    TEST_ASSERT_EQUAL(FKV_PORT_ERROR, port.program(port.context, end - 1U, data, 2U));
}

/* Each refusal leaves port_out filled with 0xA5. */
static void test_port_refuses_null_arguments_and_leaves_the_port(void)
{
    struct fkv_flash_port untouched;

    memset(&port, 0xA5, sizeof(port));
    memset(&untouched, 0xA5, sizeof(untouched));
    TEST_ASSERT_EQUAL(FLASHKV_ZEPHYR_INVALID_ARGUMENT,
                      flashkv_zephyr_port_from_area(NULL, store_area, &port));
    TEST_ASSERT_EQUAL(FLASHKV_ZEPHYR_INVALID_ARGUMENT,
                      flashkv_zephyr_port_from_area(&port_state, NULL, &port));
    TEST_ASSERT_EQUAL(FLASHKV_ZEPHYR_INVALID_ARGUMENT,
                      flashkv_zephyr_port_from_area(&port_state, store_area, NULL));
    TEST_ASSERT_EQUAL_MEMORY(&untouched, &port, sizeof(port));
}

/* The partial partition holds one page and half of the next, which no sector can cover. */
static void test_port_refuses_an_area_that_ends_inside_a_page(void)
{
    struct fkv_flash_port untouched;

    memset(&port, 0xA5, sizeof(port));
    memset(&untouched, 0xA5, sizeof(untouched));
    TEST_ASSERT_EQUAL(FLASHKV_ZEPHYR_UNSUPPORTED_GEOMETRY,
                      flashkv_zephyr_port_from_area(&port_state, partial_area, &port));
    TEST_ASSERT_EQUAL_MEMORY(&untouched, &port, sizeof(port));
}

int main(void)
{
    if (flash_area_open(PARTITION_ID(flashkv_partition), &store_area) != 0 ||
        flash_area_open(PARTITION_ID(partial_partition), &partial_area) != 0) {
        printk("flash-area-port: FAIL flash area\n");
        posix_exit(1);
    }
    UNITY_BEGIN();
    RUN_TEST(test_port_of_the_store_partition_has_sixteen_pages_of_one_byte_units);
    RUN_TEST(test_port_programs_and_reads_the_last_bytes_of_its_last_sector);
    RUN_TEST(test_port_erase_restores_the_erased_value_of_its_first_sector);
    RUN_TEST(test_port_reports_calls_past_the_area_as_errors);
    RUN_TEST(test_port_refuses_null_arguments_and_leaves_the_port);
    RUN_TEST(test_port_refuses_an_area_that_ends_inside_a_page);
    const int failures = UNITY_END();
    printk(failures == 0 ? "flash-area-port: PASS\n" : "flash-area-port: FAIL tests\n");
    posix_exit(failures == 0 ? 0 : 1);
    return 0;
}
