#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashkv/flash_port.h>
#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/board.h>
#include <flashsim/flashsim.h>
#include <unity.h>

static struct fsim_device *test_device;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* The comparison geometry: 16 sectors of 4096 bytes, programmed one byte at a time. */
static void create_test_device(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
}

static void test_port_reports_the_device_geometry(void)
{
    struct fkv_flash_port port = {0};

    create_test_device();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL_UINT(4096U, port.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT(16U, port.sector_count);
    TEST_ASSERT_EQUAL_UINT(1U, port.program_unit_bytes);
}

static void test_port_refuses_a_null_device(void)
{
    struct fkv_flash_port port = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_INVALID_ARGUMENT,
                          flashkv_port_from_device(NULL, &port));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_INVALID_ARGUMENT, flashkv_port_from_device(NULL, NULL));
}

/* The engine reads byte ranges at any offset, so a device that reads 16 bytes at a time is refused
 * and the port is left unchanged. */
static void test_port_refuses_a_device_whose_read_unit_is_not_one_byte(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 16U,
                                           .program_unit_bytes = 16U};
    struct fkv_flash_port port = {0};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_INVALID_ARGUMENT,
                          flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_NULL(port.context);
    TEST_ASSERT_NULL(port.read);
}

/* A program through the port lands in the device at the same address, and a read through the port
 * returns the device's bytes. The two paths see the same flash. */
static void test_port_program_and_read_map_byte_for_byte_to_the_device(void)
{
    struct fkv_flash_port port = {0};
    const uint8_t pattern[5] = {0x11U, 0x22U, 0x33U, 0x44U, 0x55U};
    uint8_t through_device[5] = {0U};
    uint8_t through_port[5] = {0U};

    create_test_device();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK,
                          port.program(port.context, ((size_t)4096U * 2U) + 7U, pattern, 5U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_read(test_device, ((size_t)4096U * 2U) + 7U, through_device, 5U));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(pattern, through_device, 5U);
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK,
                          port.read(port.context, ((size_t)4096U * 2U) + 7U, through_port, 5U));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(pattern, through_port, 5U);
}

/* Erasing a sector through the port clears every byte of that sector and leaves its neighbours. */
static void test_port_erase_clears_exactly_one_sector(void)
{
    struct fkv_flash_port port = {0};
    const uint8_t marker[1] = {0x00U};
    uint8_t byte_after[1] = {0U};
    uint8_t byte_in_sector[1] = {0U};

    create_test_device();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.program(port.context, (size_t)4096U * 3U, marker, 1U));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.program(port.context, (size_t)4096U * 4U, marker, 1U));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.erase(port.context, 3U));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK,
                          port.read(port.context, (size_t)4096U * 3U, byte_in_sector, 1U));
    TEST_ASSERT_EQUAL_UINT8(0xFFU, byte_in_sector[0]);
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.read(port.context, (size_t)4096U * 4U, byte_after, 1U));
    TEST_ASSERT_EQUAL_UINT8(0x00U, byte_after[0]);
}

/* Operations outside the device fail with an error, which the engine sees as a failed port call. */
static void test_port_reports_out_of_range_operations_as_errors(void)
{
    struct fkv_flash_port port = {0};
    uint8_t buffer[1] = {0U};
    const uint8_t byte[1] = {0U};

    create_test_device();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_ERROR, port.read(port.context, (size_t)16U * 4096U, buffer, 1U));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_ERROR,
                          port.program(port.context, (size_t)16U * 4096U, byte, 1U));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_ERROR, port.erase(port.context, 16U));
}

/* The program page of the ESP32 part in bytes: the device refuses a program that crosses it. */
#define ESP32_PROGRAM_PAGE_BYTES 256U

/* A program that crosses a page boundary is split at it; the bytes read back are the bytes written.
 */
