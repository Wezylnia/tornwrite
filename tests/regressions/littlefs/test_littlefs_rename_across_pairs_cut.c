#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <lfs.h>
#include <unity.h>

/* A rename between two metadata pairs, cut between its two commits.
 *
 * The volume holds the directory /dir with the file /dir/x, and the root holds the files keep, old
 * and small. lfs_rename("/old", "/dir/moved") moves the entry to another metadata pair, so it
 * commits twice. Between the commits the medium holds a pending move, which hides the old entry.
 * The pending move maps the ids of the source directory in lfs_dir_getslice (lfs.c:727-734) and in
 * lfs_dir_fetchmatch (lfs.c:1360-1367). For the entry that follows the moved one, the id check of
 * lfs_dir_getslice takes the entry as the moved one and reports it absent, so after a cut between
 * the commits the entry small is missing from the root listing and lfs_stat reports it absent. The
 * first change of the volume completes the move, and the entry is back.
 *
 * A cut before operation k is clean: operation k does not start, and every later operation fails
 * until the device is reopened. The operation indices are one-based and count every device
 * operation from the device's creation, reads included. FIRST_RENAME_PROGRAM and
 * SECOND_RENAME_PROGRAM are the indices of the rename's first and second program: a cut before the
 * first drops both commits, and a cut before the second keeps the first commit. The device is the
 * generic NOR profile of 16 sectors of 4096 bytes, one-byte read and program units. The littlefs
 * geometry is the issue's: block size 4096, 16 blocks, read and program size 16, cache 256,
 * lookahead 128. */

#define BLOCK_SIZE_BYTES 4096U
#define BLOCK_COUNT      16U
#define READ_SIZE_BYTES  16U
#define PROG_SIZE_BYTES  16U
#define CACHE_SIZE_BYTES 256U
#define LOOKAHEAD_BYTES  128U
#define LISTING_CAPACITY 8U

/* The one-based operation index of the rename's first and second program, found by the dry run. The
 * device counts every operation from its creation: the format, the creation of the directory and of
 * its file, and the creation of the root files come before the rename. */
#define FIRST_RENAME_PROGRAM  130U
#define SECOND_RENAME_PROGRAM 146U

struct volume {
    struct fsim_device *device;
    uint8_t read_buffer[CACHE_SIZE_BYTES];
    uint8_t prog_buffer[CACHE_SIZE_BYTES];
    uint8_t lookahead_buffer[LOOKAHEAD_BYTES];
    struct lfs_config config;
    lfs_t filesystem;
};

static struct volume test_volume;
static struct choice_driver *test_choices;
static uint64_t first_program_seen;
static uint64_t second_program_seen;
static uint32_t programs_seen;
static bool recording_programs;

void setUp(void)
{
    memset(&test_volume, 0, sizeof(test_volume));
    test_choices = NULL;
    first_program_seen = 0U;
    second_program_seen = 0U;
    programs_seen = 0U;
    recording_programs = false;
}

void tearDown(void)
{
    fsim_device_destroy(test_volume.device);
    choice_driver_destroy(test_choices);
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

static void create_device(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = BLOCK_SIZE_BYTES,
                                           .sector_count = BLOCK_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_create(&geometry, &fsim_profile_generic_nor,
                                                             &test_volume.device));
    struct lfs_config *config = &test_volume.config;
    config->context = test_volume.device;
    config->read = read_block;
    config->prog = program_block;
    config->erase = erase_block;
    config->sync = sync_block;
    config->read_size = READ_SIZE_BYTES;
    config->prog_size = PROG_SIZE_BYTES;
    config->block_size = BLOCK_SIZE_BYTES;
    config->block_count = BLOCK_COUNT;
    config->block_cycles = -1;
    config->cache_size = CACHE_SIZE_BYTES;
    config->lookahead_size = LOOKAHEAD_BYTES;
    config->read_buffer = test_volume.read_buffer;
    config->prog_buffer = test_volume.prog_buffer;
    config->lookahead_buffer = test_volume.lookahead_buffer;
}

static void create_file(const char *path)
{
    lfs_file_t file;
    TEST_ASSERT_EQUAL_INT(
        0, lfs_file_open(&test_volume.filesystem, &file, path, LFS_O_WRONLY | LFS_O_CREAT));
    TEST_ASSERT_EQUAL_INT(0, lfs_file_close(&test_volume.filesystem, &file));
}

