/* Reset entry of the ESP32 FreeRTOS build: the ROM passes control here after it loads the image. The
 * entry sets the register window and the processor state, moves VECBASE to the vectors of the image,
 * and calls the C start code on its own stack. */
    .section .text
    .global _start
    .type _start, @function
_start:
    movi    a2, 0
    wsr     a2, windowbase
    rsync
    movi    a2, 1
    wsr     a2, windowstart
    movi    a2, 0x40000
    wsr     a2, ps
    rsync
    movi    a2, 0x40080000
    wsr     a2, vecbase
    rsync
    movi    a1, __stack_top
    j       1f
    .align  4
1:
    entry   a1, 32
    call4   call_start_cpu0
2:
    j       2b
    .size   _start, . - _start
