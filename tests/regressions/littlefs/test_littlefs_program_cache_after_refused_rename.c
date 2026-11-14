/* fork, waitpid, dup and dup2 are POSIX.1-2008 functions. */
/* NOLINTNEXTLINE(*-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,*-identifier-naming) */
#define _POSIX_C_SOURCE 200809L

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <fcntl.h>
#include <flashsim/flashsim.h>
#include <lfs.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <unity.h>

/* A refused directory commit leaves the program cache staged, and the next commit asserts.
 *
 * A put of the adapter's kind through the LittleFS API alone creates a staging file, writes 16
 * bytes, closes it and renames it to the key's name. The volume has 8 blocks of 256 bytes on the
 * generic NOR profile (LittleFS block size 256, read and program size 16, cache 256, lookahead 16,
 * block cycles 100). From the ninth put on, the root directory outgrows its block while every
 * block is in use, so lfs_dir_split cannot allocate (lfs.c:2190) and the compaction goes on with
 * the directory in one block. At the eleventh put the compacted directory does not fit: its commit
 * region ends at block size minus 8 = 248 bytes, so the move-state attribute that the rename
 * across two metadata pairs adds (16 bytes after the 247 staged ones) makes lfs_dir_commitattr
 * return LFS_ERR_NOSPC (lfs.c:1627). lfs_dir_compact returns it (lfs.c:2062-2069) with block 3
 * erased and 247 bytes of the directory staged in the program cache. The path of a corrupt block
 * drops that cache (lfs.c:2099) and so does the start of a compaction (lfs.c:2346); this
 * no-space return does not. The open of the twelfth staging file commits to another metadata
 * pair, and lfs_bd_prog asserts that the cache is empty (lfs.c:263). No power cut and no injected
 * fault is involved.
 *
 * The asserting open aborts the process, so every run that reaches it is made in a child process,
 * and its wait status is the outcome. A child that gets to the end of its sequence exits with 0
 * when no rename was refused, with 102 when one was, with 101 when another call failed, and with
 * 100 when the volume cannot be set up. */

#define BLOCK_SIZE_BYTES      256U
#define BLOCK_COUNT           8U
#define READ_SIZE_BYTES       16U
#define PROG_SIZE_BYTES       16U
#define CACHE_SIZE_BYTES      256U
#define LOOKAHEAD_BYTES       16U
#define BLOCK_CYCLES          100
#define VALUE_BYTES           16U
#define VALUE_FILL            0x5AU
#define COMPLETE_PUT_COUNT    11U
#define OPEN_PUT_INDEX        11U
#define PUT_COUNT             12U
#define REFUSED_PUT_INDEX     10U
#define STAGED_BLOCK          3U
#define STAGED_OFFSET_BYTES   0U
#define STAGED_SIZE_BYTES     247U
#define NO_PUT_SKIPPED        SIZE_MAX
#define NULL_BLOCK            ((lfs_block_t) - 1)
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

struct volume {
    struct fsim_device *device;
    uint8_t read_buffer[CACHE_SIZE_BYTES];
    uint8_t prog_buffer[CACHE_SIZE_BYTES];
    uint8_t lookahead_buffer[LOOKAHEAD_BYTES];
    struct lfs_config config;
    lfs_t filesystem;
};

struct put_result {
    int staging_status;
    int rename_status;
};

static struct volume test_volume;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_volume.device);
    memset(&test_volume, 0, sizeof(test_volume));
}

static int read_block(const struct lfs_config *config, lfs_block_t block, lfs_off_t offset,
                      void *buffer, lfs_size_t size)
{
    struct fsim_device *device = config->context;
    const size_t address = ((size_t)block * BLOCK_SIZE_BYTES) + offset;
    return fsim_read(device, address, buffer, size) == FSIM_STATUS_OK ? 0 : LFS_ERR_IO;
}

static int program_block(const struct lfs_config *config, lfs_block_t block, lfs_off_t offset,
                         const void *buffer, lfs_size_t size)
{
    struct fsim_device *device = config->context;
    const size_t address = ((size_t)block * BLOCK_SIZE_BYTES) + offset;
    return fsim_program(device, address, buffer, size) == FSIM_STATUS_OK ? 0 : LFS_ERR_IO;
}

static int erase_block(const struct lfs_config *config, lfs_block_t block)
{
    struct fsim_device *device = config->context;
    return fsim_erase_sector(device, block) == FSIM_STATUS_OK ? 0 : LFS_ERR_IO;
}

static int sync_block(const struct lfs_config *config)
{
    (void)config;
    return 0;
}

/* Creates the device and the configuration, then formats and mounts the volume. Returns false when
 * a step fails. */
static bool create_volume(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = BLOCK_SIZE_BYTES,
                                           .sector_count = BLOCK_COUNT,
                                           .read_unit_bytes = READ_SIZE_BYTES,
                                           .program_unit_bytes = PROG_SIZE_BYTES};
    struct lfs_config *config = &test_volume.config;

    if (fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_volume.device) !=
        FSIM_STATUS_OK) {
        return false;
    }
    config->context = test_volume.device;
    config->read = read_block;
    config->prog = program_block;
    config->erase = erase_block;
    config->sync = sync_block;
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
    return lfs_format(&test_volume.filesystem, config) == 0 &&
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
 * when the staging file is complete; otherwise its status is 0. */
