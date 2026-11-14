/* fork, waitpid, dup and dup2 are POSIX.1-2008 functions. */
/* NOLINTNEXTLINE(*-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,*-identifier-naming) */
#define _POSIX_C_SOURCE 200809L

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <bd/lfs_emubd.h>
#include <fcntl.h>
#include <lfs.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <unity.h>

/* The program-cache assertion of LittleFS, reached on the emulated block device of the library's
 * own test runner, with no power cut.
 *
 * The volume is the emulator (lfs_emubd) with 8 blocks of 256 bytes, read and program size 16,
 * erase value 0xFF and block cycles 100. A put creates a staging file, writes 16 bytes, closes it
 * and renames it to the key's name. The eleventh put's rename returns LFS_ERR_NOSPC from
 * lfs_dir_compact (lfs.c:2062-2069) with 247 bytes of the root directory staged in the program
 * cache. The open of the twelfth staging file commits to another metadata pair, and lfs_bd_prog
 * asserts that the cache is empty (lfs.c:263), so the child process aborts.
 *
 * The asserting open aborts the process, so every sequence runs in a child process, and its wait
 * status is the outcome. A child that gets to the end of its sequence exits with 0 when no rename
 * was refused, with 102 when one was, with 101 when another call failed, and with 100 when the
 * volume cannot be set up. */

#define BLOCK_SIZE_BYTES      256U
#define BLOCK_COUNT           8U
#define READ_SIZE_BYTES       16U
#define PROG_SIZE_BYTES       16U
#define CACHE_SIZE_BYTES      256U
#define LOOKAHEAD_BYTES       16U
#define BLOCK_CYCLES          100
#define ERASE_VALUE           0xFF
#define VALUE_BYTES           16U
#define VALUE_FILL            0x5AU
#define COMPLETE_PUT_COUNT    11U
#define OPEN_PUT_INDEX        11U
#define PUT_COUNT             12U
#define NO_PUT_SKIPPED        SIZE_MAX
#define STATUS_END_REACHED    0
#define STATUS_SETUP_FAILED   100
#define STATUS_CALL_FAILED    101
#define STATUS_RENAME_REFUSED 102
#define MESSAGE_BYTES         48U

/* The staging name of each put and the key name that it is renamed to. The twelfth put has no key
 * name, since it stops at its open. */
static const char *const staging_names[PUT_COUNT] = {
    "t4c000000", "t47000000", "t5d000000", "t41000000", "t19000000", "t03000000",
    "t23000000", "t5e000000", "t12000000", "t45000000", "t39000000", "t18000000"};
static const char *const key_names[COMPLETE_PUT_COUNT] = {
    "k4c000000", "k47000000", "k5d000000", "k41000000", "k19000000", "k03000000",
    "k23000000", "k5e000000", "k12000000", "k45000000", "k39000000"};

static const struct lfs_emubd_config device_config = {
    .read_size = READ_SIZE_BYTES,
    .prog_size = PROG_SIZE_BYTES,
    .erase_size = BLOCK_SIZE_BYTES,
    .erase_count = BLOCK_COUNT,
    .erase_value = ERASE_VALUE,
};

struct volume {
    lfs_emubd_t device;
    uint8_t read_buffer[CACHE_SIZE_BYTES];
    uint8_t prog_buffer[CACHE_SIZE_BYTES];
    uint8_t lookahead_buffer[LOOKAHEAD_BYTES];
    struct lfs_config config;
    lfs_t filesystem;
};

static struct volume test_volume;

void setUp(void)
{
}

void tearDown(void)
{
}

/* Creates the emulated device and the configuration, then formats and mounts the volume. Returns
 * false when a step fails. */
static bool create_volume(void)
{
    struct lfs_config *config = &test_volume.config;

    config->context = &test_volume.device;
    config->read = lfs_emubd_read;
    config->prog = lfs_emubd_prog;
    config->erase = lfs_emubd_erase;
    config->sync = lfs_emubd_sync;
    config->read_size = READ_SIZE_BYTES;
    config->prog_size = PROG_SIZE_BYTES;
    config->block_size = BLOCK_SIZE_BYTES;
    config->block_count = BLOCK_COUNT;
    config->block_cycles = BLOCK_CYCLES;
    config->cache_size = CACHE_SIZE_BYTES;
    config->lookahead_size = LOOKAHEAD_BYTES;
    config->read_buffer = test_volume.read_buffer;
    config->prog_buffer = test_volume.prog_buffer;
    config->lookahead_buffer = test_volume.lookahead_buffer;
    return lfs_emubd_create(config, &device_config) == 0 &&
           lfs_format(&test_volume.filesystem, config) == 0 &&
           lfs_mount(&test_volume.filesystem, config) == 0;
}

/* Opens the staging file of put `put_index`, writes the value and closes it. Returns 0 or the
 * status of the first call that fails. */
static int stage_file(size_t put_index)
{
    uint8_t value[VALUE_BYTES];
    lfs_file_t file;

    memset(value, VALUE_FILL, sizeof(value));
    int status = lfs_file_open(&test_volume.filesystem, &file, staging_names[put_index],
                               LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC);
    if (status != 0) {
        return status;
    }
    const lfs_ssize_t written = lfs_file_write(&test_volume.filesystem, &file, value, VALUE_BYTES);
    if (written != (lfs_ssize_t)VALUE_BYTES) {
        return written < 0 ? (int)written : LFS_ERR_IO;
    }
    return lfs_file_close(&test_volume.filesystem, &file);
}