/* Formats the volume and creates /dir/x, /keep, /old and /small. The volume stays mounted. */
static void create_volume(void)
{
    create_device();
    TEST_ASSERT_EQUAL_INT(0, lfs_format(&test_volume.filesystem, &test_volume.config));
    TEST_ASSERT_EQUAL_INT(0, lfs_mount(&test_volume.filesystem, &test_volume.config));
    TEST_ASSERT_EQUAL_INT(0, lfs_mkdir(&test_volume.filesystem, "/dir"));
    create_file("/dir/x");
    create_file("/keep");
    create_file("/old");
    create_file("/small");
}

/* Records the global indices of the first two programs of the rename. */
static void record_rename_programs(void *context, uint64_t operation_index,
                                   enum fsim_trace_operation operation, uint64_t address_bytes,
                                   uint64_t length_bytes)
{
    (void)context;
    (void)address_bytes;
    (void)length_bytes;
    if (!recording_programs || operation != FSIM_TRACE_OPERATION_PROGRAM) {
        return;
    }
    if (programs_seen == 0U) {
        first_program_seen = operation_index;
    } else if (programs_seen == 1U) {
        second_program_seen = operation_index;
    }
    ++programs_seen;
}

/* Lists the names of a directory, in the order that lfs_dir_read gives them, including "." and
 * "..". Returns the number of names. */
static size_t list_directory(const char *path, char names[][LFS_NAME_MAX + 1], size_t capacity)
{
    lfs_dir_t directory;
    struct lfs_info info;
    size_t count = 0U;
    TEST_ASSERT_EQUAL_INT(0, lfs_dir_open(&test_volume.filesystem, &directory, path));
    int result = 0;
    while ((result = lfs_dir_read(&test_volume.filesystem, &directory, &info)) > 0) {
        if (count == capacity) {
            TEST_FAIL_MESSAGE("the listing is longer than the names array");
        }
        /* The name has at most LFS_NAME_MAX bytes and the slot holds LFS_NAME_MAX + 1, so the copy
         * is never truncated and the result of snprintf cannot change the listing. */
        (void)snprintf(names[count], sizeof(names[count]), "%s", info.name);
        ++count;
    }
    TEST_ASSERT_EQUAL_INT(0, result);
    TEST_ASSERT_EQUAL_INT(0, lfs_dir_close(&test_volume.filesystem, &directory));
    return count;
}

/* Reopens the device after the cut and mounts the volume again, as a restart does. */
static void restart(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_volume.device));
    TEST_ASSERT_EQUAL_INT(0, lfs_mount(&test_volume.filesystem, &test_volume.config));
}

/* Creates the volume and cuts the rename before the program with the one-based index
 * `cut_operation`. Returns the rename's status. */
static int rename_with_clean_cut_before(uint64_t cut_operation)
{
    create_volume();
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &test_choices));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_arm_clean_cut(test_volume.device, cut_operation, test_choices));
    return lfs_rename(&test_volume.filesystem, "/old", "/dir/moved");
}

/* The dry run: the first two programs of the rename have the operation indices that the cuts use.
 * The rename runs without a cut. */
static void test_the_first_two_programs_of_the_rename_have_the_recorded_indices(void)
{
    create_volume();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_operation_observer(
                                              test_volume.device, record_rename_programs, NULL));
    recording_programs = true;
    TEST_ASSERT_EQUAL_INT(0, lfs_rename(&test_volume.filesystem, "/old", "/dir/moved"));
    TEST_ASSERT_EQUAL_UINT64(FIRST_RENAME_PROGRAM, first_program_seen);
    TEST_ASSERT_EQUAL_UINT64(SECOND_RENAME_PROGRAM, second_program_seen);
}

/* A cut before the first program of the rename drops both commits. Every entry is listed where it
 * was before the rename, and small is present with its file size. */
