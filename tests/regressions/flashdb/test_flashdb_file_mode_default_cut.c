/* fork, waitpid, mkdtemp, unlink and rmdir are POSIX.1-2008 functions. */
/* NOLINTNEXTLINE(*-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,*-identifier-naming) */
#define _POSIX_C_SOURCE 200809L

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <flashdb.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <unity.h>

/* A cut in the first format of a FlashDB database in the POSIX file mode leaves a default value
 * unwritten, and the database does not write it again when it is opened.
 *
 * The database has two default values: "a" with the value "12" and "b" with the value "3". The
 * complete format makes FORMAT_WRITES file writes. A cut stops the process before the write that
 * follows the first cut_after writes, so the files keep the state of those writes; the cut is
 * clean, no write is partial. The database is opened again in the test process after each cut.
 *
 * After a cut after 1 to FIRST_DEFAULT_LAST_UNWRITTEN_CUT writes, neither default is stored. After
 * a cut after FIRST_DEFAULT_LAST_UNWRITTEN_CUT + 1 to SECOND_DEFAULT_LAST_UNWRITTEN_CUT writes, "a"
 * is stored and "b" is not. Without a write, and after the complete format, both are stored. */

#define DB_NAME                           "env"
#define SECTOR_SIZE_BYTES                 4096U
#define SECTOR_COUNT                      16U
#define MAX_SIZE_BYTES                    (SECTOR_COUNT * SECTOR_SIZE_BYTES)
#define NO_CUT                            UINT64_MAX
#define CUT_EXIT_STATUS                   7
#define PATH_BYTES                        256U
#define VALUE_BYTES                       16U
#define MESSAGE_BYTES                     48U
#define FORMAT_WRITES                     43U
#define FIRST_DEFAULT_LAST_UNWRITTEN_CUT  37U
#define SECOND_DEFAULT_LAST_UNWRITTEN_CUT 42U

static char key_a[] = "a";
static char value_a[] = "12";
static char key_b[] = "b";
static char value_b[] = "3";
static struct fdb_default_kv_node default_nodes[] = {
    {.key = key_a, .value = value_a, .value_len = sizeof(value_a) - 1U},
    {.key = key_b, .value = value_b, .value_len = sizeof(value_b) - 1U}};
static struct fdb_default_kv default_kv = {.kvs = default_nodes, .num = 2U};

static uint64_t writes_done;
static uint64_t cut_after_writes = NO_CUT;
static char directory_path[PATH_BYTES];

/* The file layer's write call. The process ends with CUT_EXIT_STATUS, before the write that follows
 * the first cut_after_writes writes, so the files keep the state of those writes. */
/* NOLINTNEXTLINE(*-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,*-identifier-naming) */
extern fdb_err_t __real__fdb_file_write(fdb_db_t db, uint32_t addr, const void *buf, size_t size,
                                        bool sync);

/* NOLINTNEXTLINE(*-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,*-identifier-naming) */
fdb_err_t __wrap__fdb_file_write(fdb_db_t db, uint32_t addr, const void *buf, size_t size,
                                 bool sync)
{
    if (writes_done == cut_after_writes) {
        _exit(CUT_EXIT_STATUS);
    }
    ++writes_done;
    return __real__fdb_file_write(db, addr, buf, size, sync);
}

static void remove_database_files(void)
{
    char path[PATH_BYTES + 32U];

    for (unsigned int index = 0U; index < SECTOR_COUNT; ++index) {
        (void)snprintf(path, sizeof(path), "%s/%s.fdb.%u", directory_path, DB_NAME, index);
        (void)unlink(path);
    }
}

static fdb_err_t open_database(struct fdb_kvdb *db)
{
    uint32_t sector_size_bytes = SECTOR_SIZE_BYTES;
    uint32_t max_size_bytes = MAX_SIZE_BYTES;
    bool file_mode = true;

    memset(db, 0, sizeof(*db));
    fdb_kvdb_control(db, FDB_KVDB_CTRL_SET_SEC_SIZE, &sector_size_bytes);
    fdb_kvdb_control(db, FDB_KVDB_CTRL_SET_MAX_SIZE, &max_size_bytes);
    fdb_kvdb_control(db, FDB_KVDB_CTRL_SET_FILE_MODE, &file_mode);
    return fdb_kvdb_init(db, DB_NAME, directory_path, &default_kv, NULL);
}

/* Returns whether the key holds exactly the value of `value_len` bytes. */
static bool value_is_stored(struct fdb_kvdb *db, const char *key, const char *value,
                            size_t value_len)
{
    uint8_t buffer[VALUE_BYTES];
    struct fdb_kv stored;

    if (value_len > sizeof(buffer) || fdb_kv_get_obj(db, key, &stored) == NULL ||
        stored.value_len != value_len) {
        return false;
    }
    struct fdb_blob blob_storage;
    fdb_blob_t blob = fdb_kv_to_blob(&stored, fdb_blob_make(&blob_storage, buffer, value_len));
    return fdb_blob_read(&db->parent, blob) == value_len && memcmp(buffer, value, value_len) == 0;
}

