#ifndef FLASHKV_CONFIG_H
#define FLASHKV_CONFIG_H

/* Compile-time capacities of the flashkv engine. Each has a default that fits the 16-sector,
 * 4096-byte comparison geometry, and each may be redefined before this header is included. */

#ifndef FKV_MAX_KEYS
#define FKV_MAX_KEYS 32U
#endif

#ifndef FKV_MAX_KEY_BYTES
#define FKV_MAX_KEY_BYTES 16U
#endif

#ifndef FKV_MAX_VALUE_BYTES
#define FKV_MAX_VALUE_BYTES 64U
#endif

#ifndef FKV_MAX_TRANSACTION_OPERATIONS
#define FKV_MAX_TRANSACTION_OPERATIONS 8U
#endif

#ifndef FKV_MAX_SECTORS
#define FKV_MAX_SECTORS 64U
#endif

/* The most sectors of the live chain. A write that needs a sector when the chain has this many
 * first compacts the chain into one snapshot sector. The geometry may lower the limit; see the
 * write protocol of docs/disk-format.md. */
#ifndef FKV_MAX_CHAIN_SECTORS
#define FKV_MAX_CHAIN_SECTORS 4U
#endif

#endif
