#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <easyflash.h>
#include <easyflash_kv/easyflash_kv.h>
#include <ef_cfg.h>
#include <setjmp.h>

/* The library writes its headers as host-order words, so the adapter takes a little-endian host. */
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
#error "The EasyFlash adapter needs a little-endian host"
#endif

/* Each key byte is written as two hexadecimal digits of four bits each. */
#define EASYFLASH_KV_HEX_DIGITS_PER_BYTE 2U
#define EASYFLASH_KV_HEX_DIGIT_BITS      4U
#define EASYFLASH_KV_HEX_DIGIT_MASK      0x0FU
#define EASYFLASH_KV_NAME_CAPACITY                                                                 \
    ((EASYFLASH_KV_HEX_DIGITS_PER_BYTE * EASYFLASH_KV_MAX_KEY_BYTES) + 1U)

#define EASYFLASH_KV_DEVICE_BYTES (EASYFLASH_KV_SECTOR_SIZE_BYTES * EASYFLASH_KV_SECTOR_COUNT)

/* The library's default variable, which it writes when it formats the blank device. Its name has
 * a hyphen, which no hexadecimal name has, so no key of the adapter can name it. */
#define EASYFLASH_KV_DEFAULT_NAME  "ef-default"
#define EASYFLASH_KV_DEFAULT_VALUE "0"

struct easyflash_kv {
    struct fsim_device *device;
    /* Where an assertion of the library returns to, and whether a library call is in progress. */
    jmp_buf assert_return;
    bool in_library_call;
};

/* The adapter whose device the library reaches, or NULL. The library's port functions take no
 * context pointer, so they reach the flash through this binding. */
static struct easyflash_kv *easyflash_bound_adapter = NULL;

/* The bounds of the library's mutable state, the section easyflash_state that the build gathers.
 * The linker defines both bounds. */
/* NOLINTNEXTLINE(*-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,*-identifier-naming) */
extern uint8_t __start_easyflash_state[];
/* NOLINTNEXTLINE(*-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,*-identifier-naming) */
extern uint8_t __stop_easyflash_state[];

/* Zeroes the library's state, so that the next start runs as a fresh boot does. The stores are
 * volatile, so the compiler cannot turn the loop into a call to memset. The function is not
 * instrumented, so the sanitizers do not check its stores. */
__attribute__((no_sanitize_address, noinline)) static void easyflash_kv_reset_library_state(void)
{
    volatile uint8_t *cursor = __start_easyflash_state;
    const volatile uint8_t *const end = __stop_easyflash_state;

    while (cursor != end) {
        *cursor = 0U;
        ++cursor;
    }
}

/* Resets the library's state and starts the library on the adapter's device, as a boot does. A
 * start on a blank device formats it. An assertion of the library during the start returns
 * EF_ENV_INIT_FAILED. */
static EfErrCode easyflash_kv_mount(struct easyflash_kv *adapter)
{
    EfErrCode result = EF_NO_ERR;

    easyflash_kv_reset_library_state();
    if (setjmp(adapter->assert_return) != 0) {
        adapter->in_library_call = false;
        return EF_ENV_INIT_FAILED;
    }
    adapter->in_library_call = true;
    result = easyflash_init();
    adapter->in_library_call = false;
    return result;
}

static const ef_env easyflash_kv_default_env[] = {
    {EASYFLASH_KV_DEFAULT_NAME, (void *)EASYFLASH_KV_DEFAULT_VALUE, 0U},
};

static bool easyflash_range_is_on_device(uint32_t address_bytes, size_t length_bytes)
{
    return (size_t)address_bytes <= EASYFLASH_KV_DEVICE_BYTES &&
           length_bytes <= EASYFLASH_KV_DEVICE_BYTES - (size_t)address_bytes;
}

EfErrCode ef_port_init(ef_env const **default_env, size_t *default_env_size)
{
    *default_env = easyflash_kv_default_env;
    *default_env_size = sizeof(easyflash_kv_default_env) / sizeof(easyflash_kv_default_env[0]);
    return EF_NO_ERR;
}

