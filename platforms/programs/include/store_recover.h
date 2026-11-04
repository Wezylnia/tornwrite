#ifndef PLATFORM_PROGRAMS_STORE_RECOVER_H
#define PLATFORM_PROGRAMS_STORE_RECOVER_H

#include <stdbool.h>
#include <stdint.h>

#include <flashkv/flashkv.h>

/* The store-and-recover program, which every RTOS platform runs on its flash. It writes eight keys,
 * closes the store, opens it again and checks every value, then deletes one key, adds one, closes,
 * opens again and checks the result. Then it deletes one key and adds one more without closing the
 * store, and opens the flash with a second store, so the log of the flash is not sealed. The second
 * store checks the result and closes. */

#define STORE_RECOVER_VALUE_BYTES     64U
#define STORE_RECOVER_OPERATION_COUNT 12U

/* The state of one run: the store, the second store that opens the unsealed flash, and the value
 * buffers. The caller allocates it; on a board it lives in static memory. */
struct store_recover {
    struct fkv_store store;
    struct fkv_store unsealed_store;
    uint8_t value[STORE_RECOVER_VALUE_BYTES];
    uint8_t read_value[STORE_RECOVER_VALUE_BYTES];
    /* The operations of the workload that the last run acknowledged: each put or delete that
     * returned FKV_OK. store_recover_run sets it to 0 and counts it up. */
    uint32_t operations_acknowledged;
    /* Called after each acknowledgement with the number acknowledged so far, or NULL for no calls.
     */
    void (*acknowledge)(uint32_t operations_acknowledged);
    /* Called once every step has passed. It returns false when the board's stack margin is short,
     * which fails the run with the step name "stack margin". NULL skips the check. */
    bool (*has_stack_margin)(void);
};

/* Runs the program on the flash behind port, which it erases first and which needs at least five
 * sectors of 4096 bytes or a geometry that fkv_format accepts. It prints its result through print,
 * in parts that make one line: "store-and-recover: PASS", or "store-and-recover: FAIL " and the
 * name of the first step that failed. Returns 0 when every step passed and 1 otherwise. */
uint32_t store_recover_run(struct store_recover *program, const struct fkv_flash_port *port,
                           void (*print)(const char *text));

/* Checks the store on the flash port after a power cut against the workload: the store must hold
 * exactly the state after some number of its operations, from none to all
 * STORE_RECOVER_OPERATION_COUNT of them. It opens the store in program->store, reads the keys of
 * the workload and closes the store. Returns 0 and writes that number to matched_operations when
 * the store holds one of those states, and 1 otherwise, including when the store does not open. */
uint32_t store_recover_check_prefix(struct store_recover *program,
                                    const struct fkv_flash_port *port,
                                    uint32_t *matched_operations);

#endif
