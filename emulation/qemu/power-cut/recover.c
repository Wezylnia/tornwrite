/* The power-cut recovery program. It opens the store on the flash that the workload left, reads
 * every key of the model, and writes "recovered <model>" to recovered.txt. A failure to open the
 * store or to read a key is written as an error line instead. */
#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>

#include "board.h"
#include "file_flash.h"
#include "model.h"

#define LINE_BYTES (MODEL_TEXT_BYTES + 32U)

static struct fkv_store store;
static struct fkv_flash_port port;
static struct model recovered;

static void write_line(uint32_t handle, const char *text, size_t length)
{
    (void)host_file_write(handle, (const uint8_t *)text, length);
}

/* Writes text as a line of the output and ends the run as a failure. */
static void fail(uint32_t handle, const char *text)
{
    char line[LINE_BYTES];
    size_t length = model_append_text(line, 0U, text);

    write_line(handle, line, length);
    semihosting_exit(1U);
}

int main(void)
{
    uint32_t output = 0U;
    char line[LINE_BYTES];
    size_t length = 0U;

    if (file_flash_open() != 0 || host_file_create("recovered.txt", &output) != 0) {
        semihosting_exit(1U);
    }
    port = file_flash_port();
    if (fkv_open(&store, &port) != FKV_OK) {
        fail(output, "recovered open-error\n");
    }
    model_clear(&recovered);
    for (size_t slot = 0U; slot < MODEL_KEY_COUNT; slot++) {
        uint8_t key = (uint8_t)('a' + slot);
        uint8_t value[MODEL_VALUE_BYTES];
        size_t value_length = 0U;
        enum fkv_status status = fkv_get(&store, &key, 1U, value, sizeof(value), &value_length);

        if (status == FKV_NOT_FOUND) {
            continue;
        }
        if (status != FKV_OK || value_length != MODEL_VALUE_BYTES) {
            fail(output, "recovered read-error\n");
        }
        recovered.present[slot] = true;
        for (size_t byte = 0U; byte < MODEL_VALUE_BYTES; byte++) {
            recovered.value[slot][byte] = value[byte];
        }
    }
    length = model_append_text(line, length, "recovered ");
    length += model_format(&recovered, &line[length]);
    line[length] = '\n';
    length++;
    write_line(output, line, length);
    semihosting_exit(0U);
}
