#ifndef FLASHDB_FILE_MODE_FDB_CFG_H
#define FLASHDB_FILE_MODE_FDB_CFG_H

/* Key-value database in the POSIX file mode: each sector is a file of the database directory. The
 * flash abstraction layer of the adapter is not compiled in this configuration. */
#define FDB_USING_KVDB
#define FDB_USING_FILE_POSIX_MODE
#define FDB_WRITE_GRAN 1

/* Library diagnostics are not printed. Callers check every result through the key-value interface.
 */
#define FDB_PRINT(...) ((void)0)

#endif /* FLASHDB_FILE_MODE_FDB_CFG_H */
