#ifndef FLASHDB_KV_FDB_CFG_H
#define FLASHDB_KV_FDB_CFG_H

/* Key-value database only. The time-series and file storage modes are not compiled. */
#define FDB_USING_KVDB

/* Flash storage goes through the Flash Abstraction Layer. NOR flash programs single bits, so the
 * write granularity is one bit. */
#define FDB_USING_FAL_MODE
#define FDB_WRITE_GRAN 1

/* Library diagnostics are not printed. Callers check every result through the key-value interface.
 */
#define FDB_PRINT(...) ((void)0)

#endif /* FLASHDB_KV_FDB_CFG_H */