static struct put_result run_complete_put(size_t put_index)
{
    struct put_result result = {.staging_status = stage_file(put_index), .rename_status = 0};

    if (result.staging_status == 0) {
        result.rename_status =
            lfs_rename(&test_volume.filesystem, staging_names[put_index], key_names[put_index]);
    }
    return result;
}

/* Runs the complete puts and then the open of the twelfth staging file, leaving out the put
 * `skipped_put`, and ends the process with the status that the header comment names when the
 * sequence gets to its end. The open is the call that asserts. */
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
        const struct put_result result = run_complete_put(put_index);
        rename_refused = rename_refused || result.rename_status == LFS_ERR_NOSPC;
        if (result.staging_status != 0 ||
            (result.rename_status != 0 && result.rename_status != LFS_ERR_NOSPC)) {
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

/* The first ten puts leave the program cache empty. The eleventh put's rename returns the no-space
 * status, and the cache then holds block 3 from its start with 247 bytes, the bytes of the
 * compacted directory that precede the move-state attribute that does not fit before the commit
 * end of 248 bytes. */
static void test_the_eleventh_rename_is_refused_and_leaves_block_3_in_the_program_cache(void)
{
    char message[MESSAGE_BYTES];
    struct put_result results[COMPLETE_PUT_COUNT] = {{0, 0}};
    lfs_block_t cache_blocks[COMPLETE_PUT_COUNT] = {0};

    (void)fflush(stdout);
    const int saved_stdout = dup(STDOUT_FILENO);
    if (saved_stdout < 0) {
        TEST_FAIL_MESSAGE("dup failed");
    }
    TEST_ASSERT_TRUE(redirect_to_null(STDOUT_FILENO));
    const bool created = create_volume();
    for (size_t put_index = 0U; created && put_index < COMPLETE_PUT_COUNT; ++put_index) {
        results[put_index] = run_complete_put(put_index);
        cache_blocks[put_index] = test_volume.filesystem.pcache.block;
    }
    (void)fflush(stdout);
    (void)dup2(saved_stdout, STDOUT_FILENO);
    (void)close(saved_stdout);

    TEST_ASSERT_TRUE(created);
    for (size_t put_index = 0U; put_index < REFUSED_PUT_INDEX; ++put_index) {
        (void)snprintf(message, sizeof(message), "put %u", (unsigned)put_index);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, results[put_index].staging_status, message);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, results[put_index].rename_status, message);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(NULL_BLOCK, cache_blocks[put_index], message);
    }
    TEST_ASSERT_EQUAL_INT(0, results[REFUSED_PUT_INDEX].staging_status);
    TEST_ASSERT_EQUAL_INT(LFS_ERR_NOSPC, results[REFUSED_PUT_INDEX].rename_status);
    TEST_ASSERT_EQUAL_UINT32(STAGED_BLOCK, cache_blocks[REFUSED_PUT_INDEX]);
    TEST_ASSERT_EQUAL_UINT32(STAGED_OFFSET_BYTES, test_volume.filesystem.pcache.off);
    TEST_ASSERT_EQUAL_UINT32(STAGED_SIZE_BYTES, test_volume.filesystem.pcache.size);
}

/* The full sequence: the open of the twelfth staging file is the commit that finds the program
 * cache staged by the refused rename, and the child ends with SIGABRT. */
static void test_the_open_after_the_refused_rename_aborts_on_the_staged_program_cache(void)
{
    const int status = wait_status_of_sequence(NO_PUT_SKIPPED);

    TEST_ASSERT_TRUE(WIFSIGNALED(status));
    TEST_ASSERT_EQUAL_INT(SIGABRT, WTERMSIG(status));
}

/* Without the open, the sequence ends at the refused rename: the child exits with the refusal
 * status and no assertion fires. */
static void test_without_the_open_the_refused_rename_ends_the_run_without_an_abort(void)
{
    const int status = wait_status_of_sequence(OPEN_PUT_INDEX);

    TEST_ASSERT_TRUE(WIFEXITED(status));
    TEST_ASSERT_EQUAL_INT(STATUS_RENAME_REFUSED, WEXITSTATUS(status));
}

/* Without any one of the eleven complete puts, ten complete puts and the open follow one another
 * with no refused rename and no abort, and the child exits with 0 for each of the eleven. */
static void test_removing_any_one_complete_put_removes_the_refusal_and_the_abort(void)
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
    RUN_TEST(test_the_eleventh_rename_is_refused_and_leaves_block_3_in_the_program_cache);
    RUN_TEST(test_the_open_after_the_refused_rename_aborts_on_the_staged_program_cache);
    RUN_TEST(test_without_the_open_the_refused_rename_ends_the_run_without_an_abort);
    RUN_TEST(test_removing_any_one_complete_put_removes_the_refusal_and_the_abort);
    return UNITY_END();
}
