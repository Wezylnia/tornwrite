/* Runs the sample application on a simulated flash of the comparison geometry: it records 24
 * periodic cycles, closes the store, opens it again as after a restart, and prints what the store
 * holds. */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/flashsim.h>
#include <sample_iot/sample_iot.h>

#define SAMPLE_IOT_DEMO_CYCLES              24U
#define SAMPLE_IOT_DEMO_SETTING_VALUE_BYTES 16U
#define SAMPLE_IOT_DEMO_CENTI_C_PER_DEGREE  100U

static const struct fsim_geometry demo_geometry = {
    .sector_size_bytes = 4096U,
    .sector_count = 16U,
    .read_unit_bytes = 1U,
    .program_unit_bytes = 1U,
};

/* Writes the settings and the periodic cycles, then reopens the store and prints the device's
 * settings, its readings and its events. Returns 0 when every call succeeds, and 1 otherwise. */
static int run_demo(struct fsim_device *device)
{
    struct fkv_flash_port port;
    struct fkv_store store;
    char setting[SAMPLE_IOT_DEMO_SETTING_VALUE_BYTES];
    size_t setting_length = 0U;
    uint32_t last_reading = 0U;
    size_t event_count = 0U;

    memset(&store, 0, sizeof(store));
    if (flashkv_port_from_device(device, &port) != FLASHKV_KV_STATUS_OK ||
        fkv_format(&store, &port) != FKV_OK || fkv_open(&store, &port) != FKV_OK ||
        sample_iot_store_setting(&store, "period_s", "60") != SAMPLE_IOT_STATUS_OK ||
        sample_iot_store_setting(&store, "device", "sensor-07") != SAMPLE_IOT_STATUS_OK) {
        return 1;
    }
    for (uint32_t sequence = 0U; sequence < SAMPLE_IOT_DEMO_CYCLES; ++sequence) {
        if (sample_iot_record_cycle(&store, sequence) != SAMPLE_IOT_STATUS_OK) {
            return 1;
        }
    }
    if (fkv_close(&store) != FKV_OK || fkv_open(&store, &port) != FKV_OK) {
        return 1;
    }
    if (sample_iot_read_setting(&store, "period_s", setting, sizeof(setting), &setting_length) !=
            SAMPLE_IOT_STATUS_OK ||
        sample_iot_read_reading(&store, SAMPLE_IOT_DEMO_CYCLES - 1U, &last_reading) !=
            SAMPLE_IOT_STATUS_OK ||
        sample_iot_count_events(&store, &event_count) != SAMPLE_IOT_STATUS_OK) {
        return 1;
    }
    printf("period_s=%s\n", setting);
    printf("sensor readings: %u, events: %zu\n", SAMPLE_IOT_DEMO_CYCLES, event_count);
    printf("last reading: sequence %u, %u.%02u C\n", SAMPLE_IOT_DEMO_CYCLES - 1U,
           last_reading / SAMPLE_IOT_DEMO_CENTI_C_PER_DEGREE,
           last_reading % SAMPLE_IOT_DEMO_CENTI_C_PER_DEGREE);
    return fkv_close(&store) == FKV_OK ? 0 : 1;
}

int main(void)
{
    struct fsim_device *device = NULL;
    if (fsim_device_create(&demo_geometry, &fsim_profile_generic_nor, &device) != FSIM_STATUS_OK) {
        return 1;
    }
    const int status = run_demo(device);
    fsim_device_destroy(device);
    return status;
}
