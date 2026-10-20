#ifndef FLASHKV_STATUS_H
#define FLASHKV_STATUS_H

/* Result of an engine operation that can fail. FKV_OK is zero; every failure is negative. Callers
 * check the result of every function that returns it. */

#define FKV_WARN_UNUSED_RESULT __attribute__((warn_unused_result))

enum fkv_status { FKV_OK = 0, FKV_INVALID_ARGUMENT = -1 };

#endif