/* Fills the buffer of a refused read with zeros. The library reads the buffer of a port read
 * whatever status the read returns, so the zeros are the bytes that it reads after a refusal. */
static void easyflash_zero_fill(uint32_t *buf, size_t size)
{
    if (buf != NULL) {
        memset(buf, 0, size);
    }
}

/* Reads `size` bytes at `addr` into `buf`. A read that is out of the device or that the device
 * refuses returns EF_READ_ERR and leaves zeros in `buf`. */
EfErrCode ef_port_read(uint32_t addr, uint32_t *buf, size_t size)
{
    if (easyflash_bound_adapter == NULL || !easyflash_range_is_on_device(addr, size)) {
        easyflash_zero_fill(buf, size);
        return EF_READ_ERR;
    }
    if (fsim_read(easyflash_bound_adapter->device, addr, (uint8_t *)buf, size) == FSIM_STATUS_OK) {
        return EF_NO_ERR;
    }
    easyflash_zero_fill(buf, size);
    return EF_READ_ERR;
}

EfErrCode ef_port_write(uint32_t addr, const uint32_t *buf, size_t size)
{
    if (easyflash_bound_adapter == NULL || !easyflash_range_is_on_device(addr, size)) {
        return EF_WRITE_ERR;
    }
    return fsim_program(easyflash_bound_adapter->device, addr, (const uint8_t *)buf, size) ==
                   FSIM_STATUS_OK
               ? EF_NO_ERR
               : EF_WRITE_ERR;
}

/* Erases whole sectors only: the start and the size are multiples of the sector size. */
EfErrCode ef_port_erase(uint32_t addr, size_t size)
{
    const size_t first_sector = (size_t)addr / EF_ERASE_MIN_SIZE;
    const size_t sector_count = size / EF_ERASE_MIN_SIZE;

    if (easyflash_bound_adapter == NULL || (size_t)addr % EF_ERASE_MIN_SIZE != 0U ||
        size % EF_ERASE_MIN_SIZE != 0U || !easyflash_range_is_on_device(addr, size)) {
        return EF_ERASE_ERR;
    }
    for (size_t sector = first_sector; sector < first_sector + sector_count; ++sector) {
        if (fsim_erase_sector(easyflash_bound_adapter->device, sector) != FSIM_STATUS_OK) {
            return EF_ERASE_ERR;
        }
    }
    return EF_NO_ERR;
}

/* The device is accessed without locking: the adapter is not used from several threads. */
void ef_port_env_lock(void)
{
}

void ef_port_env_unlock(void)
{
}

/* The message of the library's assertion, as EF_ASSERT in the library's ef_def.h formats it. */
#define EASYFLASH_KV_ASSERT_FORMAT "(%s) has assert failed at %s.\n"

/* The library's messages are not printed by the adapter. The library's assertion writes its message
 * here and then spins forever, so during a library call this function returns to the call's entry
 * instead. */
void ef_log_debug(const char *file, const long line, const char *format, ...)
{
    (void)file;
    (void)line;
    if (easyflash_bound_adapter != NULL && easyflash_bound_adapter->in_library_call &&
        format != NULL && strcmp(format, EASYFLASH_KV_ASSERT_FORMAT) == 0) {
        longjmp(easyflash_bound_adapter->assert_return, 1);
    }
}

void ef_log_info(const char *format, ...)
{
    (void)format;
}

void ef_print(const char *format, ...)
{
    (void)format;
}

static bool easyflash_kv_key_length_is_valid(size_t key_length_bytes)
{
    return key_length_bytes >= 1U && key_length_bytes <= EASYFLASH_KV_MAX_KEY_BYTES;
}