/* Runs one complete put: the staging file, then the rename to the key name. The rename runs only
 * when the staging file is complete. Returns the status of the first call that fails, or of the
 * rename. */
static int run_complete_put(size_t put_index, int *rename_status)
{
    const int staging_status = stage_file(put_index);

    *rename_status = 0;
    if (staging_status == 0) {
        *rename_status =
            lfs_rename(&test_volume.filesystem, staging_names[put_index], key_names[put_index]);
    }
    return staging_status;
}

/* Runs the complete puts, leaving out the put `skipped_put`, and then the open of the twelfth
 * staging file. The child ends with the status that the header comment names when the sequence
 * gets to its end. The open is the call that asserts. */
static void run_sequence_in_child(size_t skipped_put)
{
    bool rename_refused = false;
    lfs_file_t file;

    if (!create_volume()) {
        _exit(STATUS_SETUP_FAILED);
    }
    for (size_t put_index = 0U; put_index < COMPLETE_PUT_COUNT; ++put_index) {
        if (put_index == skipped_put) {
            continue;
        }
        int rename_status = 0;
        const int staging_status = run_complete_put(put_index, &rename_status);
        rename_refused = rename_refused || rename_status == LFS_ERR_NOSPC;
        if (staging_status != 0 || (rename_status != 0 && rename_status != LFS_ERR_NOSPC)) {
            _exit(STATUS_CALL_FAILED);
        }
    }
    if (skipped_put != OPEN_PUT_INDEX &&
        lfs_file_open(&test_volume.filesystem, &file, staging_names[OPEN_PUT_INDEX],
                      LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC) != 0) {
        _exit(STATUS_CALL_FAILED);
    }
    _exit(rename_refused ? STATUS_RENAME_REFUSED : STATUS_END_REACHED);
}

/* Redirects the file descriptor `target_fd` to /dev/null. Returns false when the redirection
 * fails. */
static bool redirect_to_null(int target_fd)
{
    const int null_fd = open("/dev/null", O_WRONLY);

    if (null_fd < 0) {
        return false;
    }
    const bool redirected = dup2(null_fd, target_fd) >= 0;
    (void)close(null_fd);
    return redirected;
}

/* Runs the sequence without the put `skipped_put` in a child process with its output silenced
 * (LittleFS prints its no-space messages to standard output) and returns the wait status of the
 * child. */
static int wait_status_of_sequence(size_t skipped_put)
{
    int status = 0;

    (void)fflush(stdout);
    (void)fflush(stderr);
    const pid_t child = fork();
    if (child < 0) {
        TEST_FAIL_MESSAGE("fork failed");
    }
    if (child == 0) {
        if (!redirect_to_null(STDOUT_FILENO) || !redirect_to_null(STDERR_FILENO)) {
            _exit(STATUS_SETUP_FAILED);
        }
        run_sequence_in_child(skipped_put);
    }
    TEST_ASSERT_EQUAL_INT(child, waitpid(child, &status, 0));
    return status;
}

/* The full sequence: the open of the twelfth staging file finds the program cache staged by the
 * refused rename, and the child ends with SIGABRT in lfs_bd_prog. */
static void test_twelve_puts_abort_in_program_cache_on_the_emulated_device(void)
{
    const int status = wait_status_of_sequence(NO_PUT_SKIPPED);

    TEST_ASSERT_TRUE(WIFSIGNALED(status));
    TEST_ASSERT_EQUAL_INT(SIGABRT, WTERMSIG(status));
}

/* Without the open, the sequence ends at the refused rename: the child exits with the refusal
 * status and no assertion fires. */
static void test_without_the_open_the_refused_rename_ends_without_an_abort(void)
{
    const int status = wait_status_of_sequence(OPEN_PUT_INDEX);

    TEST_ASSERT_TRUE(WIFEXITED(status));
    TEST_ASSERT_EQUAL_INT(STATUS_RENAME_REFUSED, WEXITSTATUS(status));
}

/* Without any one of the eleven complete puts, the remaining puts and the open run with no refused
 * rename and no abort, and the child exits with 0 for each skipped put. */
static void test_removing_any_one_complete_put_removes_the_abort(void)
{
    char message[MESSAGE_BYTES];

    for (size_t skipped_put = 0U; skipped_put < COMPLETE_PUT_COUNT; ++skipped_put) {
        const int status = wait_status_of_sequence(skipped_put);

        (void)snprintf(message, sizeof(message), "skipped put %u", (unsigned)skipped_put);
        TEST_ASSERT_TRUE_MESSAGE(WIFEXITED(status), message);
        TEST_ASSERT_EQUAL_INT_MESSAGE(STATUS_END_REACHED, WEXITSTATUS(status), message);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_twelve_puts_abort_in_program_cache_on_the_emulated_device);
    RUN_TEST(test_without_the_open_the_refused_rename_ends_without_an_abort);
    RUN_TEST(test_removing_any_one_complete_put_removes_the_abort);
    return UNITY_END();
}
