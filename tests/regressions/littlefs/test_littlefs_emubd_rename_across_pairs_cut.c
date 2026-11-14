#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <bd/lfs_emubd.h>
#include <lfs.h>
#include <setjmp.h>
#include <unity.h>

/* A rename between two metadata pairs, cut between its two device writes, on the emulated block
 * device of the library's test runner.
 *
 * The volume is the emulator (lfs_emubd) with 16 blocks of 4096 bytes, read and program size 16,
 * cache 256, lookahead 128, erase value 0xFF and no block cycle limit. The volume holds the
 * directory /dir with the file /dir/x, and the root holds /keep, /old and /small. The rename
 * lfs_rename("/old", "/dir/moved") moves the entry to another metadata pair, so it has two device
 * writes, one per commit. A power cut is armed with lfs_emubd_setpowercycles: the cut follows the
 * write that makes the count reach zero, and it leaves the device as that write left it. The cut
 * is taken with a longjmp out of the power-loss callback, and the volume is then mounted again on
 * the same device, as a restart does.
 *
 * After a cut between the two commits, the pending move hides the entry after the moved one: /small
 * is absent from the root. After a cut after both writes, /small is found. */

#define BLOCK_SIZE_BYTES    4096U
#define BLOCK_COUNT         16U
#define READ_SIZE_BYTES     16U
#define PROG_SIZE_BYTES     16U
#define CACHE_SIZE_BYTES    256U
#define LOOKAHEAD_BYTES     128U
#define BLOCK_CYCLES        (-1)
#define ERASE_VALUE         0xFF
#define COUNT_BUDGET        1000000U
#define RENAME_WRITES       2U
#define CUT_BETWEEN_COMMITS 1U
#define CUT_AFTER_COMMITS   2U

static jmp_buf power_cut_point;

static void cut_power(void *data)
{
    (void)data;
    longjmp(power_cut_point, 1);
}

static const struct lfs_emubd_config device_config = {
    .read_size = READ_SIZE_BYTES,
    .prog_size = PROG_SIZE_BYTES,
    .erase_size = BLOCK_SIZE_BYTES,
    .erase_count = BLOCK_COUNT,
    .erase_value = ERASE_VALUE,
    .powerloss_cb = cut_power,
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

static void create_file(const char *path)
{
    lfs_file_t file;

    TEST_ASSERT_EQUAL_INT(
        0, lfs_file_open(&test_volume.filesystem, &file, path, LFS_O_WRONLY | LFS_O_CREAT));
    TEST_ASSERT_EQUAL_INT(0, lfs_file_close(&test_volume.filesystem, &file));
}

/* Creates the emulated device, formats and mounts it, and creates /dir/x, /keep, /old and /small.
 * No power cut is armed. */
static void create_volume(void)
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
    TEST_ASSERT_EQUAL_INT(0, lfs_emubd_create(config, &device_config));
    TEST_ASSERT_EQUAL_INT(0, lfs_format(&test_volume.filesystem, config));
    TEST_ASSERT_EQUAL_INT(0, lfs_mount(&test_volume.filesystem, config));
    TEST_ASSERT_EQUAL_INT(0, lfs_mkdir(&test_volume.filesystem, "/dir"));
    create_file("/dir/x");
    create_file("/keep");
    create_file("/old");
    create_file("/small");
}

/* Creates the volume and returns the number of device writes (erases and programs) of the rename,
 * counted with a budget that no cut reaches. */
static uint32_t rename_device_writes(void)
{
    create_volume();
    TEST_ASSERT_EQUAL_INT(0, lfs_emubd_setpowercycles(&test_volume.config, COUNT_BUDGET));
    TEST_ASSERT_EQUAL_INT(0, lfs_rename(&test_volume.filesystem, "/old", "/dir/moved"));
    const uint32_t writes = COUNT_BUDGET - (uint32_t)lfs_emubd_powercycles(&test_volume.config);
    TEST_ASSERT_EQUAL_INT(0, lfs_unmount(&test_volume.filesystem));
    TEST_ASSERT_EQUAL_INT(0, lfs_emubd_destroy(&test_volume.config));
    return writes;
}

/* Creates the volume, cuts power after `writes_before_cut` device writes of the rename, mounts the
 * volume again and returns the lfs_stat status of /small in the root. */
static int small_status_after_cut(uint32_t writes_before_cut)
{
    create_volume();
    TEST_ASSERT_EQUAL_INT(0, lfs_emubd_setpowercycles(&test_volume.config, writes_before_cut));
    if (setjmp(power_cut_point) == 0) {
        (void)lfs_rename(&test_volume.filesystem, "/old", "/dir/moved");
    }
    TEST_ASSERT_EQUAL_INT(0, lfs_mount(&test_volume.filesystem, &test_volume.config));
    struct lfs_info info;
    const int status = lfs_stat(&test_volume.filesystem, "/small", &info);
    TEST_ASSERT_EQUAL_INT(0, lfs_unmount(&test_volume.filesystem));
    TEST_ASSERT_EQUAL_INT(0, lfs_emubd_destroy(&test_volume.config));
    return status;
}

/* The rename has one device write per commit, so a cut can fall between the two commits. */
static void test_rename_across_pairs_makes_two_device_writes(void)
{
    TEST_ASSERT_EQUAL_UINT32(RENAME_WRITES, rename_device_writes());
}

/* A cut after the first commit's write hides the entry that follows the moved one. */
static void test_cut_between_the_two_commits_hides_the_entry_after_the_moved_one(void)
{
    TEST_ASSERT_EQUAL_INT(LFS_ERR_NOENT, small_status_after_cut(CUT_BETWEEN_COMMITS));
}

/* A cut after both commits' writes leaves the entry in the root. */
static void test_cut_after_both_commits_finds_the_entry_after_the_moved_one(void)
{
    TEST_ASSERT_EQUAL_INT(0, small_status_after_cut(CUT_AFTER_COMMITS));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_rename_across_pairs_makes_two_device_writes);
    RUN_TEST(test_cut_between_the_two_commits_hides_the_entry_after_the_moved_one);
    RUN_TEST(test_cut_after_both_commits_finds_the_entry_after_the_moved_one);
    return UNITY_END();
}