static void test_port_program_splits_a_span_at_the_program_page_boundary(void)
{
    struct fsim_geometry geometry = fsim_board_esp32_spi_nor.geometry;
    struct fkv_flash_port port = {0};
    uint8_t written[12];
    uint8_t read_back[12] = {0U};

    geometry.sector_count = 4U;
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_create(&geometry, &fsim_board_esp32_spi_nor.profile, &test_device));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    for (size_t index = 0U; index < sizeof(written); ++index) {
        written[index] = (uint8_t)(0x10U + index);
    }
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.program(port.context, ESP32_PROGRAM_PAGE_BYTES - 6U,
                                                    written, sizeof(written)));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.read(port.context, ESP32_PROGRAM_PAGE_BYTES - 6U,
                                                 read_back, sizeof(read_back)));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(written, read_back, sizeof(written));
}

/* A program that crosses several page boundaries is split at each of them. */
static void test_port_program_splits_a_span_over_several_program_pages(void)
{
    struct fsim_geometry geometry = fsim_board_esp32_spi_nor.geometry;
    struct fkv_flash_port port = {0};
    uint8_t written[600];
    uint8_t read_back[600] = {0U};

    geometry.sector_count = 4U;
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_create(&geometry, &fsim_board_esp32_spi_nor.profile, &test_device));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    for (size_t index = 0U; index < sizeof(written); ++index) {
        written[index] = (uint8_t)index;
    }
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.program(port.context, 100U, written, sizeof(written)));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_OK, port.read(port.context, 100U, read_back, sizeof(read_back)));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(written, read_back, sizeof(written));
}

/* A store formatted on the ESP32 device, with 64 sectors, holds its puts after a reopen. Each put
 * writes a record of 77 bytes, so its programs cross the program page boundaries of the device. */
static void test_port_store_on_the_esp32_device_holds_its_puts_across_reopen(void)
{
    struct fsim_geometry geometry = fsim_board_esp32_spi_nor.geometry;
    struct fkv_flash_port port = {0};
    struct fkv_store store;
    uint8_t value[64];
    uint8_t read_value[64];
    size_t length = 0U;

    geometry.sector_count = 64U;
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_create(&geometry, &fsim_board_esp32_spi_nor.profile, &test_device));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_format(&store, &port));
    for (size_t index = 0U; index < 8U; ++index) {
        const uint8_t key[1] = {(uint8_t)('a' + index)};

        for (size_t byte = 0U; byte < sizeof(value); ++byte) {
            value[byte] = (uint8_t)(index + byte);
        }
        TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_put(&store, key, sizeof(key), value, sizeof(value)));
    }
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_close(&store));
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_open(&store, &port));
    for (size_t index = 0U; index < 8U; ++index) {
        const uint8_t key[1] = {(uint8_t)('a' + index)};

        for (size_t byte = 0U; byte < sizeof(value); ++byte) {
            value[byte] = (uint8_t)(index + byte);
        }
        TEST_ASSERT_EQUAL_INT(
            FKV_OK, fkv_get(&store, key, sizeof(key), read_value, sizeof(read_value), &length));
        TEST_ASSERT_EQUAL_UINT64(sizeof(value), length);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(value, read_value, sizeof(value));
    }
    TEST_ASSERT_EQUAL_INT(FKV_OK, fkv_close(&store));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_port_reports_the_device_geometry);
    RUN_TEST(test_port_refuses_a_null_device);
    RUN_TEST(test_port_refuses_a_device_whose_read_unit_is_not_one_byte);
    RUN_TEST(test_port_program_and_read_map_byte_for_byte_to_the_device);
    RUN_TEST(test_port_erase_clears_exactly_one_sector);
    RUN_TEST(test_port_reports_out_of_range_operations_as_errors);
    RUN_TEST(test_port_program_splits_a_span_at_the_program_page_boundary);
    RUN_TEST(test_port_program_splits_a_span_over_several_program_pages);
    RUN_TEST(test_port_store_on_the_esp32_device_holds_its_puts_across_reopen);
    return UNITY_END();
}
