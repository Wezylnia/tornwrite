#include <stdint.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/board.h>
#include <flashsim/flashsim.h>
#include <unity.h>

/* The worst-case time of the engine's calls on the internal flash of a board (flashsim/board.c).
 * The engine's store holds at most FKV_MAX_SECTORS sectors, 64 by default, so the store is the
 * first 64 sectors of the chip: a device with the chip's sector size, program unit, timing and
 * profile, and 64 sectors. The time of a call is its erases times the erase time of a sector, plus
 * its program bytes times the program time of a byte, plus its read bytes times the read time of a
 * byte, which is how flashsim charges an operation.
 *
 * With 32 keys of up to 16 bytes and values of up to 64 bytes, and transactions of up to 8
 * operations, the costs are those of the default capacities. A slot is rounded up to the program unit, and
 * one sector holds the whole snapshot and the largest transaction, so the reserve is 1. The nRF52
 * chip has a program unit of 4 and the ESP32 part a program unit of 1, so the program bytes below
 * differ only where the rounding does; the bytes given are those of the nRF52 chip.
 *
 * nRF52 (erase 85,000,000 ns per sector, program 10,250 ns per byte, read 0 ns per byte):
 * write:  1 erase, 43 programs, 3728 bytes, no read. 85,000,000 + 3728 * 10,250 = 123,212,000 ns.
 * close:  1 erase, 35 programs, 2988 bytes, no read. 85,000,000 + 2988 * 10,250 = 115,627,000 ns.
 * open:   1 erase, 34 programs, 2976 bytes, and 64 + 2 * 64 * 340 = 43,584 read calls of
 *         16 * 64 + 64 * 4080 = 262,144 bytes. 85,000,000 + 2976 * 10,250 = 115,504,000 ns.
 *
 * ESP32 (erase 400,000,000 ns per sector, program 11,719 ns per byte, read 160 ns per byte):
 * write:  1 erase, 3728 bytes, no read. 400,000,000 + 3728 * 11,719 = 443,688,432 ns.
 * close:  1 erase, 2988 bytes, no read. 400,000,000 + 2988 * 11,719 = 435,016,372 ns.
 * open:   1 erase, 2976 bytes, and 262,144 read bytes. 400,000,000 + 2976 * 11,719
 *         + 262,144 * 160 = 476,818,784 ns.
 */
#define STORE_SECTOR_COUNT 64U
#define NRF52_WRITE_NS     123212000U
#define NRF52_CLOSE_NS     115627000U
#define NRF52_OPEN_NS      115504000U
#define ESP32_WRITE_NS     443688432U
#define ESP32_CLOSE_NS     435016372U
#define ESP32_OPEN_NS      476818784U

static struct fsim_device *test_device;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

static enum fkv_port_status device_read(void *context, size_t address_bytes, uint8_t *buffer,
                                        size_t length_bytes)
{
    return fsim_read(context, address_bytes, buffer, length_bytes) == FSIM_STATUS_OK
               ? FKV_PORT_OK
               : FKV_PORT_ERROR;
}

static enum fkv_port_status device_program(void *context, size_t address_bytes,
                                           const uint8_t *buffer, size_t length_bytes)
{
    return fsim_program(context, address_bytes, buffer, length_bytes) == FSIM_STATUS_OK
               ? FKV_PORT_OK
               : FKV_PORT_ERROR;
}

static enum fkv_port_status device_erase(void *context, size_t sector_index)
{
    return fsim_erase_sector(context, sector_index) == FSIM_STATUS_OK ? FKV_PORT_OK
                                                                      : FKV_PORT_ERROR;
}

/* Creates the store's device on the board's chip with the store's sector count, and returns the
 * flashsim-backed port of it. */
static struct fkv_flash_port create_store_port(const struct fsim_board *board)
{
    struct fsim_geometry geometry = board->geometry;

    geometry.sector_count = STORE_SECTOR_COUNT;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &board->profile, &test_device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_timing(test_device, &board->timing));
    const struct fkv_flash_port port = {.context = test_device,
                                        .sector_size_bytes = geometry.sector_size_bytes,
                                        .sector_count = geometry.sector_count,
                                        .program_unit_bytes = geometry.program_unit_bytes,
                                        .read = device_read,
                                        .program = device_program,
                                        .erase = device_erase};
    return port;
}

/* The time that flashsim charges for the work of a call with the given cost. */
static uint64_t charged_time_ns(const struct fkv_operation_cost *cost,
                                const struct fsim_timing *timing)
{
    return ((uint64_t)cost->erase_count * timing->erase_ns_per_sector) +
           ((uint64_t)cost->program_bytes * timing->program_ns_per_byte) +
           ((uint64_t)cost->read_bytes * timing->read_ns_per_byte);
}

static void test_board_worst_case_time_of_the_nrf52_store(void)
{
    const struct fkv_flash_port port = create_store_port(&fsim_board_nrf52_flash);
    struct fkv_worst_case cost;

    TEST_ASSERT_EQUAL(FKV_OK, fkv_worst_case_cost(&port, &cost));
    TEST_ASSERT_EQUAL_UINT64(NRF52_WRITE_NS,
                             charged_time_ns(&cost.write, &fsim_board_nrf52_flash.timing));
    TEST_ASSERT_EQUAL_UINT64(NRF52_CLOSE_NS,
                             charged_time_ns(&cost.close, &fsim_board_nrf52_flash.timing));
    TEST_ASSERT_EQUAL_UINT64(NRF52_OPEN_NS,
                             charged_time_ns(&cost.open, &fsim_board_nrf52_flash.timing));
}

static void test_board_worst_case_time_of_the_esp32_store(void)
{
    const struct fkv_flash_port port = create_store_port(&fsim_board_esp32_spi_nor);
    struct fkv_worst_case cost;

    TEST_ASSERT_EQUAL(FKV_OK, fkv_worst_case_cost(&port, &cost));
    TEST_ASSERT_EQUAL_UINT64(ESP32_WRITE_NS,
                             charged_time_ns(&cost.write, &fsim_board_esp32_spi_nor.timing));
    TEST_ASSERT_EQUAL_UINT64(ESP32_CLOSE_NS,
                             charged_time_ns(&cost.close, &fsim_board_esp32_spi_nor.timing));
    TEST_ASSERT_EQUAL_UINT64(ESP32_OPEN_NS,
                             charged_time_ns(&cost.open, &fsim_board_esp32_spi_nor.timing));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_board_worst_case_time_of_the_nrf52_store);
    RUN_TEST(test_board_worst_case_time_of_the_esp32_store);
    return UNITY_END();
}