static void easyflash_kv_encode_name(const uint8_t *key, size_t key_length_bytes, char *name)
{
    static const char digits[] = "0123456789abcdef";

    for (size_t index = 0U; index < key_length_bytes; ++index) {
        name[EASYFLASH_KV_HEX_DIGITS_PER_BYTE * index] =
            digits[key[index] >> EASYFLASH_KV_HEX_DIGIT_BITS];
        name[(EASYFLASH_KV_HEX_DIGITS_PER_BYTE * index) + 1U] =
            digits[key[index] & EASYFLASH_KV_HEX_DIGIT_MASK];
    }
    name[EASYFLASH_KV_HEX_DIGITS_PER_BYTE * key_length_bytes] = '\0';
}

static enum easyflash_kv_status easyflash_kv_start_status(EfErrCode result)
{
    switch (result) {
    case EF_READ_ERR:
    case EF_WRITE_ERR:
    case EF_ERASE_ERR:
        return EASYFLASH_KV_STATUS_DEVICE_ERROR;
    default:
        return EASYFLASH_KV_STATUS_LIBRARY_ERROR;
    }
}

bool easyflash_kv_supports_geometry(const struct fsim_geometry *geometry)
{
    return geometry != NULL && geometry->sector_size_bytes == EASYFLASH_KV_SECTOR_SIZE_BYTES &&
           geometry->sector_count == EASYFLASH_KV_SECTOR_COUNT && geometry->read_unit_bytes == 1U &&
           geometry->program_unit_bytes == 1U;
}

enum easyflash_kv_status easyflash_kv_create(struct fsim_device *device,
                                             struct easyflash_kv **adapter_out)
{
    struct fsim_geometry geometry = {0};
    struct easyflash_kv *adapter = NULL;
    EfErrCode result = EF_NO_ERR;

    if (adapter_out == NULL || device == NULL) {
        return EASYFLASH_KV_STATUS_INVALID_ARGUMENT;
    }
    *adapter_out = NULL;
    if (fsim_device_get_geometry(device, &geometry) != FSIM_STATUS_OK) {
        return EASYFLASH_KV_STATUS_DEVICE_ERROR;
    }
    if (!easyflash_kv_supports_geometry(&geometry)) {
        return EASYFLASH_KV_STATUS_INVALID_ARGUMENT;
    }
    if (easyflash_bound_adapter != NULL) {
        return EASYFLASH_KV_STATUS_BUSY;
    }
    adapter = calloc(1U, sizeof(*adapter));
    if (adapter == NULL) {
        return EASYFLASH_KV_STATUS_NO_MEMORY;
    }
    adapter->device = device;
    easyflash_bound_adapter = adapter;
    result = easyflash_kv_mount(adapter);
    if (result != EF_NO_ERR) {
        easyflash_bound_adapter = NULL;
        free(adapter);
        return easyflash_kv_start_status(result);
    }
    *adapter_out = adapter;
    return EASYFLASH_KV_STATUS_OK;
}

void easyflash_kv_destroy(struct easyflash_kv *adapter)
{
    if (adapter == NULL) {
        return;
    }
    if (easyflash_bound_adapter == adapter) {
        easyflash_bound_adapter = NULL;
    }
    free(adapter);
}

static enum kv_status easyflash_kv_write_status(EfErrCode result)
{
    switch (result) {
    case EF_NO_ERR:
        return KV_STATUS_OK;
    case EF_ENV_FULL:
        return KV_STATUS_NO_SPACE;
    case EF_ENV_NAME_ERR:
        return KV_STATUS_INVALID_ARGUMENT;
    default:
        return KV_STATUS_IO_ERROR;
    }
}

static enum kv_status easyflash_kv_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                       const uint8_t *value, size_t value_length_bytes)
{
    struct easyflash_kv *adapter = context;
    char name[EASYFLASH_KV_NAME_CAPACITY];
    EfErrCode result = EF_NO_ERR;

