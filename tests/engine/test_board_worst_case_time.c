#include <stdint.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/board.h>
#include <flashsim/flashsim.h>
#include <unity.h>

/* The worst-case time of the engine's calls on the internal flash of a board (flashsim/board.c).
 * The store holds the first 64 sectors of the chip, the most that FKV_MAX_SECTORS allows by
 * default: 62 data sectors and the 2 anchor sectors that are the last two of the 64. A call's time
 * is its erases times the erase time of a sector, plus its program bytes times the program time of
 * a byte, plus its read bytes times the read time of a byte, which is how flashsim charges an
 * operation.
 *
 * The costs come from fkv_worst_case_cost for each board's geometry, with a sector of 4096 bytes. A
 * write makes 2 erases, its sector and the anchor switch, and 45 programs of 3752 bytes in all. A
 * close makes 2 erases and 37 programs of 3012 bytes. An open makes 2 erases and 35 programs of
 * 2988 bytes, its snapshot and the snapshot's anchor. An open that finds a valid anchor reads the
 * 2 * 341 anchor slots of 12 bytes, 8184 bytes, two walks of 11 sectors of 4096 bytes, 90112 bytes,
 * and the read-back of its anchor, 12 bytes: 98308 bytes. An open on any content also reads the 62
 * data sectors, 253952 bytes: 352260 bytes.
 *
 * nRF52 (erase 85,000,000 ns per sector, program 10,250 ns per byte, read 0 ns per byte):
 * write: 2 * 85,000,000 + 3752 * 10,250 = 208,458,000 ns.
 * close: 2 * 85,000,000 + 3012 * 10,250 = 200,873,000 ns.
 * open:  2 * 85,000,000 + 2988 * 10,250 = 200,627,000 ns, on any content too.
 *
 * ESP32 (erase 400,000,000 ns per sector, program 11,719 ns per byte, read 160 ns per byte):
 * write: 2 * 400,000,000 + 3752 * 11,719 + 24 * 160 = 843,969,688 + 3,840 = 843,973,528 ns. The 24
 *        bytes are the read-backs of the two anchors that the write appends.
 * close: 2 * 400,000,000 + 3012 * 11,719 + 24 * 160 = 835,297,628 + 3,840 = 835,301,468 ns.
 * open:  2 * 400,000,000 + 2988 * 11,719 + 98,308 * 160 = 835,016,372 + 15,729,280
 *        = 850,745,652 ns.
 * open on any content: 835,016,372 + 352,260 * 160 = 835,016,372 + 56,361,600 = 891,377,972 ns.
 */
#define STORE_SECTOR_COUNT 64U
#define NRF52_WRITE_NS     208458000U
#define NRF52_CLOSE_NS     200873000U
#define NRF52_OPEN_NS      200627000U
#define NRF52_OPEN_ANY_NS  200627000U
#define ESP32_WRITE_NS     843973528U
#define ESP32_CLOSE_NS     835301468U
#define ESP32_OPEN_NS      850745652U
#define ESP32_OPEN_ANY_NS  891377972U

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
    TEST_ASSERT_EQUAL_UINT64(
        NRF52_OPEN_ANY_NS, charged_time_ns(&cost.open_any_content, &fsim_board_nrf52_flash.timing));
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
    TEST_ASSERT_EQUAL_UINT64(ESP32_OPEN_ANY_NS, charged_time_ns(&cost.open_any_content,
                                                                &fsim_board_esp32_spi_nor.timing));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_board_worst_case_time_of_the_nrf52_store);
    RUN_TEST(test_board_worst_case_time_of_the_esp32_store);
    return UNITY_END();
}
