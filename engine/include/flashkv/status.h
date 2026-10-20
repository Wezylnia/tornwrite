#ifndef FLASHKV_STATUS_H
#define FLASHKV_STATUS_H

/* Result of an engine operation that can fail. FKV_OK is zero; every failure is negative. Callers
 * check the result of every function that returns it.
 *
 * FKV_RECOVERY_REQUIRED means the flash holds a store whose sectors must be read before it can be
 * opened. */

#define FKV_WARN_UNUSED_RESULT __attribute__((warn_unused_result))

enum fkv_status {
    FKV_OK = 0,
    FKV_INVALID_ARGUMENT = -1,
    FKV_NOT_FOUND = -2,
    FKV_BUFFER_TOO_SMALL = -3,
    FKV_CAPACITY = -4,
    FKV_NO_SPACE = -5,
    FKV_FLASH_ERROR = -6,
    FKV_NOT_OPEN = -7,
    FKV_RECOVERY_REQUIRED = -8,
    FKV_TRANSACTION_STATE = -9
};

#endif