static void test_cut_before_the_first_program_lists_every_entry(void)
{
    char names[LISTING_CAPACITY][LFS_NAME_MAX + 1];
    struct lfs_info info;
    const int rename_status = rename_with_clean_cut_before(FIRST_RENAME_PROGRAM);
    restart();

    TEST_ASSERT_EQUAL_INT(LFS_ERR_IO, rename_status);
    TEST_ASSERT_EQUAL_UINT(6U, list_directory("/", names, LISTING_CAPACITY));
    TEST_ASSERT_EQUAL_STRING(".", names[0]);
    TEST_ASSERT_EQUAL_STRING("..", names[1]);
    TEST_ASSERT_EQUAL_STRING("dir", names[2]);
    TEST_ASSERT_EQUAL_STRING("keep", names[3]);
    TEST_ASSERT_EQUAL_STRING("old", names[4]);
    TEST_ASSERT_EQUAL_STRING("small", names[5]);
    TEST_ASSERT_EQUAL_UINT(3U, list_directory("/dir", names, LISTING_CAPACITY));
    TEST_ASSERT_EQUAL_STRING("x", names[2]);
    TEST_ASSERT_EQUAL_INT(0, lfs_stat(&test_volume.filesystem, "/small", &info));
    TEST_ASSERT_EQUAL_INT(LFS_TYPE_REG, info.type);
}

/* A cut between the two commits, before the second program: the pending move hides old, as
 * intended, but it also hides small, which follows the moved entry in the root. The listing of the
 * root lacks small, and lfs_stat reports it absent, until the next change of the volume completes
 * the move. */
static void test_cut_between_the_commits_hides_the_entry_after_the_moved_one(void)
{
    char names[LISTING_CAPACITY][LFS_NAME_MAX + 1];
    struct lfs_info info;
    const int rename_status = rename_with_clean_cut_before(SECOND_RENAME_PROGRAM);
    restart();

    TEST_ASSERT_EQUAL_INT(LFS_ERR_IO, rename_status);
    TEST_ASSERT_EQUAL_UINT(4U, list_directory("/", names, LISTING_CAPACITY));
    TEST_ASSERT_EQUAL_STRING(".", names[0]);
    TEST_ASSERT_EQUAL_STRING("..", names[1]);
    TEST_ASSERT_EQUAL_STRING("dir", names[2]);
    TEST_ASSERT_EQUAL_STRING("keep", names[3]);
    TEST_ASSERT_EQUAL_UINT(4U, list_directory("/dir", names, LISTING_CAPACITY));
    TEST_ASSERT_EQUAL_STRING("moved", names[2]);
    TEST_ASSERT_EQUAL_STRING("x", names[3]);
    TEST_ASSERT_EQUAL_INT(LFS_ERR_NOENT, lfs_stat(&test_volume.filesystem, "/small", &info));
}

/* A cut between the commits, then one change of the volume after the restart. The change lists
 * small again, lfs_stat finds it, and the moved entry stays in /dir. */
static void test_the_first_change_after_a_cut_between_the_commits_lists_the_entry_again(void)
{
    char names[LISTING_CAPACITY][LFS_NAME_MAX + 1];
    struct lfs_info info;
    const int rename_status = rename_with_clean_cut_before(SECOND_RENAME_PROGRAM);
    restart();
    create_file("/later");

    TEST_ASSERT_EQUAL_INT(LFS_ERR_IO, rename_status);
    TEST_ASSERT_EQUAL_UINT(6U, list_directory("/", names, LISTING_CAPACITY));
    TEST_ASSERT_EQUAL_STRING(".", names[0]);
    TEST_ASSERT_EQUAL_STRING("..", names[1]);
    TEST_ASSERT_EQUAL_STRING("dir", names[2]);
    TEST_ASSERT_EQUAL_STRING("keep", names[3]);
    TEST_ASSERT_EQUAL_STRING("later", names[4]);
    TEST_ASSERT_EQUAL_STRING("small", names[5]);
    TEST_ASSERT_EQUAL_UINT(4U, list_directory("/dir", names, LISTING_CAPACITY));
    TEST_ASSERT_EQUAL_STRING("moved", names[2]);
    TEST_ASSERT_EQUAL_STRING("x", names[3]);
    TEST_ASSERT_EQUAL_INT(0, lfs_stat(&test_volume.filesystem, "/small", &info));
    TEST_ASSERT_EQUAL_INT(LFS_TYPE_REG, info.type);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_first_two_programs_of_the_rename_have_the_recorded_indices);
    RUN_TEST(test_cut_before_the_first_program_lists_every_entry);
    RUN_TEST(test_cut_between_the_commits_hides_the_entry_after_the_moved_one);
    RUN_TEST(test_the_first_change_after_a_cut_between_the_commits_lists_the_entry_again);
    return UNITY_END();
}
