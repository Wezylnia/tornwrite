/* The semihosting call of the power-cut programs. The AAPCS passes the operation number in r0 and the
 * address of its block of words in r1, which are the registers that the semihosting interface reads,
 * so the call needs no moves: BKPT 0xAB makes QEMU perform the operation and leaves its result in r0. */
    .syntax unified
    .thumb
    .text
    .global semihost_call
    .thumb_func
    .type semihost_call, %function
semihost_call:
    bkpt 0xAB
    bx lr
    .size semihost_call, . - semihost_call
