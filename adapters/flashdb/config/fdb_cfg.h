#ifndef FLASHDB_KV_FDB_CFG_H
#define FLASHDB_KV_FDB_CFG_H

/* Key-value database only. The time-series and file storage modes are not compiled. */
#define FDB_USING_KVDB

/* Flash storage goes through the Flash Abstraction Layer. The write granularity in bits is set by
 * the build: one bit for NOR flash, programmed one byte at a time, or 32 bits for a device whose
 * program unit is a four-byte word. */
#define FDB_USING_FAL_MODE
#ifndef FLASHDB_KV_WRITE_GRAN_BITS
#define FLASHDB_KV_WRITE_GRAN_BITS 1
#endif
#define FDB_WRITE_GRAN FLASHDB_KV_WRITE_GRAN_BITS

/* Library diagnostics are not printed. Callers check every result through the key-value interface.
 */
#define FDB_PRINT(...) ((void)0)

#endif /* FLASHDB_KV_FDB_CFG_H */