static uint64_t writes_of_complete_format(void)
{
    struct fdb_kvdb db;

    remove_database_files();
    cut_after_writes = NO_CUT;
    writes_done = 0U;
    TEST_ASSERT_EQUAL_INT(FDB_NO_ERR, open_database(&db));
    const uint64_t writes = writes_done;
    TEST_ASSERT_EQUAL_INT(FDB_NO_ERR, fdb_kvdb_deinit(&db));
    remove_database_files();
    return writes;
}

/* Child process: the format runs and the process ends at the cut. */
static void run_format_until_cut(uint64_t cut_after)
{
    struct fdb_kvdb db;

    cut_after_writes = cut_after;
    writes_done = 0U;
    (void)open_database(&db);
    _exit(0);
}

/* Formats the database in a child process cut after `cut_after` writes, then opens it again in this
 * process and reports whether each default is stored. */
static void format_cut_and_reopen(uint64_t cut_after, bool *first_stored, bool *second_stored)
{
    struct fdb_kvdb db;
    int status = 0;

    remove_database_files();
    const pid_t child = fork();
    if (child < 0) {
        TEST_FAIL_MESSAGE("fork failed");
    }
    if (child == 0) {
        run_format_until_cut(cut_after);
    }
    TEST_ASSERT_EQUAL_INT(child, waitpid(child, &status, 0));
    cut_after_writes = NO_CUT;
    writes_done = 0U;
    TEST_ASSERT_EQUAL_INT(FDB_NO_ERR, open_database(&db));
    *first_stored = value_is_stored(&db, key_a, value_a, sizeof(value_a) - 1U);
    *second_stored = value_is_stored(&db, key_b, value_b, sizeof(value_b) - 1U);
    TEST_ASSERT_EQUAL_INT(FDB_NO_ERR, fdb_kvdb_deinit(&db));
    remove_database_files();
}

/* Without a cut, the format makes FORMAT_WRITES writes. */
static void test_complete_format_writes_forty_three_times_and_stores_both_defaults(void)
{
    bool first_stored = false;
    bool second_stored = false;

    TEST_ASSERT_EQUAL_UINT64(FORMAT_WRITES, writes_of_complete_format());
    format_cut_and_reopen(FORMAT_WRITES, &first_stored, &second_stored);
    TEST_ASSERT_TRUE(first_stored);
    TEST_ASSERT_TRUE(second_stored);
}

/* A cut before the first write leaves nothing to repair, and the reopen stores both defaults. */
static void test_cut_before_the_first_write_leaves_both_defaults_stored(void)
{
    bool first_stored = false;
    bool second_stored = false;

    format_cut_and_reopen(0U, &first_stored, &second_stored);
    TEST_ASSERT_TRUE(first_stored);
    TEST_ASSERT_TRUE(second_stored);
}

/* A cut after 1 to FIRST_DEFAULT_LAST_UNWRITTEN_CUT writes leaves both defaults unwritten. */
static void test_cut_inside_the_first_format_leaves_both_defaults_unwritten(void)
{
    char message[MESSAGE_BYTES];

    for (uint64_t cut = 1U; cut <= FIRST_DEFAULT_LAST_UNWRITTEN_CUT; ++cut) {
        bool first_stored = false;
        bool second_stored = false;

        format_cut_and_reopen(cut, &first_stored, &second_stored);
        (void)snprintf(message, sizeof(message), "cut after %llu writes", (unsigned long long)cut);
        TEST_ASSERT_FALSE_MESSAGE(first_stored, message);
        TEST_ASSERT_FALSE_MESSAGE(second_stored, message);
    }
}

/* A cut after FIRST_DEFAULT_LAST_UNWRITTEN_CUT + 1 to SECOND_DEFAULT_LAST_UNWRITTEN_CUT writes
 * stores the first default and leaves the second unwritten. */
static void test_cut_after_the_first_default_leaves_the_second_unwritten(void)
{
    char message[MESSAGE_BYTES];

    for (uint64_t cut = FIRST_DEFAULT_LAST_UNWRITTEN_CUT + 1U;
         cut <= SECOND_DEFAULT_LAST_UNWRITTEN_CUT; ++cut) {
        bool first_stored = false;
        bool second_stored = false;

        format_cut_and_reopen(cut, &first_stored, &second_stored);
        (void)snprintf(message, sizeof(message), "cut after %llu writes", (unsigned long long)cut);
        TEST_ASSERT_TRUE_MESSAGE(first_stored, message);
        TEST_ASSERT_FALSE_MESSAGE(second_stored, message);
    }
}

void setUp(void)
{
    char template_path[] = "/tmp/flashdb-file-mode-XXXXXX";

    TEST_ASSERT_NOT_NULL(mkdtemp(template_path));
    (void)snprintf(directory_path, sizeof(directory_path), "%s", template_path);
}

void tearDown(void)
{
    remove_database_files();
    (void)rmdir(directory_path);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_complete_format_writes_forty_three_times_and_stores_both_defaults);
    RUN_TEST(test_cut_before_the_first_write_leaves_both_defaults_stored);
    RUN_TEST(test_cut_inside_the_first_format_leaves_both_defaults_unwritten);
    RUN_TEST(test_cut_after_the_first_default_leaves_the_second_unwritten);
    return UNITY_END();
}