    if (context == NULL || key == NULL || value == NULL || value_length_bytes == 0U ||
        !easyflash_kv_key_length_is_valid(key_length_bytes)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    easyflash_kv_encode_name(key, key_length_bytes, name);
    if (setjmp(adapter->assert_return) != 0) {
        adapter->in_library_call = false;
        return KV_STATUS_IO_ERROR;
    }
    adapter->in_library_call = true;
    result = ef_set_env_blob(name, value, value_length_bytes);
    adapter->in_library_call = false;
    return easyflash_kv_write_status(result);
}

/* Reads the length first, so that a value that does not fit leaves the caller's buffer untouched.
 */
static enum kv_status easyflash_kv_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                       uint8_t *value, size_t value_capacity_bytes,
                                       size_t *value_length_out)
{
    struct easyflash_kv *adapter = context;
    char name[EASYFLASH_KV_NAME_CAPACITY];
    size_t value_length = 0U;

    if (context == NULL || key == NULL || value_length_out == NULL ||
        !easyflash_kv_key_length_is_valid(key_length_bytes) ||
        (value == NULL && value_capacity_bytes != 0U)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    easyflash_kv_encode_name(key, key_length_bytes, name);
    if (setjmp(adapter->assert_return) != 0) {
        adapter->in_library_call = false;
        return KV_STATUS_IO_ERROR;
    }
    adapter->in_library_call = true;
    (void)ef_get_env_blob(name, NULL, 0U, &value_length);
    adapter->in_library_call = false;
    if (value_length == 0U) {
        return KV_STATUS_NOT_FOUND;
    }
    if (value_length > value_capacity_bytes) {
        return KV_STATUS_BUFFER_TOO_SMALL;
    }
    adapter->in_library_call = true;
    (void)ef_get_env_blob(name, value, value_capacity_bytes, &value_length);
    adapter->in_library_call = false;
    *value_length_out = value_length;
    return KV_STATUS_OK;
}

static enum kv_status easyflash_kv_remove(void *context, const uint8_t *key,
                                          size_t key_length_bytes)
{
    struct easyflash_kv *adapter = context;
    char name[EASYFLASH_KV_NAME_CAPACITY];
    EfErrCode result = EF_NO_ERR;

    if (context == NULL || key == NULL || !easyflash_kv_key_length_is_valid(key_length_bytes)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    easyflash_kv_encode_name(key, key_length_bytes, name);
    if (setjmp(adapter->assert_return) != 0) {
        adapter->in_library_call = false;
        return KV_STATUS_IO_ERROR;
    }
    adapter->in_library_call = true;
    result = ef_del_env(name);
    adapter->in_library_call = false;
    switch (result) {
    case EF_NO_ERR:
        return KV_STATUS_OK;
    case EF_ENV_NAME_ERR:
        return KV_STATUS_NOT_FOUND;
    case EF_ENV_FULL:
        return KV_STATUS_NO_SPACE;
    default:
        return KV_STATUS_IO_ERROR;
    }
}

/* The library writes each change to the flash when the change is made, and its save call does
 * nothing in this mode, so sync has no flash operation to perform. */
static enum kv_status easyflash_kv_sync(void *context)
{
    struct easyflash_kv *adapter = context;
    EfErrCode result = EF_NO_ERR;

    if (context == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    if (setjmp(adapter->assert_return) != 0) {
        adapter->in_library_call = false;
        return KV_STATUS_IO_ERROR;
    }
    adapter->in_library_call = true;
    result = ef_save_env();
    adapter->in_library_call = false;
    return easyflash_kv_write_status(result);
}

/* Resets the library's RAM and mounts the store again, as a reboot does. The adapter must be the
 * bound one. */
static enum kv_status easyflash_kv_reopen(void *context)
{
    struct easyflash_kv *adapter = context;

    if (context == NULL || context != easyflash_bound_adapter) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    return easyflash_kv_mount(adapter) == EF_NO_ERR ? KV_STATUS_OK : KV_STATUS_IO_ERROR;
}

struct kv_store easyflash_kv_as_store(struct easyflash_kv *adapter)
{
    struct kv_store store = {.context = adapter,
                             .put = easyflash_kv_put,
                             .get = easyflash_kv_get,
                             .remove = easyflash_kv_remove,
                             .sync = easyflash_kv_sync,
                             .reopen = easyflash_kv_reopen,
                             .maintenance = NULL};
    return store;
}
